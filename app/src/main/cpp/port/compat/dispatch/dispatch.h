/* MiTahoe Android port: the libdispatch subset Henge's host code uses, on
   pthreads, with blocks copied through the vendored BlocksRuntime (MIT).
   SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MITAHOE_DISPATCH_H
#define MITAHOE_DISPATCH_H
#include <stddef.h>
#include <stdint.h>
#include <pthread/qos.h>
#include <Block.h>
typedef uint64_t dispatch_time_t;
typedef long dispatch_once_t;
typedef struct mitahoe_queue *dispatch_queue_t;
typedef struct mitahoe_group *dispatch_group_t;
typedef void (^dispatch_block_t)(void);
typedef void (*dispatch_function_t)(void *);
#define DISPATCH_TIME_NOW 0ull
#define DISPATCH_TIME_FOREVER (~0ull)
#define NSEC_PER_SEC 1000000000ull
#define NSEC_PER_MSEC 1000000ull
#define NSEC_PER_USEC 1000ull
#define DISPATCH_QUEUE_SERIAL ((void *)0)
dispatch_time_t dispatch_time(dispatch_time_t when, int64_t delta);
dispatch_queue_t dispatch_get_global_queue(long identifier, unsigned long flags);
dispatch_queue_t dispatch_queue_create(const char *label, void *attr);
void dispatch_async_f(dispatch_queue_t q, void *ctx, dispatch_function_t fn);
void dispatch_sync_f(dispatch_queue_t q, void *ctx, dispatch_function_t fn);
void dispatch_after_f(dispatch_time_t when, dispatch_queue_t q, void *ctx, dispatch_function_t fn);
void dispatch_once_f(dispatch_once_t *pred, void *ctx, dispatch_function_t fn);
dispatch_group_t dispatch_group_create(void);
void dispatch_group_async_f(dispatch_group_t g, dispatch_queue_t q, void *ctx, dispatch_function_t fn);
long dispatch_group_wait(dispatch_group_t g, dispatch_time_t timeout);
void dispatch_release(void *object);
void dispatch_apply_f(size_t iterations, dispatch_queue_t q, void *ctx, void (*fn)(void *, size_t));

/* Block forms. Deferred blocks are copied to the heap and released after they run. */
void mitahoe_block_run_release(void *block);
void mitahoe_block_run(void *block);
void mitahoe_block_apply(void *block, size_t i);
static inline void dispatch_after(dispatch_time_t w, dispatch_queue_t q, dispatch_block_t b) {
    dispatch_after_f(w, q, Block_copy(b), mitahoe_block_run_release);
}
static inline void dispatch_async(dispatch_queue_t q, dispatch_block_t b) {
    dispatch_async_f(q, Block_copy(b), mitahoe_block_run_release);
}
static inline void dispatch_group_async(dispatch_group_t g, dispatch_queue_t q, dispatch_block_t b) {
    dispatch_group_async_f(g, q, Block_copy(b), mitahoe_block_run_release);
}
static inline void dispatch_sync(dispatch_queue_t q, dispatch_block_t b) { dispatch_sync_f(q, (void *)b, mitahoe_block_run); }
static inline void dispatch_once(dispatch_once_t *p, dispatch_block_t b) { dispatch_once_f(p, (void *)b, mitahoe_block_run); }
static inline void dispatch_apply(size_t n, dispatch_queue_t q, void (^b)(size_t)) {
    dispatch_apply_f(n, q, (void *)b, mitahoe_block_apply);
}
#endif
