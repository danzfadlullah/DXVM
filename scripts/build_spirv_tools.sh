#!/usr/bin/env bash
# Build the static SPIRV-Tools libraries the DXVM wrapper links against.
#
# Usage: scripts/build_spirv_tools.sh <ref> <dest-dir> [extra cmake args...]
#
#   <ref>       tag, branch or commit of the SPIRV-Tools checkout to build
#   <dest-dir>  directory that receives libSPIRV-Tools{,-opt,-link,-diff}.a,
#               normally src/vulkan/dxvm/lib
#
# IMPORTANT: <ref> must provide headers compatible with the vendored copy in
# src/vulkan/dxvm/include/spirv-tools. That copy is generated from a patched
# SPIRV-Tools and declares the Mali passes (RemoveClipCullDist,
# FixMaliSpecConstantComposite, MaliOptimizationBarrier) that upstream
# KhronosGroup/SPIRV-Tools does not ship. Building from upstream therefore
# means the wrapper compiles its "pass SPIR-V through" path; the linker fails
# if -Ddxvm-patched-spirv-tools=true is combined with libraries that lack those
# symbols. Keep the library revision and the vendored headers from the same
# fork and revision.
#
# Environment:
#   DXVM_SPIRV_TOOLS_URL      git remote (default KhronosGroup upstream)
#   DXVM_SPIRV_HEADERS_URL    git remote (default KhronosGroup/SPIRV-Headers)
#   DXVM_SPIRV_TOOLS_WORKDIR  scratch checkout (default $TMPDIR/dxvm-spirv-tools)
#   JOBS                      build parallelism (default: nproc)
#   CMAKE_TOOLCHAIN_FILE      cross-compile toolchain; ANDROID_ABI (default
#                             arm64-v8a) and ANDROID_PLATFORM (default
#                             android-33) are forwarded when it is set
#   CC / CXX                  compilers passed to CMake
#
# The four libraries must match the architecture and C++ runtime of the target
# wrapper: an x86_64 host build of these archives cannot be linked into the
# Android aarch64 ICD.
set -euo pipefail

if [ "$#" -lt 2 ]; then
  echo "usage: $0 <ref> <dest-dir> [extra cmake args...]" >&2
  exit 2
fi

REF="$1"
DEST="$2"
shift 2

URL="${DXVM_SPIRV_TOOLS_URL:-https://github.com/KhronosGroup/SPIRV-Tools}"
HEADERS_URL="${DXVM_SPIRV_HEADERS_URL:-https://github.com/KhronosGroup/SPIRV-Headers}"
WORK="${DXVM_SPIRV_TOOLS_WORKDIR:-${TMPDIR:-/tmp}/dxvm-spirv-tools}"
JOBS="${JOBS:-$(nproc)}"
SRC="$WORK/SPIRV-Tools"
HEADERS="$WORK/SPIRV-Headers"
BUILD="$WORK/build"

# The ref is a tag, branch or commit; a depth-1 fetch of it keeps the checkout
# small without changing what gets built.
rm -rf "$SRC" "$BUILD"
mkdir -p "$SRC"
git -C "$SRC" init --quiet
git -C "$SRC" remote add origin "$URL"
git -C "$SRC" fetch --quiet --depth 1 origin "$REF"
git -C "$SRC" checkout --quiet --detach FETCH_HEAD
echo "SPIRV-Tools: $URL @ $(git -C "$SRC" rev-parse HEAD)"

# SPIRV-Tools needs SPIRV-Headers; read the matching revision from its DEPS
# instead of guessing, so the pair is always consistent.
headers_rev="$(sed -n "s/^ *'spirv_headers_revision': '\([0-9a-f]\{40\}\)'.*/\1/p" "$SRC/DEPS" | head -1)"
if [ -z "$headers_rev" ]; then
  echo "cannot read spirv_headers_revision from $SRC/DEPS" >&2
  exit 1
fi
rm -rf "$HEADERS"
mkdir -p "$HEADERS"
git -C "$HEADERS" init --quiet
git -C "$HEADERS" remote add origin "$HEADERS_URL"
git -C "$HEADERS" fetch --quiet --depth 1 origin "$headers_rev"
git -C "$HEADERS" checkout --quiet --detach FETCH_HEAD

cmake_args=(
  -G Ninja
  -S "$SRC"
  -B "$BUILD"
  -DCMAKE_BUILD_TYPE=Release
  -DSPIRV_TOOLS_BUILD_STATIC=ON
  -DSPIRV_SKIP_TESTS=ON
  -DSPIRV_SKIP_EXECUTABLES=ON
  -DSPIRV_WERROR=OFF
  -DSPIRV-Headers_SOURCE_DIR="$HEADERS"
)
if [ -n "${CMAKE_TOOLCHAIN_FILE:-}" ]; then
  cmake_args+=(
    -DCMAKE_TOOLCHAIN_FILE="$CMAKE_TOOLCHAIN_FILE"
    -DANDROID_ABI="${ANDROID_ABI:-arm64-v8a}"
    -DANDROID_PLATFORM="${ANDROID_PLATFORM:-android-33}"
  )
fi
if [ -n "${CC:-}" ]; then cmake_args+=(-DCMAKE_C_COMPILER="$CC"); fi
if [ -n "${CXX:-}" ]; then cmake_args+=(-DCMAKE_CXX_COMPILER="$CXX"); fi

cmake "${cmake_args[@]}" "$@"
# Only the four archives the DXVM meson file needs. The core library's CMake
# target is SPIRV-Tools-static; SPIRV-Tools is the shared-object variant.
cmake --build "$BUILD" --parallel "$JOBS" --target \
  SPIRV-Tools-static SPIRV-Tools-opt SPIRV-Tools-link SPIRV-Tools-diff

mkdir -p "$DEST"
missing=0
for name in SPIRV-Tools SPIRV-Tools-opt SPIRV-Tools-link SPIRV-Tools-diff; do
  lib="$(find "$BUILD" -name "lib$name.a" -type f -print -quit)"
  if [ -z "$lib" ]; then
    echo "missing lib$name.a in $BUILD" >&2
    missing=1
    continue
  fi
  cp "$lib" "$DEST/lib$name.a"
  echo "installed $DEST/lib$name.a ($(stat -c %s "$lib") bytes)"
done
if [ "$missing" -ne 0 ]; then
  exit 1
fi