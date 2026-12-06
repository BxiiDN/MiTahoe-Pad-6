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
