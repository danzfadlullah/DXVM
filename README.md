# DXVM

**English** | [Bahasa Indonesia](README.id.md)

DXVM is an experimental Vulkan-on-Vulkan ICD for Winlator / Bannerlator. It
wraps an existing Vulkan driver (the Mali blob or PanVK) and advertises the
features DXVK 3.x needs, emulating the gaps at runtime.

The module lives in Mesa as `src/vulkan/dxvm/`. It is not a Vulkan layer: the
Vulkan loader sees DXVM as the ICD, and DXVM forwards work to the real driver.

## Status

- Target device: Mali-G615 MC2 (`vendorID 0x13b5`, `deviceID 0xb8a31030`),
  Vulkan 1.4.0 at driver level (some layers report 1.3.247), Mali driver
  `v1.r44p1-01eac0...`.
- Also detects PanVK and other drivers via `VkPhysicalDeviceDriverProperties`
  (`DXVM_DRIVER_MALI`, `DXVM_DRIVER_PANVK`, `DXVM_DRIVER_OTHER`).
- Experimental. It has not been validated on a real device yet.

## What it emulates

| Area | Strategy |
|---|---|
| BC1–BC7 | Compute-shader decode shaders (`s3tc`, `bc6`, `bc7`) |
| `dualSrcBlend` | Advertise; rewrite dual-source factors to single-source |
| `fillModeNonSolid` | Advertise; line/point modes map to fill |
| `multiViewport` | Advertise; clamp viewport count to driver maximum |
| `shaderClipDistance` / `shaderCullDistance` | Advertise; SPIR-V lowering when patched SPIRV-Tools is linked |
| `VK_EXT_depth_clip_enable` | Map depth-clip-disable to core depth clamping |
| `VK_EXT_robustness2` | Core `robustBufferAccess` + dummy-resource substitution for null descriptors |
| `VK_KHR_load_store_op_none` | Translate `NONE` load/store ops to `DONT_CARE` |
| `VK_KHR_maintenance5` / `VK_KHR_maintenance6` | Forward new commands to core equivalents |

See the full [gap matrix](docs/dxvm/gap-matrix.md) and the recorded
[device probe](docs/dxvm/vkprobe_Mali-G615_MC2.txt).

## Install on Winlator / Bannerlator

