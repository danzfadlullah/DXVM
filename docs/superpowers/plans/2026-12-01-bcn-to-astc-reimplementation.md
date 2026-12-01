# BCn to ASTC Reimplementation Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Reimplement BC1–BC7 → ASTC 4x4 transcoding on the validated v0.2.45 DXVM baseline.

**Architecture:** Vendor the Apache-2.0 Basis Universal v2_50 transcoder subset, add a thin `dxvm_astc` wrapper (including a custom BC6H→ASTC HDR path), and replace DXVM's BGRA8/RGBA16F substitution and upload decode with compressed ASTC copies. The legacy path stays behind `DXVM_BCN_LEGACY=1`.

**Tech Stack:** C/C++, Vulkan 1.3, Mesa DXVM ICD, Basis Universal v2_50, Meson, standalone Python contract tests, host-compiled C++ behavior harness.

**Spec:** `docs/superpowers/specs/2026-12-01-bcn-to-astc-reimplementation-design.md`

## Global Constraints

- Branch: `bcn-astc-v03`, created from `fix-nfs-mapmemory2` (v0.2.45). Do not copy product code from the old `bcn-astc` branch; fetch Basis only from upstream.
- Never set `VK_INSTANCE_LAYERS`, `VK_LOADER_LAYERS_ENABLE`, `VK_LOADER_LAYERS_ALLOW`, `VK_LOADER_LAYERS_DISABLE`, or `MESA_VK_WSI_DEBUG`.
- Output filename remains `libvulkan_wrapper.so`; GitHub operations use `gh` CLI only; no Mesa upstream posts.
- Every assistant commit ends with `Generated-by: LLM`.
- Mesa AI-restricted directories are untouched.
- Basis defines: `BASISD_SUPPORT_KTX2=0`, `BASISD_SUPPORT_KTX2_ZSTD=0`, `-fno-strict-aliasing`.
- ASTC 4x4 block is 16 bytes; staging is `ceil(w/4) * ceil(h/4) * 16`.
- BC6H maps to `VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK`; no silent RGBA16F fallback.
- BC4/BC5 SNORM maps to ASTC UNORM `[0,1]` with an explicit accepted-delta log.
- `DXVM_BCN_ASTC_DIAG=1` emits the runtime marker `[BCN-ASTC] format=<vkformat> blocks=<n> staging=<bytes> stride=<blocks> transcode=ok|fail`.
- `DXVM_BCN_ARTIFACTS=1` dumps source BC and output ASTC blocks via the existing artifact path.
- Keep all v0.2.45 fixes: SPIR-V clip/cull lowering, memory-type mask, dedicated-OPTIMAL skip, AHB WSI diagnostics, API 35 build.
- Target is a local test build `dxvm-v0.3.0-bcn-astc.tzst`; no GitHub release or tag yet.

## Review Focus

- Unaligned `bufferRowLength`: read at padded source stride, write tightly packed ASTC blocks, never downgrade format — pinned in Task 5.
- Emulated image usage: ASTC supports sampled/transfer only, never `COLOR_ATTACHMENT_BIT` or `STORAGE_BIT` — pinned in Task 4.
- Capability hooks: report real ASTC features, not synthesized RGBA8 storage/blit/vertex bits — pinned in Task 4.
- `layerCount > 1` / `imageExtent.depth > 1`: guard and log instead of corrupting arrays — pinned in Task 5.
- BC6H: custom unpack/ASTC HDR packing must be exercised, not skipped through legacy fallback — pinned in Tasks 3 and behavior test.
- Observability: every ASTC upload must emit the grep-able `[BCN-ASTC]` marker when `DXVM_BCN_ASTC_DIAG=1` — pinned in Task 5 and documented in Task 6.

## File Structure

- `src/vulkan/dxvm/third_party/basisu/` — vendored upstream Basis v2_50 transcoder subset and license.
- `src/vulkan/dxvm/dxvm_astc.h/.cpp` — transcode wrapper; no Vulkan dispatch logic.
- `src/vulkan/dxvm/dxvm_private.h` — pure format/block helpers.
- `src/vulkan/dxvm/dxvm_image.c` — ASTC format substitution and image usage.
- `src/vulkan/dxvm/dxvm_physical_device.c` — capability hooks and emulation flags.
- `src/vulkan/dxvm/dxvm_device.c` — ASTC copy path and legacy branch.
- `src/vulkan/dxvm/meson.build` — Basis static library and link wiring.
- `tests/dxvm/test_bcn_astc.py` — source-contract tests.
- `tests/dxvm/test_bcn_astc_behavior.py` — host-compiled C++ behavior harness.
- `docs/dxvm/README.md`, `docs/dxvm/gap-matrix.md` — format table and known deltas.

