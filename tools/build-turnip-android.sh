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
cat > cross-android-aarch64 <<CROSS
[binaries]
c = ['$TC/aarch64-linux-android$API-clang']
cpp = ['$TC/aarch64-linux-android$API-clang++', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-static-libstdc++']
c_ld = 'lld'
cpp_ld = 'lld'
ar = '$TC/llvm-ar'
strip = '$TC/llvm-strip'
pkg-config = '/bin/false'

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
