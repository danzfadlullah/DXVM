# Build dari source

[English](build.md)

DXVM adalah modul ICD Mesa. Repository ini tidak menyertakan Mesa; isinya adalah
modul, test, script, dan patch Meson kecil untuk build yang diuji.

## Prasyarat

- Checkout Mesa pada revisi di `patches/mesa-revision.txt`
- Python 3, Meson, Ninja
- Clang/LLD 18 untuk cross-build Android
- Sysroot NDK r27c + header/static library libc++
- Static SPIRV-Tools (`opt`, `link`, `diff`, core)
- Helper library dari wrapper original untuk packaging:
  `libadrenotools.so`, `libfile_redirect_hook.so`, `libhook_impl.so`,
  `libmain_hook.so`, `libgsl_alloc_hook.so`, `libc++_shared.so`

## Siapkan Mesa

```sh
cp -a src/vulkan/dxvm /path/to/mesa/src/vulkan/dxvm
cd /path/to/mesa
git apply /path/to/DXVM/patches/meson.build.patch
git apply /path/to/DXVM/patches/meson.options.patch
git apply /path/to/DXVM/patches/src-vulkan-meson.build.patch
```

Patch menambahkan opsi Vulkan `dxvm` dan menghubungkan modul ke build. Terapkan
pada revisi Mesa yang tercatat di `patches/mesa-revision.txt`.

## Smoke build host

```sh
meson setup build-dxvm \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms= -Dllvm=false
ninja -C build-dxvm
python3 tests/dxvm/test_dxvm_entrypoints.py \
  build-dxvm/src/vulkan/dxvm/libvulkan_wrapper.so
```

## Cross-build Android

Pakai `scripts/cross-android-aarch64.txt` sebagai cross-file Meson:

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

Cross-file mengharapkan sysroot NDK r27c di `/tmp/opencode/android-sysroot`
dan Clang 18. Edit path bila berbeda.

## Package dan release

`scripts/package_dxvm.py` dan `scripts/release_dxvm_gh.py` memakai default ini,
bisa ditimpa lewat environment variable:

| Variabel | Default |
|---|---|
| `DXVM_SO` | `build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so` |
| `DXVM_HELPERS` | `/tmp/opencode/dxvm-original/usr/lib` |
| `DXVM_ASSET` | `dxvm-v0.1.tzst` |
| `DXVM_GH_REPO` | `danzfadlullah/DXVM` |
| `DXVM_GH_TAG` | `dxvm-v0.1` |

Release memakai GitHub CLI (`gh`) dan mempertahankan prerelease/asset yang ada.
