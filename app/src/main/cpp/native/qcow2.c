/*
 * MiTahoe: QCOW2 (QEMU) disk images to the raw sparse images the engine boots.
 *
 * Reads QCOW2 version 2 and 3: any cluster size QEMU makes (512 B to 2 MB), unallocated clusters (left as holes),
 * zero clusters (v3), and deflate-compressed clusters. Allocated clusters that hold only zeros are left as holes
 * too, so the result takes no more space than the data in it. Refused, with a reason: encryption, a backing file
 * (convert the chain with qemu-img first), an external data file, zstd compression, extended L2 entries, and an
 * image QEMU marked corrupt.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qcow2.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

static volatile uint64_t prog_done, prog_total;

void mitahoe_qcow2_progress(uint64_t *done, uint64_t *total) {
    *done = prog_done;
    *total = prog_total;
}

static int fail(char *err, size_t len, const char *fmt, ...) {
    if (err && len) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, len, fmt, ap);
        va_end(ap);
    }
    return -1;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }

static int read_at(int fd, void *buf, size_t n, uint64_t off) {
    uint8_t *b = buf;
    while (n) {
        ssize_t r = pread(fd, b, n, (off_t)off);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        b += r, n -= (size_t)r, off += (uint64_t)r;
    }
    return 0;
}

static int write_at(int fd, const void *buf, size_t n, uint64_t off) {
    const uint8_t *b = buf;
    while (n) {
        ssize_t r = pwrite(fd, b, n, (off_t)off);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        b += r, n -= (size_t)r, off += (uint64_t)r;
    }
    return 0;
}

static int all_zero(const uint8_t *p, size_t n) {
    const uint64_t *q = (const uint64_t *)(const void *)p;
    for (size_t i = 0; i < n / 8; i++)
        if (q[i]) return 0;
    for (size_t i = n & ~(size_t)7; i < n; i++)
        if (p[i]) return 0;
    return 1;
}

int mitahoe_qcow2_info(int fd, Qcow2Info *info, char *err, size_t errlen) {
    uint8_t h[112] = {0};
    struct stat st;
    if (fstat(fd, &st) != 0) return fail(err, errlen, "Cannot read the image: %s", strerror(errno));
    if (read_at(fd, h, 72, 0)) return fail(err, errlen, "Too short to be a QCOW2 image.");
    if (memcmp(h, "QFI\xfb", 4)) return fail(err, errlen, "Not a QCOW2 image (no QFI magic).");
    memset(info, 0, sizeof *info);
    info->version = be32(h + 4);
    if (info->version != 2 && info->version != 3) return fail(err, errlen, "QCOW2 version %u is not supported.", info->version);
    uint64_t backing = be64(h + 8);
    info->cluster_bits = be32(h + 20);
    info->size = be64(h + 24);
    uint32_t crypt = be32(h + 32);
    info->l1_size = be32(h + 36);
    info->l1_offset = be64(h + 40);
    if (info->cluster_bits < 9 || info->cluster_bits > 21) return fail(err, errlen, "Cluster size 2^%u is not valid.", info->cluster_bits);
    if (crypt) return fail(err, errlen, "The image is encrypted; decrypt it with qemu-img first.");
    if (backing) return fail(err, errlen, "The image has a backing file; flatten it with \"qemu-img convert\" first.");
    if (info->version == 3) {
        if (read_at(fd, h + 72, 32, 72)) return fail(err, errlen, "The QCOW2 v3 header is cut short.");
        uint64_t incompat = be64(h + 72);
        uint32_t hlen = be32(h + 100);
        if (incompat & 2) return fail(err, errlen, "QEMU marked this image corrupt; repair it with \"qemu-img check -r all\".");
        if (incompat & 4) return fail(err, errlen, "The image keeps its data in an external file, which is not supported.");
        if (incompat & 16) return fail(err, errlen, "Extended L2 entries (subclusters) are not supported.");
        if (incompat & 8) {
            uint8_t ct = 0;
            if (hlen > 104 && read_at(fd, &ct, 1, 104)) return fail(err, errlen, "The QCOW2 v3 header is cut short.");
            if (ct != 0) return fail(err, errlen, "zstd-compressed images are not supported; convert with -c and zlib.");
        }
        if (incompat & ~(uint64_t)(1 | 8)) return fail(err, errlen, "Unknown incompatible QCOW2 features %#llx.", (unsigned long long)incompat);
        info->dirty = (incompat & 1) != 0;
    }
    uint64_t cluster = 1ull << info->cluster_bits, l2_entries = cluster / 8;
    uint64_t need = (info->size + cluster * l2_entries - 1) / (cluster * l2_entries);
    if (info->l1_size < need) return fail(err, errlen, "The L1 table is smaller than the disk it describes.");
    if (info->l1_size > (64u << 20) / 8) return fail(err, errlen, "The L1 table is implausibly large.");
    if (info->l1_offset & (cluster - 1)) return fail(err, errlen, "The L1 table is not cluster aligned.");
    info->file_size = (uint64_t)st.st_size;
    return 0;
}

int mitahoe_qcow2_to_raw(int in, const char *out_path, char *err, size_t errlen) {
    Qcow2Info q;
    if (mitahoe_qcow2_info(in, &q, err, errlen)) return -1;
    const uint64_t cluster = 1ull << q.cluster_bits, l2_entries = cluster / 8;
    const uint64_t offset_mask = 0x00fffffffffffe00ull; /* bits 9..55 */
    const unsigned csize_shift = 62 - (q.cluster_bits - 8);
    const uint64_t csize_mask = (1ull << (q.cluster_bits - 8)) - 1;

    uint64_t *l1 = malloc(q.l1_size * 8);
    uint8_t *l2 = malloc(cluster), *data = malloc(cluster), *packed = malloc(2 * cluster + 512);
    int out = -1, rc = -1;
    if (!l1 || !l2 || !data || !packed) {
        fail(err, errlen, "Out of memory.");
        goto done;
    }
    if (read_at(in, l1, q.l1_size * 8, q.l1_offset)) {
        fail(err, errlen, "Cannot read the L1 table.");
        goto done;
    }
    out = open(out_path, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0600);
    if (out < 0) {
        fail(err, errlen, "Cannot create %s: %s", out_path, strerror(errno));
        goto done;
    }
    if (ftruncate(out, (off_t)q.size) != 0) {
        fail(err, errlen, "Cannot size the disk to %llu bytes: %s", (unsigned long long)q.size, strerror(errno));
        goto done;
    }
    prog_total = q.size, prog_done = 0;
    for (uint64_t i = 0; i < q.l1_size; i++) {
        uint64_t l2_off = be64((const uint8_t *)&l1[i]) & offset_mask;
        uint64_t base = i * l2_entries * cluster;
        if (base >= q.size) break;
        if (!l2_off) { /* the whole stretch is unallocated: a hole */
            prog_done = base + l2_entries * cluster;
            continue;
        }
        if (read_at(in, l2, cluster, l2_off)) {
            fail(err, errlen, "Cannot read an L2 table at %#llx.", (unsigned long long)l2_off);
            goto done;
        }
        for (uint64_t j = 0; j < l2_entries; j++) {
            uint64_t gpos = base + j * cluster;
            if (gpos >= q.size) break;
            uint64_t e = be64(l2 + j * 8);
            uint64_t len = q.size - gpos < cluster ? q.size - gpos : cluster;
            prog_done = gpos + len;
            if (e & (1ull << 62)) { /* compressed: raw deflate */
                uint64_t host = e & ((1ull << csize_shift) - 1);
                uint64_t sectors = ((e >> csize_shift) & csize_mask) + 1;
                uint64_t clen = sectors * 512 - (host & 511);
                if (clen > 2 * cluster + 512) clen = 2 * cluster + 512;
                if (host + clen > q.file_size) clen = q.file_size > host ? q.file_size - host : 0;
                if (!clen || read_at(in, packed, clen, host)) {
                    fail(err, errlen, "Cannot read a compressed cluster at %#llx.", (unsigned long long)host);
                    goto done;
                }
                z_stream z = {0};
                if (inflateInit2(&z, -12) != Z_OK) {
                    fail(err, errlen, "zlib could not start.");
                    goto done;
                }
                z.next_in = packed, z.avail_in = (uInt)clen, z.next_out = data, z.avail_out = (uInt)cluster;
                int zr = inflate(&z, Z_FINISH);
                uint64_t got = cluster - z.avail_out;
                inflateEnd(&z);
                if ((zr != Z_STREAM_END && zr != Z_BUF_ERROR && zr != Z_OK) || got != cluster) {
                    fail(err, errlen, "A compressed cluster at guest offset %#llx does not decompress.", (unsigned long long)gpos);
                    goto done;
                }
            } else {
                uint64_t host = e & offset_mask;
                if ((e & 1) || !host) continue; /* zero cluster, or unallocated: a hole */
                if (read_at(in, data, len, host)) {
                    fail(err, errlen, "Cannot read the cluster at %#llx.", (unsigned long long)host);
                    goto done;
                }
            }
            if (all_zero(data, len)) continue;
            if (write_at(out, data, len, gpos)) {
                fail(err, errlen, "Writing the disk failed: %s", strerror(errno));
                goto done;
            }
        }
    }
    if (fsync(out) != 0) {
        fail(err, errlen, "Writing the disk failed: %s", strerror(errno));
        goto done;
    }
    prog_done = q.size;
    rc = 0;
done:
    if (out >= 0) close(out);
    if (rc != 0 && out >= 0) unlink(out_path);
    free(l1), free(l2), free(data), free(packed);
    return rc;
}
