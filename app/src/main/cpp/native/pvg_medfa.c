/*
 * MiTahoe: Apple's paravirtual GPU, host side, on Vulkan.
 *
 * Implements Henge's devices/pvg_lite.h API (so vmapple.c, vm.c, henge-vm.c and
 * snapshot.c stay as they are) on top of medfa12's pvg-vulkan device
 * (third_party/medfa12/pvg-vulkan, GPL-2.0-or-later): the guest's
 * AppleParavirtGPU driver talks to the gfx and IOSurface MMIO windows; pvg-vulkan
 * decodes the protocol, runs Metal render, compute and blit work on Vulkan
 * (shaders translated AIR -> SPIR-V by metal2vulkan, LGPL-3.0-or-later) and
 * answers with host actions: interrupts, scanouts, the cursor.
 *
 * This file is the Henge-side shim, modelled on medfa12's QEMU device
 * (hw/display/pvg-vulkan-mmio.c): guest memory accessors, a drain thread for
 * the device's queued work, a poll thread for completions, interrupt delivery
 * through Henge's GICv3, and the scanout copied into a frame the Android
 * Surface presenter shows. Nothing here counts work the GPU did not do: the
 * frame counter moves when pvg-vulkan hands over a scanout it produced, and
 * the Metal counters come from the Vulkan engine's own submit and dispatch
 * counters (pvg_vulkan_mitahoe_counters).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "pvg_lite.h"

#include "machine.h"
#include "mmu.h"
#include "mitahoe_native.h"
#include "pvg_vulkan_qemu_abi.h"
/* MiTahoe additions to pvg-vulkan's C ABI (src/qemu/abi.rs). */
size_t pvg_vulkan_mitahoe_set_modes(const uint32_t *wh, size_t count, uint32_t width_mm, uint32_t height_mm);

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

size_t pvg_vulkan_mitahoe_counters(uint64_t *out, size_t max);

#define GFX_WINDOW 0x4000u /* pvg-vulkan's register window; Henge maps 64 KB, the rest reads 0 */
#define PAGE PVG_VULKAN_GUEST_PAGE_SIZE_ARM64E

static uint32_t mode_w = 1280, mode_h = 800, mm_w, mm_h;
static void advertise_modes(void);

struct HvPvgLite {
    HvMachine *m;
    HvGic *gic;
    int gfx_irq, iosfc_irq;
    uint64_t handle;
    PVGVgpuHostOps ops;

    pthread_t drain_thread, poll_thread, action_thread;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int drain_pending, actions_pending, stopping;
    pthread_mutex_t action_mu; /* pop and apply in order, from whichever thread got there */

    /* The scanout surface pvg-vulkan paints (it may update only what changed, as into QEMU's surface), and the
       copy handed out with the cursor drawn in. */
    pthread_mutex_t frame_mu;
    uint8_t *work, *out;
    size_t work_cap, out_cap;
    uint32_t work_w, work_h;
    _Atomic uint64_t frame_seq; /* scanouts pvg-vulkan painted */

    /* Hardware cursor: a separate plane in PVG, composited onto the frame here. */
    pthread_mutex_t cursor_mu;
    uint32_t *cursor;
    uint32_t cursor_w, cursor_h, hot_x, hot_y;
    int cursor_x, cursor_y, cursor_show;
    uint8_t display_page[0x4000]; /* hv_vm_pointer reads the pointer at +0xe00 */

    _Atomic uint64_t irqs, scanout_failures;
    _Atomic uint64_t gfx_reads, gfx_writes, iosfc_reads, iosfc_writes, first_access_ms;
    uint64_t created_ns;
    _Atomic uint64_t last_action_ns; /* for the poll thread's back-off */
    void *layer;
};

static struct HvPvgLite *current;

/* ---- Guest memory --------------------------------------------------------- */

static int read_gpa(void *ctx, uint64_t gpa, uint8_t *buf, size_t len) {
    struct HvPvgLite *p = ctx;
    while (len) {
        size_t chunk = PAGE - (gpa & (PAGE - 1));
        if (chunk > len) chunk = len;
        void *src = hv_phys_ptr(p->m, gpa, chunk);
        if (!src) return -1;
        memcpy(buf, src, chunk);
        gpa += chunk, buf += chunk, len -= chunk;
    }
    return 0;
}

