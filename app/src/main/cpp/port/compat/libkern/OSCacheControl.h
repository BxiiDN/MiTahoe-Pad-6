/* MiTahoe Android port. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MITAHOE_OSCACHECONTROL_H
#define MITAHOE_OSCACHECONTROL_H
#include <stddef.h>
static inline void sys_icache_invalidate(void *start, size_t len) {
    __builtin___clear_cache((char *)start, (char *)start + len);
}
static inline void sys_dcache_flush(void *start, size_t len) { (void)start; (void)len; __asm__ volatile("dsb ish" ::: "memory"); }
#endif
