# Changelog

Versions follow [semantic versioning](https://semver.org/).

## v0.2.45 — hotfix (supersedes v0.2.30)

- Restored `shaderClipDistance` / `shaderCullDistance` advertisement: DXVK
  1.10.3 rejects every D3D11 feature level when they are hidden.
- Enabled real SPIR-V lowering with patched SPIRV-Tools
  (`DXVM_USE_PATCHED_SPIRV_TOOLS`), removing raw `BuiltIn` ClipDistance/CullDistance
  before shaders reach Mali.
- Rebuilt with Android platform SDK 35 and no validation layers.
- Validated on Mali-G615 MC2: AIO Graphics Test and NFS Most Wanted Black
  Edition both render. Published as `dxvm-v0.2.45.tzst`; the v0.2.30 release
  and tag were removed.

## v0.2.30 — removed

Final validated build of the 0.2.x optimization line.

- Native AHardwareBuffer WSI is enabled by default; `DXVM_WSI_AHB=0` opts out.
- DXVK/HUDs show `DXVM(Mali-G615 MC2)`.
- AHB swapchain uses XSync fences with PID-namespaced IDs, so switching between
  D3D9 and D3D11 no longer triggers `BadIDChoice` on SYNC `CreateFence`.
- Depth-clip extension is hidden from DXVK 1.10.3, matching the original
  wrapper; emulation remains for DXVK 3.x.
- Pipeline patches deep-copy every Vulkan struct they modify.
- XFixes calls are guarded; AHB blit usage is fixed at `0x333`; socketpair is
  closed immediately after the ACK.

Validated on Mali-G615 MC2 with DXVK 1.10.3: D3D8, D3D9, D3D10 and D3D11 all
render. D3D11 cube test: 884–1058 FPS with debug env vars unset (original
wrapper: about 436 FPS).

Earlier v0.2.x prereleases were intermediate debugging builds and have been
removed; this release consolidates them.

## v0.1

Initial hotfix series: ICD packaging, loader/extension fixes, XLIB WSI,
swapchain image compatibility, present-path wrappers and teardown fixes. The
v0.1 branch is kept for reference.
