/*
 * MiTahoe: the Ethernet/IPv4/UDP framing around the guest's DNS queries to 10.0.2.3 and their answers.
 * Pure functions (port/src/dns_frame.c), tested on the host (port/tests/test_dns_frame.c).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef MITAHOE_DNS_FRAME_H
#define MITAHOE_DNS_FRAME_H
#include <stdint.h>

typedef struct {
    uint32_t ip_off, udp_off, dns_off, dns_len;
} DnsQueryView;

/* 0 if `frame` is an IPv4 UDP datagram to 10.0.2.3:53 carrying one DNS query; fills v. */
int hv_dns_parse_query(const uint8_t *frame, uint32_t len, DnsQueryView *v);
/* The frame 10.0.2.3 sends back with `dns` (an answer message) for the query `query`. Returns its length, 0 if
   it does not fit in `cap` or the answer does not answer this query (other ID). */
uint32_t hv_dns_build_answer(const uint8_t *query, const DnsQueryView *v, const uint8_t *dns, uint32_t dns_len,
                             uint8_t *out, uint32_t cap);

#endif
