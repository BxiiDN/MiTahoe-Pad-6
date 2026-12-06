/*
 * MiTahoe Android port: the JIT memory Henge's app layer (henge-vm.c) asks
 * for. On iOS a debugger grants it; on Android the app maps it itself, as an
 * RW + RX dual mapping of one memfd (see jit_region_android.c).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "henge-ios-jit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 1u
#endif

static HengeDualMapping mapping;
static size_t wanted = 512u << 20; /* the code cache; set before the first machine starts */

void mitahoe_jit_set_size(size_t bytes) {
    if (bytes >= (64u << 20)) wanted = bytes;
}

HengeDualMapping henge_ios_jit_allocate(size_t bytes) {
    HengeDualMapping m = {0};
    int fd = (int)syscall(SYS_memfd_create, "mitahoe-jit", MFD_CLOEXEC);
    if (fd < 0) return m;
    if (ftruncate(fd, (off_t)bytes) == 0) {
        void *rw = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        void *rx = mmap(NULL, bytes, PROT_READ | PROT_EXEC, MAP_SHARED, fd, 0);
        if (rw != MAP_FAILED && rx != MAP_FAILED) {
            m.rw_addr = rw, m.rx_addr = rx, m.size = bytes;
        } else {
            if (rw != MAP_FAILED) munmap(rw, bytes);
            if (rx != MAP_FAILED) munmap(rx, bytes);
        }
    }
    close(fd);
    return m;
}

HengeDualMapping *henge_ios_jit_get_mapping(void) {
    if (!mapping.rw_addr) {
        mapping = henge_ios_jit_allocate(wanted);
        if (!mapping.rw_addr) fprintf(stderr, "mitahoe: jit: could not map %zu MB of code cache\n", wanted >> 20);
        else fprintf(stderr, "mitahoe: jit: %zu MB code cache, RW and RX views of one memfd\n", wanted >> 20);
    }
    return mapping.rw_addr ? &mapping : NULL;
}

void henge_ios_jit_release(HengeDualMapping *m) {
    if (!m || !m->rw_addr) return;
    munmap(m->rw_addr, m->size);
    munmap(m->rx_addr, m->size);
    memset(m, 0, sizeof *m);
}

bool henge_ios_jit_is_available(void) { return henge_ios_jit_get_mapping() != NULL; }
void henge_ios_jit_install_trap_handler(void) {}
void henge_ios_jit_detach(void) {}
bool henge_ios_jit_mapjit_works(void) { return true; }
const char *henge_ios_jit_self_route(void) { return "android-memfd"; }
bool henge_ios_jit_prewarm(size_t bytes) { (void)bytes; return true; }
bool henge_ios_jit_prewarm_self(size_t bytes) { (void)bytes; return true; }
bool henge_ios_jit_reserve_bottom(size_t end) { (void)end; return true; }
int henge_ios_take_high_room(void **base, size_t *bytes) { (void)base; (void)bytes; return 0; }

/* Profiling hook the iOS build starts; nothing on Android. */
void hv_prof_ios_start(void) {}

size_t os_proc_available_memory(void) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return 0;
    char line[256];
    unsigned long long kb = 0;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1) break;
    fclose(f);
    return (size_t)kb * 1024u;
}
