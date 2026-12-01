# DXVM BCn Multi-Slice Copy Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make the DXVM BCn→ASTC copy path transcode every layer and depth slice, and use the correct block-compressed address arithmetic so array, 3D, and row-padded uploads reach the GPU intact.

**Architecture:** A small pure header (`dxvm_bcn_copy.h`) computes the block grid, source row stride, slice pitch and staging size from a `VkExtent3D` plus `VkBufferImageCopy` fields. The ASTC branch of `dxvm_CmdCopyBufferToImage` uses it to size the staging buffer, walks every slice, and hands one tightly packed multi-slice copy to the driver.

**Tech Stack:** C (Mesa Vulkan layer), `vkCmdCopyBufferToImage`, host-compiled C test harness driven from a Python test script.

**Spec:** `docs/superpowers/specs/2026-12-01-bcnbench-test-design.md` (section 6.9)

## Global Constraints

- Build: `cd /root/workspace/mesa && ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so`
- Tests run as plain scripts: `python3 tests/dxvm/<file>.py` (no pytest).
- Output library name stays `libvulkan_wrapper.so`; no layer env, no silent software fallback.
- ASTC payload is always 16 bytes per 4x4 block; BCn block size is 8 for BC1/BC4, 16 for everything else (`get_bc_block_size`).
- `VkBufferImageCopy::bufferRowLength` and `bufferImageHeight` are in **texels** for all formats, including block-compressed ones; convert to blocks with `(value + 3) / 4` (`0` still means tightly packed, falling back to `blocks_x`/`blocks_y`).
- Do not touch the legacy path (`DXVM_BCN_LEGACY=1`) or the compute-shader/image-view branches.
- Keep changes surgical: no unrelated refactors, no reformatting of untouched lines.
- Commits carry the Mesa trailer `Generated-by: LLM`.

## Review Focus

- Upload with a padded `bufferRowLength` in texels (for example 36 for a 32-texel-wide image): the `(value + 3) / 4` conversion must turn it into 9 blocks. Omitting the conversion leaves 36 as the block stride and makes every row read four times too far.
- Array upload where `layerCount > 1` and `bufferImageHeight` is set: slice pitch must be `rowLength * imageHeight * block_size`, not `rowLength * extent.height`.
- 3D upload with `extent.depth > 1`: every slice must be transcoded, and the staging buffer must be big enough that the final copy cannot read past it.
- BC1/BC4 (8-byte blocks) mixed with BC2/BC3/BC5/BC6H/BC7 (16-byte blocks): the same layout code must produce the right pitch for both.
- `bufferOffset` non-zero combined with `layerCount > 1`: every slice offset is relative to the mapped source pointer, never to absolute buffer memory.

---

### Task 1: Block-compressed copy layout header

**Files:**
- Create: `src/vulkan/dxvm/dxvm_bcn_copy.h`
- Test: `tests/dxvm/test_bcn_copy_layout_host.py`

**Interfaces:**
- Consumes: nothing.
- Produces:
  - `struct dxvm_bcn_copy_layout { uint32_t blocks_x, blocks_y, layers, depth, row_stride_blocks, image_height_blocks, block_size; uint64_t slice_pitch_bytes, staging_bytes; }`
  - `static inline struct dxvm_bcn_copy_layout dxvm_bcn_copy_layout(VkExtent3D extent, uint32_t layerCount, uint32_t bufferRowLength, uint32_t bufferImageHeight, uint32_t block_size);`
  - `static inline uint64_t dxvm_bcn_slice_offset(const struct dxvm_bcn_copy_layout *layout, uint32_t slice);`

- [ ] **Step 1: Write the failing host test**

Create `tests/dxvm/test_bcn_copy_layout_host.py`. It must compile a C program that includes `dxvm_bcn_copy.h` (with `-I src/vulkan/dxvm -I include`) and assert these cases:

```c
/* name, extent, layers, rowLength(texels), imageHeight(texels), blockSize -> rowStride, imgHeight, slicePitch, staging */
{ "tight-bc1",     {32,32,1}, 1, 0,  0,  8,  8,  8,  512,  1024 },
{ "padded-bc3",    {32,32,1}, 1, 48, 40, 16, 12, 10, 1920, 1024 },
{ "rowlen-texels", {32,32,1}, 1, 36, 0,  8,  9,  8,  576,  1024 },
{ "array2-bc1",    {64,64,1}, 2, 0,  0,  8,  16, 16, 2048, 8192 },
{ "array2-padded", {64,64,1}, 2, 80, 72, 8,  20, 18, 2880, 8192 },
{ "depth3-bc1",    {16,16,3}, 1, 0,  0,  8,  4,  4,  128,  768 },
{ "odd-bc7",       {13,7,1},  1, 0,  0,  16, 4,  2,  128,  128 }
```

Non-zero `bufferRowLength`/`bufferImageHeight` are at least the corresponding extent and a multiple of 4, as Vulkan valid usage requires.

