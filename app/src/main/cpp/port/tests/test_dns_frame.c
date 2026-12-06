/*
 * The guest's DNS framing (port/src/dns_frame.c): a query to 10.0.2.3:53 is recognised, everything else is not,
 * and the answer frame has swapped addresses and ports, a valid IPv4 header checksum and the answer inside.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "dns_frame.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(c, m) do { if (!(c)) { failures++; printf("FAIL %s\n", m); } else printf("ok   %s\n", m); } while (0)

static const uint8_t query_dns[] = {0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0,
                                    7, 'e', 'x', 'a', 'm', 'p', 'l', 'e', 3, 'c', 'o', 'm', 0, 0, 1, 0, 1};

static uint32_t make_query(uint8_t *f, const uint8_t dst_ip[4], uint16_t dport) {
    memset(f, 0, 128);
    memcpy(f, "\x52\x55\x0a\x00\x02\x02", 6);           /* slirp's MAC */
    memcpy(f + 6, "\x02\x00\x00\x00\x00\x01", 6);       /* guest MAC */
    f[12] = 8, f[13] = 0;
    uint8_t *ip = f + 14;
    ip[0] = 0x45;
    uint16_t tot = 20 + 8 + sizeof query_dns;
    ip[2] = tot >> 8, ip[3] = tot & 255, ip[4] = 0xab, ip[5] = 0xcd, ip[8] = 64, ip[9] = 17;
    memcpy(ip + 12, "\x0a\x00\x02\x0f", 4);             /* 10.0.2.15 */
    memcpy(ip + 16, dst_ip, 4);
    uint8_t *udp = ip + 20;
    udp[0] = 0xc3, udp[1] = 0x50;                       /* 50000 */
    udp[2] = dport >> 8, udp[3] = dport & 255;
    udp[4] = (8 + sizeof query_dns) >> 8, udp[5] = (8 + sizeof query_dns) & 255;
    memcpy(udp + 8, query_dns, sizeof query_dns);
    return 14 + tot;
}

static int checksum_ok(const uint8_t *ip) {
    unsigned s = 0;
    for (int i = 0; i < 20; i += 2) s += ip[i] << 8 | ip[i + 1];
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    return s == 0xffff;
}

int main(void) {
    uint8_t f[256], out[512];
    DnsQueryView v;
    uint32_t len = make_query(f, (const uint8_t *)"\x0a\x00\x02\x03", 53);
    CHECK(hv_dns_parse_query(f, len, &v) == 0 && v.dns_len == sizeof query_dns, "a query to 10.0.2.3:53 is taken");
    uint8_t ans[sizeof query_dns + 16];
    memcpy(ans, query_dns, sizeof query_dns);
    ans[2] = 0x81, ans[3] = 0x80, ans[7] = 1;           /* response, one answer (body abridged) */
    memcpy(ans + sizeof query_dns, "\xc0\x0c\x00\x01\x00\x01\x00\x00\x00\x3c\x00\x04\x5d\xb8\xd8\x22", 16);
    uint32_t n = hv_dns_build_answer(f, &v, ans, sizeof ans, out, sizeof out);
    CHECK(n == 14 + 20 + 8 + sizeof ans, "answer frame length");
    CHECK(!memcmp(out, f + 6, 6) && !memcmp(out + 6, f, 6), "MACs swapped");
    CHECK(!memcmp(out + 26, "\x0a\x00\x02\x03", 4) && !memcmp(out + 30, "\x0a\x00\x02\x0f", 4), "IPs swapped");
    CHECK(out[34] == 0 && out[35] == 53 && out[36] == 0xc3 && out[37] == 0x50, "ports swapped");
    CHECK(checksum_ok(out + 14), "IPv4 header checksum");
    CHECK(!memcmp(out + 42, ans, sizeof ans), "answer carried unchanged");
    ans[0] ^= 1;
    CHECK(hv_dns_build_answer(f, &v, ans, sizeof ans, out, sizeof out) == 0, "an answer with another ID is refused");
    len = make_query(f, (const uint8_t *)"\x08\x08\x08\x08", 53);
    CHECK(hv_dns_parse_query(f, len, &v) != 0, "a query to another server is left to libslirp");
    len = make_query(f, (const uint8_t *)"\x0a\x00\x02\x03", 5353);
    CHECK(hv_dns_parse_query(f, len, &v) != 0, "another port is left alone");
    len = make_query(f, (const uint8_t *)"\x0a\x00\x02\x03", 53);
    f[14 + 20 + 8 + 2] |= 0x80;
    CHECK(hv_dns_parse_query(f, len, &v) != 0, "a response is not a query");
    CHECK(hv_dns_parse_query(f, 40, &v) != 0, "a short frame is refused");
    printf("test_dns_frame: %d failures\n", failures);
    return failures != 0;
}
