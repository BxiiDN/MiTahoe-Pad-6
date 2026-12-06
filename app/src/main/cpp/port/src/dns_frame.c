/*
 * MiTahoe: framing for the guest's DNS (see dns_frame.h).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "dns_frame.h"

#include <string.h>

static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8), p[1] = (uint8_t)v; }

static uint16_t ip_checksum(const uint8_t *p, uint32_t n) {
    uint32_t s = 0;
    for (uint32_t i = 0; i + 1 < n; i += 2) s += be16(p + i);
    if (n & 1) s += (uint32_t)p[n - 1] << 8;
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    return (uint16_t)~s;
}

int hv_dns_parse_query(const uint8_t *f, uint32_t len, DnsQueryView *v) {
    if (len < 14 + 20 + 8 + 12) return -1;
    if (be16(f + 12) != 0x0800) return -1;                   /* IPv4 */
    const uint8_t *ip = f + 14;
    unsigned ihl = (ip[0] & 15) * 4u;
    if ((ip[0] >> 4) != 4 || ihl < 20 || 14 + ihl + 8 > len) return -1;
    if (ip[9] != 17) return -1;                              /* UDP */
    if (be16(ip + 6) & 0x3fff) return -1;                    /* a fragment */
    if (ip[16] != 10 || ip[17] != 0 || ip[18] != 2 || ip[19] != 3) return -1; /* to 10.0.2.3 */
    uint32_t total = be16(ip + 2);
    if (total < ihl + 8 || 14 + total > len) return -1;
    const uint8_t *udp = ip + ihl;
    if (be16(udp + 2) != 53) return -1;
    uint32_t ulen = be16(udp + 4);
    if (ulen < 8 + 12 || ihl + ulen > total) return -1;
    const uint8_t *dns = udp + 8;
    if (dns[2] & 0x80) return -1;                            /* a response, not a query */
    if (((dns[2] >> 3) & 15) != 0) return -1;                /* opcode QUERY only */
    if (be16(dns + 4) != 1) return -1;                       /* one question */
    v->ip_off = 14, v->udp_off = 14 + ihl, v->dns_off = 14 + ihl + 8, v->dns_len = ulen - 8;
    return 0;
}

uint32_t hv_dns_build_answer(const uint8_t *q, const DnsQueryView *v, const uint8_t *dns, uint32_t dns_len,
                             uint8_t *out, uint32_t cap) {
    uint32_t total = 14 + 20 + 8 + dns_len;
    if (dns_len < 12 || total > cap || 20 + 8 + dns_len > 0xffff) return 0;
    if (memcmp(dns, q + v->dns_off, 2) != 0) return 0; /* not the answer to this query's ID */
    memcpy(out, q + 6, 6);                             /* to the guest's MAC */
    memcpy(out + 6, q, 6);                             /* from the MAC it sent to */
    put16(out + 12, 0x0800);
    uint8_t *ip = out + 14;
    memset(ip, 0, 20);
    ip[0] = 0x45;
    put16(ip + 2, (uint16_t)(20 + 8 + dns_len));
    put16(ip + 4, be16(q + v->ip_off + 4));
    put16(ip + 6, 0x4000);                             /* don't fragment */
    ip[8] = 64;
    ip[9] = 17;
    memcpy(ip + 12, q + v->ip_off + 16, 4);            /* from 10.0.2.3 */
    memcpy(ip + 16, q + v->ip_off + 12, 4);            /* to the guest */
    put16(ip + 10, ip_checksum(ip, 20));
    uint8_t *udp = ip + 20;
    put16(udp, 53);
    put16(udp + 2, be16(q + v->udp_off));
    put16(udp + 4, (uint16_t)(8 + dns_len));
    put16(udp + 6, 0);                                 /* no checksum: allowed for UDP over IPv4 */
    memcpy(udp + 8, dns, dns_len);
    return total;
}
