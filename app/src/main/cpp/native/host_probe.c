/*
 * MiTahoe: what this Android device offers a virtual Mac. Everything here is
 * measured on the device, never assumed from its model name.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "mitahoe_native.h"
#include "mitahoe_hostemu.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/ioctl.h>
#include <sys/system_properties.h>
#include <sys/utsname.h>
#include <unistd.h>

int mitahoe_jit_ctr_idc(void);
int mitahoe_jit_ctr_dic(void);

typedef struct { char *s; size_t n, cap; } Buf;
static void bf(Buf *b, const char *fmt, ...) {
    for (;;) {
        va_list ap;
        va_start(ap, fmt);
        int k = b->s ? vsnprintf(b->s + b->n, b->cap - b->n, fmt, ap) : -1;
        va_end(ap);
        if (k >= 0 && (size_t)k < b->cap - b->n) { b->n += (size_t)k; return; }
        size_t want = b->cap ? b->cap * 2 : 8192;
        char *t = realloc(b->s, want);
        if (!t) return;
        b->s = t, b->cap = want;
    }
}
static void bq(Buf *b, const char *t) {
    bf(b, "\"");
    for (; t && *t; t++) {
        unsigned char c = (unsigned char)*t;
        if (c == '"' || c == '\\') bf(b, "\\%c", c);
        else if (c < 0x20) bf(b, " ");
        else bf(b, "%c", c);
    }
    bf(b, "\"");
}

static void prop(Buf *b, const char *key, const char *name) {
    char v[PROP_VALUE_MAX] = {0};
    __system_property_get(name, v);
    bf(b, ",\"%s\":", key);
    bq(b, v);
}

/* KVM's ioctls (linux/kvm.h): KVM_GET_API_VERSION = _IO(0xAE, 0), KVM_CHECK_EXTENSION = _IO(0xAE, 3). */
#define KVM_GET_API_VERSION_ 0xAE00
#define KVM_CHECK_EXTENSION_ 0xAE03
#define KVM_CAP_ARM_VM_IPA_SIZE_ 165

