# DX12 via vkd3d-proton on Mali: requirements research

Milestone A (agreed 2026-12-07): BCnBench `--api=dx12` runs end-to-end
under Bannerlator with the DXVM wrapper (adapter found, capabilities
reported, DX12 verification suite completes). Real DX12 games and
performance parity are later milestones.

## How DX12 runs here

```
DX12 game (or BCnBench DX12)
  -> vkd3d-proton d3d12.dll (bundled with Bannerlator, 3.1-arm64ec)
  -> Vulkan through WineVulkan
  -> DXVM wrapper (this repo)
  -> Mali-G615 MC2 blob driver
```

vkd3d-proton implements D3D12 on Vulkan and shares DXGI with DXVK 2.1+.
It is developed for Proton and aggressively uses modern Vulkan. Its
hard driver requirements (upstream README, master):

- Vulkan 1.3
- Descriptor indexing with at least 1,000,000 update-after-bind
  descriptors for all types except uniform buffers; effectively all
  `VkPhysicalDeviceDescriptorIndexingFeatures`
- `samplerMirrorClampToEdge`
- `shaderDrawParameters`
- `VK_EXT_robustness2`
- `VK_KHR_push_descriptor`

Recommended (likely to become mandatory): `VK_EXT_image_view_min_lod`.
Highly recommended: `VK_EXT_mutable_descriptor_type` (or the VALVE
alias) and `VK_EXT_descriptor_buffer`.

The local panprobe requirement gate (`panprobe-dxvm/tests/vkd3d/
vkd3d_reqs.c`, derived from vkd3d-proton device creation checks plus
Wine vkd3d 1.18) additionally treats these as hard for the proton
build it targets: `maintenance5`, `maintenance6`,
`robustBufferAccess2`, `robustImageAccess2`, `nullDescriptor`,
`vertexAttributeInstanceRateDivisor/ZeroDivisor`,
`transformFeedbackQueries`, single-texel alignment for texel buffers,
`descriptorIndexing` and the non-uniform indexing features,
`descriptorBindingVariableDescriptorCount`, and 1M per-stage
update-after-bind descriptor limits (or descriptor buffers). Features
it uses without checking (soft in that gate, still crash if null):
`timelineSemaphore`, `bufferDeviceAddress`, `synchronization2`,
`dynamicRendering`.

## Mali-G615 MC2 raw capabilities vs requirements

Source: `Device probe/vulkan-info (1).json` in the workspace
(raw blob, driver v1.r44p1, Vulkan 1.3.247, 115 device extensions).

| Requirement | Raw Mali | Notes |
|---|---|---|
| Vulkan 1.3 | yes (1.3.247) | |
| Descriptor indexing (non-uniform texel/image, runtime arrays, variable count, partially bound) | yes via `VK_EXT_descriptor_indexing` | `VK_KHR_descriptor_indexing` name absent; EXT struct queries work |
| Update-after-bind descriptor limits | not in probe dump | must be queried on device (BCnBench probe); proton wants 1M |
| `samplerMirrorClampToEdge` | yes | Vulkan 1.2 feature struct |
| `shaderDrawParameters` | extension listed, feature bit not in dump | confirm on device |
| `VK_EXT_robustness2` (`robustBufferAccess2`, `robustImageAccess2`, `nullDescriptor`) | **no** | hard gap, see below |
| `VK_KHR_push_descriptor` | **no** | hard gap, see below |
| `VK_KHR_maintenance5` / `maintenance6` | **no** (maintenance1-4 yes) | wrapper already fakes both for DXVK: m6 commands emulated, m5 entrypoints hidden behind `DXVM_NO_MAINTENANCE5` / emulated bind-index |
| `timelineSemaphore` | yes | |
| `synchronization2`, `dynamicRendering` | yes (1.3 core) | |
| `bufferDeviceAddress` | yes | |
| `VK_EXT_vertex_attribute_divisor` | **no** | proton hard in panprobe list |
| `VK_EXT_transform_feedback` | yes | queries feature to confirm |
| `VK_KHR_draw_indirect_count` | yes | |
| `VK_EXT_mutable_descriptor_type` | **no** | recommended only |
| `VK_EXT_descriptor_buffer` / VALVE alias | **no** | recommended only |
| `VK_EXT_image_view_min_lod` | **no** | recommended; likely mandatory later |
| `VK_EXT_mesh_shader` | **no** | mesh-shader games will not run; probe-only tier |
| `VK_KHR_fragment_shading_rate` | yes | VRS support exists at Vulkan level |
| `VK_EXT_conservative_rasterization` | yes | |
| `VK_KHR_deferred_host_operations` | **no** | only affects pipeline creation latency |
| `maxPushConstantsSize` | 256 bytes | exactly the proton/D3D12 expectation ceiling |
| `maxBoundDescriptorSets` | 7 | low; vkd3d-proton merges heaps into few sets, this is workable |

## What most DX12 games exercise (and why BCnBench must simulate it)

Real games do not call the small D3D12 subset a tutorial uses. The
surface below is what shows up in shipping titles and what
vkd3d-proton translates; BCnBench should exercise the same paths so
failures surface in the benchmark instead of in a game:

1. **Descriptor heaps, not descriptor sets.** Games allocate CBV/SRV/UAV
   heaps with thousands to millions of descriptors and index them from
   shaders (bindless). This maps to Vulkan descriptor indexing with
   update-after-bind and non-uniform indexing.
2. **Root signatures** with descriptor tables, 32-bit root constants
   and static samplers. Root constants become push constants
   (256 byte ceiling) or push descriptors; descriptor tables become
   spliced descriptor sets.