Also assert `dxvm_bcn_slice_offset(&layout, 1) == slice_pitch_bytes` and that a zero `layerCount`/`depth` is treated as 1.

Run it and confirm it fails because the header does not exist:

```
cd /root/workspace/mesa && python3 tests/dxvm/test_bcn_copy_layout_host.py
```
Expected: FAIL, `dxvm_bcn_copy.h not found`.

- [ ] **Step 2: Add the header with the current (wrong) arithmetic moved in**

Create `src/vulkan/dxvm/dxvm_bcn_copy.h` containing the struct and both functions, but with the arithmetic the layer uses today: `row_stride_blocks = bufferRowLength` when `bufferRowLength` is non-zero, `image_height_blocks = blocks_y` always (imageHeight ignored), and `staging_bytes` without `layers`/`depth`.

Run the test again. Expected: FAIL on `rowlen-texels` (got 36, want 9), `padded-bc3` (row/imageHeight wrong), `array2-bc1` and `depth3-bc1` (staging too small).

- [ ] **Step 3: Implement the correct layout**

Replace the arithmetic with:

```
row_stride_blocks   = bufferRowLength ? (bufferRowLength + 3) / 4 : blocks_x;
image_height_blocks = bufferImageHeight ? (bufferImageHeight + 3) / 4 : blocks_y;
slice_pitch_bytes   = (uint64_t)row_stride_blocks * image_height_blocks * block_size;
staging_bytes       = (uint64_t)blocks_x * blocks_y * 16 * layers * depth;
layers              = layerCount ? layerCount : 1;
depth               = extent.depth ? extent.depth : 1;
blocks_x            = (extent.width + 3) / 4;
blocks_y            = (extent.height + 3) / 4;
```

`dxvm_bcn_slice_offset` returns `(uint64_t)slice * layout->slice_pitch_bytes`.

- [ ] **Step 4: Run the test to verify it passes**

```
cd /root/workspace/mesa && python3 tests/dxvm/test_bcn_copy_layout_host.py
```
Expected: PASS for all seven cases.

- [ ] **Step 5: Commit**

```bash
git add src/vulkan/dxvm/dxvm_bcn_copy.h tests/dxvm/test_bcn_copy_layout_host.py
git commit -m "vulkan/dxvm: add block-compressed copy layout helper"
```

---

### Task 2: Use the layout helper in the ASTC copy path

**Files:**
- Modify: `src/vulkan/dxvm/dxvm_device.c:1644-1725`
- Test: `tests/dxvm/test_bcn_copy_path_layout.py`

**Interfaces:**
- Consumes: `dxvm_bcn_copy_layout()`, `struct dxvm_bcn_copy_layout` from Task 1.
- Produces: the ASTC branch computes `layout` once per region and passes `layout.blocks_x`, `layout.blocks_y`, `layout.row_stride_blocks` to `dxvm_transcode_bcn_to_astc()`.

- [ ] **Step 1: Write the failing source test**

Create `tests/dxvm/test_bcn_copy_path_layout.py` (same style as `tests/dxvm/test_bcn_astc.py`: read the file, assert substrings) checking that `dxvm_device.c`:

- includes `"dxvm_bcn_copy.h"`,
- calls `dxvm_bcn_copy_layout(`,
- checks that `dxvm_bcn_copy.h` performs the texel→block conversion (both `(bufferRowLength + 3) / 4` and `(bufferImageHeight + 3) / 4`),
- sizes the staging buffer from `layout.staging_bytes`,
- uses `layout.row_stride_blocks` as the stride argument to `dxvm_transcode_bcn_to_astc`.

Run: `python3 tests/dxvm/test_bcn_copy_path_layout.py` — expected FAIL on all four checks.

- [ ] **Step 2: Replace the inline arithmetic**

In the ASTC branch, after the source-mapping succeeds and before the staging buffer is created:

```c
uint32_t layer_count = region->imageSubresource.layerCount;
if (layer_count == VK_REMAINING_ARRAY_LAYERS) {
   layer_count = wimg->vk.array_layers - region->imageSubresource.baseArrayLayer;
}

struct dxvm_bcn_copy_layout layout = dxvm_bcn_copy_layout(
   region->imageExtent,
   layer_count,
   region->bufferRowLength,
   region->bufferImageHeight,
   get_bc_block_size(wimg->original_format));
```

Use `layout.staging_bytes` for `CreateStagingBuffer`, and pass `layout.blocks_x`, `layout.blocks_y`, `layout.row_stride_blocks` to `dxvm_transcode_bcn_to_astc`. Keep `blocks_x`, `blocks_y`, and `block_count` for the diagnostic marker output.

- [ ] **Step 3: Run the tests**

