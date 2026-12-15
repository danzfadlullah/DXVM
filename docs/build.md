# Build from source

[Bahasa Indonesia](build.id.md)

DXVM is a Mesa ICD module. This repository does not vendor Mesa; it contains the
module, tests, scripts and the small Meson patches used for the tested build.

## Release builds (CI)

Releases are built by `.github/workflows/build.yml` on GitHub Actions, not on a
workstation:

```sh
gh workflow run build -f spirv_tools_ref=v2024.4
gh run watch
```

The workflow publishes one artifact, `dxvm-v<version>.tzst` plus its
`sha256sum` file, where `<version>` is `DXVM_BRAND_VERSION` from
`src/vulkan/dxvm/dxvm_private.h`. That artifact is the shippable package. A
`dxvm-v*` tag push builds the same way and uploads the package to the release
that carries the tag (`gh release upload --clobber`); a manual run only touches
a release when it runs on a tag with `publish_release` set.

Local builds (the recipes below) are for experiments only: they depend on paths
outside the repository (`/tmp/opencode/...`), so they are not reproducible and
not shippable. The workflow caches the Android NDK, the SPIRV-Tools archives and
ccache, but it compiles with the same flags as the local recipe, so the binary
it produces is unchanged by the caching.

The workflow installs Meson `MESON_VERSION` (1.7.0) from PyPI: the Mesa revision
requires Meson >= 1.7.0, and Ubuntu 24.04 ships 1.3.2. Use a Meson at least that
new for a local build too.

## Prerequisites

- Mesa checkout at the revision in `patches/mesa-revision.txt`
- Python 3, Meson, Ninja
- Clang/LLD 18 for the Android cross-build
- Android NDK r27c sysroot + libc++ headers/static libraries
- Static SPIRV-Tools libraries (`opt`, `link`, `diff`, core), built by
  `scripts/build_spirv_tools.sh`
- Helper libraries from the original wrapper for packaging. The five `.so`
  files are vendored in `vendor/helpers/`; `libc++_shared.so` comes from the
  NDK sysroot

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

The Meson cross-file is generated from `scripts/meson-android-aarch64.txt.in`, so
no machine-specific absolute path is committed more than once:

```sh
scripts/gen_android_cross_file.sh build-android-cross.txt   # renders with local defaults
meson setup build-dxvm-android \
  --cross-file build-android-cross.txt \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms=android,x11 -Dandroid-stub=true \
  -Dandroid-libbacktrace=disabled -Dplatform-sdk-version=35 \
  -Dllvm=false -Dpanfrost-rust=false -Dgallium-rusticl=false \
  -Dshader-cache=false -Db_lundef=false \
  -Degl=disabled
ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so
python3 tests/dxvm/test_dxvm_dispatch_duplicates.py \
  build-dxvm-android build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so
```

`scripts/meson-android-aarch64.txt` is the same template rendered with the
defaults below; regenerate it instead of editing it:

```sh
scripts/gen_android_cross_file.sh scripts/meson-android-aarch64.txt
```

| Variable | Default | Meaning |
|---|---|---|
| `DXVM_CC` / `DXVM_CXX` | `clang-18` / `clang++-18` | cross compilers |
| `DXVM_AR` / `DXVM_STRIP` | `llvm-ar-18` / `llvm-strip-18` | binutils |
| `DXVM_TARGET` | `aarch64-linux-android33` | clang target triple |
| `DXVM_SYSROOT` | `/tmp/opencode/android-sysroot/sysroot` | NDK sysroot |
| `DXVM_RESOURCE_DIR` | `/tmp/opencode/android-clang-resource` | clang resource dir |
| `DXVM_X11_PC_DIR` | `/tmp/opencode/x11-pc` | X11/XCB/libdrm/zlib `.pc` stubs; set to `""` for a build without the x11 platform |
| `DXVM_FUSE_LD` | `lld-18` | `-fuse-ld=` value |
| `DXVM_UNRESOLVED_IGNORE_ALL` | `1` | `-Wl,--unresolved-symbols=ignore-all` in the link flags |
| `DXVM_CCACHE` | `0` | `1` runs both compilers as `ccache <compiler>` |

`pkg_config_libdir` lists the sysroot pkgconfig directory and, when set, the
X11 stub directory. The cross-file expects an NDK r27c sysroot at
`/tmp/opencode/android-sysroot` and Clang 18; pass the variables above to point
it somewhere else.

### Verified local recipe (v0.4.9)

Cross-file: `scripts/meson-android-aarch64.txt`, with the X11/XCB headers in
`/tmp/opencode/x11-deps/usr/include` and stub libraries in
`/tmp/opencode/x11-stubs`. Three details are easy to get wrong:

