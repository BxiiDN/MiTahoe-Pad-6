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
STUB_INC=$PWD/stub-include
cat > cross-android-aarch64 <<CROSS
[binaries]
c = ['$TC/aarch64-linux-android$API-clang']
cpp = ['$TC/aarch64-linux-android$API-clang++', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-static-libstdc++']
c_ld = 'lld'
cpp_ld = 'lld'
ar = '$TC/llvm-ar'
strip = '$TC/llvm-strip'
pkg-config = '/bin/false'

[built-in options]
c_args = ['-I$STUB_INC']
cpp_args = ['-I$STUB_INC']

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