3. **Resource barrier chains** with state transitions on every
   texture/buffer, including UAV barriers and aliasing barriers.
4. **Fences and timeline semantics.** D3D12 fence values map to
   timeline semaphores; games signal and wait across queues.
5. **Async compute and copy queues.** Compute-heavy post-processing
   runs on separate queues with queue-family ownership transfers.
6. **ExecuteIndirect with predication** for GPU-driven rendering:
   indirect draws whose arguments come from GPU buffers, guarded by
   predicates.
7. **UAV operations without format** (clears, counters, append/consume
   buffers) and typed UAV loads on many formats.
8. **Typeless and depth-stencil formats** with separate aspect views.
9. **BCn textures through D3D12** (BC1-BC7 uploads and reads), which is
   exactly the wrapper's ASTC transcode path under a different API.
10. **Feature queries games gate on:** ResourceBindingTier,
    TypedUAVLoadAdditionalFormats, ConservativeRasterizationTier,
    TiledResourcesTier, wave operations (SM 6.x), sampler feedback and
    variable-rate shading in newer titles. Ray tracing (DXR) is
    high-end only and out of scope for Mali.

## BCnBench DX12 simulation checklist (implementation input)

Device/caps probe, mirroring the proton hard list above:

- Query and report every hard item: apiVersion, descriptor indexing
  feature bits, update-after-bind limits per type, sampler mirror
  clamp, shader draw parameters, robustness2 trio, push descriptor,
  maintenance5/6, vertex attribute divisor, transform feedback
  queries, texel buffer alignment. Print as caps lines in the same
  style as the existing `*_Caps.txt` output.
- Report D3D12-side tiers as vkd3d sees them: ResourceBindingTier,
  TypedUAVLoadAdditionalFormats count, ConservativeRasterizationTier,
  TiledResourcesTier, shader model it negotiates.

Functional simulation, each producing a clear pass/fail row:

- Descriptor heap stress: allocate heaps of increasing size
  (1K, 64K, 1M where supported), write SRV/CBV/UAV entries, sample
  them from a compute shader by heap index (bindless readback).
- Root signature with 64 dword root constants (256 bytes), descriptor
  tables for CBV/SRV/UAV, and static samplers; render one quad.
- Fence timeline test: signal values from graphics and compute
  queues, wait on CPU and cross-queue, assert monotonic completion.
- Async compute: dispatch on the compute queue writing a buffer the
  graphics queue reads after a barrier.
- ExecuteIndirect: build an indirect draw argument buffer, predication
  counter zero and non-zero cases.
- UAV clear without format and typed UAV load on the format list
  vkd3d-proton expects (BCn formats included).
- Typeless depth-stencil: create D24S8 typeless, view as
  depth-only and stencil-only, render and read back depth.
- BCn through DX12: upload BC1/BC3/BC5/BC7 textures, sample and
  read back (this exercises the wrapper ASTC path via vkd3d).

Probe-only (report, do not fail):

- Mesh shader support, sampler feedback, variable-rate shading tiers,
  ray tracing caps. Expected on Mali today: mesh shaders and DXR
  absent, VRS present at Vulkan level.

## Wrapper implementation backlog (after probe data arrives)

1. **robustness2 / nullDescriptor.** The Mali blob has neither
   `VK_EXT_robustness2` nor the features. vkd3d-proton checks them at
   device creation. Options, in order of preference: confirm what the
   bundled 3.1-arm64ec build actually requires (it may degrade
   gracefully); if hard, spoof the features and emulate null
   descriptors by binding a dummy descriptor range (the standard
   trick: reserve a sink descriptor and point nulls at it), and rely
   on core `robustBufferAccess` (present) for access robustness.
2. **push descriptors.** Absent on Mali. vkd3d-proton uses push
   descriptors for root descriptor tables. Emulation in the wrapper:
   intercept `vkCmdPushDescriptorSetKHR`, materialize a real
   descriptor set from a pool and rewrite the bind. The wrapper
   already emulates maintenance6 descriptor commands, so the seam
   exists in `dxvm_device.c` procaddr handling.
3. **maintenance5/6 presentation.** Already faked for DXVK (emulated
   commands, hidden entrypoints, `vkGetDeviceImageSubresourceLayoutKHR`
   emulated since v0.4.45). Verify the same presentation satisfies
   vkd3d-proton device creation checks; adjust feature reporting in
   `dxvm_physical_device.c` if it probes differently than DXVK.
4. **vertex attribute divisor.** Absent as EXT; core 1.3 has it via
   `VK_KHR_vertex_attribute_divisor` promotion? Confirm feature bits
   on device; if absent, vkd3d may fall back or fail creation.
5. **Descriptor indexing via EXT name.** The blob exposes
   `VK_EXT_descriptor_indexing`; make sure enumeration/probing in the
   wrapper presents the KHR names vkd3d-proton looks for, or confirm
   it accepts the EXT alias.

## Sources

- vkd3d-proton upstream README (driver requirements), fetched
  2026-12-07 from HansKristian-Work/vkd3d-proton master.
- `panprobe-dxvm/tests/vkd3d/vkd3d_reqs.c` requirement gate derived
  from vkd3d-proton and Wine vkd3d 1.18 device creation code.
- `Device probe/vulkan-info (1).json` (workspace): raw Mali-G615 MC2
  capabilities, Vulkan 1.3.247, driver v1.r44p1.
- Bannerlator dxwrapper state from device logs: bundled vkd3d-proton
  3.1-arm64ec.
