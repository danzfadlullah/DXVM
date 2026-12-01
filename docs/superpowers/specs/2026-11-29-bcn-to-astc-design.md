# BCn → ASTC transcoding in DXVM (v0.3.x design)

## Intent and why

Mali-G615 MC2 has no native BC decode (`textureCompressionBC = 0`) but has
full ASTC LDR and HDR support plus `VK_EXT_astc_decode_mode` with
`decodeModeSharedExponent`. DXVM currently emulates BC by replacing the image
format with `R8G8B8A8_UNORM` (or `R16G16B16A16_SFLOAT` for BC6H) and decoding
the compressed blocks to texels on upload. That costs 64 bytes per 4x4 block
(BC1–BC5/BC7) or 128 bytes (BC6H) in VRAM and staging memory.

This work transcodes BC1–BC7 blocks directly to ASTC 4x4 blocks at upload time,
so the emulated image stays compressed. Target VRAM per 4x4 block is 16 bytes:
4x less for LDR, 8x less for BC6H.

## Goals

- All BC1–BC7 formats, including SRGB/SNORM/SFLOAT variants, use ASTC images.
- No application or DXVK changes: the hook stays inside DXVM's format
  substitution and `CmdCopyBufferToImage` interception.
- Keep D3D8, D3D9, D3D10 and D3D11 rendering as in v0.2.30.
- Keep the legacy BGRA8 path available only as an explicit debug flag, never as
  a silent fallback.

## Non-goals

- GPU compute ASTC encoder. That is a later experiment on a separate branch so
  it cannot damage the main source line.
- D3D12 / vkd3d-proton work, WSI changes, release/packaging changes.
- Posting anything to Mesa upstream GitLab.

## Anti-goals

- Silent software fallback that leaves an image in BGRA8 without a log.
- Regressing the AHB WSI handshake, fence namespacing, pipeline deep-copy, or
  depth-clip parity fixes from v0.2.30.
- Mutating DXVK-owned Vulkan structs or pNext chains.
- Setting `VK_INSTANCE_LAYERS`, `VK_LOADER_LAYERS_ENABLE`,
  `VK_LOADER_LAYERS_ALLOW`, `VK_LOADER_LAYERS_DISABLE`, or
  `MESA_VK_WSI_DEBUG`.

## Constraints

- Source lives in `src/vulkan/dxvm/` inside the local Mesa checkout. Mesa's
  `AGENTS.md` forbids AI changes in several unrelated driver directories; none
  are touched here. Any commit written by the assistant carries
  `Generated-by: LLM`.
- GitHub operations use `gh` CLI only.
- Device probe facts:
  - `textureCompressionASTC_LDR = 1`, `textureCompressionASTC_HDR = 1`.
  - `VK_EXT_astc_decode_mode`, `decodeModeSharedExponent = 1`.
  - ASTC 4x4 format features: sampled, transfer src/dst, blit src, filter
    linear. **No color attachment and no storage image support.**
  - BC feature is false.
- Current code facts:
  - `unwrap_vk_format_physical_device()` maps BC → RGBA8 / RGBA16F.
  - `DXVM_CreateImage()` adds `COLOR_ATTACHMENT | TRANSFER_DST | STORAGE` and
    `MUTABLE_FORMAT` to emulated images.
  - `DXVM_CmdCopyBufferToImage()` allocates a staging buffer of
    `width * height * target_texel_size`, runs a compute or host decoder, then
    copies staging → image.
  - `use_image_view` writes decoded texels directly into a storage image view;
    this is incompatible with ASTC.

## Approaches considered

1. **CPU transcode with vendored Basis Universal (chosen).** Vendor the
   Apache-2.0 `basisu_transcoder` subset, transcode BC blocks into ASTC blocks
   on the CPU at `CmdCopyBufferToImage` time, then do a normal compressed copy.
   Lowest implementation risk; BC1/BC3/BC7 have direct/near-lossless latent
   paths. Cost is CPU time during texture upload.

2. **GPU compute ASTC encoder (deferred).** New GLSL compute shaders would pack
   ASTC blocks from BC blocks. Avoids CPU stalls but requires implementing ASTC
   block modes, integer sequence encoding, endpoint modes, and HDR handling.
   Too risky for the main line; will be tried later on another branch.

3. **Hybrid GPU decode + CPU pack (rejected).** Keeps current compute decoders
   but still pays CPU packing cost and maintains two data paths.

## Design

### Vendored transcoder

- Add `src/vulkan/dxvm/third_party/basisu/` with the transcoder sources and
  Apache-2.0 license.
- Compile with `BASISD_SUPPORT_KTX2=0` so Zstd and container parsing are not
  pulled in. Add `-fno-strict-aliasing` as required by the Basis header.
- Add a thin wrapper `dxvm_astc.c/.h` exposing:
  `dxvm_transcode_bcn_to_astc(format, src_blocks, dst_blocks, region)`.
- Keep Basis state per calling thread; the existing copy hook is called from
  application threads.

### Format mapping

