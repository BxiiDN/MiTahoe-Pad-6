/*
 * QCOW2 as a running disk (port/src/qcow2_rw.c), against a plain in-memory model of the disk:
 * random writes and reads through a raw base + two overlays, reopening, commit into the base, and writes into
 * images made by tests/make_qcow2.py (compressed and zero clusters). The images are left in the directory so
 * CI can run `qemu-img check` and `qemu-img compare` on them.
 * usage: test_q2 <dir> [qcow2 images from make_qcow2.py...]      SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "mitahoe_q2.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint64_t rng = 88172645463325252ull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

static void random_io(Q2 *q, uint8_t *model, uint64_t size, int ops, const char *what) {
    uint8_t *buf = malloc(1 << 20), *got = malloc(1 << 20);
    for (int i = 0; i < ops; i++) {
        uint64_t len = 1 + next() % ((next() & 3) ? 4096 : (1 << 20));
        uint64_t off = next() % (size - len);
        if (next() & 1) {
            for (uint64_t k = 0; k < len; k++) buf[k] = (uint8_t)next();
            CHECK(mitahoe_q2_write(q, off, buf, len) == 0, "%s: write %llu+%llu", what, (unsigned long long)off, (unsigned long long)len);
            memcpy(model + off, buf, len);
        } else {
            CHECK(mitahoe_q2_read(q, off, got, len) == 0 && !memcmp(got, model + off, len), "%s: read %llu+%llu differs", what,
                  (unsigned long long)off, (unsigned long long)len);
        }
    }
    free(buf), free(got);
}

static void verify_all(Q2 *q, const uint8_t *model, uint64_t size, const char *what) {
    uint8_t *got = malloc(size);
    CHECK(mitahoe_q2_read(q, 0, got, size) == 0 && !memcmp(got, model, size), "%s: whole disk differs", what);
    free(got);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".";
    char base[512], o1[512], o2[512], err[256];
    snprintf(base, sizeof base, "%s/base.raw", dir);
    snprintf(o1, sizeof o1, "%s/overlay1.qcow2", dir);
    snprintf(o2, sizeof o2, "%s/overlay2.qcow2", dir);
    unlink(base), unlink(o1), unlink(o2);
    const uint64_t size = (64ull << 20) + 12288; /* not a whole number of clusters (whole sectors) */
    uint8_t *model = calloc(1, size);
    /* the base: a raw file with some data */
    int fd = open(base, O_CREAT | O_TRUNC | O_RDWR, 0644);
    for (uint64_t i = 0; i < size; i += 1 << 20) model[i] = (uint8_t)(i >> 20) + 1;
    CHECK(write(fd, model, size) == (ssize_t)size, "base written");
    close(fd);

    CHECK(mitahoe_q2_create(o1, size, "base.raw", "raw", 16, err, sizeof err) == 0, "create overlay1: %s", err);
    Q2 *q = mitahoe_q2_open(o1, 0, err, sizeof err);
    CHECK(q != NULL, "open overlay1: %s", err);
    if (!q) return 1;
    CHECK(mitahoe_q2_size(q) == size, "overlay size");
    verify_all(q, model, size, "overlay1 before writes = base");
    random_io(q, model, size, 3000, "overlay1");
    CHECK(mitahoe_q2_close(q) == 0, "close overlay1");
    uint8_t *snap1 = malloc(size);
    memcpy(snap1, model, size); /* what overlay1 freezes */

    CHECK(mitahoe_q2_create(o2, size, "overlay1.qcow2", "qcow2", 12, err, sizeof err) == 0, "create overlay2: %s", err);
    q = mitahoe_q2_open(o2, 0, err, sizeof err);
    CHECK(q != NULL, "open overlay2: %s", err);
    if (!q) return 1;
    verify_all(q, model, size, "overlay2 (4 KB clusters) over overlay1 (64 KB)");
    random_io(q, model, size, 3000, "overlay2");
    CHECK(mitahoe_q2_close(q) == 0, "close overlay2");
    q = mitahoe_q2_open(o2, 0, err, sizeof err);
    verify_all(q, model, size, "overlay2 reopened");
    mitahoe_q2_close(q);
    q = mitahoe_q2_open(o1, 1, err, sizeof err);
    verify_all(q, snap1, size, "overlay1 unchanged by overlay2's writes (the snapshot)");
    mitahoe_q2_close(q);

    uint64_t vs = 0, alloc = 0;
    uint32_t cs = 0;
    char bk[256];
    CHECK(mitahoe_q2_stat(o2, &vs, &alloc, &cs, bk, sizeof bk) == 0 && vs == size && cs == 4096 && alloc > 0 &&
              !strcmp(bk, "overlay1.qcow2"), "stat overlay2");
    printf("overlay2: %llu clusters of %u bytes, backing %s\n", (unsigned long long)alloc, cs, bk);

    /* commit the whole chain into the raw base */
    char basecopy[512];
    snprintf(basecopy, sizeof basecopy, "%s/base-committed.raw", dir);
    CHECK(mitahoe_q2_commit(o2, base, NULL, err, sizeof err) == 0, "commit: %s", err);
    fd = open(base, O_RDONLY);
    uint8_t *got = malloc(size);
    CHECK(pread(fd, got, size, 0) == (ssize_t)size && !memcmp(got, model, size), "base after commit = top");
    close(fd);
    rename(base, basecopy);
    /* overlay2 still refers to overlay1, which refers to base.raw: put the old base back for qemu-img */
    fd = open(base, O_CREAT | O_TRUNC | O_RDWR, 0644);
    for (uint64_t i = 0; i < size; i++) got[i] = 0;
    for (uint64_t i = 0; i < size; i += 1 << 20) got[i] = (uint8_t)(i >> 20) + 1;
    CHECK(write(fd, got, size) == (ssize_t)size, "base restored");
    close(fd);
    /* the model of overlay2's view, for qemu-img compare */
    char modelpath[512];
    snprintf(modelpath, sizeof modelpath, "%s/overlay2.expected.raw", dir);
    fd = open(modelpath, O_CREAT | O_TRUNC | O_RDWR, 0644);
    CHECK(write(fd, model, size) == (ssize_t)size, "model written");
    close(fd);

    /* images made by make_qcow2.py: v3 ones take writes (compressed and zero clusters replaced) */
    for (int a = 2; a < argc; a++) {
        Q2 *m = mitahoe_q2_open(argv[a], 0, err, sizeof err);
        int v2 = strstr(argv[a], "v2_") != NULL;
        if (v2) {
            CHECK(m == NULL, "%s: v2 refused for writing", argv[a]);
            m = mitahoe_q2_open(argv[a], 1, err, sizeof err);
        }
        CHECK(m != NULL, "%s: %s", argv[a], err);
        if (!m) continue;
        uint64_t sz = mitahoe_q2_size(m);
        uint8_t *mm = malloc(sz);
        char raw[512];
        snprintf(raw, sizeof raw, "%s.raw", argv[a]);
        fd = open(raw, O_RDONLY);
        CHECK(fd >= 0 && pread(fd, mm, sz, 0) == (ssize_t)sz, "%s expected contents", raw);
        close(fd);
        verify_all(m, mm, sz, argv[a]);
        if (!v2) {
            random_io(m, mm, sz, 2000, argv[a]);
            CHECK(mitahoe_q2_close(m) == 0, "%s close", argv[a]);
            m = mitahoe_q2_open(argv[a], 1, err, sizeof err);
            verify_all(m, mm, sz, "reopened");
            fd = open(raw, O_WRONLY | O_TRUNC);
            CHECK(write(fd, mm, sz) == (ssize_t)sz, "new expected contents");
            close(fd);
        }
        mitahoe_q2_close(m);
        free(mm);
    }
    printf("test_q2: %d failures\n", failures);
    return failures != 0;
}
