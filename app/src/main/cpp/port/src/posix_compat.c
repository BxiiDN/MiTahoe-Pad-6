/* MiTahoe Android port: Darwin-only fcntl commands, libcompression on zlib,
   copyfile(3), and the display-layer retain hooks. SPDX-License-Identifier: GPL-2.0-or-later */
#include <compression.h>
#include <copyfile.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include "mitahoe_compat.h"
#undef fcntl
#ifndef FALLOC_FL_KEEP_SIZE
#define FALLOC_FL_KEEP_SIZE 0x01
#endif
#ifndef FALLOC_FL_PUNCH_HOLE
#define FALLOC_FL_PUNCH_HOLE 0x02
#endif

void (*mitahoe_layer_retain)(const void *);
void (*mitahoe_layer_release)(const void *);

int mitahoe_fcntl(int fd, int cmd, ...) {
    va_list ap;
    va_start(ap, cmd);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    switch (cmd) {
    case F_NOCACHE: return 0; /* page cache stays; disk.c only uses this to bound write-back */
    case F_FULLFSYNC: return fsync(fd);
    case F_BARRIERFSYNC: return fdatasync(fd);
    case F_PUNCHHOLE: {
        const struct fpunchhole *ph = arg;
        return fallocate(fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, ph->fp_offset, ph->fp_length);
    }
    default: return fcntl(fd, cmd, arg);
    }
}

size_t compression_encode_scratch_buffer_size(compression_algorithm a) { (void)a; return 1; }
size_t compression_decode_scratch_buffer_size(compression_algorithm a) { (void)a; return 1; }

size_t compression_encode_buffer(uint8_t *dst, size_t dst_size, const uint8_t *src, size_t src_size, void *scratch,
                                 compression_algorithm a) {
    (void)scratch; (void)a;
    uLongf out = (uLongf)dst_size;
    return compress2(dst, &out, src, (uLong)src_size, 1) == Z_OK ? (size_t)out : 0;
}

size_t compression_decode_buffer(uint8_t *dst, size_t dst_size, const uint8_t *src, size_t src_size, void *scratch,
                                 compression_algorithm a) {
    (void)scratch; (void)a;
    uLongf out = (uLongf)dst_size;
    int rc = uncompress(dst, &out, src, (uLong)src_size);
    return rc == Z_OK || rc == Z_BUF_ERROR ? (size_t)out : 0;
}

static int copy_one(const char *from, const char *to, const struct stat *st) {
    int in = open(from, O_RDONLY | O_CLOEXEC);
    if (in < 0) return -1;
    int out = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, st->st_mode & 07777);
    if (out < 0) { close(in); return -1; }
    char buf[1 << 16];
    ssize_t n;
    int rc = 0;
    while ((n = read(in, buf, sizeof buf)) > 0) {
        for (ssize_t w = 0; w < n;) {
            ssize_t k = write(out, buf + w, (size_t)(n - w));
            if (k < 0) { if (errno == EINTR) continue; rc = -1; break; }
            w += k;
        }
        if (rc) break;
    }
    if (n < 0) rc = -1;
    close(in);
    if (close(out) != 0) rc = -1;
    return rc;
}

int copyfile(const char *from, const char *to, copyfile_state_t state, copyfile_flags_t flags) {
    (void)state;
    struct stat st;
    if (lstat(from, &st) != 0) return -1;
    if (S_ISLNK(st.st_mode)) {
        char target[PATH_MAX];
        ssize_t n = readlink(from, target, sizeof target - 1);
        if (n < 0) return -1;
        target[n] = 0;
        return symlink(target, to);
    }
    if (!S_ISDIR(st.st_mode)) return copy_one(from, to, &st);
    if (!(flags & COPYFILE_RECURSIVE)) { errno = EISDIR; return -1; }
    if (mkdir(to, st.st_mode & 07777) != 0 && errno != EEXIST) return -1;
    DIR *d = opendir(from);
    if (!d) return -1;
    struct dirent *e;
    int rc = 0;
    while (!rc && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char a[PATH_MAX], b[PATH_MAX];
        if (snprintf(a, sizeof a, "%s/%s", from, e->d_name) >= (int)sizeof a ||
            snprintf(b, sizeof b, "%s/%s", to, e->d_name) >= (int)sizeof b) { errno = ENAMETOOLONG; rc = -1; break; }
        rc = copyfile(a, b, NULL, flags);
    }
    closedir(d);
    return rc;
}

#include <removefile.h>
#include <ftw.h>

static int rm_entry(const char *path, const struct stat *st, int type, struct FTW *ftw) {
    (void)st; (void)type; (void)ftw;
    return remove(path);
}

int removefile(const char *path, removefile_state_t state, removefile_flags_t flags) {
    (void)state;
    if (!(flags & REMOVEFILE_RECURSIVE)) return remove(path);
    return nftw(path, rm_entry, 32, FTW_DEPTH | FTW_PHYS);
}
