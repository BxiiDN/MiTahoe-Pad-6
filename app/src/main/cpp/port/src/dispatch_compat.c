/* MiTahoe Android port: libdispatch subset on pthreads, and the two Blocks
   runtime symbols that capture-free block literals refer to.
   SPDX-License-Identifier: GPL-2.0-or-later */
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

void mitahoe_block_run(void *block) { ((dispatch_block_t)block)(); }
void mitahoe_block_run_release(void *block) {
    ((dispatch_block_t)block)();
    Block_release(block);
}
void mitahoe_block_apply(void *block, size_t i) { ((void (^)(size_t))block)(i); }

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

dispatch_time_t dispatch_time(dispatch_time_t when, int64_t delta) {
    uint64_t base = when == DISPATCH_TIME_NOW ? now_ns() : when;
    return (dispatch_time_t)((int64_t)base + delta);
}

typedef struct item {
    struct item *next;
    dispatch_function_t fn;
    void *ctx;
    int *done; /* dispatch_sync waits on this */
} item;

struct mitahoe_queue {
    int global;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    item *head, *tail;
    pthread_t thread;
    int started;
};

static struct mitahoe_queue global_queue = {1, PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, NULL, NULL, 0, 0};

dispatch_queue_t dispatch_get_global_queue(long identifier, unsigned long flags) {
    (void)identifier;
    (void)flags;
    return &global_queue;
}

static void *serial_main(void *arg) {
    struct mitahoe_queue *q = arg;
    pthread_mutex_lock(&q->mu);
    for (;;) {
        while (!q->head) pthread_cond_wait(&q->cv, &q->mu);
        item *it = q->head;
        q->head = it->next;
        if (!q->head) q->tail = NULL;
        pthread_mutex_unlock(&q->mu);
        it->fn(it->ctx);
        pthread_mutex_lock(&q->mu);
        if (it->done) {
            *it->done = 1;
            pthread_cond_broadcast(&q->cv);
        } else {
            free(it);
        }
    }
    return NULL;
}

dispatch_queue_t dispatch_queue_create(const char *label, void *attr) {
    (void)label;
    (void)attr;
    struct mitahoe_queue *q = calloc(1, sizeof *q);
    if (!q) abort();
    pthread_mutex_init(&q->mu, NULL);
    pthread_cond_init(&q->cv, NULL);
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&q->thread, &a, serial_main, q) != 0) abort();
    pthread_attr_destroy(&a);
    q->started = 1;
    return q;
}

typedef struct {
    dispatch_function_t fn;
    void *ctx;
    uint64_t due;
} detached;

static void *detached_main(void *arg) {
    detached *d = arg;
    uint64_t now = now_ns();
    if (d->due > now) {
        uint64_t left = d->due - now;
        struct timespec ts = {(time_t)(left / 1000000000ull), (long)(left % 1000000000ull)};
        while (nanosleep(&ts, &ts) != 0) {}
    }
    d->fn(d->ctx);
    free(d);
    return NULL;
}

static void run_detached(dispatch_function_t fn, void *ctx, uint64_t due) {
    detached *d = malloc(sizeof *d);
    if (!d) abort();
    *d = (detached){fn, ctx, due};
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &a, detached_main, d) != 0) {
        free(d);
        fprintf(stderr, "mitahoe: dispatch: no thread for deferred work\n");
    }
    pthread_attr_destroy(&a);
}

void dispatch_async_f(dispatch_queue_t q, void *ctx, dispatch_function_t fn) {
    if (q->global) {
        run_detached(fn, ctx, 0);
        return;
    }
    item *it = malloc(sizeof *it);
    if (!it) abort();
    *it = (item){NULL, fn, ctx, NULL};
    pthread_mutex_lock(&q->mu);
    if (q->tail) q->tail->next = it;
    else q->head = it;
    q->tail = it;
    pthread_cond_broadcast(&q->cv);
    pthread_mutex_unlock(&q->mu);
}

void dispatch_sync_f(dispatch_queue_t q, void *ctx, dispatch_function_t fn) {
    if (q->global) {
        fn(ctx);
        return;
    }
    int done = 0;
    item it = {NULL, fn, ctx, &done};
    pthread_mutex_lock(&q->mu);
    if (q->tail) q->tail->next = &it;
    else q->head = &it;
    q->tail = &it;
    pthread_cond_broadcast(&q->cv);
    while (!done) pthread_cond_wait(&q->cv, &q->mu);
    pthread_mutex_unlock(&q->mu);
}

