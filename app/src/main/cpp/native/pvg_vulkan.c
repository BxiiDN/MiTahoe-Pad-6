/*
 * MiTahoe: the host side of Apple's paravirtual GPU on Android/Vulkan.
 *
 * Henge's devices/pvg_lite.c speaks the protocol of macOS's own guest driver
 * (AppleParavirtGPU) and hands each command to a backend through the
 * hv_pvg_metal_* functions; on iOS that backend (pvg_metal.m) replays them
 * with Metal, loading the guest's Metal libraries (AIR) directly. Android has
 * no Metal, so this backend is where Metal work becomes Vulkan work.
 *
 * STATUS (be precise about what this does today):
 *  - Implemented: the command protocol. Every command is taken in order on a
 *    worker thread and completed (hv_pvg_lite_complete), so the guest's GPU
 *    driver and WindowServer never wait forever; resource bookkeeping commands
 *    are accepted; swap (0x08) and cursor commands reach pvg_lite as on iOS.
 *  - Implemented: counters of everything received, by opcode, readable from
 *    the app (GPU Manager / Diagnostics), so "is the GPU accelerated?" is
 *    answered by numbers, not by the existence of a Vulkan device.
 *  - NOT implemented yet: executing Metal command buffers (0x37/0x43/0x45).
 *    That needs the guest's AIR shaders translated to SPIR-V and Metal's
 *    render/compute/blit encoders mapped onto Vulkan (the approach of
 *    medfa12/apple-silicon-anyos-project and of reims-vgpu's metal2vulkan).
 *    Until then those commands complete without drawing, so the guest's
 *    screen stays empty: there is no hardware-accelerated macOS display yet.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "pvg_lite.h"
#include "mitahoe_native.h"

#include <dispatch/dispatch.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct HvPvgMetal {
    HvPvgLite *lite;
    dispatch_queue_t worker;
    atomic_int stopping;
    void *layer;
    _Atomic uint64_t by_op[256];
    _Atomic uint64_t metal_untranslated;
    _Atomic uint64_t swaps;
    _Atomic uint64_t commands;
};

static struct HvPvgMetal *current; /* one machine per process, as in Henge */

HvPvgMetal *hv_pvg_metal_create(HvPvgLite *lite) {
    struct HvPvgMetal *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->lite = lite;
    m->worker = dispatch_queue_create("mitahoe.pvg", DISPATCH_QUEUE_SERIAL);
    __atomic_store_n(&current, m, __ATOMIC_RELEASE);
    fprintf(stderr, "mitahoe: pvg-vulkan: protocol backend up; Metal command translation is not implemented yet\n");
    return m;
}

typedef struct {
    struct HvPvgMetal *m;
    HvPvgLite *lite;
    uint32_t ch, len;
    uint32_t *cmd;
} Job;

static void run_job(void *arg) {
    Job *j = arg;
    struct HvPvgMetal *m = j->m;
    uint32_t *cmd = j->cmd, len = j->len;
    uint32_t op = cmd[0] & 0xffff, skip = (cmd[0] >> 16) * 8;
    uint32_t n = len > 12 + skip ? len - 12 - skip : 0;
    atomic_fetch_add(&m->commands, 1);
    atomic_fetch_add(&m->by_op[op & 0xff], 1);
    if (!atomic_load(&m->stopping)) {
        if (op == 0x43 || op == 0x45 || op == 0x37) {
            /* A Metal command buffer: not translated yet (see the header). */
            atomic_fetch_add(&m->metal_untranslated, 1);
        } else if (op == 0x25 || op == 0x28 || op == 0x35 || op == 0x3e || op == 0x34 || op == 0x3f || op == 0x20) {
            /* Object lifetime, synchronisation and purgeability: nothing held on the host yet. */
        } else {
            hv_pvg_lite_command(j->lite, cmd, len);
            if (op == 8 && n >= 16) atomic_fetch_add(&m->swaps, 1);
        }
        hv_pvg_lite_complete(j->lite, j->ch, cmd[2]);
    }
    free(cmd);
    free(j);
}

void hv_pvg_metal_submit(HvPvgMetal *m, HvPvgLite *lite, uint32_t ch, uint32_t *cmd, uint32_t len) {
    Job *j = malloc(sizeof *j);
    if (!j) {
        hv_pvg_lite_complete(lite, ch, cmd[2]);
        free(cmd);
        return;
    }
    *j = (Job){m, lite, ch, len, cmd};
    dispatch_async_f(m->worker, j, run_job);
}

static void noop(void *ctx) { (void)ctx; }

void hv_pvg_metal_destroy(HvPvgMetal *m) {
    if (!m) return;
    atomic_store(&m->stopping, 1);
    dispatch_sync_f(m->worker, NULL, noop);
    __atomic_store_n(&current, NULL, __ATOMIC_RELEASE);
    free(m);
}

void hv_pvg_metal_quiesce(HvPvgMetal *m) {
    if (m) dispatch_sync_f(m->worker, NULL, noop);
}

int hv_pvg_metal_snapshot(HvPvgMetal *m, uint8_t *bgra, uint32_t width, uint32_t height) {
    (void)m; (void)bgra; (void)width; (void)height;
    return -1; /* no frame: nothing is rendered yet */
}

int hv_pvg_metal_frame(HvPvgMetal *m, const uint8_t **pixels, uint32_t *width, uint32_t *height) {
    (void)m; (void)pixels; (void)width; (void)height;
    return -1;
}

void hv_pvg_metal_unmap(HvPvgMetal *m, uint32_t mapping) { (void)m; (void)mapping; }
void hv_pvg_metal_cursor_moved(HvPvgMetal *m) { (void)m; }
void hv_pvg_metal_set_layer(HvPvgMetal *m, void *layer) { if (m) m->layer = layer; }
uint64_t hv_pvg_metal_gpu_frames(HvPvgMetal *m) { (void)m; return 0; }
size_t hv_pvg_metal_display_state(HvPvgMetal *m, void *out, size_t cap) { (void)m; (void)out; (void)cap; return 0; }
void hv_pvg_metal_set_display_state(HvPvgMetal *m, const void *in, size_t len) { (void)m; (void)in; (void)len; }

int mitahoe_pvg_stats(MitahoePvgStats *s) {
    memset(s, 0, sizeof *s);
    struct HvPvgMetal *m = __atomic_load_n(&current, __ATOMIC_ACQUIRE);
    if (!m) return -1;
    s->commands = atomic_load(&m->commands);
    s->metal_untranslated = atomic_load(&m->metal_untranslated);
    s->metal_translated = 0;
    s->swaps = atomic_load(&m->swaps);
    s->gpu_frames = 0;
    for (int i = 0; i < 256; i++) s->by_op[i] = atomic_load(&m->by_op[i]);
    return 0;
}
