#!/usr/bin/env bash
# Mesa Turnip (Vulkan for Adreno 6xx/7xx) as a plain, headless ICD for Android arm64.
#
# Built with no window-system platform: the driver then needs only libc, libm, libdl, liblog and libz,
# all public to apps, instead of the HAL's libcutils/libhardware that an app may not load. MiTahoe's
# guest GPU engine renders off-screen and the screen is presented through Android's own Vulkan loader,
# so Turnip needs no swapchain. KGSL (/dev/kgsl-3d0) is the kernel interface, as Qualcomm's driver uses.
#
# usage: build-turnip-android.sh <mesa-tag> <out-dir>      needs ANDROID_NDK_HOME, meson, ninja, python3 mako/pyyaml
# SPDX-License-Identifier: GPL-2.0-or-later (this script); Mesa is MIT.
set -euo pipefail
TAG=$1
OUT=$(realpath -m "$2")
API=29
TC=$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin
WORK=${WORK:-$PWD/turnip-build}
mkdir -p "$WORK" "$OUT"
cd "$WORK"
[ -d mesa ] || git clone --depth 1 --branch "$TAG" https://gitlab.freedesktop.org/mesa/mesa.git mesa
# Mesa's Android tracing includes <cutils/trace.h> (libcutils, not loadable by apps): tracing off, as no-ops.
mkdir -p stub-include/cutils
cat > stub-include/cutils/trace.h <<'STUB'
/* MiTahoe: Android systrace hooks as no-ops (no libcutils). */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#define ATRACE_TAG_GRAPHICS (1 << 1)
#define ATRACE_TAG_ALWAYS 1
static inline void atrace_init(void) {}
static inline void atrace_setup(void) {}
static inline uint64_t atrace_get_enabled_tags(void) { return 0; }
static inline void atrace_set_tracing_enabled(bool enabled) { (void)enabled; }
static inline bool atrace_is_tag_enabled(uint64_t tag) { (void)tag; return false; }
static inline void atrace_begin_body(const char *name) { (void)name; }
static inline void atrace_end_body(void) {}
static inline void atrace_begin(uint64_t tag, const char *name) { (void)tag; (void)name; }
static inline void atrace_end(uint64_t tag) { (void)tag; }
static inline void atrace_async_begin(uint64_t tag, const char *name, int32_t cookie) { (void)tag; (void)name; (void)cookie; }
static inline void atrace_async_end(uint64_t tag, const char *name, int32_t cookie) { (void)tag; (void)name; (void)cookie; }
static inline void atrace_int(uint64_t tag, const char *name, int32_t value) { (void)tag; (void)name; (void)value; }
static inline void atrace_int64(uint64_t tag, const char *name, int64_t value) { (void)tag; (void)name; (void)value; }
#define ATRACE_ENABLED() false
#define ATRACE_BEGIN(name) ((void)0)
#define ATRACE_END() ((void)0)
#define ATRACE_INT(name, value) ((void)0)
STUB
# <log/log.h> is AOSP's: the NDK's <android/log.h> plus the ALOG macros Mesa uses.
mkdir -p stub-include/log
cat > stub-include/log/log.h <<'STUB'
/* MiTahoe: AOSP's log macros over the NDK's liblog. */
#pragma once
#include <android/log.h>
#ifndef LOG_TAG
#define LOG_TAG NULL
#endif
#define LOG_PRI(prio, tag, ...) __android_log_print(prio, tag, __VA_ARGS__)
#define ALOGV(...) ((void)0)
#define ALOGD(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)
#define ALOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define ALOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define ALOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define ALOGW_IF(c, ...) ((c) ? (void)ALOGW(__VA_ARGS__) : (void)0)
#define ALOGE_IF(c, ...) ((c) ? (void)ALOGE(__VA_ARGS__) : (void)0)
#define LOG_ALWAYS_FATAL(...) __android_log_assert(NULL, LOG_TAG, __VA_ARGS__)
#define LOG_ALWAYS_FATAL_IF(c, ...) ((c) ? __android_log_assert(#c, LOG_TAG, __VA_ARGS__) : (void)0)
#define LOG_FATAL_IF(c, ...) LOG_ALWAYS_FATAL_IF(c, __VA_ARGS__)
#define ALOG_ASSERT(c, ...) ((void)0)
STUB
# <cutils/properties.h>: property_get over the NDK's public __system_property_get (libc), so Mesa's
# debug.mesa.* / vendor options read on Android work as they do with libcutils.
cat > stub-include/cutils/properties.h <<'STUB'
/* MiTahoe: property_get without libcutils. */
#pragma once
#include <string.h>
#include <sys/system_properties.h>
#define PROPERTY_KEY_MAX PROP_NAME_MAX
#define PROPERTY_VALUE_MAX PROP_VALUE_MAX
static inline int property_get(const char *key, char *value, const char *default_value) {
    int len = __system_property_get(key, value);
    if (len > 0) return len;
    if (default_value) {
        len = (int)strlen(default_value);
        if (len >= PROPERTY_VALUE_MAX) len = PROPERTY_VALUE_MAX - 1;
        memcpy(value, default_value, (size_t)len);
    } else len = 0;
    value[len] = '\0';
    return len;
}
STUB
STUB_INC=$PWD/stub-include
# What the driver calls outside the NDK. sync_wait/sync_merge: the kernel's sync_file interface directly (AOSP's
# libsync is not public to apps). Android native buffers / gralloc: only for window-system images, which this
# headless build never makes, so they report "not supported".
cat > turnip-stubs.c <<'STUB'
/* MiTahoe: Turnip's non-NDK dependencies for an app-loadable, headless driver. SPDX-License-Identifier: MIT */
#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <linux/sync_file.h>