char *mitahoe_host_probe_json(void) {
    Buf b = {0};
    struct utsname u;
    uname(&u);
    bf(&b, "{\"kernel\":");
    bq(&b, u.release);
    prop(&b, "android_sdk", "ro.build.version.sdk");
    prop(&b, "android_release", "ro.build.version.release");
    prop(&b, "device", "ro.product.device");
    prop(&b, "model", "ro.product.model");
    prop(&b, "soc", "ro.soc.model");
    prop(&b, "hyperos", "ro.mi.os.version.name");
    bf(&b, ",\"page_size\":%ld", sysconf(_SC_PAGESIZE));
    bf(&b, ",\"cpus\":%ld", sysconf(_SC_NPROCESSORS_CONF));
    unsigned long h1 = getauxval(AT_HWCAP), h2 = getauxval(AT_HWCAP2);
    bf(&b, ",\"hwcap\":\"0x%lx\",\"hwcap2\":\"0x%lx\"", h1, h2);
    uint64_t frq = 0;
#if defined(__aarch64__)
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frq));
#endif
    bf(&b, ",\"cntfrq_hz\":%llu,\"guest_counter_hz\":24000000", (unsigned long long)frq);
    bf(&b, ",\"ctr_el0_idc\":%d,\"ctr_el0_dic\":%d", mitahoe_jit_ctr_idc(), mitahoe_jit_ctr_dic());
    /* The cores, as the kernel lists them: implementer and part (0xd0d Cortex-A77, 0xd05 Cortex-A55, ...). */
    FILE *f = fopen("/proc/cpuinfo", "r");
    bf(&b, ",\"cores\":[");
    int first = 1;
    char line[1024], features[1024] = "";
    if (f) {
        while (fgets(line, sizeof line, f)) {
            unsigned part;
            if (sscanf(line, "CPU part : %x", &part) == 1 || sscanf(line, "CPU part\t: %x", &part) == 1) {
                bf(&b, "%s\"0x%03x\"", first ? "" : ",", part);
                first = 0;
            }
            if (!features[0] && !strncmp(line, "Features", 8)) {
                char *c = strchr(line, ':');
                if (c) {
                    snprintf(features, sizeof features, "%s", c + 2);
                    features[strcspn(features, "\n")] = 0;
                }
            }
        }
        fclose(f);
    }
    bf(&b, "],\"features\":");
    bq(&b, features);
    /* What the guest is told it has but this host lacks (each runs in an emulation helper). */
    uint32_t miss = mitahoe_hostemu_missing();
    bf(&b, ",\"apple_features_emulated\":[");
    first = 1;
    for (int i = 0; i < MITAHOE_FEAT_COUNT; i++)
        if (miss & (1u << i)) bf(&b, "%s\"%s\"", first ? "" : ",", mitahoe_hostemu_feature_name(i)), first = 0;
    bf(&b, "]");
    /* KVM: present and usable by this app? (Snapdragon 870 runs Android under Qualcomm's hypervisor: normally not.) */
    int kfd = open("/dev/kvm", O_RDWR | O_CLOEXEC);
    int kerr = kfd < 0 ? errno : 0;
    bf(&b, ",\"kvm\":{\"exists\":%s,\"usable\":%s", access("/dev/kvm", F_OK) == 0 ? "true" : "false", kfd >= 0 ? "true" : "false");
    if (kfd >= 0) {
        int api = ioctl(kfd, KVM_GET_API_VERSION_, 0);
        int ipa = ioctl(kfd, KVM_CHECK_EXTENSION_, KVM_CAP_ARM_VM_IPA_SIZE_);
        bf(&b, ",\"api_version\":%d,\"max_ipa_bits\":%d", api, ipa);
        close(kfd);
    } else {
        bf(&b, ",\"error\":");
        bq(&b, strerror(kerr));
    }
    bf(&b, "}");
    bf(&b, ",\"kgsl\":%s", access("/dev/kgsl-3d0", R_OK | W_OK) == 0 ? "true" : "false");
    /* Memory */
    unsigned long long total = 0, avail = 0;
    f = fopen("/proc/meminfo", "r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            sscanf(line, "MemTotal: %llu kB", &total);
            sscanf(line, "MemAvailable: %llu kB", &avail);
        }
        fclose(f);
    }
    bf(&b, ",\"mem_total_mb\":%llu,\"mem_available_mb\":%llu", total / 1024, avail / 1024);
    /* Temperatures: every thermal zone the app may read. */
    bf(&b, ",\"thermal\":[");
    first = 1;
    DIR *d = opendir("/sys/class/thermal");
    struct dirent *e;
    int zones = 0;
    while (d && (e = readdir(d)) && zones < 64) {
        if (strncmp(e->d_name, "thermal_zone", 12)) continue;
        char p[256], type[64] = "", temp[32] = "";
        snprintf(p, sizeof p, "/sys/class/thermal/%s/type", e->d_name);
        FILE *t = fopen(p, "r");
        if (t) { if (fgets(type, sizeof type, t)) type[strcspn(type, "\n")] = 0; fclose(t); }
        snprintf(p, sizeof p, "/sys/class/thermal/%s/temp", e->d_name);
        t = fopen(p, "r");
        if (t) { if (fgets(temp, sizeof temp, t)) temp[strcspn(temp, "\n")] = 0; fclose(t); }
        if (!type[0] || !temp[0]) continue;
        bf(&b, "%s{\"zone\":", first ? "" : ",");
        bq(&b, type);
        bf(&b, ",\"milli_c\":%ld}", atol(temp));
        first = 0;
        zones++;
    }
    if (d) closedir(d);
    bf(&b, "]}");
    return b.s;
}
