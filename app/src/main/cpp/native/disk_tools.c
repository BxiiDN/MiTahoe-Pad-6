/*
 * MiTahoe: virtual disk files. A Mac's disk is a raw image, as
 * Virtualization.framework and Henge use; it is created sparse, so a 64 GB
 * disk takes only what macOS writes. The partitions (GPT, the APFS container
 * and its volumes) are made by macOS's own restore inside the image: nothing
 * here touches the device's real partitions.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "mitahoe_native.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

int mitahoe_disk_create_sparse(const char *path, uint64_t bytes, char *err, size_t errlen) {
    struct statvfs fs;
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    if (statvfs(slash ? dir : ".", &fs) == 0) {
        uint64_t free_bytes = (uint64_t)fs.f_bavail * fs.f_frsize;
        if (free_bytes < (8ull << 30)) { /* the restore alone writes ~15 GB; refuse what cannot work */
            snprintf(err, errlen, "Only %llu MB free on this storage", (unsigned long long)(free_bytes >> 20));
            return -1;
        }
    }
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) {
        snprintf(err, errlen, "create %s: %s", path, strerror(errno));
        return -1;
    }
    if (ftruncate(fd, (off_t)bytes) != 0) { /* sparse: no blocks are allocated */
        snprintf(err, errlen, "size %s: %s", path, strerror(errno));
        close(fd);
        unlink(path);
        return -1;
    }
    close(fd);
    return 0;
}

int mitahoe_disk_resize(const char *path, uint64_t bytes, char *err, size_t errlen) {
    struct stat st;
    if (stat(path, &st) != 0) {
        snprintf(err, errlen, "%s: %s", path, strerror(errno));
        return -1;
    }
    if ((uint64_t)st.st_size > bytes) {
        snprintf(err, errlen, "Shrinking would cut off the APFS container; only growing is allowed");
        return -1;
    }
    if (truncate(path, (off_t)bytes) != 0) {
        snprintf(err, errlen, "resize: %s", strerror(errno));
        return -1;
    }
    return 0;
}

int64_t mitahoe_disk_allocated(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    return (int64_t)st.st_blocks * 512;
}
