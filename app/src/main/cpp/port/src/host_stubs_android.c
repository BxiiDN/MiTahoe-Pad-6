/* MiTahoe Android port: host services.
   - Network: with libslirp built for Android (CI builds it, see tools/build-slirp-android.sh) Henge's own
     net_slirp.c runs, and DNS goes through Android's resolver (dns_proxy_android.c). A build without it (a local
     build that skipped that step) attaches the NIC with its link down, as before.
   - Sound: port/src/audio_aaudio.c.
   SPDX-License-Identifier: GPL-2.0-or-later */
#include "net_slirp.h"
#include "dns_proxy.h"
#include "virtio_net.h"

#include <stdio.h>

#ifndef MITAHOE_SLIRP
void hv_net_set_share_socket(const char *path) { (void)path; }

int hv_net_attach(HvMachine *m, HvVirtioNet *n) {
    (void)m;
    if (n) hv_virtio_net_set_link(n, 0);
    fprintf(stderr, "mitahoe: network: this build has no libslirp; link down\n");
    return -1;
}
void hv_net_detach(void) {}
void hv_net_poll(void) {}

int hv_dns_proxy_on(void) { return 0; }
void hv_dns_proxy_start(void) {}
void hv_dns_proxy_stop(void) {}
int hv_dns_proxy_take(const uint8_t *frame, uint32_t len, HvDnsSend send) { (void)frame; (void)len; (void)send; return 0; }
void hv_dns_proxy_stats(uint64_t *a, uint64_t *h, uint64_t *t) { if (a) *a = 0; if (h) *h = 0; if (t) *t = 0; }

uint64_t hv_net_tx_frames, hv_net_rx_frames;
int mitahoe_dns_selftest(char *out, size_t cap) { return snprintf(out, cap, "{\"ok\":false,\"error\":\"this build has no network\"}"); }
#endif

int mitahoe_net_built(void) {
#ifdef MITAHOE_SLIRP
    return 1;
#else
    return 0;
#endif
}
