/* MiTahoe Android port: force-included into every Henge source file.
   Declares the Darwin-only pthread extensions the engine calls.
   SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MITAHOE_COMPAT_H
#define MITAHOE_COMPAT_H
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "pthread/qos.h"
#ifdef __cplusplus
extern "C" {
#endif
int pthread_cond_timedwait_relative_np(pthread_cond_t *cond, pthread_mutex_t *mutex, const struct timespec *rel);
#ifdef __cplusplus
}
#endif

/* Darwin fcntl commands and madvise advice the engine uses, routed through
   mitahoe_fcntl (port/src/posix_compat.c). */
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/types.h>
#define F_NOCACHE 48
#define F_FULLFSYNC 51
#define F_PUNCHHOLE 99
#define F_BARRIERFSYNC 85
struct fpunchhole {
    unsigned int fp_flags;
    unsigned int reserved;
    off_t fp_offset;
    off_t fp_length;
};
#ifndef MADV_FREE
#define MADV_FREE 8
#endif
#define MADV_FREE_REUSABLE MADV_FREE
#define MADV_FREE_REUSE MADV_NORMAL
#ifdef __cplusplus
extern "C" {
#endif
int mitahoe_fcntl(int fd, int cmd, ...);
#ifdef __cplusplus
}
#endif
#define fcntl mitahoe_fcntl

/* struct stat: Darwin names for the Linux timestamp fields (no birth time on Linux: the change time stands in). */
#include <sys/stat.h>
#include <sys/vfs.h>
#define st_mtimespec st_mtim
#define st_atimespec st_atim
#define st_ctimespec st_ctim
#define st_birthtimespec st_ctim

/* No per-socket SIGPIPE switch on Linux: setsockopt refuses this harmlessly,
   and the JNI glue ignores SIGPIPE for the whole process instead. */
#define SO_NOSIGPIPE 0x7ffe

#endif /* MITAHOE_COMPAT_H */