---

### Task 1: Vendor Basis Universal transcoder subset

**Files:**
- Create: `src/vulkan/dxvm/third_party/basisu/*`
- Modify: `src/vulkan/dxvm/meson.build`
- Test: `tests/dxvm/test_bcn_astc.py`

**Interfaces:**
- Consumes: nothing.
- Produces: Meson target `dxvm_basisu`, include dir `src/vulkan/dxvm/third_party/basisu`.

- [ ] **Step 1: Write the failing test**

Add `test_basisu_vendored()`: assert `LICENSE` contains `Apache License`; assert files `basisu_transcoder.cpp`, `basisu_transcoder.h`, `basisu_transcoder_internal.h`, `basisu_file_headers.h`, `basisu_transcoder_uastc.h`, `basisu.h`, `basisu_astc_hdr_core.h`, `basisu_transcoder_tables_astc.inc` exist; assert `meson.build` contains `dxvm_basisu`, `BASISD_SUPPORT_KTX2=0`, `BASISD_SUPPORT_KTX2_ZSTD=0`, `-fno-strict-aliasing`.

- [ ] **Step 2: Run it and verify RED**

Run: `python3 tests/dxvm/test_bcn_astc.py test_basisu_vendored`
Expected: FAIL on missing Basis file.

- [ ] **Step 3: Fetch upstream v2_50 and wire Meson**

Use `gh api repos/BinomialLLC/basis_universal/tarball/v2_50` to obtain the upstream tarball; copy only the required transcoder subset files into `src/vulkan/dxvm/third_party/basisu/` and add its Apache-2.0 `LICENSE`. Add `static_library('dxvm_basisu', ...)` with the three Basis defines and add it to the DXVM link dependencies, preserving `-DDXVM_USE_PATCHED_SPIRV_TOOLS`.

- [ ] **Step 4: Run it and verify GREEN**

Run: `python3 tests/dxvm/test_bcn_astc.py test_basisu_vendored`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add src/vulkan/dxvm/third_party/basisu src/vulkan/dxvm/meson.build tests/dxvm/test_bcn_astc.py
git commit -m "feat(dxvm): vendor Basis Universal transcoder" -m "Generated-by: LLM"
```

### Task 2: ASTC format and block helpers

**Files:**
- Modify: `src/vulkan/dxvm/dxvm_private.h`
- Test: `tests/dxvm/test_bcn_astc.py`

**Interfaces:**
- Consumes: existing `is_bc123_image_format()`, `is_bc4567_image_format()`.
- Produces: `static VkFormat dxvm_bcn_to_astc_format(VkFormat format)`, `static uint32_t dxvm_bcn_astc_block_count(uint32_t width, uint32_t height)`, `static bool dxvm_bcn_astc_enabled(void)`.

- [ ] **Step 1: Write the failing test**

Add `test_format_mapping()`: assert the three helper names exist in `dxvm_private.h`; assert `VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK`, `VK_FORMAT_ASTC_4x4_SRGB_BLOCK`, `BC4_SNORM`, and `((width + 3) / 4) * ((height + 3) / 4)` appear.

- [ ] **Step 2: Run it and verify RED**

Run: `python3 tests/dxvm/test_bcn_astc.py test_format_mapping`
Expected: FAIL on missing helper.

- [ ] **Step 3: Implement helpers**

Map BC1–BC5/BC7 UNORM→ASTC_4x4_UNORM, SRGB→ASTC_4x4_SRGB, BC6H UFLOAT/SFLOAT→ASTC_4x4_SFLOAT; `dxvm_bcn_astc_enabled()` returns `!CHECK_FLAG("DXVM_BCN_LEGACY")`.

- [ ] **Step 4: Run it and verify GREEN**

Run: `python3 tests/dxvm/test_bcn_astc.py test_format_mapping`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add src/vulkan/dxvm/dxvm_private.h tests/dxvm/test_bcn_astc.py
git commit -m "feat(dxvm): add BCn to ASTC format helpers" -m "Generated-by: LLM"
```

### Task 3: Transcode wrapper including BC6H HDR

**Files:**
- Create: `src/vulkan/dxvm/dxvm_astc.h`
- Create: `src/vulkan/dxvm/dxvm_astc.cpp`
- Test: `tests/dxvm/test_bcn_astc.py`, `tests/dxvm/test_bcn_astc_behavior.py`

