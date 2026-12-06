#!/usr/bin/env bash
# libslirp (user-mode NAT, as QEMU uses) and the part of GLib it needs, as static libraries for Android arm64.
#
# Only GLib's core library is built (libglib-2.0.a, plus PCRE2 which it may pull in): no GIO, no GObject.
# libslirp is configured against a pkg-config file written for that build tree, so nothing is installed.
# Output: <out>/include/{libslirp.h,libslirp-version.h,glib headers}, <out>/lib/{libslirp.a,libglib-2.0.a,libpcre2-8.a}
#
# usage: build-slirp-android.sh <glib-tag> <libslirp-tag> <out-dir>     needs ANDROID_NDK_HOME, meson, ninja, pkg-config
# SPDX-License-Identifier: GPL-2.0-or-later (this script); libslirp is BSD-3-Clause, GLib LGPL-2.1-or-later.
set -euo pipefail
GLIB_TAG=$1
SLIRP_TAG=$2
OUT=$(realpath -m "$3")
API=29
TC=$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin
WORK=${WORK:-$PWD/slirp-build}
mkdir -p "$WORK" "$OUT/lib" "$OUT/include"
cd "$WORK"
[ -d glib ] || git clone --depth 1 --branch "$GLIB_TAG" https://gitlab.gnome.org/GNOME/glib.git glib
[ -d libslirp ] || git clone --depth 1 --branch "$SLIRP_TAG" https://gitlab.freedesktop.org/slirp/libslirp.git libslirp

cat > cross-android-aarch64 <<CROSS
[binaries]
c = ['$TC/aarch64-linux-android$API-clang']
cpp = ['$TC/aarch64-linux-android$API-clang++']
ar = '$TC/llvm-ar'
strip = '$TC/llvm-strip'
pkg-config = 'pkg-config'

[built-in options]
c_args = ['-fPIC']
cpp_args = ['-fPIC']

[properties]
needs_exe_wrapper = true

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
CROSS

# ---- GLib: libglib-2.0.a only ----
# Its own dependencies come from meson wraps (PCRE2 for GLib; zlib and libffi only so GIO/GObject configure).
export PKG_CONFIG_LIBDIR=$WORK/nonexistent
(cd glib && meson setup ../build-glib --cross-file ../cross-android-aarch64 \
  -Dbuildtype=release -Ddefault_library=static -Dtests=false -Dinstalled_tests=false \
  -Dintrospection=disabled -Dnls=disabled -Dselinux=disabled -Dxattr=false -Dlibmount=disabled \
  -Dlibelf=disabled -Dsysprof=disabled -Ddocumentation=false -Dman-pages=disabled -Ddtrace=disabled \
  -Dsystemtap=disabled -Dglib_debug=disabled -Dglib_assert=false -Dglib_checks=false \
  --wrap-mode=default --force-fallback-for=pcre2,zlib,libffi)
ninja -C build-glib glib/libglib-2.0.a
PCRE=$(cd build-glib && ninja -t targets all | grep -oE '^subprojects/pcre2[^:]*/libpcre2-8\.a' | head -1 || true)
[ -n "$PCRE" ] && ninja -C build-glib "$PCRE"
# GLib's gettext calls go through proxy-libintl (a stub library) when there is no libintl, even with NLS off.
INTL=$(cd build-glib && ninja -t targets all | grep -oE '^subprojects/proxy-libintl[^:]*/libintl\.a' | head -1 || true)
[ -n "$INTL" ] && ninja -C build-glib "$INTL"
GVER=$(grep -oE "version *: *'[0-9.]+'" glib/meson.build | head -1 | grep -oE '[0-9.]+')

# A pkg-config file for that build tree, so libslirp's meson finds it without an install.
mkdir -p "$WORK/pc"
cat > "$WORK/pc/glib-2.0.pc" <<PC
Name: GLib
Description: GLib core (static, build tree)
Version: $GVER
Cflags: -I$WORK/glib -I$WORK/glib/glib -I$WORK/build-glib/glib -I$WORK/build-glib
Libs: $WORK/build-glib/glib/libglib-2.0.a ${PCRE:+$WORK/build-glib/$PCRE} ${INTL:+$WORK/build-glib/$INTL} -llog
PC

# ---- libslirp ----
export PKG_CONFIG_LIBDIR=$WORK/pc
(cd libslirp && meson setup ../build-slirp --cross-file ../cross-android-aarch64 \
  -Dbuildtype=release -Ddefault_library=static)
ninja -C build-slirp libslirp.a

# ---- output ----
cp build-slirp/libslirp.a build-glib/glib/libglib-2.0.a "$OUT/lib/"
[ -n "$PCRE" ] && cp "build-glib/$PCRE" "$OUT/lib/"
[ -n "$INTL" ] && cp "build-glib/$INTL" "$OUT/lib/libintl.a"
cp libslirp/src/libslirp.h "$OUT/include/"
cp "$(find build-slirp -name libslirp-version.h | head -1)" "$OUT/include/"
# GLib's public headers, which libslirp.h includes.
mkdir -p "$OUT/include/glib-2.0"
(cd glib && find glib -name '*.h' -not -path '*/tests/*' -not -path '*/gnulib/*' -not -path '*/libcharset/*' \
   -exec install -D -m 644 {} "$OUT/include/glib-2.0/{}" \;)
cp glib/glib/glib.h "$OUT/include/glib-2.0/" 2>/dev/null || true
cp build-glib/glib/glibconfig.h "$OUT/include/glib-2.0/"
find build-glib/glib -maxdepth 1 -name 'glib*enumtypes.h' -o -maxdepth 1 -name 'gversionmacros.h' | xargs -r cp -t "$OUT/include/glib-2.0/glib/" 2>/dev/null || true
"$TC/llvm-nm" "$OUT/lib/libslirp.a" 2>/dev/null | grep -E " T (slirp_new|slirp_input|slirp_pollfds_fill_socket)$"
echo "glib $GLIB_TAG ($GVER), libslirp $SLIRP_TAG" > "$OUT/slirp-version.txt"
ls -la "$OUT/lib"
