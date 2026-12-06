/*
 * MiTahoe: QCOW2 as a running disk, with backing files. See mitahoe_q2.h.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "mitahoe_q2.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#define L2_CACHE 16
#define MAX_CHAIN 16
#define OFFSET_MASK 0x00fffffffffffe00ull /* bits 9..55 */
#define F_COPIED (1ull << 63)
#define F_COMPRESSED (1ull << 62)
#define F_ZERO 1ull

typedef struct {
    uint64_t off; /* file offset of the L2 table, 0: empty slot */
    uint64_t *t;  /* host-endian */
    uint64_t used;
} L2Slot;

struct Q2 {
    int fd, readonly, version, depth;
    uint32_t cluster_bits, l1_size, refcount_order, header_length;
    uint64_t cluster, l2_entries, size, l1_offset, file_end, use_clock;
    uint64_t *l1;  /* host-endian */
    int dirty;     /* metadata written since open: rebuild refcounts on close */
    /* backing: a QCOW2 image or a raw file */
    Q2 *bq;
    int bfd;
    uint64_t bsize;
    L2Slot l2[L2_CACHE];
    uint64_t zc_index; /* the cluster last decompressed, +1; 0: none */
    uint8_t *zc, *zin, *tmp;
    pthread_mutex_t mu;
};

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
static void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24, p[1] = v >> 16, p[2] = v >> 8, p[3] = (uint8_t)v; }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)(v >> 32)), put32(p + 4, (uint32_t)v); }

static int pread_all(int fd, void *buf, size_t n, uint64_t off) {
    uint8_t *b = buf;
    while (n) {
        ssize_t r = pread(fd, b, n, (off_t)off);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return -1;
        if (r == 0) { /* past the end of the file: zeros (a sparse tail) */
            memset(b, 0, n);
            return 0;
        }
        b += r, n -= (size_t)r, off += (uint64_t)r;
    }
    return 0;
}

static int pwrite_all(int fd, const void *buf, size_t n, uint64_t off) {
    const uint8_t *b = buf;
    while (n) {
        ssize_t r = pwrite(fd, b, n, (off_t)off);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        b += r, n -= (size_t)r, off += (uint64_t)r;
    }
    return 0;
}

int mitahoe_q2_probe(int fd) {
    uint8_t m[4];
    return pread(fd, m, 4, 0) == 4 && !memcmp(m, "QFI\xfb", 4);
}

uint64_t mitahoe_q2_size(const Q2 *q) { return q->size; }
int mitahoe_q2_readonly(const Q2 *q) { return q->readonly; }

static void free_q(Q2 *q) {
    if (!q) return;
    if (q->bq) mitahoe_q2_close(q->bq);
    if (q->bfd >= 0) close(q->bfd);
    for (int i = 0; i < L2_CACHE; i++) free(q->l2[i].t);
    free(q->l1), free(q->zc), free(q->zin), free(q->tmp);
    if (q->fd >= 0) close(q->fd);
    pthread_mutex_destroy(&q->mu);
    free(q);
}

static Q2 *open_depth(const char *path, int readonly, int depth, char *err, size_t errlen);

