/* MiTahoe Android port: host services not yet ported, with honest behaviour.
   - Network: libslirp (and its glib dependency) is not built for Android yet,
     so the virtual NIC is attached with its link down. macOS installs and boots
     without a network; Setup Assistant offers "no network".
   - Sound: the virtio-snd device exists but no AAudio player is attached yet.
   - DNS proxy: only used by the slirp path.
   SPDX-License-Identifier: GPL-2.0-or-later */
#include "net_slirp.h"
#include "audio_mac.h"
#include "dns_proxy.h"
#include "virtio_net.h"

#include <stdio.h>

void hv_net_set_share_socket(const char *path) { (void)path; }

int hv_net_attach(HvMachine *m, HvVirtioNet *n) {
    (void)m;
    if (n) hv_virtio_net_set_link(n, 0);
    fprintf(stderr, "mitahoe: network: user-mode NAT not built for Android yet; link down\n");
    return -1;
}
void hv_net_detach(void) {}
void hv_net_poll(void) {}

void hv_audio_attach(HvVirtioSnd *d) {
    (void)d;
    fprintf(stderr, "mitahoe: audio: AAudio output not attached yet\n");
}
void hv_audio_detach(void) {}

int hv_dns_proxy_on(void) { return 0; }
void hv_dns_proxy_start(void) {}
void hv_dns_proxy_stop(void) {}
int hv_dns_proxy_take(const uint8_t *frame, uint32_t len, HvDnsSend send) { (void)frame; (void)len; (void)send; return 0; }
void hv_dns_proxy_stats(uint64_t *a, uint64_t *h, uint64_t *t) { if (a) *a = 0; if (h) *h = 0; if (t) *t = 0; }

/* henge-vm.c reports these; nothing moves while the NIC has no backend. */
uint64_t hv_net_tx_frames, hv_net_rx_frames;
