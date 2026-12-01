#!/bin/sh
# Fetch and build the patched SPIRV-Tools needed for Mali clip/cull lowering.
set -eu

root=$(git rev-parse --show-toplevel)
tools="$root/../SPIRV-Tools-patched"
toolchain=${ANDROID_TOOLCHAIN:-/tmp/opencode/android-toolchain.cmake}

if [ ! -d "$tools/.git" ]; then
   git clone https://github.com/leegao/SPIRV-Tools.git "$tools"
fi

cmake -B "$tools/build-android" -G Ninja \
   -DCMAKE_TOOLCHAIN_FILE="$toolchain" \
   -DSPIRV_SKIP_TESTS=ON \
   -DCMAKE_BUILD_TYPE=Release
cmake --build "$tools/build-android" -j4 \
   --target SPIRV-Tools SPIRV-Tools-opt SPIRV-Tools-link SPIRV-Tools-diff

mkdir -p "$root/src/vulkan/dxvm/lib"
rm -f "$root/src/vulkan/dxvm/lib"/libSPIRV-Tools*.a
cp "$tools/build-android/source/libSPIRV-Tools.a" \
   "$tools/build-android/source/opt/libSPIRV-Tools-opt.a" \
   "$tools/build-android/source/link/libSPIRV-Tools-link.a" \
   "$tools/build-android/source/diff/libSPIRV-Tools-diff.a" \
   "$root/src/vulkan/dxvm/lib/"

mkdir -p "$root/src/vulkan/dxvm/include/spirv-tools"
rm -rf "$root/src/vulkan/dxvm/include/spirv-tools/spirv-tools"
cp -r "$tools/include/spirv-tools/spirv-tools" \
   "$root/src/vulkan/dxvm/include/spirv-tools/"