static int open_backing(Q2 *q, const char *path, const char *name, char *err, size_t errlen) {
    char full[PATH_MAX];
    if (name[0] == '/') snprintf(full, sizeof full, "%s", name);
    else {
        const char *slash = strrchr(path, '/');
        int dir = slash ? (int)(slash - path + 1) : 0;
        snprintf(full, sizeof full, "%.*s%s", dir, path, name);
    }
    int fd = open(full, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return fail(err, errlen, "Backing file %s: %s", full, strerror(errno));
    if (mitahoe_q2_probe(fd)) {
        close(fd);
        q->bq = open_depth(full, 1, q->depth + 1, err, errlen);
        return q->bq ? 0 : -1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0) {
        close(fd);
        return fail(err, errlen, "Backing file %s: %s", full, strerror(errno));
    }
    q->bfd = fd, q->bsize = (uint64_t)st.st_size;
    return 0;
}

static Q2 *open_depth(const char *path, int readonly, int depth, char *err, size_t errlen) {
    if (depth >= MAX_CHAIN) {
        fail(err, errlen, "The chain of backing files is deeper than %d.", MAX_CHAIN);
        return NULL;
    }
    Q2 *q = calloc(1, sizeof *q);
    if (!q) return NULL;
    q->fd = q->bfd = -1;
    q->depth = depth;
    pthread_mutex_init(&q->mu, NULL);
    q->fd = open(path, (readonly ? O_RDONLY : O_RDWR) | O_CLOEXEC);
    if (q->fd < 0) {
        fail(err, errlen, "Cannot open %s: %s", path, strerror(errno));
        goto bad;
    }
    uint8_t h[112] = {0};
    if (pread_all(q->fd, h, sizeof h, 0) || memcmp(h, "QFI\xfb", 4)) {
        fail(err, errlen, "%s is not a QCOW2 image.", path);
        goto bad;
    }
    q->version = (int)be32(h + 4);
    uint64_t backing_off = be64(h + 8);
    uint32_t backing_len = be32(h + 16);
    q->cluster_bits = be32(h + 20);
    q->size = be64(h + 24);
    uint32_t crypt = be32(h + 32);
    q->l1_size = be32(h + 36);
    q->l1_offset = be64(h + 40);
    uint32_t nb_snapshots = be32(h + 60);
    q->refcount_order = 4;
    q->header_length = 72;
    if (q->version != 2 && q->version != 3) {
        fail(err, errlen, "QCOW2 version %d is not supported.", q->version);
        goto bad;
    }
    if (q->cluster_bits < 9 || q->cluster_bits > 21) {
        fail(err, errlen, "Cluster size 2^%u is not valid.", q->cluster_bits);
        goto bad;
    }
    if (crypt) {
        fail(err, errlen, "Encrypted images are not supported.");
        goto bad;
    }
    if (q->version == 3) {
        uint64_t incompat = be64(h + 72);
        q->refcount_order = be32(h + 96);
        q->header_length = be32(h + 100);
        if (incompat & 2) {
            fail(err, errlen, "QEMU marked this image corrupt.");
            goto bad;
        }
        if (incompat & (4 | 16)) {
            fail(err, errlen, "External data files and extended L2 entries are not supported.");
            goto bad;
        }
        if ((incompat & 8) && q->header_length > 104 && h[104] != 0) {
            fail(err, errlen, "zstd-compressed images are not supported.");
            goto bad;
        }
        if (incompat & ~(uint64_t)(1 | 8)) {
            fail(err, errlen, "Unknown incompatible QCOW2 features.");
            goto bad;
        }
        if (q->refcount_order > 6) {
            fail(err, errlen, "Refcount order %u is not valid.", q->refcount_order);
            goto bad;
        }
    }
    /* Writing needs v3 (for the dirty bit) and no internal snapshots (clusters they share would need copying). */
    if (!readonly && (q->version != 3 || nb_snapshots)) {
        fail(err, errlen, q->version != 3 ? "QCOW2 v2 images can only be read; convert with \"qemu-img amend -o compat=1.1\"."
                                          : "Images with internal snapshots can only be read.");
        goto bad;
    }
    q->readonly = readonly;
    q->cluster = 1ull << q->cluster_bits;
    q->l2_entries = q->cluster / 8;
    uint64_t need = (q->size + q->cluster * q->l2_entries - 1) / (q->cluster * q->l2_entries);
    if (q->l1_size < need || q->l1_size > (64u << 20) / 8 || (q->l1_offset & (q->cluster - 1))) {
        fail(err, errlen, "The L1 table is not valid.");
        goto bad;
    }
    q->l1 = calloc(q->l1_size ? q->l1_size : 1, 8);
    q->zc = malloc(q->cluster), q->zin = malloc(2 * q->cluster + 512), q->tmp = malloc(q->cluster);
    if (!q->l1 || !q->zc || !q->zin || !q->tmp) {
        fail(err, errlen, "Out of memory.");
        goto bad;
    }
    if (q->l1_size) {
        uint8_t *raw = (uint8_t *)q->l1;
        if (pread_all(q->fd, raw, (size_t)q->l1_size * 8, q->l1_offset)) {
            fail(err, errlen, "Cannot read the L1 table.");
            goto bad;
        }
        for (uint32_t i = 0; i < q->l1_size; i++) q->l1[i] = be64(raw + i * 8);
    }
    struct stat st;
    fstat(q->fd, &st);
    q->file_end = ((uint64_t)st.st_size + q->cluster - 1) & ~(q->cluster - 1);
    if (backing_off) {
        if (backing_len == 0 || backing_len > 1023) {
            fail(err, errlen, "The backing file name is not valid.");
            goto bad;
        }
        char name[1024] = {0};
        if (pread_all(q->fd, name, backing_len, backing_off)) {
            fail(err, errlen, "Cannot read the backing file name.");
            goto bad;
        }
        if (open_backing(q, path, name, err, errlen)) goto bad;
    }
    return q;
bad:
    free_q(q);
    return NULL;
}

Q2 *mitahoe_q2_open(const char *path, int readonly, char *err, size_t errlen) {
    return open_depth(path, readonly, 0, err, errlen);
}

/* ---- metadata ---- */

static uint64_t *l2_table(Q2 *q, uint64_t off) {
    L2Slot *victim = &q->l2[0];
    for (int i = 0; i < L2_CACHE; i++) {
        if (q->l2[i].off == off) {
            q->l2[i].used = ++q->use_clock;
            return q->l2[i].t;
        }
        if (q->l2[i].used < victim->used) victim = &q->l2[i];
    }
    if (!victim->t && !(victim->t = malloc(q->cluster))) return NULL;
    uint8_t *raw = q->tmp;
    if (pread_all(q->fd, raw, q->cluster, off)) return NULL;
    for (uint64_t i = 0; i < q->l2_entries; i++) victim->t[i] = be64(raw + i * 8);
    victim->off = off;
    victim->used = ++q->use_clock;
    return victim->t;
}

static int mark_dirty(Q2 *q) {
    if (q->dirty) return 0;
    uint8_t h[8];
    if (pread_all(q->fd, h, 8, 72)) return -1;
    uint64_t incompat = be64(h) | 1; /* dirty: refcounts may be stale */
    put64(h, incompat);
    uint8_t zero[8] = {0};
    /* Autoclear features (persistent bitmaps and the like) are no longer valid once we write. */
    if (pwrite_all(q->fd, h, 8, 72) || pwrite_all(q->fd, zero, 8, 88) || fsync(q->fd)) return -1;
    q->dirty = 1;
    return 0;
}

static uint64_t alloc_cluster(Q2 *q) {
    uint64_t off = q->file_end;
    q->file_end += q->cluster;
    return off;
}

/* L2 entry of guest cluster `idx`, and where its L2 table is (0: none). */
static int lookup(Q2 *q, uint64_t idx, uint64_t *entry, uint64_t *l2_off) {
    uint64_t l1i = idx / q->l2_entries;
    *entry = 0, *l2_off = 0;
    if (l1i >= q->l1_size) return 0;
    uint64_t o = q->l1[l1i] & OFFSET_MASK;
    if (!o) return 0;
    uint64_t *t = l2_table(q, o);
    if (!t) return -1;
    *l2_off = o;
    *entry = t[idx % q->l2_entries];
    return 0;
}

static int read_backing(Q2 *q, uint64_t off, uint8_t *buf, uint64_t len) {
    if (q->bq) {
        uint64_t bs = q->bq->size;
        uint64_t n = off >= bs ? 0 : (bs - off < len ? bs - off : len);
        if (n && mitahoe_q2_read(q->bq, off, buf, n)) return -1;
        if (n < len) memset(buf + n, 0, len - n);
        return 0;
    }
    if (q->bfd >= 0) {
        uint64_t n = off >= q->bsize ? 0 : (q->bsize - off < len ? q->bsize - off : len);
        if (n && pread_all(q->bfd, buf, n, off)) return -1;
        if (n < len) memset(buf + n, 0, len - n);
        return 0;
    }
    memset(buf, 0, len);
    return 0;
}

static int decompress(Q2 *q, uint64_t idx, uint64_t e) {
    if (q->zc_index == idx + 1) return 0;
    unsigned x = 62 - (q->cluster_bits - 8);
    uint64_t host = e & ((1ull << x) - 1);
    uint64_t sectors = ((e >> x) & ((1ull << (q->cluster_bits - 8)) - 1)) + 1;
    uint64_t clen = sectors * 512 - (host & 511);
    if (clen > 2 * q->cluster + 512) clen = 2 * q->cluster + 512;
    if (pread_all(q->fd, q->zin, clen, host)) return -1;
    z_stream z = {0};
    if (inflateInit2(&z, -12) != Z_OK) return -1;
    z.next_in = q->zin, z.avail_in = (uInt)clen, z.next_out = q->zc, z.avail_out = (uInt)q->cluster;
    inflate(&z, Z_FINISH);
    int ok = z.avail_out == 0;
    inflateEnd(&z);
    if (!ok) return -1;
    q->zc_index = idx + 1;
    return 0;
}

/* `len` bytes of guest cluster `idx` from byte `in` of it, whatever the cluster's kind. */
static int read_cluster(Q2 *q, uint64_t idx, uint64_t in, uint8_t *buf, uint64_t len) {
    uint64_t e, l2o;
    if (lookup(q, idx, &e, &l2o)) return -1;
    if (e & F_COMPRESSED) {
        if (decompress(q, idx, e)) return -1;
        memcpy(buf, q->zc + in, len);
        return 0;
    }
    if (e & F_ZERO) {
        memset(buf, 0, len);
        return 0;
    }
    uint64_t host = e & OFFSET_MASK;
    if (host) return pread_all(q->fd, buf, len, host + in);
    return read_backing(q, idx * q->cluster + in, buf, len);
}

int mitahoe_q2_read(Q2 *q, uint64_t off, void *buf, uint64_t len) {
    if (off > q->size || len > q->size - off) return -1;
    uint8_t *p = buf;
    pthread_mutex_lock(&q->mu);
    int rc = 0;
    while (len && !rc) {
        uint64_t idx = off >> q->cluster_bits, in = off & (q->cluster - 1);
        uint64_t n = q->cluster - in < len ? q->cluster - in : len;
        rc = read_cluster(q, idx, in, p, n);
        p += n, off += n, len -= n;
    }
    pthread_mutex_unlock(&q->mu);
    return rc;
}

static int set_l2_entry(Q2 *q, uint64_t idx, uint64_t l2_off, uint64_t entry) {
    uint64_t l1i = idx / q->l2_entries;
    if (!l2_off) { /* a new L2 table */
        l2_off = alloc_cluster(q);
        memset(q->tmp, 0, q->cluster);
        if (pwrite_all(q->fd, q->tmp, q->cluster, l2_off)) return -1;
        q->l1[l1i] = l2_off | F_COPIED;
        uint8_t b[8];
        put64(b, q->l1[l1i]);
        if (pwrite_all(q->fd, b, 8, q->l1_offset + l1i * 8)) return -1;
    }
    uint64_t *t = l2_table(q, l2_off);
    if (!t) return -1;
    t[idx % q->l2_entries] = entry;
    uint8_t b[8];
    put64(b, entry);
    return pwrite_all(q->fd, b, 8, l2_off + (idx % q->l2_entries) * 8);
}

static int write_cluster(Q2 *q, uint64_t idx, uint64_t in, const uint8_t *buf, uint64_t len) {
    uint64_t e, l2o;
    if (lookup(q, idx, &e, &l2o)) return -1;
    uint64_t host = e & OFFSET_MASK;
    if (!(e & F_COMPRESSED) && !(e & F_ZERO) && host) return pwrite_all(q->fd, buf, len, host + in);
    /* A new cluster: what the guest saw there before, with this write over it. */
    if (mark_dirty(q)) return -1;
    uint8_t *c = malloc(q->cluster);
    if (!c) return -1;
    int rc = 0;
    if (len < q->cluster) rc = read_cluster(q, idx, 0, c, q->cluster);
    if (!rc) {
        memcpy(c + in, buf, len);
        uint64_t at = alloc_cluster(q);
        rc = pwrite_all(q->fd, c, q->cluster, at);
        /* The data first, then the entry that points at it. */
        if (!rc) rc = set_l2_entry(q, idx, l2o, at | F_COPIED);
        if (q->zc_index == idx + 1) q->zc_index = 0;
    }
    free(c);
    return rc;
}

int mitahoe_q2_write(Q2 *q, uint64_t off, const void *buf, uint64_t len) {
    if (q->readonly || off > q->size || len > q->size - off) return -1;
    const uint8_t *p = buf;
    pthread_mutex_lock(&q->mu);
    int rc = 0;
    while (len && !rc) {
        uint64_t idx = off >> q->cluster_bits, in = off & (q->cluster - 1);
        uint64_t n = q->cluster - in < len ? q->cluster - in : len;
        rc = write_cluster(q, idx, in, p, n);
        p += n, off += n, len -= n;
    }
    pthread_mutex_unlock(&q->mu);
    return rc;
}

int mitahoe_q2_flush(Q2 *q) { return q->readonly ? 0 : fsync(q->fd); }

/* ---- refcounts, rebuilt from the tables on close ---- */

static void refs_add(uint32_t *refs, uint64_t nclusters, uint64_t off, uint64_t len, uint32_t cb) {
    if (!len) return;
    for (uint64_t c = off >> cb; c <= (off + len - 1) >> cb && c < nclusters; c++) refs[c]++;
}

static void put_ref(uint8_t *block, uint64_t i, uint64_t v, unsigned bits) {
    if (bits >= 8) {
        unsigned bytes = bits / 8;
        for (unsigned k = 0; k < bytes; k++) block[i * bytes + k] = (uint8_t)(v >> (8 * (bytes - 1 - k)));
    } else {
        uint64_t bit = i * bits;
        block[bit / 8] |= (uint8_t)((v & ((1u << bits) - 1)) << (bit % 8));
    }
}

static int rebuild_refcounts(Q2 *q) {
    const uint32_t cb = q->cluster_bits;
    const unsigned bits = 1u << q->refcount_order;
    const uint64_t per_block = q->cluster * 8 / bits;
    uint64_t used = q->file_end >> cb;
    /* The new table and blocks go at the end; they must count themselves. */
    uint64_t blocks = 1, tclusters = 1;
    for (int i = 0; i < 64; i++) {
        uint64_t total = used + tclusters + blocks;
        uint64_t nb = (total + per_block - 1) / per_block;
        uint64_t nt = (nb * 8 + q->cluster - 1) / q->cluster;
        if (nb == blocks && nt == tclusters) break;
        blocks = nb, tclusters = nt;
    }
    uint64_t table_off = used << cb, blocks_off = table_off + (tclusters << cb);
    uint64_t total = used + tclusters + blocks;
    uint32_t *refs = calloc(total, sizeof *refs);
    if (!refs) return -1;
    refs_add(refs, total, 0, q->cluster, cb); /* header, extensions, backing name */
    refs_add(refs, total, q->l1_offset, (uint64_t)q->l1_size * 8, cb);
    uint8_t *raw = malloc(q->cluster);
    if (!raw) {
        free(refs);
        return -1;
    }
    unsigned x = 62 - (cb - 8);
    for (uint32_t i = 0; i < q->l1_size; i++) {
        uint64_t l2o = q->l1[i] & OFFSET_MASK;
        if (!l2o) continue;
        refs_add(refs, total, l2o, q->cluster, cb);
        if (pread_all(q->fd, raw, q->cluster, l2o)) {
            free(refs), free(raw);
            return -1;
        }
        for (uint64_t j = 0; j < q->l2_entries; j++) {
            uint64_t e = be64(raw + j * 8);
            if (e & F_COMPRESSED) {
                uint64_t host = e & ((1ull << x) - 1);
                uint64_t sectors = ((e >> x) & ((1ull << (cb - 8)) - 1)) + 1;
                uint64_t start = host & ~511ull;
                refs_add(refs, total, start, sectors * 512, cb);
            } else if (e & OFFSET_MASK) {
                refs_add(refs, total, e & OFFSET_MASK, q->cluster, cb);
            }
        }
    }
    free(raw);
    refs_add(refs, total, table_off, tclusters << cb, cb);
    refs_add(refs, total, blocks_off, blocks << cb, cb);
    uint8_t *table = calloc(tclusters, q->cluster), *block = malloc(q->cluster);
    int rc = table && block ? 0 : -1;
    for (uint64_t b = 0; b < blocks && !rc; b++) {
        memset(block, 0, q->cluster);
        for (uint64_t i = 0; i < per_block && b * per_block + i < total; i++) put_ref(block, i, refs[b * per_block + i], bits);
        rc = pwrite_all(q->fd, block, q->cluster, blocks_off + (b << cb));
        put64(table + b * 8, blocks_off + (b << cb));
    }
    if (!rc) rc = pwrite_all(q->fd, table, tclusters << cb, table_off);
    if (!rc) rc = fsync(q->fd);
    if (!rc) { /* point the header at them, then clear the dirty bit */
        uint8_t h[12];
        put64(h, table_off);
        put32(h + 8, (uint32_t)tclusters);
        rc = pwrite_all(q->fd, h, 12, 48);
    }
    if (!rc) {
        uint8_t h[8];
        rc = pread_all(q->fd, h, 8, 72);
        put64(h, be64(h) & ~1ull);
        if (!rc) rc = pwrite_all(q->fd, h, 8, 72);
    }
    if (!rc) rc = fsync(q->fd);
    free(table), free(block), free(refs);
    q->file_end = (blocks_off + (blocks << cb));
    return rc;
}

int mitahoe_q2_close(Q2 *q) {
    if (!q) return 0;
    int rc = 0;
    if (!q->readonly && q->dirty) rc = rebuild_refcounts(q);
    free_q(q);
    return rc;
}

/* ---- creating, committing, inspecting ---- */

int mitahoe_q2_create(const char *path, uint64_t size, const char *backing, const char *backing_fmt,
                      unsigned cluster_bits, char *err, size_t errlen) {
    if (cluster_bits < 9 || cluster_bits > 21) return fail(err, errlen, "Cluster size 2^%u is not valid.", cluster_bits);
    uint64_t cluster = 1ull << cluster_bits, l2e = cluster / 8;
    uint64_t l1_size = (size + cluster * l2e - 1) / (cluster * l2e);
    uint64_t l1_clusters = (l1_size * 8 + cluster - 1) / cluster;
    if (!l1_clusters) l1_clusters = 1;
    size_t blen = backing ? strlen(backing) : 0;
    if (blen > 1023) return fail(err, errlen, "The backing file name is too long.");
    uint8_t *c0 = calloc(1, cluster);
    if (!c0) return fail(err, errlen, "Out of memory.");
    memcpy(c0, "QFI\xfb", 4);
    put32(c0 + 4, 3);
    put32(c0 + 20, cluster_bits);
    put64(c0 + 24, size);
    put32(c0 + 36, (uint32_t)l1_size);
    put64(c0 + 40, cluster); /* L1 in cluster 1 */
    put64(c0 + 72, 1);       /* dirty until the refcounts below exist */
    put32(c0 + 96, 4);       /* 16-bit refcounts */
    put32(c0 + 100, 104);
    uint32_t at = 104;
    if (backing) {
        const char *fmt = backing_fmt ? backing_fmt : "raw";
        uint32_t fl = (uint32_t)strlen(fmt);
        put32(c0 + at, 0xe2792aca); /* backing file format */
        put32(c0 + at + 4, fl);
        memcpy(c0 + at + 8, fmt, fl);
        at += 8 + ((fl + 7) & ~7u);
    }
    at += 8; /* end of extensions */
    if (backing) {
        if (at + blen > cluster) {
            free(c0);
            return fail(err, errlen, "The backing file name does not fit in the header.");
        }
        put64(c0 + 8, at);
        put32(c0 + 16, (uint32_t)blen);
        memcpy(c0 + at, backing, blen);
    }
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) {
        free(c0);
        return fail(err, errlen, "Cannot create %s: %s", path, strerror(errno));
    }
    int rc = pwrite_all(fd, c0, cluster, 0);
    memset(c0, 0, cluster);
    for (uint64_t i = 0; i < l1_clusters && !rc; i++) rc = pwrite_all(fd, c0, cluster, (1 + i) * cluster);
    free(c0);
    if (!rc) rc = fsync(fd);
    close(fd);
    if (rc) {
        unlink(path);
        return fail(err, errlen, "Writing %s failed: %s", path, strerror(errno));
    }
    /* Open it (dirty), let close write the refcounts for header and L1. */
    Q2 *q = mitahoe_q2_open(path, 0, err, errlen);
    if (!q) {
        unlink(path);
        return -1;
    }
    q->dirty = 1;
    if (mitahoe_q2_close(q)) {
        unlink(path);
        return fail(err, errlen, "Writing the refcounts of %s failed.", path);
    }
    return 0;
}

