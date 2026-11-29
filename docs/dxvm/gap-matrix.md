# DXVM gap matrix — DXVK 3.x on Mali-G615 MC2

DXVK 3.x gates device creation on the feature list in
`src/dxvk/dxvk_device_info.cpp`. DXVM advertises and (where possible)
emulates every entry that the Mali blob or PanVK lacks.

| Requirement | Mali blob | PanVK | DXVM strategy | Status |
|---|---|---|---|---|
| `dualSrcBlend` | no | varies | advertise; rewrite dual-source blend factors to single-source when a pipeline uses them | approximation, caveat |
| `fillModeNonSolid` | no | yes | advertise; `VK_POLYGON_MODE_LINE/POINT` → `FILL` | existing leegao path |
| `multiViewport` | no | yes | advertise; clamp viewport count in `vkCmdSetViewport[WithCount]` to driver maximum | emulated, caveat |
| `shaderClipDistance` / `shaderCullDistance` | no | varies | advertise; SPIR-V clip-distance lowering pass | pass requires patched SPIRV-Tools; system fallback passes module through |
| `textureCompressionBC` | no | yes/no | BC1–BC7 compute decode via `s3tc/bc6/bc7` shaders | ported from leegao |
| `VK_EXT_depth_clip_enable` | no | no | advertise; map `depthClipEnable=false` to core `depthClampEnable=true` | emulated |
| `VK_EXT_robustness2` (`robustBufferAccess2`, `nullDescriptor`) | no | no | advertise; core robustBufferAccess + null-handle substitution with dummy resources | emulated, caveat |
| `VK_KHR_load_store_op_none` | no (EXT only) | varies | advertise; translate `LOAD_OP_NONE`/`STORE_OP_NONE` to `DONT_CARE` | emulated |
| `VK_KHR_maintenance5` | no | no | advertise; forward 4 new commands to core equivalents | emulated |
| `VK_KHR_maintenance6` | no | no | advertise; forward 6 new commands to core equivalents | emulated |
| `VK_KHR_robustness2` | no | no | alias of EXT_robustness2 for apps querying the KHR name | advertised |
| `computeFullSubgroups` / `subgroupSizeControl` | unknown | varies | runtime property query; no spoof unless probed | pending |

## Caveats

* Dual-source blending is **not** bit-exact: DXVK shaders that use
  `Src2Color`/`Dst2Color` blend factors are rewritten to a single-source
  approximation. Games using dual-source for advanced blending will look
  different.
* `multiViewport` is clamped to the physical device's `maxViewports`
  (1 on Mali-G615). Geometry that relies on per-viewport state will only see
  the first viewport.
* Null descriptors are replaced with valid dummy resources at
  `vkUpdateDescriptorSets` time. Descriptors created through other paths
  (e.g. descriptor buffers) are not covered.
* The clip/cull-distance lowering pass comes from leegao's patched
  SPIRV-Tools. When DXVM is built against distro SPIRV-Tools the SPIR-V
  module is passed through unchanged; enable
  `DXVM_USE_PATCHED_SPIRV_TOOLS` and link the patched static libraries for
  full behavior.
