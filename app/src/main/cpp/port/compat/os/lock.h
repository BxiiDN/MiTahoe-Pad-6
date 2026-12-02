/* MiTahoe Android port: os_unfair_lock as a small test-and-test-and-set lock
   that yields to the scheduler when contended. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MITAHOE_OS_LOCK_H
#define MITAHOE_OS_LOCK_H
#include <sched.h>
#include <stdint.h>
typedef struct os_unfair_lock_s { uint32_t _v; } os_unfair_lock, *os_unfair_lock_t;
#define OS_UNFAIR_LOCK_INIT ((os_unfair_lock){0})
static inline void os_unfair_lock_lock(os_unfair_lock_t l) {
    for (unsigned spins = 0;; spins++) {
        if (!__atomic_load_n(&l->_v, __ATOMIC_RELAXED) && !__atomic_exchange_n(&l->_v, 1, __ATOMIC_ACQUIRE)) return;
        if (spins > 64) sched_yield(); else __asm__ volatile("yield");
    }
}
static inline int os_unfair_lock_trylock(os_unfair_lock_t l) { return !__atomic_exchange_n(&l->_v, 1, __ATOMIC_ACQUIRE); }
static inline void os_unfair_lock_unlock(os_unfair_lock_t l) { __atomic_store_n(&l->_v, 0, __ATOMIC_RELEASE); }
static inline void os_unfair_lock_assert_owner(const os_unfair_lock *l) { (void)l; }
#endif