static int allocated_here(Q2 *q, uint64_t idx) {
    uint64_t e, l2o;
    if (lookup(q, idx, &e, &l2o)) return -1;
    return (e & F_COMPRESSED) || (e & F_ZERO) || (e & OFFSET_MASK) ? 1 : 0;
}

int mitahoe_q2_commit(const char *top, const char *base, void (*progress)(uint64_t, uint64_t), char *err, size_t errlen) {
    Q2 *t = mitahoe_q2_open(top, 1, err, errlen);
    if (!t) return -1;
    /* The overlays from top down to the one whose backing is base. */
    Q2 *layers[MAX_CHAIN];
    int n = 0;
    for (Q2 *q = t; q; q = q->bq) layers[n++] = q;
    int bfd = -1;
    Q2 *bq = NULL;
    {
        int fd = open(base, O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            mitahoe_q2_close(t);
            return fail(err, errlen, "Cannot open %s: %s", base, strerror(errno));
        }
        if (mitahoe_q2_probe(fd)) {
            close(fd);
            bq = mitahoe_q2_open(base, 0, err, errlen);
            if (!bq) {
                mitahoe_q2_close(t);
                return -1;
            }
            /* layers[n-1] is base itself (opened read-only as part of the chain): commit the ones above. */
            n--;
        } else {
            bfd = fd;
        }
    }
    int rc = 0;
    uint64_t clusters = (t->size + t->cluster - 1) >> t->cluster_bits;
    uint8_t *buf = malloc(t->cluster);
    if (!buf) rc = fail(err, errlen, "Out of memory.");
    for (uint64_t idx = 0; idx < clusters && !rc; idx++) {
        int any = 0;
        for (int i = 0; i < n && !any; i++) {
            if (layers[i]->cluster != t->cluster) { /* different cluster sizes: check the byte range */
                uint64_t a = (idx * t->cluster) >> layers[i]->cluster_bits, b = ((idx + 1) * t->cluster - 1) >> layers[i]->cluster_bits;
                for (uint64_t k = a; k <= b && !any; k++) any = allocated_here(layers[i], k) > 0;
            } else any = allocated_here(layers[i], idx) > 0;
        }
        if (!any) continue;
        uint64_t off = idx * t->cluster, len = t->size - off < t->cluster ? t->size - off : t->cluster;
        if (mitahoe_q2_read(t, off, buf, len)) rc = fail(err, errlen, "Reading %s failed.", top);
        else if (bq ? mitahoe_q2_write(bq, off, buf, len) : pwrite_all(bfd, buf, len, off))
            rc = fail(err, errlen, "Writing %s failed: %s", base, strerror(errno));
        if (progress && (idx & 255) == 0) progress(idx, clusters);
    }
    free(buf);
    mitahoe_q2_close(t);
    if (bq && mitahoe_q2_close(bq) && !rc) rc = fail(err, errlen, "Finishing %s failed.", base);
    if (bfd >= 0) {
        if (!rc && fsync(bfd)) rc = fail(err, errlen, "Writing %s failed: %s", base, strerror(errno));
        close(bfd);
    }
    if (progress) progress(clusters, clusters);
    return rc;
}

