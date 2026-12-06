#!/bin/sh
# Cross-compile check for aarch64-linux-android29 against bionic headers (no NDK available in this sandbox).
exec clang --target=aarch64-linux-android29 -nostdinc -isystem /usr/lib/llvm-18/lib/clang/18/include -isystem ${SDK:-$HOME/sdk}/bionic/libc/include -isystem ${SDK:-$HOME/sdk}/bionic/libc/kernel/uapi -isystem ${SDK:-$HOME/sdk}/bionic/libc/kernel/uapi/asm-arm64 -isystem ${SDK:-$HOME/sdk}/bionic/libc/kernel/android/uapi -isystem ${SDK:-$HOME/sdk}/extra -fPIC "$@"
