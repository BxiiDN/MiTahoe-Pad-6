/*
 * MiTahoe Android port: Mach API subset on Linux/bionic.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <pthread/qos.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

uint64_t mitahoe_cntfrq;
uint64_t mitahoe_scale_mul;

#if !defined(__aarch64__)
/* Host-side unit tests on x86-64: CLOCK_MONOTONIC as a 1 GHz counter. */
uint64_t mitahoe_host_counter_fallback(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
#endif

void mitahoe_time_init(void) {
    uint64_t f = 0;
#if defined(__aarch64__)
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
#else
    f = 1000000000ull;
#endif
    if (f == 0) f = 19200000ull; /* Qualcomm's usual rate if firmware left CNTFRQ unset */
    uint64_t mul = (uint64_t)(((unsigned __int128)MITAHOE_GUEST_HZ << 32) / f);
    __atomic_store_n(&mitahoe_cntfrq, f, __ATOMIC_RELAXED);
    __atomic_store_n(&mitahoe_scale_mul, mul, __ATOMIC_RELEASE);
}

mach_port_t mach_thread_self(void) { return (mach_port_t)syscall(SYS_gettid); }
mach_port_t mitahoe_mach_task_self(void) { return (mach_port_t)getpid(); }
kern_return_t mach_port_deallocate(task_t task, mach_port_t name) {
    (void)task;
    (void)name;
    return KERN_SUCCESS;
}

/* /proc/self/task/<tid>/stat: state is field 3, utime and stime fields 14 and 15 (clock ticks). */
kern_return_t thread_info(thread_act_t thread, thread_flavor_t flavor, thread_info_t out, mach_msg_type_number_t *count) {
    if (flavor != THREAD_BASIC_INFO || !count || *count < THREAD_BASIC_INFO_COUNT) return KERN_FAILURE;
    char path[64], buf[1024];
    snprintf(path, sizeof path, "/proc/self/task/%u/stat", (unsigned)thread);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return KERN_FAILURE;
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return KERN_FAILURE;
    buf[n] = 0;
    char *p = strrchr(buf, ')'); /* the name may contain spaces */
    if (!p || p[1] != ' ') return KERN_FAILURE;
    char state = p[2];
    unsigned long long utime = 0, stime = 0;
    /* After ") S ": fields 4..13 are skipped, then utime stime. */
    if (sscanf(p + 4, "%*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu", &utime, &stime) != 2) return KERN_FAILURE;
    long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0) hz = 100;
    thread_basic_info_data_t *ti = (thread_basic_info_data_t *)out;
    memset(ti, 0, sizeof *ti);
    ti->user_time.seconds = (int)(utime / (unsigned long long)hz);
    ti->user_time.microseconds = (int)((utime % (unsigned long long)hz) * 1000000ull / (unsigned long long)hz);
    ti->system_time.seconds = (int)(stime / (unsigned long long)hz);
    ti->system_time.microseconds = (int)((stime % (unsigned long long)hz) * 1000000ull / (unsigned long long)hz);
    ti->run_state = state == 'R' ? TH_STATE_RUNNING : state == 'D' ? TH_STATE_UNINTERRUPTIBLE
                  : state == 'T' || state == 't' ? TH_STATE_STOPPED : TH_STATE_WAITING;
    *count = THREAD_BASIC_INFO_COUNT;
    return KERN_SUCCESS;
}

kern_return_t vm_allocate(task_t task, vm_address_t *addr, vm_size_t size, int flags) {
    (void)task;
    int mflags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
    void *hint = NULL;
    if (!(flags & VM_FLAGS_ANYWHERE)) {
        hint = (void *)*addr;
        mflags |= MAP_FIXED;
    }
    void *p = mmap(hint, size, PROT_READ | PROT_WRITE, mflags, -1, 0);
    if (p == MAP_FAILED) return KERN_NO_SPACE;
    *addr = (vm_address_t)p;
    return KERN_SUCCESS;
}

kern_return_t vm_deallocate(task_t task, vm_address_t addr, vm_size_t size) {
    (void)task;
    return munmap((void *)addr, size) == 0 ? KERN_SUCCESS : KERN_FAILURE;
}