- **Drop `-Wl,--unresolved-symbols=ignore-all` while Meson configures.** With
  it, Meson's `cc.has_function()` link tests pass for symbols Android does not
  have, so `HAVE_QSORT_S`/`HAVE_SECURE_GETENV` end up defined and
  `src/util/os_misc.c` and `u_qsort.h` fail to compile. Render the cross-file
  with `DXVM_UNRESOLVED_IGNORE_ALL=0` and leave the flag out of the build:
  `-Db_lundef=false` already lets the empty XCB/DRM stubs stay unresolved while
  they are recorded as `DT_NEEDED`, which is what the workflow does. Do not add
  the flag back with `meson configure`: that re-runs the configure checks with
  it and brings the same trap back.
- **`-Degl=disabled`** is required together with `-Dplatforms=android,x11`,
  otherwise `src/egl/meson.build` errors out.
- **`-Dplatform-sdk-version=35`**: `ANDROID_STRICT` checks Mesa's
  `ALLOWED_ANDROID_VERSION`, which only permits `VK_KHR_load_store_op_none`
  from API 35 and the newer `VK_KHR_maintenance7/8/9` and
  `VK_KHR_compute_shader_derivatives` from API 36/37. The setup-time
  android-allowed filter (patch 0168) simply does not advertise the
  ≥ 36 extensions, so no D3D device creation ever requests them and
  PanVK works at 35 too. Building with 37 was tried and regressed Mali
  DX11 BC sampling (all BC cases black), so 35 is required.
- XCB/X11/libdrm/zlib come from pkg-config stub `.pc` files that point at the
  directories above; keep `pkg_config_libdir` in the cross-file listing them.

The Mali SPIR-V passes (`RemoveClipCullDist`, `FixMaliSpecConstantComposite`,
`MaliOptimizationBarrier`) exist only in the patched SPIRV-Tools, so the four
static libraries in `src/vulkan/dxvm/lib/` must be built from it:

| Source | Revision |
|---|---|
| `leegao/SPIRV-Tools` branch `main` | `20a5b4305f22d94f78281d7fd9a185ae89590d4f` |
| `KhronosGroup/SPIRV-Headers` | `97e96f9e9defeb4bba3cfbd034dec516671dd7a3` |

`scripts/build_spirv_tools.sh` builds them for the target wrapper, so they are
aarch64/libc++ (`__ndk1` ABI) archives:

```sh
DXVM_SPIRV_TOOLS_URL=https://github.com/leegao/SPIRV-Tools \
CMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
ANDROID_ABI=arm64-v8a ANDROID_PLATFORM=android-33 \
  scripts/build_spirv_tools.sh 20a5b4305f22d94f78281d7fd9a185ae89590d4f \
    src/vulkan/dxvm/lib
```

It fetches the ref and the matching SPIRV-Headers revision from `DEPS`, builds
with `-DSPIRV_SKIP_TESTS=ON -DSPIRV_SKIP_EXECUTABLES=ON` in Release, builds only
the four library targets, and fails if one is missing. The ref must provide
headers compatible with the vendored `src/vulkan/dxvm/include/spirv-tools`
copy: `tests/dxvm/test_spirv_lowering_enabled.py` verifies that the passes are
linked in, and `-Ddxvm-patched-spirv-tools=true` only links when they are.
Building from upstream `KhronosGroup/SPIRV-Tools` works for the rest of the
wrapper through its pass-through path, but that test fails.

If a source repo disappears, use the archived forks under `danzfadlullah`:
`SPIRV-Tools`, `bionic-vulkan-wrapper`, `SPIRV-Headers`, `libadrenotools`,
`bcdec`, `vulkan_wrapper_termux-packages`, `compat_layer`, `bcn_layer`, `mesa`.

## Package and release

`scripts/package_dxvm.py` and `scripts/release_dxvm_gh.py` use these defaults,
all overridable by environment variables:

| Variable | Default |
|---|---|
| `DXVM_SO` | `build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so` |
| `DXVM_LAYER_SO` | `build-wsi/libdxvm_wsi_layer.so` |
| `DXVM_HELPERS` | `vendor/helpers` |
| `DXVM_SYSROOT_LIB` | `/tmp/opencode/android-sysroot/sysroot/usr/lib/aarch64-linux-android` |
| `DXVM_ASSET` | `dxvm-v0.2.0.tzst` |
| `DXVM_GH_REPO` | `danzfadlullah/DXVM` |
| `DXVM_GH_TAG` | `dxvm-v0.2.0` |

`DXVM_HELPERS` holds the five vendored helper libraries
(`libadrenotools.so`, `libfile_redirect_hook.so`, `libhook_impl.so`,
`libmain_hook.so`, `libgsl_alloc_hook.so`); `.gitignore` keeps `vendor/helpers/*.so`
tracked despite the global `*.so` rule. A release still uploaded with
`scripts/release_dxvm_gh.py` is a local experiment; use the workflow above for
the shippable package.