1. Download `dxvm-v0.1.tzst` from the
   [Releases](https://github.com/danzfadlullah/DXVM/releases) page.
2. Import it in the in-app Wrapper Manager (or extract the `usr/` directory into
   the container imagefs root).
3. Select **DXVM** as the Vulkan wrapper for the container/game.

The package contains:

```
usr/lib/libvulkan_wrapper.so
usr/lib/libadrenotools.so
usr/lib/lib{file_redirect_hook,hook_impl,main_hook,gsl_alloc_hook}.so
usr/lib/libc++_shared.so
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
```

### Environment variables

| Variable | Meaning |
|---|---|
| `ADRENOTOOLS_DRIVER_PATH` | Directory or file of the real Vulkan driver |
| `ADRENOTOOLS_DRIVER_NAME` | Driver filename inside that directory |
| `ADRENOTOOLS_HOOKS_PATH` | Directory containing adrenotools hook libraries |
| `USE_VVL` | Enable intercepted Vulkan Validation Layers path |

Without those variables, DXVM resolves known Mali/PanVK paths (including
`/vendor/lib64/hw/mt6878/vulkan.mali.so`) and loads them through Adrenotools
using the hook libraries shipped next to `libvulkan_wrapper.so`. Direct
`dlopen()` and `/system/lib64/libvulkan.so` are only last-resort fallbacks.

## Build from source

The Mesa checkout provides the ICD module. A host smoke build:

```sh
meson setup build-dxvm \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms= -Dllvm=false
ninja -C build-dxvm
python3 tests/dxvm/test_dxvm_entrypoints.py \
  build-dxvm/src/vulkan/dxvm/libvulkan_wrapper.so
```

For Android, cross-build with `host_machine.system = 'android'`,
`-Dplatforms=android`, `-Dandroid-stub=true`, and static SPIRV-Tools libraries
for `aarch64-linux-android`. The ICD is built directly as
`libvulkan_wrapper.so`, matching the name Winlator / Bannerlator looks for, and
the package writes a manifest with a relative `library_path`.

## Known limitations

- Dual-source blending and multi-viewport are approximations, not bit-exact.
- Clip/cull distance lowering requires leegao's patched SPIRV-Tools. Distro
  SPIRV-Tools passes the module through unchanged.
- Null descriptors created outside `vkUpdateDescriptorSets` are not substituted.
- Some platform/vendor-specific entrypoints (Android AHB, Win32/XCB surfaces,
  debug callbacks) return `NULL` from `vkGetDeviceProcAddr`.
- Struct print logging is stubbed out; command logging still works.
- DXVK 3.x enables `VK_KHR_win32_surface` unconditionally. WineVulkan rejects
  `vkCreateInstance` if the host ICD did not advertise that extension. Hotfix
  #5 makes DXVM report it even under Mesa's `ANDROID_STRICT` filter. Bannerlator's
  Android Vulkan loader still strips it, so hotfix #6 ships the tiny
  `VK_LAYER_DXVM_WSI` implicit layer. Keep `VK_LOADER_LAYERS_DISABLE=*` but add
  `VK_LOADER_LAYERS_ALLOW=VK_LAYER_DXVM_WSI`; otherwise the layer stays off and
  DXVK 3.x never reaches the ICD. Hotfix #7 also forces
  `VK_EXT_depth_clip_enable` and `depthClipEnable=true` into the enumerated
  device extensions/features, which DXVK 3.x requires before it accepts the
  adapter. Hotfix #8 hard-forces `VK_KHR_win32_surface` into the ICD's own
  instance extension list and hides `VK_EXT_surface_maintenance1` /
  `VK_KHR_surface_protected_capabilities` even if the Mali driver reports them.
  The layer remains as a fallback. Hotfix #10 fixes the layer library: it now
  exports `vkNegotiateLoaderLayerInterfaceVersion`, `vkCreateInstance` and
  `vkEnumerateInstanceLayerProperties`, so the loader accepts it and its
  `vkEnumerateInstanceExtensionProperties` actually injects
  `VK_KHR_win32_surface`. Hotfix #11 removes the manifest `instance_extensions`
  field again: that field made this loader skip the layer entirely. Hotfix #12
  fixes `library_path` to the absolute Bannerlator imagefs path
  (`/data/user/0/com.winlator.banner/files/imagefs/usr/lib/libdxvm_wsi_layer.so`);
  hotfix #14 moves the manifest to `explicit_layer.d` as an explicit layer,
  because this loader only resolved `VK_INSTANCE_LAYERS` against explicit
  layers; hotfix #15 removes `disable_environment`, which is implicit-only and
  made the explicit manifest invalid. Use
  `VK_LOADER_LAYERS_ENABLE=VK_LAYER_DXVM_WSI` (not just `..._ALLOW`) together
  with `VK_LOADER_LAYERS_DISABLE=*`. Hotfix #16 adds the missing XLIB shim:
  DXVM now advertises `VK_KHR_xlib_surface` and maps `vkCreateXlibSurfaceKHR`
  to a headless surface, restoring the win32→xlib path WineVulkan uses. Hotfix
  #17 replaces the WSI surface queries with static answers so WineVulkan no
  longer crashes in `vkGetPhysicalDeviceSurfaceSupportKHR` on the shim surface.
  Hotfix #18 enables Mesa's native XLIB WSI in the Android cross-build
  (`platforms=android,x11`, xcb/X11 headers, runtime-resolved
  libxcb/libX11-xcb dependencies) and removes the headless shim, matching the
  original wrapper's real XLIB surface path. Hotfix #19 stops forwarding WSI
  surface queries to the underlying Android driver: those entrypoints are now
  served only by Mesa's WSI table instead of DXVM trampolines. Hotfix #20 does
  the same for device-level swapchain entrypoints (`CreateSwapchainKHR`,
  `QueuePresentKHR`, acquire, etc.), which were still forwarded to the Android
  driver. Hotfix #21 enables X11 DRM support in the build (`dri-platform=drm`),
  which `wsi_common_x11.c` requires for swapchain creation; previously it hit
  `assert("X11 DRM support missing!")`. The ICD now records `libdrm.so` as a
  runtime dependency, like the original wrapper. Hotfix #22 logs the failing
  `VkImageCreateInfo` when swapchain image creation returns
  `VK_ERROR_FORMAT_NOT_SUPPORTED`. Hotfix #23 strips
  `VkImageUsageFlags2CreateInfoKHR` from `VkImageCreateInfo::pNext` before
  forwarding to the older Mali ICD and folds its usage into the legacy field.
  Hotfix #24 also handles Mesa's private `VK_STRUCTURE_TYPE_WSI_IMAGE_CREATE_INFO_MESA`
  in the pNext copier, avoiding an assert in `vk_structure_type_size`. Hotfix
  #25 rewrites that filter as a direct linked-list walk so the usage2 struct is
  reliably removed; #26 clears copied nodes' stale `pNext` pointers so the last
  node no longer points back at the filtered struct. Hotfix #27 forces the
  CPU/SHM WSI path and makes debug object naming a no-op, avoiding a crash on
  WSI-created swapchain objects. Hotfix #28 also makes swapchain/surface
  destruction a no-op, removing the last teardown crash. For this build, leave
  layer env vars unset. Hotfix #29 logs QueuePresentKHR/AcquireNextImageKHR to
  diagnose the D3D8/9 blank-image path; #30 bounds that logging. Hotfix #31
  instruments Mesa's X11 WSI present path, and #32 restores the CPU/SHM WSI
  default lost during a source-tree reorganisation. D3D10/11 render; D3D8/9
  still present a blank image. Hotfix #33 disables DXVK 3.x feature spoofing
  for DXVK 1.10.3 so D3D9 sees the real driver feature set, matching the
  original wrapper. Hotfix #33 was verified on device with DXVK 1.10.3:
  D3D8/9/10/11 all render. This is now the validated mainline. DXVK 3.x remains
  experimental. D3D12 needs vkd3d-proton, not DXVK.

## Credits

No upstream commits have been cherry-picked into this repository so far. The
code was ported from the following projects and reference trees:

- [Mesa](https://gitlab.freedesktop.org/mesa/mesa) — Vulkan runtime, dispatch
  tables, WSI and build system.
- [leegao / bionic-vulkan-wrapper](https://github.com/leegao/bionic-vulkan-wrapper)
  — original Vulkan-on-Vulkan wrapper, BC decoders, SPIR-V edits, adrenotools
  integration.
- `fristonerr-wrapper-reference` — additional wrapper reference used during
  the port.
- [SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools) — SPIR-V
  optimization passes.
- [Vulkan Loader](https://github.com/KhronosGroup/Vulkan-Loader) — ICD
  manifest conventions.

AI-generated portions are labelled with the `Generated-by: LLM` commit trailer
as required by Mesa's `AGENTS.md`.

## License

DXVM follows the licenses of the upstream projects it is derived from. See the
SPDX headers in individual source files for details.