kern_return_t mach_make_memory_entry_64(task_t task, memory_object_size_t *size, uint64_t offset, vm_prot_t perm,
                                        mach_port_t *entry, mach_port_t parent) {
    (void)task; (void)size; (void)offset; (void)perm; (void)parent;
    if (entry) *entry = MACH_PORT_NULL;
    return KERN_NOT_SUPPORTED;
}

kern_return_t vm_map(task_t task, vm_address_t *addr, vm_size_t size, vm_address_t mask, int flags, mach_port_t object,
                     uint64_t offset, boolean_t copy, vm_prot_t cur, vm_prot_t max, vm_inherit_t inherit) {
    (void)task; (void)addr; (void)size; (void)mask; (void)flags; (void)object; (void)offset; (void)copy; (void)cur;
    (void)max; (void)inherit;
    return KERN_NOT_SUPPORTED;
}

kern_return_t vm_remap(task_t task, vm_address_t *target, vm_size_t size, vm_address_t mask, int flags, task_t src_task,
                       vm_address_t src, boolean_t copy, vm_prot_t *cur, vm_prot_t *max, vm_inherit_t inherit) {
    (void)task; (void)target; (void)size; (void)mask; (void)flags; (void)src_task; (void)src; (void)copy; (void)cur;
    (void)max; (void)inherit;
    return KERN_NOT_SUPPORTED;
}

const char *mach_error_string(kern_return_t kr) {
    switch (kr) {
    case KERN_SUCCESS: return "success";
    case KERN_NO_SPACE: return "no space";
    case KERN_NOT_SUPPORTED: return "not supported on Android";
    default: return "failure";
    }
}

int pthread_set_qos_class_self_np(qos_class_t qos, int relpri) {
    (void)relpri;
    int nice = qos >= QOS_CLASS_USER_INTERACTIVE ? -8 : qos >= QOS_CLASS_USER_INITIATED ? -4
             : qos >= QOS_CLASS_DEFAULT ? 0 : qos >= QOS_CLASS_UTILITY ? 4 : 10;
    /* Raising priority (negative nice) may be refused for an app; that is fine. */
    if (setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), nice) != 0 && nice < 0)
        setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 0);
    return 0;
}

int pthread_cond_timedwait_relative_np(pthread_cond_t *cond, pthread_mutex_t *mutex, const struct timespec *rel) {
    struct timespec abs;
    clock_gettime(CLOCK_REALTIME, &abs); /* default-initialised condition variables use CLOCK_REALTIME */
    abs.tv_sec += rel->tv_sec;
    abs.tv_nsec += rel->tv_nsec;
    if (abs.tv_nsec >= 1000000000L) {
        abs.tv_sec += abs.tv_nsec / 1000000000L;
        abs.tv_nsec %= 1000000000L;
    }
    return pthread_cond_timedwait(cond, mutex, &abs);
}

kern_return_t mach_memory_entry_ownership(mach_port_t entry, task_t owner, int ledger_tag, int ledger_flags) {
    (void)entry; (void)owner; (void)ledger_tag; (void)ledger_flags;
    return KERN_NOT_SUPPORTED;
}

/* Darwin's compare-and-wait on a 32-bit word (core/machine.c, HV_SYNC_WAIT) is Linux's futex. */
#include <limits.h>
#include <linux/futex.h>
#define UL_WAKE_ALL 0x100u

int __ulock_wait(uint32_t operation, void *addr, uint64_t value, uint32_t timeout_us) {
    (void)operation;
    struct timespec ts = {(time_t)(timeout_us / 1000000u), (long)(timeout_us % 1000000u) * 1000L};
    long rc = syscall(SYS_futex, addr, FUTEX_WAIT_PRIVATE, (uint32_t)value, timeout_us ? &ts : NULL, NULL, 0);
    return rc == 0 ? 0 : -errno;
}

int __ulock_wake(uint32_t operation, void *addr, uint64_t wake_value) {
    (void)wake_value;
    long rc = syscall(SYS_futex, addr, FUTEX_WAKE_PRIVATE, (operation & UL_WAKE_ALL) ? INT_MAX : 1, NULL, NULL, 0);
    return rc >= 0 ? 0 : -errno;
}
