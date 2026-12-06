#!/usr/bin/env bash
# llvm-dis for Android arm64: metal2vulkan reads the guest's Metal shaders (AIR, LLVM bitcode) through it.
# Packaged in the APK as lib/arm64-v8a/libllvmdis.so (a PIE executable; Android extracts it to
# nativeLibraryDir, the one place an app may run a program from) and named by METAL2VULKAN_LLVM_DIS.
#
# usage: build-llvm-dis-android.sh <llvm-tag> <out-dir>      needs ANDROID_NDK_HOME, cmake, ninja
# SPDX-License-Identifier: GPL-2.0-or-later (this script); LLVM is Apache-2.0 WITH LLVM-exception.
set -euo pipefail
TAG=$1
OUT=$(realpath -m "$2")
WORK=${WORK:-$PWD/llvm-build}
mkdir -p "$WORK" "$OUT"
cd "$WORK"
[ -d llvm-project ] || git clone --depth 1 --branch "$TAG" https://github.com/llvm/llvm-project.git
COMMON=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DLLVM_TARGETS_TO_BUILD=AArch64 -DLLVM_ENABLE_PROJECTS=
        -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_DOCS=OFF
        -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_TERMINFO=OFF
        -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_ENABLE_BINDINGS=OFF)
# A tablegen for this machine first.
cmake -S llvm-project/llvm -B native "${COMMON[@]}"
ninja -C native llvm-tblgen
cmake -S llvm-project/llvm -B android "${COMMON[@]}" \
  -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_static \
  -DLLVM_HOST_TRIPLE=aarch64-linux-android -DLLVM_TABLEGEN=$PWD/native/bin/llvm-tblgen \
  -DLLVM_NATIVE_TOOL_DIR=$PWD/native/bin -DLLVM_BUILD_LLVM_DYLIB=OFF -DLLVM_ENABLE_PIC=ON \
  -DCMAKE_EXE_LINKER_FLAGS="-Wl,-z,max-page-size=16384"
ninja -C android llvm-dis
TC=$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin
"$TC/llvm-strip" -o "$OUT/libllvmdis.so" android/bin/llvm-dis
"$TC/llvm-readelf" -h "$OUT/libllvmdis.so" | grep -E "Type:|Machine:"
"$TC/llvm-readelf" -d "$OUT/libllvmdis.so" | grep NEEDED
echo "$TAG" > "$OUT/llvm-dis-version.txt"
