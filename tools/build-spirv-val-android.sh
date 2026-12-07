#!/usr/bin/env bash
# spirv-val for Android arm64: pvg-vulkan validates every SPIR-V module before a driver sees it (an invalid
# module is undefined behaviour inside the driver). Packaged as lib/arm64-v8a/libspirvval.so (a PIE executable,
# run from nativeLibraryDir) and named by METAL2VULKAN_SPIRV_VAL.
# usage: build-spirv-val-android.sh <sdk-tag> <out-dir>     needs ANDROID_NDK_HOME, cmake, ninja, python3
# SPDX-License-Identifier: GPL-2.0-or-later (this script); SPIRV-Tools and SPIRV-Headers are Apache-2.0 / MIT.
set -euo pipefail
TAG=$1
OUT=$(realpath -m "$2")
WORK=${WORK:-$PWD/spirv-build}
mkdir -p "$WORK" "$OUT"
cd "$WORK"
[ -d SPIRV-Tools ] || git clone --depth 1 --branch "$TAG" https://github.com/KhronosGroup/SPIRV-Tools.git
[ -d SPIRV-Tools/external/spirv-headers ] || git clone --depth 1 --branch "$TAG" https://github.com/KhronosGroup/SPIRV-Headers.git SPIRV-Tools/external/spirv-headers
cmake -S SPIRV-Tools -B android -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_static \
  -DSPIRV_SKIP_TESTS=ON -DSPIRV_SKIP_EXECUTABLES=OFF -DSPIRV_WERROR=OFF -DSPIRV_TOOLS_BUILD_STATIC=ON \
  -DCMAKE_EXE_LINKER_FLAGS="-Wl,-z,max-page-size=16384"
# SPIRV-Tools does not add its executables when cross-compiling for Android: build the library, then the
# validator's own sources against it.
ninja -C android SPIRV-Tools-static
TC=$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin
ST=SPIRV-Tools
SRCS=$(ls $ST/tools/val/*.cpp $ST/tools/io.cpp $ST/tools/util/*.cpp 2>/dev/null)
"$TC/aarch64-linux-android29-clang++" -std=c++17 -O2 -fPIE -pie -static-libstdc++ \
  -I$ST -I$ST/include -Iandroid -Iandroid/include -I$ST/external/spirv-headers/include \
  $SRCS "$(find android -name libSPIRV-Tools.a | head -1)" -o android-spirv-val -Wl,-z,max-page-size=16384
"$TC/llvm-strip" -o "$OUT/libspirvval.so" android-spirv-val
"$TC/llvm-readelf" -h "$OUT/libspirvval.so" | grep -E "Type:|Machine:"
"$TC/llvm-readelf" -d "$OUT/libspirvval.so" | grep NEEDED
echo "$TAG" > "$OUT/spirv-val-version.txt"
