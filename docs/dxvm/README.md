# DXVM — Vulkan-on-Vulkan ICD for DXVK 3.x on Mali-G615 MC2

DXVM is a Mesa ICD module (`src/vulkan/dxvm/`) that wraps an existing Vulkan
ICD (the Mali blob or PanVK) and emulates the features DXVK 3.x requires.

## Host build

```sh
meson setup build-dxvm \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false -Dgles1=false \
  -Dgles2=false -Dvulkan-layers= -Dbuild-tests=false -Dtools= \
  -Dplatforms= -Dllvm=false -Dpanfrost-rust=false -Dgallium-rusticl=false
python3 /tmp/opencode/fix_ninja.py   # sandbox GCC relative-include workaround
ninja -C build-dxvm
python3 tests/dxvm/test_dxvm_entrypoints.py \
  build-dxvm/src/vulkan/dxvm/libvulkan_dxvm.so
```

## Android / Winlator

Build with `-Dplatforms=android` and `VK_USE_PLATFORM_ANDROID_KHR`, then
install `libvulkan_dxvm.so` and `dxvm_icd.aarch64.json` into the guest
`/system/etc/vulkan/icd.d/` (or set `VK_ICD_FILENAMES`). The wrapped driver is
located through `ADRENOTOOLS_DRIVER_PATH` / `ADRENOTOOLS_DRIVER_NAME`, or the
default `/system/lib64/libvulkan.so`.

## Runtime driver paths

DXVM detects the underlying driver from `VkPhysicalDeviceDriverProperties`:

* `DXVM_DRIVER_MALI` — blob path, uses the compute BCn decoders and
  depth-format overrides.
* `DXVM_DRIVER_PANVK` — Mesa path, keeps hardware BC where available.
* `DXVM_DRIVER_OTHER` — conservative feature advertisement only.

## BCn to ASTC emulation

DXVM implements BCn→ASTC transcoding using Basis Universal v2_50 for Mali-G615
MC2, which lacks native BCn support. The BCn image is created with an ASTC
target format and transcoded on the copy path.

### Format mapping (4x4 blocks)

| BCn format | ASTC target format | Notes |
|---|---|---|
| `BC1_RGB_UNORM_BLOCK` / `BC1_RGBA_UNORM_BLOCK` | `ASTC_4x4_UNORM_BLOCK` | |
| `BC2_UNORM_BLOCK` | `ASTC_4x4_UNORM_BLOCK` | |
| `BC3_UNORM_BLOCK` | `ASTC_4x4_UNORM_BLOCK` | |
| `BC1_RGB_SRGB_BLOCK` / `BC1_RGBA_SRGB_BLOCK` | `ASTC_4x4_SRGB_BLOCK` | |
| `BC2_SRGB_BLOCK` | `ASTC_4x4_SRGB_BLOCK` | |
| `BC3_SRGB_BLOCK` | `ASTC_4x4_SRGB_BLOCK` | |
| `BC4_UNORM_BLOCK` / `BC5_UNORM_BLOCK` | `ASTC_4x4_UNORM_BLOCK` | |
| `BC4_SNORM_BLOCK` / `BC5_SNORM_BLOCK` | `ASTC_4x4_UNORM_BLOCK` | **BC4/BC5 SNORM** → **ASTC UNORM**; SNORM `[-1,1]` is remapped onto UNORM `[0,1]` so shaders recomputing `2*u-1` recover the signed value; log emits `snorm=remapped` |
| `BC6H_UFLOAT_BLOCK` / `BC6H_SFLOAT_BLOCK` | `ASTC_4x4_SFLOAT_BLOCK` | **No silent RGBA16F fallback** — BC6H maps directly to ASTC SFLOAT |
| `BC7_UNORM_BLOCK` | `ASTC_4x4_UNORM_BLOCK` | |
| `BC7_SRGB_BLOCK` | `ASTC_4x4_SRGB_BLOCK` | |

### Control flags

* `DXVM_BCN_LEGACY=1` — Force legacy compute-shader decode path (disables ASTC path).
* `DXVM_BCN_ASTC_DIAG=1` — Emit runtime diagnostic marker:
  ```
  [BCN-ASTC] format=<vkformat> blocks=<n> staging=<bytes> stride=<blocks> transcode=ok|fail
  ```
  Find these in `Wrapper/dxvm_log_*.txt` and grep for `[BCN-ASTC]` to confirm `transcode=ok`
  with the expected `blocks` and `staging` values.
* `DXVM_BCN_ARTIFACTS=1` — Dump source BC and output ASTC blocks via the existing
  artifact path for comparison.

### Proof procedure

1. Set `DXVM_BCN_ASTC_DIAG=1`
2. Run the game
3. `grep "\[BCN-ASTC\]" Wrapper/dxvm_log_*.txt`
4. Confirm `transcode=ok` with expected `blocks` and `staging` values
5. Optionally set `DXVM_BCN_ARTIFACTS=1` to compare source BC and output ASTC blocks

## Emulated gaps

See [gap-matrix.md](gap-matrix.md). The raw device probe is in
[vkprobe_Mali-G615_MC2.txt](vkprobe_Mali-G615_MC2.txt).

## Known limitations

* Dual-source blending, multi-viewport and clip/cull distance are
  approximations; see the gap matrix.
* The generated device dispatch table covers all core and DXVK-relevant
  commands. A small set of vendor/platform-specific entrypoints (Android
  hardware buffer import, Win32/XCB surfaces when built without those
  platforms, debug callbacks) remain absent and will return `NULL` from
  `vkGetDeviceProcAddr`.
* Struct print logging is stubbed out in this port; command logging still
  works.