/*
 * MiTahoe Android port: the subset of Mach APIs that the Henge engine uses,
 * implemented on Linux/bionic (port/src/mach_compat.c).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef MITAHOE_COMPAT_MACH_H
#define MITAHOE_COMPAT_MACH_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "mach_time.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef int kern_return_t;
typedef uint32_t mach_port_t;
typedef mach_port_t task_t;
typedef mach_port_t thread_act_t;
typedef uint32_t mach_msg_type_number_t;
typedef int *thread_info_t;
typedef int thread_flavor_t;
typedef uintptr_t vm_address_t;
typedef uintptr_t vm_size_t;
typedef uint64_t memory_object_size_t;
typedef int vm_prot_t;
typedef unsigned vm_inherit_t;
typedef int boolean_t;

#define KERN_SUCCESS 0
#define KERN_FAILURE 5
#define KERN_NO_SPACE 3
#define KERN_NOT_SUPPORTED 46
#define MACH_PORT_NULL ((mach_port_t)0)
#define TASK_NULL ((task_t)0)
#ifndef FALSE
#define FALSE 0
#define TRUE 1
#endif

#define VM_FLAGS_FIXED 0x0000
#define VM_FLAGS_ANYWHERE 0x0001
#define VM_FLAGS_OVERWRITE 0x4000
#define VM_PROT_NONE 0
#define VM_PROT_READ 1
#define VM_PROT_WRITE 2
#define VM_PROT_EXECUTE 4
#define VM_INHERIT_NONE 2

typedef struct time_value {
    int seconds;
    int microseconds;
} time_value_t;

#define TH_STATE_RUNNING 1
#define TH_STATE_STOPPED 2
#define TH_STATE_WAITING 3
#define TH_STATE_UNINTERRUPTIBLE 4
#define TH_STATE_HALTED 5

typedef struct thread_basic_info {
    time_value_t user_time;
    time_value_t system_time;
    int cpu_usage;
    int policy;
    int run_state;
    int flags;
    int suspend_count;
    int sleep_time;
} thread_basic_info_data_t;
#define THREAD_BASIC_INFO 3
#define THREAD_BASIC_INFO_COUNT ((mach_msg_type_number_t)(sizeof(thread_basic_info_data_t) / sizeof(int)))

/* A "port" here is a Linux thread id (gettid), which is what the engine stores
   per CPU and later asks about. Task ports are always the current process. */
mach_port_t mach_thread_self(void);
mach_port_t mitahoe_mach_task_self(void);
#define mach_task_self() mitahoe_mach_task_self()
#define mach_task_self_ mitahoe_mach_task_self()
kern_return_t mach_port_deallocate(task_t task, mach_port_t name);
kern_return_t thread_info(thread_act_t thread, thread_flavor_t flavor, thread_info_t out, mach_msg_type_number_t *count);

/* Virtual memory: anonymous mappings. Named memory entries (the iOS
   "outside the footprint" trick) do not exist on Linux and report failure,
   so callers take their ordinary allocation path. */
kern_return_t vm_allocate(task_t task, vm_address_t *addr, vm_size_t size, int flags);
kern_return_t vm_deallocate(task_t task, vm_address_t addr, vm_size_t size);
kern_return_t mach_make_memory_entry_64(task_t task, memory_object_size_t *size, uint64_t offset, vm_prot_t perm,
                                        mach_port_t *entry, mach_port_t parent);
kern_return_t vm_map(task_t task, vm_address_t *addr, vm_size_t size, vm_address_t mask, int flags, mach_port_t object,
                     uint64_t offset, boolean_t copy, vm_prot_t cur, vm_prot_t max, vm_inherit_t inherit);
kern_return_t vm_remap(task_t task, vm_address_t *target, vm_size_t size, vm_address_t mask, int flags, task_t src_task,
                       vm_address_t src, boolean_t copy, vm_prot_t *cur, vm_prot_t *max, vm_inherit_t inherit);
const char *mach_error_string(kern_return_t kr);

#ifdef __cplusplus
}
#endif

#endif
