/*
 * MiTahoe: QCOW2 as a running disk, with backing files (port/src/qcow2_rw.c).
 *
 * Reads and writes QCOW2 version 3 images (any cluster size, zlib-compressed and zero clusters, a chain of
 * backing files that are raw or QCOW2), so a QEMU disk can be booted as it is and a snapshot can be a thin
 * overlay on top of the disk it freezes. Version 2 images and images with internal snapshots open read-only.
 * While open for writing, new clusters go at the end of the file and the image is marked dirty (QCOW2's own
 * "refcounts may be stale" bit); closing rebuilds the refcounts and clears it, so `qemu-img check` finds no
 * corruption. Not supported: encryption, external data files, zstd, extended L2 entries.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef MITAHOE_Q2_H
#define MITAHOE_Q2_H
#include <stddef.h>
#include <stdint.h>

typedef struct Q2 Q2;

/* 1 if the file at fd starts with QCOW2's magic. */
int mitahoe_q2_probe(int fd);
/* Opens the image at path (its backing chain too, read-only). NULL with a reason in err. */
Q2 *mitahoe_q2_open(const char *path, int readonly, char *err, size_t errlen);
uint64_t mitahoe_q2_size(const Q2 *q);
int mitahoe_q2_readonly(const Q2 *q);
int mitahoe_q2_read(Q2 *q, uint64_t off, void *buf, uint64_t len);
int mitahoe_q2_write(Q2 *q, uint64_t off, const void *buf, uint64_t len);
int mitahoe_q2_flush(Q2 *q);
/* Rebuilds the refcounts if anything was written, clears the dirty bit, closes the chain. 0 on success. */
int mitahoe_q2_close(Q2 *q);

/* A new, empty QCOW2 v3 image of `size` bytes whose unwritten clusters read from `backing` (a file name
   relative to the new image's directory, or NULL for none). `backing_fmt` "raw" or "qcow2". */
int mitahoe_q2_create(const char *path, uint64_t size, const char *backing, const char *backing_fmt,
                      unsigned cluster_bits, char *err, size_t errlen);
/* Writes every cluster the top image (and the overlays under it, down to but not including the raw or QCOW2
   file `base`) holds into `base`, so `base` alone has the top image's contents. `base` must be the bottom of
   top's chain. progress(done, total) may be NULL. */
int mitahoe_q2_commit(const char *top, const char *base, void (*progress)(uint64_t, uint64_t), char *err, size_t errlen);
/* Bytes the image's own file holds (not its backing files) and the clusters allocated in it. */
int mitahoe_q2_stat(const char *path, uint64_t *virtual_size, uint64_t *allocated_clusters, uint32_t *cluster_bytes,
                    char *backing, size_t backing_len);

#endif
