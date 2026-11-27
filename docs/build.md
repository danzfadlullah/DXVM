# Build from source

[Bahasa Indonesia](build.id.md)

DXVM is a Mesa ICD module. This repository does not vendor Mesa; it contains the
module, tests, scripts and the small Meson patches used for the tested build.

## Prerequisites

- Mesa checkout at the revision in `patches/mesa-revision.txt`
- Python 3, Meson, Ninja
- Clang/LLD 18 for the Android cross-build
- Android NDK r27c sysroot + libc++ headers/static libraries
- Static SPIRV-Tools libraries (`opt`, `link`, `diff`, core)
- Helper libraries from the original wrapper for packaging:
  `libadrenotools.so`, `libfile_redirect_hook.so`, `libhook_impl.so`,
  `libmain_hook.so`, `libgsl_alloc_hook.so`, `libc++_shared.so`

## Prepare Mesa

```sh
cp -a src/vulkan/dxvm /path/to/mesa/src/vulkan/dxvm
cd /path/to/mesa
git apply /path/to/DXVM/patches/meson.build.patch
git apply /path/to/DXVM/patches/meson.options.patch
git apply /path/to/DXVM/patches/src-vulkan-meson.build.patch
```

The patches add the `dxvm` Vulkan driver option and wire the module into the
build. Apply them to the Mesa revision recorded in
`patches/mesa-revision.txt`.

## Host smoke build

```sh
meson setup build-dxvm \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms= -Dllvm=false
ninja -C build-dxvm
python3 tests/dxvm/test_dxvm_entrypoints.py \
  build-dxvm/src/vulkan/dxvm/libvulkan_wrapper.so
```

## Android cross-build

Use `scripts/cross-android-aarch64.txt` as the Meson cross-file:

```sh
meson setup build-dxvm-android \
  --cross-file scripts/cross-android-aarch64.txt \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms=android,x11 -Dandroid-stub=true \
  -Dandroid-libbacktrace=disabled -Dplatform-sdk-version=33 \
  -Dllvm=false -Dpanfrost-rust=false -Dgallium-rusticl=false \
  -Dshader-cache=false -Db_lundef=false
ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so
python3 tests/dxvm/test_dxvm_dispatch_duplicates.py \
  build-dxvm-android build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so
```

The cross-file expects an NDK r27c sysroot at `/tmp/opencode/android-sysroot`
and Clang 18. Edit the paths if your environment differs.

## Package and release

`scripts/package_dxvm.py` and `scripts/release_dxvm_gh.py` use these defaults,
all overridable by environment variables:

| Variable | Default |
|---|---|
| `DXVM_SO` | `build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so` |
| `DXVM_HELPERS` | `/tmp/opencode/dxvm-original/usr/lib` |
| `DXVM_ASSET` | `dxvm-v0.1.tzst` |
| `DXVM_GH_REPO` | `danzfadlullah/DXVM` |
| `DXVM_GH_TAG` | `dxvm-v0.1` |

Release uses the GitHub CLI (`gh`) and keeps the existing prerelease/asset.