__attribute__((visibility("hidden"))) int sync_wait(int fd, int timeout) {
    struct pollfd p = {.fd = fd, .events = POLLIN};
    int r;
    do r = poll(&p, 1, timeout);
    while (r < 0 && (errno == EINTR || errno == EAGAIN));
    if (r == 0) { errno = ETIME; return -1; }
    if (r > 0 && (p.revents & (POLLERR | POLLNVAL))) { errno = EINVAL; return -1; }
    return r > 0 ? 0 : -1;
}

__attribute__((visibility("hidden"))) int sync_merge(const char *name, int fd1, int fd2) {
    struct sync_merge_data d;
    memset(&d, 0, sizeof d);
    strncpy(d.name, name ? name : "mitahoe", sizeof d.name - 1);
    d.fd2 = fd2;
    if (ioctl(fd1, SYNC_IOC_MERGE, &d) < 0) return -1;
    return d.fence;
}

#define VK_ERROR_FEATURE_NOT_PRESENT (-8)
__attribute__((visibility("hidden"))) int vk_android_import_anb(void *a, const void *b, const void *c, void *d) {
    (void)a, (void)b, (void)c, (void)d;
    return VK_ERROR_FEATURE_NOT_PRESENT;
}
__attribute__((visibility("hidden"))) int vk_android_get_anb_layout(const void *a, void *b, void *c, int d) {
    (void)a, (void)b, (void)c, (void)d;
    return VK_ERROR_FEATURE_NOT_PRESENT;
}
__attribute__((visibility("hidden"))) void *vk_android_get_ugralloc(void) { return NULL; }
__attribute__((visibility("hidden"))) const void *AHardwareBuffer_getNativeHandle(const void *buffer) { (void)buffer; return NULL; }
STUB
"$TC/aarch64-linux-android$API-clang" -O2 -fPIC -Wall -c turnip-stubs.c -o turnip-stubs.o
"$TC/llvm-ar" rcs libturnip-stubs.a turnip-stubs.o
STUB_LIB=$PWD/libturnip-stubs.a
cat > cross-android-aarch64 <<CROSS
[binaries]
c = ['$TC/aarch64-linux-android$API-clang']
cpp = ['$TC/aarch64-linux-android$API-clang++']
c_ld = 'lld'
cpp_ld = 'lld'
ar = '$TC/llvm-ar'
strip = '$TC/llvm-strip'
pkg-config = '/bin/false'

[built-in options]
# Ours first (no-op trace, property_get, log over the NDK), then Mesa's own copies of the other AOSP headers
# (native_handle.h, hardware/*). A function those declare that nothing implements fails the link below.
c_args = ['-I$STUB_INC', '-I$WORK/mesa/include/android_stub']
cpp_args = ['-I$STUB_INC', '-I$WORK/mesa/include/android_stub']
# Every symbol resolved at link time (a missing one fails here, not at dlopen on the tablet); the C++
# runtime inside the driver, so it needs no libc++_shared.so.
c_link_args = ['-Wl,--no-undefined', '$STUB_LIB', '-llog']
cpp_link_args = ['-Wl,--no-undefined', '-static-libstdc++', '$STUB_LIB', '-llog']

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
CROSS
cd mesa
meson setup ../build --cross-file ../cross-android-aarch64 \
  -Dbuildtype=release -Db_ndebug=true -Dstrip=true \
  -Dplatforms= -Dgallium-drivers= -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl \
  -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dgles1=disabled -Dgles2=disabled -Dopengl=false \
  -Dllvm=disabled -Dzstd=disabled -Dexpat=disabled -Dvalgrind=disabled -Dlibunwind=disabled \
  -Dvulkan-beta=true -Dbuild-tests=false --wrap-mode=default
ninja -C ../build src/freedreno/vulkan/libvulkan_freedreno.so
SO=../build/src/freedreno/vulkan/libvulkan_freedreno.so
cp "$SO" "$OUT/libvulkan_freedreno.so"
"$TC/llvm-readelf" -d "$OUT/libvulkan_freedreno.so" | grep NEEDED
# Only libraries every app may load.
if "$TC/llvm-readelf" -d "$OUT/libvulkan_freedreno.so" | grep NEEDED | grep -vE "\[(libc|libm|libdl|liblog|libz|libsync)\.so\]"; then
  echo "Turnip needs a library apps cannot load" >&2; exit 1
fi
"$TC/llvm-nm" -D --defined-only "$OUT/libvulkan_freedreno.so" | grep -E " (vk_icdGetInstanceProcAddr|vk_icdNegotiateLoaderICDInterfaceVersion)$"
echo "$TAG" > "$OUT/turnip-version.txt"
