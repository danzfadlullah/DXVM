# Gap matrix

[Bahasa Indonesia](gap-matrix.id.md)

DXVK gates device creation on its own feature list. DXVM advertises and, where
possible, emulates every entry the Mali blob or PanVK lacks.

| Requirement | Mali blob | PanVK | DXVM strategy | Status |
|---|---|---|---|---|
| `dualSrcBlend` | no | varies | advertise; rewrite dual-source factors to single-source | approximation |
| `fillModeNonSolid` | no | yes | advertise; `LINE`/`POINT` → `FILL` | emulated |
| `multiViewport` | no | yes | advertise; clamp viewport count to driver maximum | approximation |
| `shaderClipDistance` / `shaderCullDistance` | no | varies | advertise; SPIR-V lowering | needs patched SPIRV-Tools |
| `textureCompressionBC` | no | varies | transcode BCn to ASTC 4x4 on upload; BC6H to ASTC HDR; compute-shader decode kept as an experimental path | BCn-to-ASTC |
| `VK_EXT_depth_clip_enable` | no | no | map to core depth clamping | emulated |
| `VK_EXT_robustness2` | no | no | core `robustBufferAccess` + dummy resources for null descriptors | emulated, caveat |
| `VK_KHR_load_store_op_none` | EXT only | varies | translate `NONE` → `DONT_CARE` | emulated |
| `VK_KHR_maintenance5` / `6` | no | no | forward new commands to core equivalents | emulated |

## Caveats

- Dual-source blending is not bit-exact. Blend factors `Src2Color` /
  `Dst2Color` are rewritten to a single-source approximation.
- `multiViewport` is clamped to `maxViewports` (1 on Mali-G615 MC2).
  Geometry relying on per-viewport state only sees the first viewport.
- Null descriptors outside `vkUpdateDescriptorSets` (for example descriptor
  buffers) are not substituted.
- Clip/cull-distance lowering requires leegao's patched SPIRV-Tools. Distro
  builds pass the module through unchanged.
- Some vendor/platform entrypoints (Android AHB, Win32/XCB surfaces, debug
  callbacks) return `NULL` from `vkGetDeviceProcAddr`.

The raw device values are in [device-probe.txt](device-probe.txt).
