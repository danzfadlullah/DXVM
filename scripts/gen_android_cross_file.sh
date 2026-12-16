#!/usr/bin/env bash
# Render the Android aarch64 Meson cross-file from its template.
#
# Usage: scripts/gen_android_cross_file.sh [output-path]
#
# The output path defaults to build-android-cross.txt (gitignored). Every
# input comes from the environment, so the same generator serves the local
# recipe and CI:
#
#   DXVM_CC                 C compiler            (default clang-18)
#   DXVM_CXX                C++ compiler          (default clang++-18)
#   DXVM_AR                 archiver              (default llvm-ar-18)
#   DXVM_STRIP              strip                 (default llvm-strip-18)
#   DXVM_TARGET             clang target triple   (default aarch64-linux-android33)
#   DXVM_SYSROOT            NDK sysroot           (default /tmp/opencode/android-sysroot/sysroot)
#   DXVM_RESOURCE_DIR       clang resource dir    (default /tmp/opencode/android-clang-resource)
#   DXVM_PKG_CONFIG_DIR     sysroot pkgconfig dir (default <sysroot>/usr/lib/<triple>/pkgconfig)
#   DXVM_X11_PC_DIR         optional X11/XCB/libdrm/zlib .pc dir; omit or set
#                           to "" for a build without the x11 platform
#   DXVM_FUSE_LD            -fuse-ld= value      (default lld-18)
#   DXVM_UNRESOLVED_IGNORE_ALL
#                           1 (default) adds -Wl,--unresolved-symbols=ignore-all
#                           to the link flags; set 0 while Meson configures,
#                           otherwise its link tests pass for symbols Android
#                           does not have (docs/build.md, verified recipe)
#   DXVM_CCACHE             1 wraps both compilers with 'ccache'
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TEMPLATE="$ROOT/scripts/meson-android-aarch64.txt.in"
OUT="${1:-build-android-cross.txt}"

CC="${DXVM_CC:-clang-18}"
CXX="${DXVM_CXX:-clang++-18}"
AR="${DXVM_AR:-llvm-ar-18}"
STRIP="${DXVM_STRIP:-llvm-strip-18}"
TARGET="${DXVM_TARGET:-aarch64-linux-android33}"
SYSROOT="${DXVM_SYSROOT:-/tmp/opencode/android-sysroot/sysroot}"
RESOURCE_DIR="${DXVM_RESOURCE_DIR:-/tmp/opencode/android-clang-resource}"
FUSE_LD="${DXVM_FUSE_LD:-lld-18}"
UNRESOLVED_IGNORE_ALL="${DXVM_UNRESOLVED_IGNORE_ALL:-1}"
CCACHE="${DXVM_CCACHE:-0}"

# <sysroot>/usr/lib/aarch64-linux-android/pkgconfig: drop the API level
# (the trailing digits) from the clang target triple.
target_triple="$(printf '%s' "$TARGET" | sed 's/[0-9]*$//')"
PKG_CONFIG_DIR="${DXVM_PKG_CONFIG_DIR:-$SYSROOT/usr/lib/$target_triple/pkgconfig}"
X11_PC_DIR="${DXVM_X11_PC_DIR-/tmp/opencode/x11-pc}"

if [ ! -f "$TEMPLATE" ]; then
  echo "missing template $TEMPLATE" >&2
  exit 1
fi

# The sysroot can only be empty when the caller builds for a non-Android host;
# a wrong path silently produces a cross-file that fails much later in Meson.
if [ ! -d "$SYSROOT" ]; then
  echo "warning: sysroot $SYSROOT does not exist" >&2
fi

cc_entries="'$CC', '--target=$TARGET', '--sysroot=$SYSROOT', '-resource-dir=$RESOURCE_DIR'"
cpp_entries="'$CXX', '--target=$TARGET', '--sysroot=$SYSROOT', '-resource-dir=$RESOURCE_DIR', '-stdlib=libc++'"
if [ "$CCACHE" = "1" ]; then
  cc_entries="'ccache', $cc_entries"
  cpp_entries="'ccache', $cpp_entries"
fi

# Extra header directories for dependencies whose headers are not where the
# compiler looks by default (libdrm keeps xf86drm.h under /usr/include/libdrm).
EXTRA_INCLUDE="${DXVM_EXTRA_INCLUDE:-}"
c_args="'-fPIC'"
cpp_args="'-fPIC', '-stdlib=libc++'"
# A space-separated list of extra header directories, each searched last.
# -idirafter, not -I: a directory that also holds host libc headers must come
# after the sysroot ones, or glibc shadows the Android headers and Meson's own
# preprocessor checks fail. Two directories are typically needed: the one with
# xf86drm.h and the one with the rest of the libdrm headers, which include each
# other by bare name.
for extra_dir in $EXTRA_INCLUDE; do
  [ -n "$extra_dir" ] || continue
  c_args="$c_args, '-idirafter', '$extra_dir'"
  cpp_args="$cpp_args, '-idirafter', '$extra_dir'"
done

c_link_args="'-fuse-ld=$FUSE_LD', '-rtlib=compiler-rt', '-unwindlib=none'"
cpp_link_args="'-fuse-ld=$FUSE_LD', '-rtlib=compiler-rt', '-unwindlib=none', '-stdlib=libc++'"
if [ "$UNRESOLVED_IGNORE_ALL" = "1" ]; then
  c_link_args="$c_link_args, '-Wl,--unresolved-symbols=ignore-all'"
  cpp_link_args="$cpp_link_args, '-Wl,--unresolved-symbols=ignore-all'"
fi

pkg_config_libdir="'$PKG_CONFIG_DIR'"
if [ -n "$X11_PC_DIR" ]; then
  pkg_config_libdir="$pkg_config_libdir, '$X11_PC_DIR'"
fi

sed -e "s|@C_ENTRIES@|$cc_entries|" \
    -e "s|@CPP_ENTRIES@|$cpp_entries|" \
    -e "s|@AR@|$AR|" \
    -e "s|@STRIP@|$STRIP|" \
    -e "s|@C_ARGS@|$c_args|" \
    -e "s|@CPP_ARGS@|$cpp_args|" \
    -e "s|@C_LINK_ARGS@|$c_link_args|" \
    -e "s|@CPP_LINK_ARGS@|$cpp_link_args|" \
    -e "s|@PKG_CONFIG_LIBDIR@|$pkg_config_libdir|" \
    "$TEMPLATE" > "$OUT"

echo "$OUT"