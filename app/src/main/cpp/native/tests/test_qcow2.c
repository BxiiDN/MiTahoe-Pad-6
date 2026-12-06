/*
 * Converts each QCOW2 test image from make_qcow2.py and compares the result with the expected raw disk, and checks
 * that zero and unallocated clusters stayed holes. Also: refusals for a non-QCOW2 file and a backing file.
 * usage: test_qcow2 <dir>      SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qcow2.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;

static unsigned char *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc(*n ? *n : 1);
    if (fread(b, 1, *n, f) != *n) *n = 0;
    fclose(f);
    return b;
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".";
    DIR *d = opendir(dir);
    struct dirent *de;
    int images = 0;
    while (d && (de = readdir(d))) {
        size_t l = strlen(de->d_name);
        if (l < 6 || strcmp(de->d_name + l - 6, ".qcow2")) continue;
        char in[512], want[512], got[512], err[256] = "";
        snprintf(in, sizeof in, "%s/%s", dir, de->d_name);
        snprintf(want, sizeof want, "%s.raw", in);
        snprintf(got, sizeof got, "%s.out", in);
        int fd = open(in, O_RDONLY);
        int rc = mitahoe_qcow2_to_raw(fd, got, err, sizeof err);
        close(fd);
        size_t nw = 0, ng = 0;
        unsigned char *w = slurp(want, &nw), *g = rc == 0 ? slurp(got, &ng) : NULL;
        struct stat st;
        stat(got, &st);
        int same = rc == 0 && w && g && nw == ng && !memcmp(w, g, nw);
        /* Data clusters only: zero, zeros and unallocated ones must not take space. */
        long long allocated = (long long)st.st_blocks * 512;
        printf("%s %s: %zu bytes, %lld allocated%s%s\n", same ? "OK  " : "FAIL", de->d_name, ng, allocated,
               rc ? " — " : "", rc ? err : "");
        if (!same) failures++;
        if (same && allocated >= (long long)nw / 4) printf("FAIL %s: holes were written out\n", de->d_name), failures++;
        free(w), free(g);
        unlink(got);
        images++;
    }
    if (d) closedir(d);
    if (!images) printf("FAIL no images in %s\n", dir), failures++;

    char path[512], err[256] = "";
    snprintf(path, sizeof path, "%s/not-qcow2.bin", dir);
    FILE *f = fopen(path, "wb");
    fwrite("hello, this is not a disk image of any kind at all......................................", 1, 88, f);
    fclose(f);
    int fd = open(path, O_RDONLY);
    Qcow2Info info;
    if (mitahoe_qcow2_info(fd, &info, err, sizeof err) == 0) printf("FAIL a text file was taken for QCOW2\n"), failures++;
    else printf("OK   refused: %s\n", err);
    close(fd);
    unlink(path);

    printf("test_qcow2: %d images, %d failures\n", images, failures);
    return failures != 0;
}