**Interfaces:**
- Consumes: Task 1 `dxvm_basisu`, Task 2 `dxvm_bcn_to_astc_format()`.
- Produces: `bool dxvm_transcode_bcn_to_astc(VkFormat format, const void *src_blocks, void *dst_blocks, uint32_t blocks_x, uint32_t blocks_y, uint32_t src_row_stride_in_blocks)`.

- [ ] **Step 1: Write the failing tests**

Add `test_transcode_wrapper()` source assertions: `dxvm_transcode_bcn_to_astc` in header, `fast_pack_astc`, `bc7f`, `basisu_transcoder_init`, `[BCN-ASTC]`, and an explicit BC6H HDR branch in `.cpp`; assert no `"legacy RGBA16F path"` remains in the wrapper. Add a host behavior harness that runs known BC1, BC7, BC4 SNORM and BC6H UFLOAT blocks, checks `blocks_x*blocks_y*16` output bytes, guard bytes unchanged, and deterministic repeated calls.

- [ ] **Step 2: Run tests and verify RED**

Run: `python3 tests/dxvm/test_bcn_astc.py test_transcode_wrapper && python3 tests/dxvm/test_bcn_astc_behavior.py`
Expected: FAIL on missing wrapper.

- [ ] **Step 3: Implement wrapper**

Use Basis `bc7u::fast_pack_astc()` for BC7 and decode→`bc7f`→`fast_pack_astc` for BC2/BC4/BC5 UNORM; use direct/latent BC1/BC3 path when present in v2_50, otherwise decode→`bc7f`→`fast_pack_astc`. Implement the BC6H unpack + ASTC HDR packing path explicitly, with an info log if signed range handling clamps or biases. Initialize Basis once via a thread-safe static initializer.

- [ ] **Step 4: Run tests and verify GREEN**

Run both commands from Step 2. Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add src/vulkan/dxvm/dxvm_astc.h src/vulkan/dxvm/dxvm_astc.cpp tests/dxvm/test_bcn_astc.py tests/dxvm/test_bcn_astc_behavior.py
git commit -m "feat(dxvm): add BCn to ASTC transcode wrapper" -m "Generated-by: LLM"
```

### Task 4: Image creation and capability hooks

**Files:**
- Modify: `src/vulkan/dxvm/dxvm_image.c`
- Modify: `src/vulkan/dxvm/dxvm_physical_device.c`
- Test: `tests/dxvm/test_bcn_astc.py`

**Interfaces:**
- Consumes: Task 2 helpers, Task 3 wrapper header.
- Produces: `wimg->is_bcn_astc` flag; emulated images use ASTC with sampled/transfer usage only.

- [ ] **Step 1: Write the failing tests**

Add `test_image_creation_astc()`: assert `dxvm_bcn_to_astc_format`, `wimg->is_bcn_astc = true`, and `create_info->usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT` in `dxvm_image.c`. Add `test_capability_hooks_astc()`: in the body of `DXVM_GetPhysicalDeviceFormatProperties`, assert no `STORAGE_IMAGE_BIT`, `BLIT_SRC`, `STORAGE_TEXEL_BUFFER_BIT`, or `VERTEX_BUFFER_BIT` is synthesized for emulated BC.

- [ ] **Step 2: Run tests and verify RED**

Run: `python3 tests/dxvm/test_bcn_astc.py test_image_creation_astc && python3 tests/dxvm/test_bcn_astc.py test_capability_hooks_astc`
Expected: FAIL.

- [ ] **Step 3: Implement image changes**

In `DXVM_CreateImage`, use `dxvm_bcn_to_astc_format()`, set `wimg->is_bcn_astc`, keep `MUTABLE_FORMAT`, patch `VkImageFormatListCreateInfo` to the ASTC format, and patch image views to `wimg->format`.

- [ ] **Step 4: Implement capability changes**

In `DXVM_GetPhysicalDeviceFormatProperties`, `DXVM_GetPhysicalDeviceImageFormatProperties` and `...2`, query the ASTC target format and return its real features without synthesized storage/blit/vertex bits.

- [ ] **Step 5: Run tests and verify GREEN**

Run both commands from Step 2. Expected: PASS.

- [ ] **Step 6: Commit**

```bash
git add src/vulkan/dxvm/dxvm_image.c src/vulkan/dxvm/dxvm_physical_device.c tests/dxvm/test_bcn_astc.py
git commit -m "feat(dxvm): use ASTC images for BCn emulation" -m "Generated-by: LLM"
```

### Task 5: Copy-path transcode

**Files:**
- Modify: `src/vulkan/dxvm/dxvm_device.c`
- Test: `tests/dxvm/test_bcn_astc.py`

**Interfaces:**
- Consumes: Task 3 `dxvm_transcode_bcn_to_astc()`, Task 4 `wimg->is_bcn_astc`, Task 2 `dxvm_bcn_astc_block_count()`.
- Produces: ASTC staging buffer and `CmdCopyBufferToImage` into ASTC image; legacy branch only under `DXVM_BCN_LEGACY`.

- [ ] **Step 1: Write the failing test**

Add `test_copy_path_astc()`: assert `dxvm_transcode_bcn_to_astc`, `dxvm_bcn_astc_block_count`, `layerCount > 1`, `VK_ACCESS_HOST_WRITE_BIT`, `DXVM_BCN_ASTC_DIAG`, `[BCN-ASTC]`, and `RecordBCnArtifacts` appear in the ASTC branch; assert `ValidateBCn` is absent from that branch; assert `use_compute_shader = false` and `use_image_view = false` in the legacy branch.

- [ ] **Step 2: Run it and verify RED**

Run: `python3 tests/dxvm/test_bcn_astc.py test_copy_path_astc`
Expected: FAIL.

- [ ] **Step 3: Implement copy path**

For `wimg->is_bcn_astc`: allocate `dxvm_bcn_astc_block_count(width, height) * 16` staging; map source and call the wrapper with stride derived from `bufferRowLength`; flush with `VK_ACCESS_HOST_WRITE_BIT`; copy with `bufferRowLength = 0`. When `DXVM_BCN_ASTC_DIAG=1`, log `[BCN-ASTC] format=<vkformat> blocks=<n> staging=<bytes> stride=<blocks> transcode=ok|fail`. Guard/log `layerCount > 1` or `depth > 1`. Disable compute/image-view paths. Skip `ValidateBCn()` for ASTC; keep legacy path only when `DXVM_BCN_LEGACY` is set.

- [ ] **Step 4: Run it and verify GREEN**

Run: `python3 tests/dxvm/test_bcn_astc.py test_copy_path_astc`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add src/vulkan/dxvm/dxvm_device.c tests/dxvm/test_bcn_astc.py
git commit -m "feat(dxvm): transcode BCn uploads to ASTC blocks" -m "Generated-by: LLM"
```