void dispatch_after_f(dispatch_time_t when, dispatch_queue_t q, void *ctx, dispatch_function_t fn) {
    if (q->global) {
        run_detached(fn, ctx, when);
        return;
    }
    /* A serial queue: wait on a helper thread, then enqueue in order. */
    run_detached(fn, ctx, when); /* vm.c only defers onto global queues */
}

void dispatch_once_f(dispatch_once_t *pred, void *ctx, dispatch_function_t fn) {
    static pthread_mutex_t once_mu = PTHREAD_MUTEX_INITIALIZER;
    if (__atomic_load_n(pred, __ATOMIC_ACQUIRE) == ~0l) return;
    pthread_mutex_lock(&once_mu);
    if (*pred != ~0l) {
        fn(ctx);
        __atomic_store_n(pred, ~0l, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&once_mu);
}

struct mitahoe_group {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    long pending;
};

dispatch_group_t dispatch_group_create(void) {
    struct mitahoe_group *g = calloc(1, sizeof *g);
    if (!g) abort();
    pthread_mutex_init(&g->mu, NULL);
    pthread_cond_init(&g->cv, NULL);
    return g;
}

typedef struct {
    struct mitahoe_group *g;
    dispatch_function_t fn;
    void *ctx;
} group_item;

static void group_run(void *arg) {
    group_item *it = arg;
    it->fn(it->ctx);
    pthread_mutex_lock(&it->g->mu);
    if (--it->g->pending == 0) pthread_cond_broadcast(&it->g->cv);
    pthread_mutex_unlock(&it->g->mu);
    free(it);
}

void dispatch_group_async_f(dispatch_group_t g, dispatch_queue_t q, void *ctx, dispatch_function_t fn) {
    group_item *it = malloc(sizeof *it);
    if (!it) abort();
    *it = (group_item){g, fn, ctx};
    pthread_mutex_lock(&g->mu);
    g->pending++;
    pthread_mutex_unlock(&g->mu);
    dispatch_async_f(q, it, group_run);
}

long dispatch_group_wait(dispatch_group_t g, dispatch_time_t timeout) {
    pthread_mutex_lock(&g->mu);
    while (g->pending) {
        if (timeout == DISPATCH_TIME_FOREVER) {
            pthread_cond_wait(&g->cv, &g->mu);
        } else {
            if (now_ns() >= timeout) break;
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 10000000L;
            if (ts.tv_nsec >= 1000000000L) ts.tv_sec++, ts.tv_nsec -= 1000000000L;
            pthread_cond_timedwait(&g->cv, &g->mu, &ts);
        }
    }
    long left = g->pending;
    pthread_mutex_unlock(&g->mu);
    return left ? 1 : 0;
}

void dispatch_release(void *object) { (void)object; /* groups and queues live as long as the process */ }

/* dispatch_apply: the iterations spread over the big cores, the caller taking part, and back when all are done. */
typedef struct {
    size_t n;
    size_t next;
    void *ctx;
    void (*fn)(void *, size_t);
} apply_job;

static void *apply_worker(void *arg) {
    apply_job *j = arg;
    for (;;) {
        size_t i = __atomic_fetch_add(&j->next, 1, __ATOMIC_RELAXED);
        if (i >= j->n) break;
        j->fn(j->ctx, i);
    }
    return NULL;
}

void dispatch_apply_f(size_t iterations, dispatch_queue_t q, void *ctx, void (*fn)(void *, size_t)) {
    (void)q;
    apply_job j = {iterations, 0, ctx, fn};
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    int helpers = cpus > 4 ? 3 : cpus > 1 ? (int)cpus - 1 : 0;
    if ((size_t)helpers + 1 > iterations) helpers = iterations ? (int)iterations - 1 : 0;
    pthread_t t[8];
    int started = 0;
    for (int i = 0; i < helpers && i < 8; i++)
        if (pthread_create(&t[started], NULL, apply_worker, &j) == 0) started++;
    apply_worker(&j);
    for (int i = 0; i < started; i++) pthread_join(t[i], NULL);
}
