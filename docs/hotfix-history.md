# Hotfix history

[Bahasa Indonesia](hotfix-history.id.md)

The asset kept the `dxvm-v0.1` tag and was overwritten in place. This page
condenses the hotfix sequence that led to the verified build.

## #5–#15 — Instance extensions and loader plumbing

- Forced `VK_KHR_win32_surface` into DXVM's instance extension list even under
  Mesa's `ANDROID_STRICT` filter.
- Hid `VK_EXT_surface_maintenance1` and `VK_KHR_surface_protected_capabilities`.
- Added then repeatedly corrected the `VK_LAYER_DXVM_WSI` manifest: loader
  interface exports, absolute `library_path`, `explicit_layer.d`, no
  implicit-only fields.
- Ultimately the layer became unnecessary; the current build does not require
  any Vulkan layer environment variables.

## #16–#21 — XLIB WSI

- Replaced the headless-surface shim with Mesa's real XLIB WSI
  (`platforms=android,x11`, xcb/X11 headers, runtime-resolved
  `libxcb`/`libX11-xcb`).
- Stopped forwarding WSI surface queries and device-level swapchain commands to
  the underlying Android ICD; Mesa's WSI table serves them.
- Enabled X11 DRM (`dri-platform=drm`) so `wsi_common_x11.c` can create
  swapchains; the ICD now records `libdrm.so` as a runtime dependency.

## #22–#26 — Swapchain image creation

- Logged the failing `VkImageCreateInfo` when image creation returned
  `VK_ERROR_FORMAT_NOT_SUPPORTED`.
- Stripped `VkImageUsageFlags2CreateInfoKHR` from `pNext` before forwarding to
  the older Mali ICD and folded its usage into the legacy field.
- Taught the pNext copier about Mesa's private
  `VK_STRUCTURE_TYPE_WSI_IMAGE_CREATE_INFO_MESA`.
- Rewrote the filter as a direct linked-list walk and cleared stale `pNext`
  pointers on copied nodes.

## #27–#29 — Present path and teardown

- Forced the CPU/SHM WSI path (`MESA_VK_WSI_DEBUG=sw`) internally because the
  DRM path still rejected swapchain images on this driver.
- Made debug object naming and swapchain/surface destruction no-ops; those
  calls crashed when the real ICD saw WSI-created objects.
- Added `QueuePresentKHR` / `AcquireNextImageKHR` logging. This exposed the
  final difference: the present entrypoints needed explicit hand-written
  wrappers that call Mesa's WSI directly.

## Verified result

With that last change, DXVK 1.10.3 renders D3D8, D3D9, D3D10 and D3D11. See
[verification.md](verification.md). DXVK 3.x remains experimental and D3D12
requires vkd3d-proton, not DXVK.

## v0.2.0 — performance release

- Removed per-frame `QueuePresentKHR` / `AcquireNextImageKHR` logging. The
  direct WSI wrappers remain, but no longer write one log line per frame.
- Restored Mesa's native X11 DRM WSI path as the default. The CPU/SHM fallback
  is still available with `MESA_VK_WSI_DEBUG=sw`.
- Downgraded the one-time `VkImageUsageFlags2CreateInfoKHR` filter message from
  error to debug.

The release is versioned with semver from this point on; `v0.1` is kept intact.
