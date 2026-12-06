/*
 * MiTahoe Diagnostics: the storage the Mac's disk lives on, tested in a scratch folder.
 * - Sequential write (with fsync) and read speed of a 64 MB file, and its contents read back.
 * - A sparse 1 GB file takes no space until written (as the VM's disk does).
 * - Copy-on-write: a QCOW2 overlay on a raw disk, 400 random writes and reads checked against a model,
 *   reopened, then committed into the raw disk and checked again.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "mitahoe_q2.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec / 1e9;
}

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

int mitahoe_storage_selftest(const char *dir, char *out, size_t cap) {
    char path[1024], base[1024], ov[1024], sparse[1024], err[256] = "";
    snprintf(path, sizeof path, "%s/mitahoe-io-test.bin", dir);
    snprintf(base, sizeof base, "%s/mitahoe-cow-base.raw", dir);
    snprintf(ov, sizeof ov, "%s/mitahoe-cow-overlay.qcow2", dir);
    snprintf(sparse, sizeof sparse, "%s/mitahoe-sparse.raw", dir);
    unlink(path), unlink(base), unlink(ov), unlink(sparse);
    const size_t chunk = 1 << 20, total = 64 << 20;
    uint8_t *buf = malloc(chunk), *got = malloc(chunk);
    double wmb = 0, rmb = 0;
    int io_ok = 0, sparse_ok = 0, cow_ok = 0;
    /* sequential speed */
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0600);
    if (fd >= 0 && buf && got) {
        double t0 = now_s();
        int ok = 1;
        for (size_t off = 0; off < total && ok; off += chunk) {
            for (size_t i = 0; i < chunk; i += 8) memcpy(buf + i, &(uint64_t){off + i}, 8);
            ok = pwrite(fd, buf, chunk, (off_t)off) == (ssize_t)chunk;
        }
        ok = ok && fsync(fd) == 0;
        double t1 = now_s();
        posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
        for (size_t off = 0; off < total && ok; off += chunk) {
            ok = pread(fd, got, chunk, (off_t)off) == (ssize_t)chunk;
            for (size_t i = 0; i < chunk && ok; i += 8) ok = !memcmp(got + i, &(uint64_t){off + i}, 8);
        }
        double t2 = now_s();
        io_ok = ok;
        wmb = total / 1048576.0 / (t1 - t0);
        rmb = total / 1048576.0 / (t2 - t1);
        close(fd);
    }
    unlink(path);
    /* sparse */
    fd = open(sparse, O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0600);
    if (fd >= 0) {
        struct stat st;
        sparse_ok = ftruncate(fd, 1ll << 30) == 0 && fstat(fd, &st) == 0 && st.st_size == (1ll << 30) && st.st_blocks * 512 < (1 << 20);
        close(fd);
    }
    unlink(sparse);
    /* copy-on-write overlay */
    const uint64_t size = 32 << 20;
    uint8_t *model = calloc(1, size);
    fd = open(base, O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0600);
    if (fd >= 0 && model) {
        for (uint64_t i = 0; i < size; i += 4096) model[i] = (uint8_t)(i >> 12) | 1;
        int ok = pwrite(fd, model, size, 0) == (ssize_t)size;
        close(fd);
        const char *bname = strrchr(base, '/') + 1;
        ok = ok && mitahoe_q2_create(ov, size, bname, "raw", 16, err, sizeof err) == 0;
        Q2 *q = ok ? mitahoe_q2_open(ov, 0, err, sizeof err) : NULL;
        ok = q != NULL;
        for (int i = 0; i < 400 && ok; i++) {
            uint64_t len = 1 + next() % 65536, off = next() % (size - len);
            if (next() & 1) {
                for (uint64_t k = 0; k < len && k < chunk; k++) buf[k] = (uint8_t)next();
                ok = mitahoe_q2_write(q, off, buf, len) == 0;
                memcpy(model + off, buf, len);
            } else {
                ok = mitahoe_q2_read(q, off, got, len) == 0 && !memcmp(got, model + off, len);
            }
        }
        if (q && mitahoe_q2_close(q) != 0) ok = 0;
        q = ok ? mitahoe_q2_open(ov, 1, err, sizeof err) : NULL;
        for (uint64_t off = 0; q && ok && off < size; off += chunk) ok = mitahoe_q2_read(q, off, got, chunk) == 0 && !memcmp(got, model + off, chunk);
        if (q) mitahoe_q2_close(q);
        ok = ok && mitahoe_q2_commit(ov, base, NULL, err, sizeof err) == 0;
        fd = ok ? open(base, O_RDONLY | O_CLOEXEC) : -1;
        for (uint64_t off = 0; fd >= 0 && ok && off < size; off += chunk) ok = pread(fd, got, chunk, (off_t)off) == (ssize_t)chunk && !memcmp(got, model + off, chunk);
        if (fd >= 0) close(fd);
        cow_ok = ok;
    }
    unlink(base), unlink(ov);
    free(model), free(buf), free(got);
    return snprintf(out, cap,
                    "{\"ok\":%s,\"sequential\":{\"ok\":%s,\"write_mb_s\":%.0f,\"read_mb_s\":%.0f},\"sparse\":{\"ok\":%s},"
                    "\"copy_on_write\":{\"ok\":%s,\"error\":\"%s\"}}",
                    io_ok && sparse_ok && cow_ok ? "true" : "false", io_ok ? "true" : "false", wmb, rmb,
                    sparse_ok ? "true" : "false", cow_ok ? "true" : "false", err);
}
