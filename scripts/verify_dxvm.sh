#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SO="${DXVM_SO:-$ROOT/build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so}"
PKG="${DXVM_ASSET:-$ROOT/dxvm-v0.1.tzst}"

echo '== ELF =='
readelf -h "$SO" | grep -E 'Class|Machine'
echo '== DT_NEEDED =='
readelf -d "$SO" | grep NEEDED
echo '== ICD export =='
nm -D --defined-only "$SO" | grep -E ' vk_icdGetInstanceProcAddr$' || true
echo '== glibc check =='
if readelf -d "$SO" | grep -q 'libc\.so\.6\|libstdc++'; then
  echo 'ERROR: glibc-linked'
  exit 1
else
  echo 'OK: no glibc/libstdc++ dependency'
fi
echo '== package =='
tar --zstd -tvf "$PKG"
echo '== manifest =='
tar --zstd -xOf "$PKG" usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
