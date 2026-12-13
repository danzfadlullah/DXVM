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
cd /path/to/mesa
git checkout 681b4df9a55dd94315f87011ea9a6ec27d3a96bb
git am /path/to/DXVM/patches/mesa-681b4df9/*.patch
```

The patch series adds the `dxvm` Vulkan ICD module, its Meson wiring and the
AHardwareBuffer WSI support. Apply it to the Mesa revision recorded in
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
  -Dandroid-libbacktrace=disabled -Dplatform-sdk-version=37 \
  -Dllvm=false -Dpanfrost-rust=false -Dgallium-rusticl=false \
  -Dshader-cache=false -Db_lundef=false
ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so
python3 tests/dxvm/test_dxvm_dispatch_duplicates.py \
  build-dxvm-android build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so
```

The cross-file expects an NDK r27c sysroot at `/tmp/opencode/android-sysroot`
and Clang 18. Edit the paths if your environment differs.

### Verified local recipe (v0.4.9)

Cross-file: `scripts/meson-android-aarch64.txt`, with the X11/XCB headers in
`/tmp/opencode/x11-deps/usr/include` and stub libraries in
`/tmp/opencode/x11-stubs`. Three details are easy to get wrong:

- **Drop `-Wl,--unresolved-symbols=ignore-all` while Meson configures.** With
  it, Meson's `cc.has_function()` link tests pass for symbols Android does not
  have, so `HAVE_QSORT_S`/`HAVE_SECURE_GETENV` end up defined and
  `src/util/os_misc.c` and `u_qsort.h` fail to compile. Add the flag back for
  the final link only (after configuration, e.g. append it to the failing link
  command), because the XCB/DRM stubs exist only to record `DT_NEEDED` and
  export no symbols.
- **`-Degl=disabled`** is required together with `-Dplatforms=android,x11`,
  otherwise `src/egl/meson.build` errors out.
- **`-Dplatform-sdk-version=37`**, not 35: `ANDROID_STRICT` checks Mesa's
  `ALLOWED_ANDROID_VERSION`, which only permits `VK_KHR_load_store_op_none`
  from API 35 and the newer `VK_KHR_maintenance7/8/9` and
  `VK_KHR_compute_shader_derivatives` from API 36/37. With a PanVK
  downstream those are enumerated and DXVK/vkd3d-proton enable them, so at
  35 `vkCreateDevice` fails with `VK_ERROR_EXTENSION_NOT_PRESENT` and no
  D3D device can be created at all. (Extensions hardcoded `false` in that
  table, e.g. `VK_KHR_swapchain_maintenance1`, are filtered out during
  physical-device setup instead — see patch 0168.)
- XCB/X11/libdrm/zlib come from pkg-config stub `.pc` files that point at the
  directories above; keep `pkg_config_libdir` in the cross-file listing them.

The Mali SPIR-V passes (`RemoveClipCullDist`, `FixMaliSpecConstantComposite`,
`MaliOptimizationBarrier`) exist only in the patched SPIRV-Tools, so the four
static libraries in `src/vulkan/dxvm/lib/` must be built from it:

| Source | Revision |
|---|---|
| `leegao/SPIRV-Tools` branch `main` | `20a5b4305f22d94f78281d7fd9a185ae89590d4f` |
| `KhronosGroup/SPIRV-Headers` | `97e96f9e9defeb4bba3cfbd034dec516671dd7a3` |

Build `libSPIRV-Tools{,-opt,-link,-diff}.a` for `aarch64-linux-android33` with
the same Clang/libc++ (`__ndk1` ABI) as the wrapper, then copy them into
`src/vulkan/dxvm/lib/`. `tests/dxvm/test_spirv_lowering_enabled.py` verifies the
passes are actually linked in.

If a source repo disappears, use the archived forks under `danzfadlullah`:
`SPIRV-Tools`, `bionic-vulkan-wrapper`, `SPIRV-Headers`, `libadrenotools`,
`bcdec`, `vulkan_wrapper_termux-packages`, `compat_layer`, `bcn_layer`, `mesa`.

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
