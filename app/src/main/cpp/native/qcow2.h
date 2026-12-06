/*
 * MiTahoe: QCOW2 disk images to raw sparse images. See qcow2.c.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef MITAHOE_QCOW2_H
#define MITAHOE_QCOW2_H
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t version, cluster_bits, l1_size;
    uint64_t size, l1_offset, file_size;
    int dirty; /* QEMU did not close it cleanly: refcounts may be stale, which the conversion does not read */
} Qcow2Info;

/* 0, or -1 with a reason in err. */
int mitahoe_qcow2_info(int fd, Qcow2Info *info, char *err, size_t errlen);
/* Writes the whole disk to out_path as a raw sparse file (holes for unallocated and zero clusters). */
int mitahoe_qcow2_to_raw(int fd, const char *out_path, char *err, size_t errlen);
/* Bytes of the guest disk done so far, and the disk's size, for the conversion in progress. */
void mitahoe_qcow2_progress(uint64_t *done, uint64_t *total);

#endif