static int write_gpa(void *ctx, uint64_t gpa, const uint8_t *buf, size_t len) {
    struct HvPvgLite *p = ctx;
    uint64_t start = gpa, total = len;
    while (len) {
        size_t chunk = PAGE - (gpa & (PAGE - 1));
        if (chunk > len) chunk = len;
        void *dst = hv_phys_ptr(p->m, gpa, chunk);
        if (!dst) return -1;
        memcpy(dst, buf, chunk);
        gpa += chunk, buf += chunk, len -= chunk;
    }
    hv_dma_written(p->m, start, total); /* translated code made from these pages is stale */
    return 0;
}

static uint64_t mono_ns(void *ctx) {
    (void)ctx;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void wake(struct HvPvgLite *p, int drain, int actions) {
    pthread_mutex_lock(&p->mu);
    if (drain) p->drain_pending = 1;
    if (actions) p->actions_pending = 1;
    pthread_cond_broadcast(&p->cv);
    pthread_mutex_unlock(&p->mu);
}

static void schedule_bh(void *ctx) { wake(ctx, 1, 0); }
static void notify_actions(void *ctx) { wake(ctx, 0, 1); }

/* A CPU whose translation regime can read kernel addresses: the one doing this MMIO access, else CPU 0
   (TTBR1, the kernel's half, is the same on every CPU). */
static HvCpu *walker(struct HvPvgLite *p) { return hv_self ? hv_self : p->m->cpus[0]; }

static int read_kva(void *ctx, uint64_t kva, uint8_t *buf, size_t len) {
    struct HvPvgLite *p = ctx;
    HvCpu *cpu = walker(p);
    if (!cpu) return -1;
    while (len) {
        HvWalk w;
        hv_mmu_walk(cpu, kva, HV_ACC_READ, 1, &w);
        if (w.fsc) return -1;
        size_t chunk = PAGE - (kva & (PAGE - 1));
        if (chunk > len) chunk = len;
        void *src = hv_phys_ptr(p->m, w.pa, chunk);
        if (!src) return -1;
        memcpy(buf, src, chunk);
        kva += chunk, buf += chunk, len -= chunk;
    }
    return 0;
}

static int read_xreg(void *ctx, uint32_t index, uint64_t *out) {
    (void)ctx;
    if (!out || index >= 31 || !hv_self) return -1; /* only from the CPU doing the MMIO access */
    *out = hv_self->x[index];
    return 0;
}

/* A view of the pages when they are contiguous in host memory (guest RAM is one mapping); otherwise no view,
   as medfa12's device answers on Linux. */
static int map_pages(void *ctx, const uint64_t *gpas, size_t count, void **out_ptr) {
    struct HvPvgLite *p = ctx;
    if (!gpas || !count || !out_ptr) return -1;
    uint8_t *first = hv_phys_ptr(p->m, gpas[0], PAGE);
    if (!first || ((uintptr_t)first & (PAGE - 1))) return -1;
    for (size_t i = 1; i < count; i++)
        if ((uint8_t *)hv_phys_ptr(p->m, gpas[i], PAGE) != first + i * PAGE) return -1;
    *out_ptr = first;
    return 0;
}

static void unmap_pages(void *ctx, void *ptr, size_t len) { (void)ctx, (void)ptr, (void)len; }

static int guest_ram_regions(void *ctx, PVGVgpuGuestRamRegion *out, size_t max) {
    struct HvPvgLite *p = ctx;
    size_t n = 0;
    for (int i = 0; i < p->m->nram; i++) {
        HvRam *r = &p->m->ram[i];
        if (r->readonly || !r->host) continue;
        if (out && n < max) out[n] = (PVGVgpuGuestRamRegion){r->pa, (uint64_t)(uintptr_t)r->host, r->size};
        n++;
    }
    return (int)n;
}

static int is_ram_gpa(void *ctx, uint64_t gpa) {
    struct HvPvgLite *p = ctx;
    HvRam *r = hv_ram_lookup(p->m, gpa);
    return r && !r->readonly;
}

/* Henge cannot observe guest stores to a page set: the documented answer is token 0, "assume written". */
static uint64_t track_guest_writes(void *ctx, const uint64_t *gpas, size_t count, size_t page_size) {
    (void)ctx, (void)gpas, (void)count, (void)page_size;
    return 0;
}
static void untrack_guest_writes(void *ctx, uint64_t token) { (void)ctx, (void)token; }
static uint64_t guest_write_gen(void *ctx, uint64_t token) { (void)ctx, (void)token; return 0; }
static int64_t guest_written_pages(void *ctx, uint64_t token, uint64_t since, uint64_t *out, size_t max) {
    (void)ctx, (void)token, (void)since, (void)out, (void)max;
    return -1;
}

/* ---- Host actions -------------------------------------------------------------- */

static void paint_scanout(struct HvPvgLite *p, uint32_t mapping, uint32_t w, uint32_t h, uint32_t gen) {
    uint32_t may = 0;
    if (!w || !h || w > PVG_VULKAN_MAX_SCANOUT_DIM || h > PVG_VULKAN_MAX_SCANOUT_DIM) return;
    if (pvg_vulkan_qemu_scanout_may_paint(p->handle, mapping, &may) != PVG_VULKAN_QEMU_OK || !may) return;
    pthread_mutex_lock(&p->frame_mu);
    size_t need = (size_t)w * h * 4;
    if (p->work_w != w || p->work_h != h || p->work_cap < need) {
        uint8_t *n = realloc(p->work, need);
        if (!n) { pthread_mutex_unlock(&p->frame_mu); return; }
        memset(n, 0, need);
        p->work = n, p->work_cap = need, p->work_w = w, p->work_h = h;
        gen = 0; /* a new surface: paint all of it */
    }
    int rc = pvg_vulkan_qemu_scanout_copy(p->handle, mapping, p->work, w * 4, w, h, gen);
    if (rc == PVG_VULKAN_QEMU_OK) atomic_fetch_add(&p->frame_seq, 1);
    else if (rc != PVG_VULKAN_QEMU_EMPTY) atomic_fetch_add(&p->scanout_failures, 1);
    pthread_mutex_unlock(&p->frame_mu);
}

static void cursor_glyph(struct HvPvgLite *p) {
    PVGVgpuCursorGlyphInfo info;
    if (pvg_vulkan_qemu_cursor_glyph_info(p->handle, &info) != PVG_VULKAN_QEMU_OK) return;
    if (!info.width || !info.height || info.pixel_count != info.width * info.height || info.width > 512 || info.height > 512) return;
    uint32_t *px = malloc((size_t)info.pixel_count * 4);
    if (!px) return;
    if (pvg_vulkan_qemu_cursor_glyph_copy(p->handle, px, info.pixel_count) != PVG_VULKAN_QEMU_OK) { free(px); return; }
    pthread_mutex_lock(&p->cursor_mu);
    free(p->cursor);
    p->cursor = px, p->cursor_w = info.width, p->cursor_h = info.height, p->hot_x = info.hot_x, p->hot_y = info.hot_y;
    pthread_mutex_unlock(&p->cursor_mu);
}

static void apply(struct HvPvgLite *p, const PVGVgpuHostAction *a) {
    switch (a->kind) {
    case PVG_VULKAN_HOST_ACTION_IRQ_GFX:
        hv_gicv3_pend(p->gic, p->gfx_irq);
        atomic_fetch_add(&p->irqs, 1);
        break;
    case PVG_VULKAN_HOST_ACTION_IRQ_IOSFC:
        hv_gicv3_pend(p->gic, p->iosfc_irq);
        atomic_fetch_add(&p->irqs, 1);
        break;
    case PVG_VULKAN_HOST_ACTION_SCANOUT:
        paint_scanout(p, (uint32_t)a->a0, (uint32_t)a->a1, (uint32_t)a->a2, (uint32_t)a->a3);
        break;
    case PVG_VULKAN_HOST_ACTION_CURSOR: {
        pthread_mutex_lock(&p->cursor_mu);
        p->cursor_x = (int)a->a0, p->cursor_y = (int)a->a1, p->cursor_show = a->a2 != 0;
        pthread_mutex_unlock(&p->cursor_mu);
        uint32_t at = p->cursor_show ? ((uint32_t)(p->cursor_y & 0xffff) << 16 | (uint32_t)(p->cursor_x & 0xffff)) : 0xffffffffu;
        memcpy(p->display_page + 0xe00, &at, 4);
        break;
    }
    case PVG_VULKAN_HOST_ACTION_CURSOR_GLYPH:
        cursor_glyph(p);
        break;
    default: /* TRACE, the host-window's input and close: not used on Android (input goes through Henge's USB devices) */
        break;
    }
}

static int deliver(struct HvPvgLite *p) {
    if (!p->handle) return 0;
    int n = 0;
    pthread_mutex_lock(&p->action_mu);
    PVGVgpuHostAction a;
    while (pvg_vulkan_qemu_device_pop_action(p->handle, &a) == PVG_VULKAN_QEMU_OK) apply(p, &a), n++;
    pthread_mutex_unlock(&p->action_mu);
    if (n) atomic_store(&p->last_action_ns, mono_ns(NULL));
    return n;
}

static void touched(struct HvPvgLite *p) {
    if (!atomic_load(&p->first_access_ms)) {
        uint64_t ms = (mono_ns(NULL) - p->created_ns) / 1000000 + 1;
        uint64_t zero = 0;
        if (atomic_compare_exchange_strong(&p->first_access_ms, &zero, ms))
            fprintf(stderr, "mitahoe: gpu: the guest's GPU driver reached the device %.1f s after it was created\n", ms / 1000.0);
        atomic_store(&p->last_action_ns, mono_ns(NULL));
    }
}

static void *drain_main(void *arg) {
    struct HvPvgLite *p = arg;
    pthread_setname_np(pthread_self(), "gpu-drain");
    for (;;) {
        pthread_mutex_lock(&p->mu);
        while (!p->drain_pending && !p->stopping) pthread_cond_wait(&p->cv, &p->mu);
        if (p->stopping) { pthread_mutex_unlock(&p->mu); break; }
        p->drain_pending = 0;
        pthread_mutex_unlock(&p->mu);
        int rc = pvg_vulkan_qemu_device_drain(p->handle);
        if (rc != PVG_VULKAN_QEMU_OK) fprintf(stderr, "mitahoe: pvg-vulkan: drain failed (%d)\n", rc);
        deliver(p);
    }
    return NULL;
}

static void *action_main(void *arg) {
    struct HvPvgLite *p = arg;
    pthread_setname_np(pthread_self(), "gpu-actions");
    for (;;) {
        pthread_mutex_lock(&p->mu);
        while (!p->actions_pending && !p->stopping) pthread_cond_wait(&p->cv, &p->mu);
        if (p->stopping) { pthread_mutex_unlock(&p->mu); break; }
        p->actions_pending = 0;
        pthread_mutex_unlock(&p->mu);
        deliver(p);
    }
    return NULL;
}

/* Completions and scanouts that arrive without an MMIO access (medfa12 polls from QEMU's main loop). */
/* Every 4 ms while the GPU is busy (as medfa12's QEMU main loop); after a second with nothing to deliver, every
   50 ms, so an idle or not-yet-started guest GPU does not wake a core 250 times a second. An MMIO access or an
   action brings it back to 4 ms at once (the MMIO path delivers by itself in between). */
static void *poll_main(void *arg) {
    struct HvPvgLite *p = arg;
    pthread_setname_np(pthread_self(), "gpu-poll");
    while (!__atomic_load_n(&p->stopping, __ATOMIC_ACQUIRE)) {
        if (pvg_vulkan_qemu_device_poll(p->handle) == PVG_VULKAN_QEMU_OK) deliver(p);
        int idle = mono_ns(NULL) - atomic_load(&p->last_action_ns) > 1000000000ull;
        struct timespec ts = {0, (idle ? 50 : 4) * 1000 * 1000};
        nanosleep(&ts, NULL);
    }
    return NULL;
}

/* ---- MMIO ------------------------------------------------------------------------ */

static uint64_t gfx_read(void *opaque, uint64_t off, unsigned size) {
    struct HvPvgLite *p = opaque;
    atomic_fetch_add(&p->gfx_reads, 1);
    touched(p);
    uint64_t v = 0;
    if (off >= GFX_WINDOW) return 0;
    if (pvg_vulkan_qemu_gfx_read(p->handle, off, size, &v) != PVG_VULKAN_QEMU_OK) return 0;
    return v;
}

static _Atomic int gpu_touched; /* the guest's driver has talked to the device: its state is in pvg-vulkan now */
int hv_pvg_lite_in_use(HvPvgLite *p) { return p && atomic_load(&gpu_touched); }

static void gfx_write(void *opaque, uint64_t off, uint64_t v, unsigned size) {
    atomic_store(&gpu_touched, 1);
    struct HvPvgLite *p = opaque;
    atomic_fetch_add(&p->gfx_writes, 1);
    touched(p);
    atomic_store(&p->last_action_ns, mono_ns(NULL));
    if (off >= GFX_WINDOW) return;
    if (pvg_vulkan_qemu_gfx_write(p->handle, off, v, size) == PVG_VULKAN_QEMU_OK) deliver(p);
}

static uint64_t iosfc_read(void *opaque, uint64_t off, unsigned size) {
    struct HvPvgLite *p = opaque;
    atomic_fetch_add(&p->iosfc_reads, 1);
    touched(p);
    uint64_t v = 0;
    if (pvg_vulkan_qemu_iosfc_read(p->handle, off, size, &v) != PVG_VULKAN_QEMU_OK) return 0;
    return v;
}

static void iosfc_write(void *opaque, uint64_t off, uint64_t v, unsigned size) {
    struct HvPvgLite *p = opaque;
    atomic_fetch_add(&p->iosfc_writes, 1);
    touched(p);
    atomic_store(&p->last_action_ns, mono_ns(NULL));
    if (pvg_vulkan_qemu_iosfc_write(p->handle, off, v, size) == PVG_VULKAN_QEMU_OK) deliver(p);
}

/* ---- pvg_lite.h ------------------------------------------------------------------- */

HvPvgLite *hv_pvg_lite_create(HvMachine *m, HvGic *gic, uint64_t gfx_pa, uint64_t iosfc_pa, int gfx_irq, int iosfc_irq) {
    if (pvg_vulkan_qemu_abi_version() != PVG_VULKAN_QEMU_ABI_VERSION) {
        fprintf(stderr, "mitahoe: pvg-vulkan ABI %u, expected %u: no GPU\n", pvg_vulkan_qemu_abi_version(),
                PVG_VULKAN_QEMU_ABI_VERSION);
        return NULL;
    }
    struct HvPvgLite *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->m = m, p->gic = gic, p->gfx_irq = gfx_irq, p->iosfc_irq = iosfc_irq;
    p->created_ns = mono_ns(NULL);
    atomic_store(&p->last_action_ns, p->created_ns);
    memset(p->display_page + 0xe00, 0xff, 4);
    pthread_mutex_init(&p->mu, NULL);
    pthread_cond_init(&p->cv, NULL);
    pthread_mutex_init(&p->action_mu, NULL);
    pthread_mutex_init(&p->cursor_mu, NULL);
    pthread_mutex_init(&p->frame_mu, NULL);
    p->ops = (PVGVgpuHostOps){
        .abi_version = PVG_VULKAN_QEMU_ABI_VERSION,
        .struct_size = sizeof(PVGVgpuHostOps),
        .ctx = p,
        .read_gpa = read_gpa,
        .write_gpa = write_gpa,
        .mono_ns = mono_ns,
        .schedule_bh = schedule_bh,
        .read_kva = read_kva,
        .read_xreg = read_xreg,
        .map_pages = map_pages,
        .unmap_pages = unmap_pages,
        .guest_ram_regions = guest_ram_regions,
        .is_ram_gpa = is_ram_gpa,
        .notify_actions = notify_actions,
        .map_pages_stable = 1, /* a direct pointer into guest RAM, never remapped */
        .track_guest_writes = track_guest_writes,
        .untrack_guest_writes = untrack_guest_writes,
        .guest_write_gen = guest_write_gen,
        .guest_written_pages = guest_written_pages,
    };
    PVGVgpuQemuCreateInfo info = {
        .abi_version = PVG_VULKAN_QEMU_ABI_VERSION,
        .struct_size = sizeof(PVGVgpuQemuCreateInfo),
        .host_ops = &p->ops,
        .guest_page_shift = PVG_VULKAN_GUEST_PAGE_SHIFT_ARM64E,
    };
    PVGVgpuQemuDevice dev = {0};
    advertise_modes();
    int rc = pvg_vulkan_qemu_device_create(&info, &dev);
    if (rc != PVG_VULKAN_QEMU_OK || !dev.handle) {
        fprintf(stderr, "mitahoe: pvg-vulkan: device_create failed (%d)\n", rc);
        free(p);
        return NULL;
    }
    p->handle = dev.handle;
    char name[32] = "";
    pvg_vulkan_qemu_backend_name(name, sizeof name);
    fprintf(stderr, "mitahoe: pvg-vulkan device up (backend %s, ABI %u)\n", name, PVG_VULKAN_QEMU_ABI_VERSION);
    hv_machine_add_mmio(m, gfx_pa, 0x10000, p, gfx_read, gfx_write, "gfx");
    hv_machine_add_mmio(m, iosfc_pa, 0x10000, p, iosfc_read, iosfc_write, "iosurface");
    pthread_create(&p->drain_thread, NULL, drain_main, p);
    pthread_create(&p->action_thread, NULL, action_main, p);
    pthread_create(&p->poll_thread, NULL, poll_main, p);
    __atomic_store_n(&current, p, __ATOMIC_RELEASE);
    return p;
}

void hv_pvg_lite_destroy(HvPvgLite *p) {
    if (!p) return;
    __atomic_store_n(&current, NULL, __ATOMIC_RELEASE);
    pthread_mutex_lock(&p->mu);
    __atomic_store_n(&p->stopping, 1, __ATOMIC_RELEASE);
    pthread_cond_broadcast(&p->cv);
    pthread_mutex_unlock(&p->mu);
    pthread_join(p->drain_thread, NULL);
    pthread_join(p->action_thread, NULL);
    pthread_join(p->poll_thread, NULL);
    pvg_vulkan_qemu_device_destroy(p->handle);
    free(p->work);
    free(p->out);
    free(p->cursor);
    free(p);
}

void hv_pvg_lite_poll(HvPvgLite *p) {
    if (p && pvg_vulkan_qemu_device_poll(p->handle) == PVG_VULKAN_QEMU_OK) deliver(p);
}

/* The newest scanout with the cursor drawn in. The buffer stays valid until the next call (one presenter). */
int hv_pvg_lite_frame(HvPvgLite *p, const uint8_t **pixels, uint32_t *width, uint32_t *height) {
    if (!p || !atomic_load(&p->frame_seq)) return -1;
    pthread_mutex_lock(&p->frame_mu);
    uint32_t w = p->work_w, h = p->work_h;
    size_t need = (size_t)w * h * 4;
    if (p->out_cap < need) {
        uint8_t *n = realloc(p->out, need);
        if (!n) { pthread_mutex_unlock(&p->frame_mu); return -1; }
        p->out = n, p->out_cap = need;
    }
    memcpy(p->out, p->work, need);
    pthread_mutex_unlock(&p->frame_mu);
    uint8_t *f = p->out;
    pthread_mutex_lock(&p->cursor_mu);
    if (p->cursor && p->cursor_show) {
        for (uint32_t y = 0; y < p->cursor_h; y++) {
            int fy = p->cursor_y - (int)p->hot_y + (int)y;
            if (fy < 0 || fy >= (int)h) continue;
            for (uint32_t x = 0; x < p->cursor_w; x++) {
                int fx = p->cursor_x - (int)p->hot_x + (int)x;
                if (fx < 0 || fx >= (int)w) continue;
                uint32_t c = p->cursor[y * p->cursor_w + x];
                uint32_t a = c >> 24;
                if (!a) continue;
                uint8_t *d = f + ((size_t)fy * w + (size_t)fx) * 4; /* BGRA */
                d[0] = (uint8_t)(((c & 0xff) * a + d[0] * (255 - a)) / 255);
                d[1] = (uint8_t)((((c >> 8) & 0xff) * a + d[1] * (255 - a)) / 255);
                d[2] = (uint8_t)((((c >> 16) & 0xff) * a + d[2] * (255 - a)) / 255);
            }
        }
    }
    pthread_mutex_unlock(&p->cursor_mu);
    *pixels = f, *width = w, *height = h;
    return 0;
}

int hv_pvg_lite_snapshot(HvPvgLite *p, uint8_t *bgra, uint32_t width, uint32_t height) {
    const uint8_t *f;
    uint32_t w, h;
    if (hv_pvg_lite_frame(p, &f, &w, &h) != 0) return -1;
    /* nearest-neighbour scale to what the caller asked for */
    for (uint32_t y = 0; y < height; y++)
        for (uint32_t x = 0; x < width; x++)
            memcpy(bgra + ((size_t)y * width + x) * 4, f + ((size_t)(y * h / height) * w + (x * w / width)) * 4, 4);
    return 0;
}

uint64_t hv_pvg_lite_gpu_frames(HvPvgLite *p) { return p ? atomic_load(&p->frame_seq) : 0; }
void hv_pvg_lite_set_layer(HvPvgLite *p, void *layer) { if (p) p->layer = layer; }
uint8_t *hv_pvg_lite_display_page(HvPvgLite *p) { return p ? p->display_page : NULL; }
void hv_pvg_lite_barrier_stats(HvPvgLite *p, uint64_t out[4]) { (void)p; memset(out, 0, 4 * sizeof *out); }
void hv_pvg_lite_quiesce(HvPvgLite *p) {
    if (p) { pvg_vulkan_qemu_device_drain(p->handle); deliver(p); }
}
void hv_pvg_lite_set_mode(uint32_t width, uint32_t height) { mode_w = width, mode_h = height; }
void hv_pvg_lite_set_size_mm(uint32_t width_mm, uint32_t height_mm) { mm_w = width_mm, mm_h = height_mm; }

/* The modes macOS may choose from in System Settings → Displays: the machine's own first (the one it starts in),
   then the usual 16:10 sizes (the tablet's shape) and 1920×1080. macOS switches between them while it runs and
   the screen follows the size of what it presents. The panel's millimetres set what macOS calls Retina. */
static void advertise_modes(void) {
    static const uint32_t common[][2] = {{1280, 800}, {1440, 900}, {1680, 1050}, {1920, 1200}, {2560, 1600},
                                         {2880, 1800}, {1920, 1080}, {2560, 1440}};
    uint32_t wh[2 * 12];
    size_t n = 0;
    wh[n * 2] = mode_w & ~1u, wh[n * 2 + 1] = mode_h & ~1u, n++;
    for (size_t i = 0; i < sizeof common / sizeof common[0]; i++) {
        if (common[i][0] == wh[0] && common[i][1] == wh[1]) continue;
        wh[n * 2] = common[i][0], wh[n * 2 + 1] = common[i][1], n++;
    }
    /* Xiaomi Pad 6: an 11-inch 16:10 panel, about 237 × 148 mm. Another size if the app gave one. */
    uint32_t kept = (uint32_t)pvg_vulkan_mitahoe_set_modes(wh, n, mm_w ? mm_w : 237, mm_h ? mm_h : 148);
    fprintf(stderr, "mitahoe: display: %ux%u preferred, %u modes advertised\n", mode_w, mode_h, kept);
}

/* The GPU's state lives in pvg-vulkan, which has no save format: a saved machine cannot carry it.
   Saving writes an empty section and restoring refuses it, so a resume fails cleanly instead of
   continuing with a guest driver that no longer matches its device. */
size_t hv_pvg_lite_state(HvPvgLite *p, void *out, size_t cap) { (void)p, (void)out, (void)cap; return 0; }
int hv_pvg_lite_set_state(HvPvgLite *p, const void *in, size_t len) {
    (void)p, (void)in, (void)len;
    fprintf(stderr, "mitahoe: pvg-vulkan has no saved state: this machine cannot resume, boot it instead\n");
    return -1;
}
size_t hv_pvg_lite_display_state(HvPvgLite *p, void *out, size_t cap) { (void)p, (void)out, (void)cap; return 0; }
void hv_pvg_lite_set_display_state(HvPvgLite *p, const void *in, size_t len) { (void)p, (void)in, (void)len; }

void hv_pvg_lite_debug(HvPvgLite *p, FILE *f) {
    if (!p) return;
    MitahoePvgStats s;
    mitahoe_pvg_stats(&s);
    fprintf(f, "pvg-vulkan: frames %llu, irqs %llu, scanout failures %llu, submits %llu, draws %llu, dispatches %llu\n",
            (unsigned long long)atomic_load(&p->frame_seq), (unsigned long long)atomic_load(&p->irqs),
            (unsigned long long)atomic_load(&p->scanout_failures), (unsigned long long)s.submits,
            (unsigned long long)s.draws, (unsigned long long)s.dispatches);
}

int hv_pvg_trace_on(void) { return 0; }

/* Henge's Metal path (pvg_metal.m) is not part of this build; these exist only for the header. */
int hv_pvg_lite_task_read(HvPvgLite *p, uint32_t t, uint64_t o, void *to, uint32_t l) { (void)p, (void)t, (void)o, (void)to, (void)l; return -1; }
uint32_t hv_pvg_lite_task_page(HvPvgLite *p, uint32_t t, uint64_t o) { (void)p, (void)t, (void)o; return 0; }
uint8_t *hv_pvg_lite_page(HvPvgLite *p, uint32_t g) { (void)p, (void)g; return NULL; }
void *hv_pvg_lite_phys(HvPvgLite *p, uint64_t pa, uint64_t len) { return p ? hv_phys_ptr(p->m, pa, len) : NULL; }
uint64_t hv_pvg_lite_task_objects(HvPvgLite *p, uint32_t t) { (void)p, (void)t; return 0; }
int hv_pvg_lite_old_driver(HvPvgLite *p) { (void)p; return 0; }
const uint8_t *hv_pvg_lite_surface(HvPvgLite *p, uint32_t m) { (void)p, (void)m; return NULL; }
void hv_pvg_lite_task_pages(HvPvgLite *p, uint32_t t, uint64_t f, uint64_t n, uint32_t *o) { (void)p, (void)t, (void)f, (void)n, (void)o; }
void hv_pvg_lite_command(HvPvgLite *p, const uint32_t *c, uint32_t l) { (void)p, (void)c, (void)l; }
void hv_pvg_lite_complete(HvPvgLite *p, uint32_t ch, uint32_t st) { (void)p, (void)ch, (void)st; }

/* ---- Counters for the app -------------------------------------------------------- */

int mitahoe_pvg_stats(MitahoePvgStats *s) {
    memset(s, 0, sizeof *s);
    struct HvPvgLite *p = __atomic_load_n(&current, __ATOMIC_ACQUIRE);
    uint64_t c[7] = {0};
    size_t n = pvg_vulkan_mitahoe_counters(c, 7);
    s->backend_built = n > 0;
    s->submits = c[0];
    s->draws = c[1];
    s->dispatches = c[2];
    s->shaders_compiled = c[3] + c[4];
    s->device_lost = c[5];
    s->gpu_stamps = c[6];
    s->metal_translated = c[1] + c[2]; /* Metal draws and dispatches the Vulkan engine executed */
    if (!p) return -1;
    s->gpu_frames = atomic_load(&p->frame_seq);
    s->irqs = atomic_load(&p->irqs);
    s->scanout_failures = atomic_load(&p->scanout_failures);
    s->gfx_reads = atomic_load(&p->gfx_reads), s->gfx_writes = atomic_load(&p->gfx_writes);
    s->iosfc_reads = atomic_load(&p->iosfc_reads), s->iosfc_writes = atomic_load(&p->iosfc_writes);
    s->first_access_ms = atomic_load(&p->first_access_ms);
    return 0;
}