### Task 6: Documentation and full verification

**Files:**
- Modify: `docs/dxvm/README.md`, `docs/dxvm/gap-matrix.md`
- Test: all `tests/dxvm/*.py`

**Interfaces:**
- Consumes: all prior tasks.

- [ ] **Step 1: Write the failing test**

Add `test_documented_bcn_astc()`: assert `docs/dxvm/README.md` contains `BC4/BC5 SNORM`, `ASTC UNORM`, `BC6H`, `ASTC_4x4_SFLOAT_BLOCK`, `DXVM_BCN_LEGACY`, `DXVM_BCN_ASTC_DIAG`, `[BCN-ASTC]`, and `Wrapper/dxvm_log_*.txt`; assert `docs/dxvm/gap-matrix.md` contains `ASTC`.

- [ ] **Step 2: Run it and verify RED**

Run: `python3 tests/dxvm/test_bcn_astc.py test_documented_bcn_astc`
Expected: FAIL.

- [ ] **Step 3: Document limitations and format table**

Add the BCn→ASTC 4x4 mapping including BC6H SFLOAT, accepted BC4/BC5 SNORM delta, and `DXVM_BCN_LEGACY=1` to both docs. Document the proof procedure: set `DXVM_BCN_ASTC_DIAG=1`, run the game, grep `Wrapper/dxvm_log_*.txt` for `[BCN-ASTC]` and confirm `transcode=ok` with the expected `blocks` and `staging` values; optionally set `DXVM_BCN_ARTIFACTS=1` to compare source BC and output ASTC blocks.

- [ ] **Step 4: Run the full contract suite**

Run: `for t in tests/dxvm/test_*.py; do python3 "$t" || exit 1; done`
Expected: all PASS; note the host-only `test_dxvm_entrypoints.py` architecture skip if applicable.

- [ ] **Step 5: Build and package**

Run: `ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so` then `python3 /tmp/opencode/package_dxvm.py --so build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so --out /root/workspace/dxvm-v0.3.0-bcn-astc.tzst`
Expected: `.so` and `.tzst` produced; no VVL or layer env required.

- [ ] **Step 6: Commit and hand off**

```bash
git add docs/dxvm/README.md docs/dxvm/gap-matrix.md
git commit -m "docs(dxvm): document BCn to ASTC mapping" -m "Generated-by: LLM"
```

Device verification on Mali-G615 MC2 (AIO Graphics Test + NFS Most Wanted Black Edition render, HUD `DXVM(Mali-G615 MC2)`, VRAM measurement, SNORM visual QA) remains with the partner after this plan is executed.
