/*
 * MiTahoe Android port: mach_absolute_time() as the Henge engine expects it.
 *
 * Henge assumes Apple silicon's 24 MHz system counter everywhere (guest
 * CNTFRQ_EL0, timer deadlines, spin limits). Snapdragon 870's generic timer
 * runs at 19.2 MHz, so the host counter (CNTVCT_EL0, readable from EL0 on
 * Android) is rescaled to 24 MHz here. The scale is computed from the real
 * CNTFRQ_EL0 once, so other SoCs work too.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef MITAHOE_COMPAT_MACH_TIME_H
#define MITAHOE_COMPAT_MACH_TIME_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mach_timebase_info {
    uint32_t numer;
    uint32_t denom;
} mach_timebase_info_data_t, *mach_timebase_info_t;

#define MITAHOE_GUEST_HZ 24000000ull

/* Host counter frequency (CNTFRQ_EL0) and the 24 MHz scale, set up once. */
extern uint64_t mitahoe_cntfrq;
extern uint64_t mitahoe_scale_mul; /* 2^32 * 24 MHz / CNTFRQ */
void mitahoe_time_init(void);

static inline uint64_t mitahoe_host_counter(void) {
#if defined(__aarch64__)
    uint64_t v;
    __asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(v)::"memory");
    return v;
#else
    extern uint64_t mitahoe_host_counter_fallback(void);
    return mitahoe_host_counter_fallback();
#endif
}

/* 24 MHz ticks. 128-bit product: exact for the device's lifetime. */
static inline uint64_t mach_absolute_time(void) {
    if (__builtin_expect(mitahoe_scale_mul == 0, 0)) mitahoe_time_init();
    return (uint64_t)(((unsigned __int128)mitahoe_host_counter() * mitahoe_scale_mul) >> 32);
}

static inline int mach_timebase_info(mach_timebase_info_t info) {
    /* 24 MHz ticks to ns: 125/3 */
    info->numer = 125;
    info->denom = 3;
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif
