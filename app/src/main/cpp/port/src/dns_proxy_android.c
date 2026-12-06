/*
 * MiTahoe: the guest's DNS through Android's own resolver.
 *
 * libslirp answers queries to 10.0.2.3 by forwarding them to the name server in /etc/resolv.conf, which Android
 * does not have. Here each UDP query to 10.0.2.3:53 is handed, as it is, to android_res_nsend (API 29): the
 * resolver every Android app uses, which follows the active network, Private DNS and VPNs, and caches. The raw
 * answer goes back to the guest as the frame 10.0.2.3 would have sent. Anything that is not a plain IPv4 UDP
 * query to 10.0.2.3:53 goes to libslirp unchanged.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "dns_proxy.h"
#include "dns_frame.h"

#include <android/multinetwork.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TIMEOUT_MS 5000
#define MAX_INFLIGHT 64

static _Atomic int inflight;
static _Atomic unsigned session; /* bumped by stop: a lookup from an older session drops its answer */
static _Atomic uint64_t answered, handed_back, timed_out;

int hv_dns_proxy_on(void) {
    const char *e = getenv("HV_DNS_PROXY");
    return !(e && e[0] == '0');
}

void hv_dns_proxy_start(void) { atomic_fetch_add(&session, 1); }

void hv_dns_proxy_stop(void) {
    atomic_fetch_add(&session, 1);
    /* Lookups end within TIMEOUT_MS; none may call send after this returns. */
    for (int i = 0; i < TIMEOUT_MS / 10 + 100 && atomic_load(&inflight) > 0; i++) usleep(10000);
}

void hv_dns_proxy_stats(uint64_t *a, uint64_t *h, uint64_t *t) {
    if (a) *a = atomic_load(&answered);
    if (h) *h = atomic_load(&handed_back);
    if (t) *t = atomic_load(&timed_out);
}

typedef struct {
    HvDnsSend send;
    unsigned session;
    uint32_t len;
    uint8_t frame[]; /* the guest's query frame */
} Lookup;

static void *lookup(void *arg) {
    Lookup *q = arg;
    DnsQueryView v;
    uint8_t answer[4096];
    int n = -1;
    if (hv_dns_parse_query(q->frame, q->len, &v) == 0) {
        int fd = android_res_nsend(NETWORK_UNSPECIFIED, q->frame + v.dns_off, v.dns_len, 0);
        if (fd >= 0) {
            struct pollfd p = {.fd = fd, .events = POLLIN};
            int r;
            do r = poll(&p, 1, TIMEOUT_MS);
            while (r < 0 && errno == EINTR);
            if (r > 0) {
                int rcode = 0;
                n = android_res_nresult(fd, &rcode, answer, sizeof answer); /* closes fd */
            } else {
                android_res_cancel(fd);
                atomic_fetch_add(&timed_out, 1);
            }
        }
    }
    if (atomic_load(&session) == q->session) {
        if (n > 0) {
            uint8_t out[14 + 20 + 8 + sizeof answer];
            uint32_t len = hv_dns_build_answer(q->frame, &v, answer, (uint32_t)n, out, sizeof out);
            if (len) {
                q->send(out, len, 1);
                atomic_fetch_add(&answered, 1);
            } else n = -1;
        }
        if (n <= 0) { /* the resolver could not: libslirp tries */
            q->send(q->frame, q->len, 0);
            atomic_fetch_add(&handed_back, 1);
        }
    }
    free(q);
    atomic_fetch_sub(&inflight, 1);
    return NULL;
}

int hv_dns_proxy_take(const uint8_t *frame, uint32_t len, HvDnsSend send) {
    if (!hv_dns_proxy_on()) return 0;
    DnsQueryView v;
    if (hv_dns_parse_query(frame, len, &v) != 0) return 0;
    if (atomic_fetch_add(&inflight, 1) >= MAX_INFLIGHT) {
        atomic_fetch_sub(&inflight, 1);
        return 0;
    }
    Lookup *q = malloc(sizeof *q + len);
    if (!q) {
        atomic_fetch_sub(&inflight, 1);
        return 0;
    }
    q->send = send, q->session = atomic_load(&session), q->len = len;
    memcpy(q->frame, frame, len);
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    int ok = pthread_create(&t, &a, lookup, q) == 0;
    pthread_attr_destroy(&a);
    if (!ok) {
        free(q);
        atomic_fetch_sub(&inflight, 1);
        return 0;
    }
    return 1;
}

/* ---- Diagnostics: one query for apple.com through exactly this path, with no guest ---- */
static pthread_mutex_t st_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t st_cv = PTHREAD_COND_INITIALIZER;
static uint8_t st_answer[4096];
static uint32_t st_len;
static int st_to_guest, st_done;

static void st_send(const uint8_t *frame, uint32_t len, int to_guest) {
    pthread_mutex_lock(&st_mu);
    st_len = len < sizeof st_answer ? len : (uint32_t)sizeof st_answer;
    memcpy(st_answer, frame, st_len);
    st_to_guest = to_guest, st_done = 1;
    pthread_cond_signal(&st_cv);
    pthread_mutex_unlock(&st_mu);
}

int mitahoe_dns_selftest(char *out, size_t cap) {
    static const uint8_t q[] = {0xab, 0xcd, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0, 5, 'a', 'p', 'p', 'l', 'e', 3, 'c', 'o', 'm', 0, 0, 1, 0, 1};
    uint8_t f[14 + 20 + 8 + sizeof q] = {0};
    memcpy(f, "\x52\x55\x0a\x00\x02\x02\x02\x48\x56\x4d\x00\x01", 12);
    f[12] = 8;
    uint8_t *ip = f + 14;
    ip[0] = 0x45, ip[3] = (uint8_t)(20 + 8 + sizeof q), ip[8] = 64, ip[9] = 17;
    memcpy(ip + 12, "\x0a\x00\x02\x0f\x0a\x00\x02\x03", 8);
    uint8_t *udp = ip + 20;
    udp[0] = 0xc0, udp[1] = 0x01, udp[3] = 53, udp[5] = (uint8_t)(8 + sizeof q);
    memcpy(udp + 8, q, sizeof q);
    st_done = 0;
    hv_dns_proxy_start();
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    if (!hv_dns_proxy_take(f, sizeof f, st_send)) {
        hv_dns_proxy_stop();
        return snprintf(out, cap, "{\"ok\":false,\"error\":\"the query was not taken\"}");
    }
    pthread_mutex_lock(&st_mu);
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += TIMEOUT_MS / 1000 + 2;
    while (!st_done && pthread_cond_timedwait(&st_cv, &st_mu, &until) == 0) {}
    int done = st_done, to_guest = st_to_guest;
    uint32_t len = st_len;
    pthread_mutex_unlock(&st_mu);
    hv_dns_proxy_stop();
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long ms = (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
    if (!done) return snprintf(out, cap, "{\"ok\":false,\"error\":\"no answer in time\",\"ms\":%ld}", ms);
    if (!to_guest) return snprintf(out, cap, "{\"ok\":false,\"error\":\"Android's resolver could not answer\",\"ms\":%ld}", ms);
    const uint8_t *dns = st_answer + 14 + 20 + 8;
    int rcode = len > 14 + 20 + 8 + 12 ? (dns[3] & 15) : -1;
    int answers = len > 14 + 20 + 8 + 12 ? (dns[6] << 8 | dns[7]) : 0;
    return snprintf(out, cap, "{\"ok\":%s,\"rcode\":%d,\"answers\":%d,\"ms\":%ld}", rcode == 0 && answers > 0 ? "true" : "false",
                    rcode, answers, ms);
}
