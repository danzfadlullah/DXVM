# Changelog

Versions follow [semantic versioning](https://semver.org/). The `v0.1` tag and
asset are kept unchanged.

## v0.2.0

Performance release:

- Removed per-frame `QueuePresentKHR` / `AcquireNextImageKHR` logging.
- Restored Mesa's native X11 DRM WSI path as the default; `MESA_VK_WSI_DEBUG=sw`
  remains available as a fallback.
- Reduced one-time `VkImageUsageFlags2CreateInfoKHR` filter message to debug.

Baseline verification from v0.1: DXVK 1.10.3 renders D3D8, D3D9, D3D10 and
D3D11 on Mali-G615 MC2.

Details: [hotfix history](docs/hotfix-history.md) ·
[Bahasa Indonesia](docs/hotfix-history.id.md)

## v0.1

Initial hotfix series: ICD packaging, loader/extension fixes, XLIB WSI,
swapchain image compatibility, present-path wrappers and teardown fixes.
