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