int mitahoe_q2_stat(const char *path, uint64_t *virtual_size, uint64_t *allocated, uint32_t *cluster_bytes,
                    char *backing, size_t backing_len) {
    char err[128];
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    uint8_t h[24];
    int ok = pread_all(fd, h, sizeof h, 0) == 0 && !memcmp(h, "QFI\xfb", 4);
    if (ok && backing && backing_len) {
        uint64_t bo = be64(h + 8);
        uint32_t bl = be32(h + 16);
        backing[0] = 0;
        if (bo && bl < backing_len) {
            pread_all(fd, backing, bl, bo);
            backing[bl] = 0;
        }
    }
    close(fd);
    if (!ok) return -1;
    /* Only this file's own clusters count (allocated_here looks at no backing file). */
    Q2 *o = mitahoe_q2_open(path, 1, err, sizeof err);
    if (!o) return -1;
    uint64_t count = 0, clusters = (o->size + o->cluster - 1) >> o->cluster_bits;
    for (uint64_t idx = 0; idx < clusters; idx++) {
        if ((idx % o->l2_entries) == 0 && (idx / o->l2_entries >= o->l1_size || !(o->l1[idx / o->l2_entries] & OFFSET_MASK))) {
            idx += o->l2_entries - 1; /* a whole L2 range with no table */
            continue;
        }
        count += allocated_here(o, idx) > 0;
    }
    if (virtual_size) *virtual_size = o->size;
    if (allocated) *allocated = count;
    if (cluster_bytes) *cluster_bytes = (uint32_t)o->cluster;
    mitahoe_q2_close(o);
    return 0;
}
