#!/bin/sh
# Cross-compile check for aarch64-linux-android29 against bionic headers (no NDK available in this sandbox).
exec clang --target=aarch64-linux-android29 -nostdinc -isystem /usr/lib/llvm-18/lib/clang/18/include -isystem /home/claude/sdk/bionic/libc/include -isystem /home/claude/sdk/bionic/libc/kernel/uapi -isystem /home/claude/sdk/bionic/libc/kernel/uapi/asm-arm64 -isystem /home/claude/sdk/bionic/libc/kernel/android/uapi -isystem /home/claude/sdk/extra -fPIC "$@"
