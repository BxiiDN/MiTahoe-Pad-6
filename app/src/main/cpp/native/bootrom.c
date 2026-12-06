/*
 * MiTahoe: the virtual Mac's boot ROM (AVPBooter), from Apple's own restore image.
 *
 * Same method as Henge's ios/Henge/BootROM.swift: Apple's macOS 14.6.1 restore
 * image (not encrypted) holds the ROM inside one LZFSE block of its system
 * image; the app downloads that block from updates.cdn-apple.com with an HTTP
 * Range request (Kotlin side), and this file unpacks it: LZFSE block, then the
 * APFS compressed file's resource fork (a piece table, then LZVN pieces), then
 * checks the SHA-256. Nothing from Apple is shipped with MiTahoe.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "mitahoe_native.h"

#include <stdlib.h>
#include <string.h>

#include "lzfse.h"
#include "lzvn_decode_base.h"
#include "mbedtls/sha256.h"

#define BLOCK_UNPACKED 1048576
#define FORK_OFFSET 876544
#define FORK_LENGTH 116335
#define ROM_LENGTH 214904
static const char ROM_SHA256[] = "fd4973e42e609751830df6f3dd2d2b2ad2309fe38f0ca0f5aba02dcbefe45f91";

const char *mitahoe_bootrom_url(void) {
    return "https://updates.cdn-apple.com/2024SummerFCS/fullrestores/062-52859/932E0A8F-6644-4759-82DA-F8FA8DEA806A/"
           "UniversalMac_14.6.1_23G93_Restore.ipsw";
}
uint64_t mitahoe_bootrom_block_offset(void) { return 5349700747ull; }
uint32_t mitahoe_bootrom_block_length(void) { return 859848u; }
uint32_t mitahoe_bootrom_length(void) { return ROM_LENGTH; }

int mitahoe_bootrom_genuine(const uint8_t *rom, size_t len) {
    if (len != ROM_LENGTH) return 0;
    unsigned char h[32];
    if (mbedtls_sha256(rom, len, h, 0) != 0) return 0;
    char hex[65];
    for (int i = 0; i < 32; i++) {
        static const char d[] = "0123456789abcdef";
        hex[2 * i] = d[h[i] >> 4];
        hex[2 * i + 1] = d[h[i] & 15];
    }
    hex[64] = 0;
    return strcmp(hex, ROM_SHA256) == 0;
}

static uint32_t word(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

int mitahoe_bootrom_unpack(const uint8_t *block, size_t block_len, uint8_t *rom_out /* ROM_LENGTH */) {
    uint8_t *whole = malloc(BLOCK_UNPACKED);
    void *scratch = malloc(lzfse_decode_scratch_size());
    int rc = -1;
    if (!whole || !scratch) goto out;
    if (lzfse_decode_buffer(whole, BLOCK_UNPACKED, block, block_len, scratch) != BLOCK_UNPACKED) goto out;
    const uint8_t *fork = whole + FORK_OFFSET;
    uint32_t table = word(fork);
    if (table < 8 || table % 4 || table > FORK_LENGTH) goto out;
    size_t at = 0;
    for (uint32_t piece = 0; piece < table / 4 - 1; piece++) {
        uint32_t start = word(fork + piece * 4), end = word(fork + (piece + 1) * 4);
        if (start >= end || end > FORK_LENGTH) goto out;
        size_t want = ROM_LENGTH - piece * 65536u;
        if (want > 65536) want = 65536;
        if (at + want > ROM_LENGTH) goto out;
        if (fork[start] == 0x06) { /* stored */
            if (end - start - 1 != want) goto out;
            memcpy(rom_out + at, fork + start + 1, want);
        } else {
            lzvn_decoder_state s;
            memset(&s, 0, sizeof s);
            s.src = fork + start;
            s.src_end = fork + end;
            s.dst = s.dst_begin = rom_out + at;
            s.dst_end = rom_out + at + want;
            lzvn_decode(&s);
            if ((size_t)(s.dst - (rom_out + at)) != want) goto out;
        }
        at += want;
    }
    rc = at == ROM_LENGTH && mitahoe_bootrom_genuine(rom_out, ROM_LENGTH) ? 0 : -2;
out:
    free(whole);
    free(scratch);
    return rc;
}
