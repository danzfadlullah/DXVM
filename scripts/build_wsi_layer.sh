#!/usr/bin/env bash
# Build the inert VK_LAYER_DXVM_WSI helper shipped in the release package.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${DXVM_LAYER_OUT:-$ROOT/build-wsi/libdxvm_wsi_layer.so}"
CC="${DXVM_CC:-clang-18}"
TARGET="${DXVM_TARGET:-aarch64-linux-android33}"
SYSROOT="${DXVM_SYSROOT:-/tmp/opencode/android-sysroot/sysroot}"
RESOURCE_DIR="${DXVM_RESOURCE_DIR:-/tmp/opencode/android-clang-resource}"

mkdir -p "$(dirname "$OUT")"
"$CC" --target="$TARGET" --sysroot="$SYSROOT" -resource-dir="$RESOURCE_DIR" \
  -shared -fPIC -fuse-ld=lld-18 -rtlib=compiler-rt -unwindlib=none \
  -Wl,-soname,libdxvm_wsi_layer.so -o "$OUT" \
  "$ROOT/src/wsi-layer/dxvm_wsi_layer.c"
echo "$OUT"