```
python3 tests/dxvm/test_bcn_copy_path_layout.py
python3 tests/dxvm/test_bcn_astc.py
python3 tests/dxvm/test_bcn_astc_behavior.py
python3 tests/dxvm/test_bcn_snorm_host.py
```
Expected: all PASS.

- [ ] **Step 4: Build**

```
cd /root/workspace/mesa && ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so
```
Expected: links, no new warnings from `dxvm_device.c`.

- [ ] **Step 5: Commit**

```bash
git add src/vulkan/dxvm/dxvm_device.c tests/dxvm/test_bcn_copy_path_layout.py
git commit -m "vulkan/dxvm: use block-compressed layout in the ASTC copy path"
```

---

### Task 3: Transcode every layer and slice

**Files:**
- Modify: `src/vulkan/dxvm/dxvm_device.c:1644-1819`
- Test: `tests/dxvm/test_bcn_multi_slice.py`

**Interfaces:**
- Consumes: `layout.layers`, `layout.depth`, `layout.staging_bytes`, `dxvm_bcn_slice_offset()` from Tasks 1 and 2.
- Produces: one staging buffer holding `layers * depth` ASTC payloads, packed slice after slice; the final `VkBufferImageCopy` keeps the original `layerCount`/`extent.depth`.

- [ ] **Step 1: Write the failing source test**

Create `tests/dxvm/test_bcn_multi_slice.py` asserting that `dxvm_device.c`:

- no longer contains `"only first layer will be transcoded"` or `"only first slice will be transcoded"`,
- contains a loop bounded by `layout.layers * layout.depth`,
- calls `dxvm_bcn_slice_offset(`,
- derives each slice pointer from the already-offset mapped pointer (`srcData`), so a
  non-zero `bufferOffset` applies to every slice,
- accumulates the transcode result across slices (`transcode_ok &=`),
- keeps `local_region.imageSubresource.layerCount` and `local_region.imageExtent.depth` from the application region (i.e. does not set them to 1).

Run: expected FAIL on the removed strings and the missing loop.

- [ ] **Step 2: Implement the loop**

Replace the single transcode call with:

```c
bool transcode_ok = true;
uint32_t slices = layout.layers * layout.depth;
for (uint32_t slice = 0; slice < slices; slice++) {
   const uint8_t *src_slice = (const uint8_t *)srcData +
                              dxvm_bcn_slice_offset(&layout, slice);
   uint8_t *dst_slice = (uint8_t *)dstData +
                        (uint64_t)slice * layout.blocks_x * layout.blocks_y * 16;
   transcode_ok &= dxvm_transcode_bcn_to_astc(
      wimg->original_format, src_slice, dst_slice,
      layout.blocks_x, layout.blocks_y, layout.row_stride_blocks);
}
```

Delete the two "only first ..." diagnostic guards. After the loop, emit the existing call-site `[BCN-ASTC]` marker once per region with `transcode=ok|fail` based on `transcode_ok`.

- [ ] **Step 3: Run the tests**

```
python3 tests/dxvm/test_bcn_multi_slice.py
python3 tests/dxvm/test_bcn_copy_path_layout.py
python3 tests/dxvm/test_bcn_astc.py
python3 tests/dxvm/test_bcn_astc_behavior.py
python3 tests/dxvm/test_bcn_snorm_host.py
```
Expected: all PASS.

- [ ] **Step 4: Build and package**

```
cd /root/workspace/mesa && ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so
python3 /tmp/opencode/package_dxvm.py --so mesa/build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so \
  --out /root/workspace/dxvm-v0.3.0-bcn-astc-r5.tzst
```
Expected: package written with a printed sha256.

- [ ] **Step 5: Commit**

```bash
git add src/vulkan/dxvm/dxvm_device.c tests/dxvm/test_bcn_multi_slice.py
git commit -m "vulkan/dxvm: transcode every layer and depth slice"
```

---

### Task 4: Device verification

**Files:**
- Modify: nothing (verification only; record results in the commit message or the spec).

**Interfaces:**
- Consumes: `dxvm-v0.3.0-bcn-astc-r5.tzst` from Task 3.
- Produces: evidence that array/3D uploads are transcoded and that nothing regressed.

- [ ] **Step 1: Install r5 and run Need for Speed Most Wanted** with `DXVM_BCN_ASTC_DIAG=1`.

Check `Wrapper/dxvm_log_*.speed.exe.*.txt`:

```
grep -c "transcode=fail" <log>     # expect 0
grep -c "transcode=ok"   <log>     # expect > 0
grep -cE "Unhandled exception|page fault" wine_debug.log   # expect 0
```

- [ ] **Step 2: Run the existing BCnBench x32 and x64** and confirm the four formats still report `transcode=ok` with no crash.

- [ ] **Step 3: Upstream the result**

If a case fails, capture the fresh `wine_debug.log`, the DXVM log, and the exact `RESULT` line before changing code. Otherwise record the log filenames, marker counts, and package sha256 in the Task 4 commit, then hand off to the BCnBench plan.