| Source | Target image format | Notes |
|---|---|---|
| BC1_RGB/RGBA UNORM/SRGB | `VK_FORMAT_ASTC_4x4_UNORM_BLOCK` / `_SRGB_BLOCK` | Direct/latent path preferred |
| BC2 UNORM/SRGB | `ASTC_4x4_UNORM_BLOCK` / `_SRGB_BLOCK` | Decode → `bc7f` → `fast_pack_astc` |
| BC3 UNORM/SRGB | `ASTC_4x4_UNORM_BLOCK` / `_SRGB_BLOCK` | Direct/latent path preferred |
| BC4/BC5 UNORM | `ASTC_4x4_UNORM_BLOCK` | Decode → `bc7f` → `fast_pack_astc` |
| BC4/BC5 SNORM | `ASTC_4x4_UNORM_BLOCK` | Accepted visual delta: signed → `[0,1]` |
| BC6H UFLOAT/SFLOAT | `VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK` | HDR; SFLOAT signed range needs explicit handling |
| BC7 UNORM/SRGB | `ASTC_4x4_UNORM_BLOCK` / `_SRGB_BLOCK` | `bc7u::fast_pack_astc`, near-lossless |

If a direct BC1/BC3 latent path is not available in the vendored revision, fall
back to decode → `bc7f` → `fast_pack_astc`; this is still ASTC, not a silent
BGRA8 fallback. The exact Basis API selection is left to the builder.

### Image creation

- Replace `unwrap_vk_format()` for BC images with `unwrap_vk_format_astc()`.
- `DXVM_BCN_LEGACY=1` is a whole-image decision made at `CreateImage`, not a
  per-region switch. An unaligned source row pitch is handled during transcode
  by reading with the padded pitch and writing tightly packed ASTC blocks; it
  does not downgrade the image to BGRA8.
- Capability hooks are in scope: `GetPhysicalDeviceFormatProperties`,
  `GetPhysicalDeviceImageFormatProperties` and `...2` must query the chosen ASTC
  format and report its real features. Remove synthesized `STORAGE_IMAGE_BIT`,
  `BLIT_SRC`, `STORAGE_TEXEL_BUFFER_BIT` and `VERTEX_BUFFER_BIT` for emulated BC.
- Keep `VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT`.
- Replace usage bits with `VK_IMAGE_USAGE_TRANSFER_DST_BIT |
  VK_IMAGE_USAGE_SAMPLED_BIT`. Do **not** request `COLOR_ATTACHMENT_BIT` or
  `STORAGE_BIT` for ASTC images; Mali does not support them for these formats.
- Patch `VkImageFormatListCreateInfo` to the chosen ASTC format.
- Patch image views from original BC format to `wimg->format`, as today.
- Track `wimg->is_bcn_astc` so the copy path can branch without guessing.

### Upload/copy path

- Staging buffer size: `ceil(width / 4) * ceil(height / 4) * 16`, with
  `bufferRowLength` / `bufferImageHeight` honored when they are nonzero and a
  multiple of 4. Unaligned pitches are read at their padded stride and written
  tightly packed; log a warning, but do not switch formats mid-image.
- Current path assumes one region per layer/mip (`layerCount == 1`,
  `imageExtent.depth == 1`), which is why the BGRA8 path has been stable.
  Preserve that assumption and add an explicit guard/log if it is ever violated.
- Map source BC buffer, transcode block-by-block into the ASTC staging buffer,
  flush, insert the existing compute→transfer barrier (renamed to
  host-write→transfer), then `CmdCopyBufferToImage` with `bufferRowLength = 0`.
- Disable `use_compute_shader` and `use_image_view` for ASTC images.
- Keep the current decode/compute/BGRA8 code behind
  `DXVM_BCN_LEGACY=1` for A/B debugging and for unsupported row-pitch cases.

### Diagnostics and tests

- Artifact dumping writes source BC blocks and output ASTC blocks. The old
  `ValidateBCn()` equality check against RGBA8 is disabled for the ASTC path;
  a software ASTC decode check may be added later.
- TDD order:
  1. RED: test format mapping, block count/staging size, and ASTC block header
     validity for known solid-color BC1/BC7 inputs.
  2. GREEN: implement `dxvm_astc.c/.h` and wire the copy path.
  3. Verify existing `test_dxvm_dispatch_duplicates.py` and
     `test_ahb_wsi_contract.py` still pass.
  4. Host smoke build, Android aarch64 build, package build.
- Contract test additions: emulated images must not request
  `COLOR_ATTACHMENT_BIT`/`STORAGE_BIT`; staging size must equal
  `blocks * 16`; legacy path only when flag is set or pitch is unaligned.

### Success criteria

- Build succeeds with vendored Basis subset on Android aarch64.
- All dispatch and contract tests pass.
- On Mali-G615 MC2: D3D8, D3D9, D3D10 and D3D11 still render; HUD shows
  `DXVM(Mali-G615 MC2)`; no visual regression versus v0.2.30, except the
  accepted BC4/BC5 SNORM normal-map delta.
- Measured VRAM for an identical texture set is at least 3x lower than the
  BGRA8 path for LDR BC and at least 6x lower for BC6H.
- No forbidden env var is required, and no WSI/fence/pipeline fix from v0.2.30
  is reverted.

## Decision: BC4/BC5 SNORM

Option (a) chosen: all BC1–BC7 use ASTC. BC4/BC5 SNORM is stored in ASTC
UNORM and read as `[0,1]` instead of `[-1,1]`. The resulting lighting delta is
accepted and must be documented in the README as a known limitation. No
shader-side remap is in scope.

## Left to the builder

- Exact Basis functions for direct BC1/BC3 transcode and the BC7 fast path in
  the vendored revision.
- Signed BC6H (`SFLOAT`) mapping to ASTC HDR, including whether a bias/remap is
  needed or whether to clamp with an explicit warning.
- Thread-state pooling and whether to cache transcoded blocks for repeated
  uploads of the same buffer.
- Final flag name and log wording.
- Whether to commit this design doc with the implementation or separately.
