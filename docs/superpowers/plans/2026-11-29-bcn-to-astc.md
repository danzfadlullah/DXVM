# BCn → ASTC Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Transcode BC1–BC7 textures to ASTC 4x4 on upload so DXVM images stay compressed on Mali.

**Architecture:** Vendor the Apache-2.0 Basis Universal transcoder subset into `src/vulkan/dxvm/third_party/basisu/`, add a thin `dxvm_astc` wrapper, and replace the BGRA8 format substitution and copy-time decode with ASTC block transcoding. The legacy BGRA8 path stays behind `DXVM_BCN_LEGACY=1`.

**Tech Stack:** C/C++, Vulkan 1.3, Mesa DXVM ICD, Basis Universal v2.50 transcoder, Meson, pytest-style source contract tests.

**Spec:** `docs/superpowers/specs/2026-11-29-bcn-to-astc-design.md`

## Global Constraints

- Never set `VK_INSTANCE_LAYERS`, `VK_LOADER_LAYERS_ENABLE`, `VK_LOADER_LAYERS_ALLOW`, `VK_LOADER_LAYERS_DISABLE`, or `MESA_VK_WSI_DEBUG`.
- Keep the output filename `libvulkan_wrapper.so`.
- Use `gh` CLI only for GitHub operations; never post to Mesa upstream GitLab.
- Every commit written by the assistant ends with `Generated-by: LLM`.
- Do not modify `src/asahi`, `src/gallium/drivers/asahi`, `src/gallium/drivers/nouveau`, `src/gallium/drivers/panfrost`, `src/imagination`, `src/intel/compiler/jay`, `src/nouveau`, `src/panfrost`, or `src/poly`.
- Basis compile defines: `BASISD_SUPPORT_KTX2=0`, plus `-fno-strict-aliasing` on the Basis source.
- ASTC 4x4 block is 16 bytes; staging size is `blocks_x * blocks_y * 16`.
- BC4/BC5 SNORM → ASTC UNORM `[0,1]` delta is accepted and documented; no shader remap.
- The GPU-compute ASTC encoder stays on a separate branch and is not part of this plan.

## Review Focus

- Unaligned `bufferRowLength`: must read at padded source stride and write tightly packed ASTC blocks, never silently downgrade the image — pinned in Task 5.
- Emulated image usage: must not request `COLOR_ATTACHMENT_BIT` or `STORAGE_BIT` because Mali ASTC supports sampled/transfer only — pinned in Task 4.
- Capability hooks: must report ASTC's real format features, not synthesized RGBA8 storage/blit/vertex bits — pinned in Task 4.
- `layerCount > 1` or `imageExtent.depth > 1`: current path assumes per-layer copies; must guard/log instead of corrupting arrays — pinned in Task 5.
- BC4/BC5 SNORM: must map to ASTC UNORM with an explicit accepted-delta log — pinned in Tasks 2 and 6.

---

## File Structure

- `src/vulkan/dxvm/third_party/basisu/` — vendored transcoder sources and license.
- `src/vulkan/dxvm/dxvm_astc.h/.cpp` — transcode wrapper; no Vulkan dispatch logic.
- `src/vulkan/dxvm/dxvm_private.h` — pure format/block helpers.
- `src/vulkan/dxvm/dxvm_image.c` — format substitution and image usage.
- `src/vulkan/dxvm/dxvm_physical_device.c` — capability hooks and emulation flags.
- `src/vulkan/dxvm/dxvm_device.c` — `CmdCopyBufferToImage` transcode path.
- `tests/dxvm/test_bcn_astc.py` — source contract tests for all of the above.
- `README.md`, `README.id.md` — known limitation and format table.

## Task 1: Vendor Basis Universal transcoder subset

**Files:**
- Create: `src/vulkan/dxvm/third_party/basisu/LICENSE`
- Create: `src/vulkan/dxvm/third_party/basisu/basisu_transcoder.cpp`
- Create: `src/vulkan/dxvm/third_party/basisu/basisu_transcoder.h`
- Create: `src/vulkan/dxvm/third_party/basisu/basisu_transcoder_internal.h`
- Create: `src/vulkan/dxvm/third_party/basisu/basisu_file_headers.h`
- Create: `src/vulkan/dxvm/third_party/basisu/basisu_transcoder_uastc.h`
- Modify: `src/vulkan/dxvm/meson.build`
- Test: `tests/dxvm/test_bcn_astc.py`

**Interfaces:**
- Consumes: nothing.
- Produces: Meson target `dxvm_basisu` and include directory `src/vulkan/dxvm/third_party/basisu`, used by Task 3.

- [ ] **Step 1: Write the failing test**

```python
def test_basisu_vendored():
    basis = MESA_ROOT / "src/vulkan/dxvm/third_party/basisu"
    for name in ("LICENSE", "basisu_transcoder.cpp", "basisu_transcoder.h",
                 "basisu_transcoder_internal.h", "basisu_file_headers.h",
                 "basisu_transcoder_uastc.h"):
        assert (basis / name).is_file()
    assert "Apache License" in (basis / "LICENSE").read_text()
    meson = source("src/vulkan/dxvm/meson.build")
    assert "dxvm_basisu" in meson
    assert "BASISD_SUPPORT_KTX2=0" in meson
    assert "fno-strict-aliasing" in meson
```

- [ ] **Step 2: Run test to verify it fails**

Run: `python3 tests/dxvm/test_bcn_astc.py::test_basisu_vendored`  
Expected: FAIL on missing file.

- [ ] **Step 3: Vendor upstream v2.50 transcoder sources**

Copy only the six files listed above from BinomialLLC/basis_universal tag v2.50; keep upstream headers intact and add the Apache-2.0 license file.

- [ ] **Step 4: Wire Meson**

Add a `static_library('dxvm_basisu', ...)` with those sources, `cpp_args: ['-DBASISD_SUPPORT_KTX2=0', '-fno-strict-aliasing']`, and add it to the DXVM link dependencies.

- [ ] **Step 5: Run test to verify it passes**

Run: `python3 tests/dxvm/test_bcn_astc.py::test_basisu_vendored`  
Expected: PASS.

- [ ] **Step 6: Commit**

```bash
git add src/vulkan/dxvm/third_party/basisu src/vulkan/dxvm/meson.build tests/dxvm/test_bcn_astc.py
git commit -m "feat(dxvm): vendor Basis Universal transcoder" -m "Generated-by: LLM"
```

## Task 2: ASTC format and block helpers

**Files:**
- Modify: `src/vulkan/dxvm/dxvm_private.h`
- Test: `tests/dxvm/test_bcn_astc.py`

**Interfaces:**
- Consumes: `is_bc123_image_format()`, `is_bc4567_image_format()` from `dxvm_private.h`.
- Produces:
  - `static VkFormat dxvm_bcn_to_astc_format(VkFormat format)`
  - `static uint32_t dxvm_bcn_astc_block_count(uint32_t width, uint32_t height)`
  - `static bool dxvm_bcn_astc_enabled(void)`

- [ ] **Step 1: Write the failing test**

```python
def test_format_mapping():
    h = source("src/vulkan/dxvm/dxvm_private.h")
    for fn in ("dxvm_bcn_to_astc_format", "dxvm_bcn_astc_block_count",
               "dxvm_bcn_astc_enabled"):
        assert fn in h
    assert "VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK" in h
    assert "VK_FORMAT_ASTC_4x4_SRGB_BLOCK" in h
    assert "BC4_SNORM" in h  # accepted-delta branch explicitly present
    assert "((width + 3) / 4) * ((height + 3) / 4)" in h
```

- [ ] **Step 2: Run test to verify it fails**

Run: `python3 tests/dxvm/test_bcn_astc.py::test_format_mapping`  
Expected: FAIL on missing symbol.

- [ ] **Step 3: Implement helpers**

`dxvm_bcn_to_astc_format()` returns ASTC_4x4_UNORM/SRGB for BC1–BC5/BC7 and ASTC_4x4_SFLOAT for BC6H. `dxvm_bcn_astc_enabled()` returns `!CHECK_FLAG("DXVM_BCN_LEGACY")`.

- [ ] **Step 4: Run test to verify it passes**

Run: `python3 tests/dxvm/test_bcn_astc.py::test_format_mapping`  
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add src/vulkan/dxvm/dxvm_private.h tests/dxvm/test_bcn_astc.py
git commit -m "feat(dxvm): add BCn to ASTC format helpers" -m "Generated-by: LLM"
```

## Task 3: Transcode wrapper

**Files:**
- Create: `src/vulkan/dxvm/dxvm_astc.h`
- Create: `src/vulkan/dxvm/dxvm_astc.cpp`
- Modify: `src/vulkan/dxvm/meson.build`
- Test: `tests/dxvm/test_bcn_astc.py`

**Interfaces:**
- Consumes: Task 1 `dxvm_basisu`; Task 2 `dxvm_bcn_to_astc_format()`.
- Produces: `bool dxvm_transcode_bcn_to_astc(VkFormat format, const void *src_blocks, void *dst_blocks, uint32_t blocks_x, uint32_t blocks_y, uint32_t src_row_stride_in_blocks);` and include header `dxvm_astc.h`.

- [ ] **Step 1: Write the failing test**

```python
def test_transcode_wrapper():
    h = source("src/vulkan/dxvm/dxvm_astc.h")
    cpp = source("src/vulkan/dxvm/dxvm_astc.cpp")
    assert "dxvm_transcode_bcn_to_astc" in h
    assert "fast_pack_astc" in cpp
    assert "bc7f" in cpp
    assert "basisu_transcoder_init" in cpp
```

- [ ] **Step 2: Run test to verify it fails**

Run: `python3 tests/dxvm/test_bcn_astc.py::test_transcode_wrapper`  
Expected: FAIL on missing file.

- [ ] **Step 3: Implement wrapper**

Implement `dxvm_transcode_bcn_to_astc()`. Use Basis `bc7u::fast_pack_astc()` for BC7 and for the decode→BC7→ASTC chain used by BC2/BC4/BC5 UNORM; use the direct/latent BC1/BC3 path when available in v2.50, otherwise decode→`bc7f`→`fast_pack_astc`. Call `basisu_transcoder_init()` once via a thread-safe static initializer.

- [ ] **Step 4: Run test to verify it passes**

Run: `python3 tests/dxvm/test_bcn_astc.py::test_transcode_wrapper`  
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add src/vulkan/dxvm/dxvm_astc.h src/vulkan/dxvm/dxvm_astc.cpp src/vulkan/dxvm/meson.build tests/dxvm/test_bcn_astc.py
git commit -m "feat(dxvm): add BCn to ASTC transcode wrapper" -m "Generated-by: LLM"
```

## Task 4: Image creation and capability hooks

**Files:**
- Modify: `src/vulkan/dxvm/dxvm_image.c`
- Modify: `src/vulkan/dxvm/dxvm_physical_device.c`
- Test: `tests/dxvm/test_bcn_astc.py`

**Interfaces:**
- Consumes: Task 2 helpers.
- Produces: tracked `wimg->is_bcn_astc`; emulated formats are ASTC with sampled/transfer usage only.

- [ ] **Step 1: Write the failing test**

```python
def test_image_creation_astc():
    img = source("src/vulkan/dxvm/dxvm_image.c")
    assert "dxvm_bcn_to_astc_format" in img
    assert "wimg->is_bcn_astc = true" in img
    assert "create_info->usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT" in img

def test_capability_hooks_astc():
    phys = source("src/vulkan/dxvm/dxvm_physical_device.c")
    assert "dxvm_bcn_to_astc_format" in phys
    start = phys.index("DXVM_GetPhysicalDeviceFormatProperties")
    brace = phys.index("{", start)
    depth = 0
    for i in range(brace, len(phys)):
        if phys[i] == "{":
            depth += 1
        elif phys[i] == "}":
            depth -= 1
            if depth == 0:
                body = phys[brace:i + 1]
                break
    assert "STORAGE_IMAGE_BIT" not in body
```

- [ ] **Step 2: Run tests to verify they fail**

Run: `python3 tests/dxvm/test_bcn_astc.py::test_image_creation_astc` and `...::test_capability_hooks_astc`  
Expected: FAIL.

- [ ] **Step 3: Implement image changes**

In `DXVM_CreateImage`, call `dxvm_bcn_to_astc_format()` and set usage to `TRANSFER_DST | SAMPLED` only. Keep `MUTABLE_FORMAT`, patch `VkImageFormatListCreateInfo` to the ASTC format, set `wimg->is_bcn_astc = true`.

- [ ] **Step 4: Implement capability changes**

In `DXVM_GetPhysicalDeviceFormatProperties`, `DXVM_GetPhysicalDeviceImageFormatProperties` and `...2`, query the ASTC target format and return its real features without synthesized storage/blit/vertex bits.

- [ ] **Step 5: Run tests to verify they pass**

Run both tests above. Expected: PASS.

- [ ] **Step 6: Commit**

```bash
git add src/vulkan/dxvm/dxvm_image.c src/vulkan/dxvm/dxvm_physical_device.c tests/dxvm/test_bcn_astc.py
git commit -m "feat(dxvm): use ASTC images for BCn emulation" -m "Generated-by: LLM"
```

## Task 5: Copy-path transcode

**Files:**
- Modify: `src/vulkan/dxvm/dxvm_device.c`
- Test: `tests/dxvm/test_bcn_astc.py`

**Interfaces:**
- Consumes: Task 3 `dxvm_transcode_bcn_to_astc()`; Task 4 `wimg->is_bcn_astc`.
- Produces: ASTC staging buffer and `CmdCopyBufferToImage` into the ASTC image.

- [ ] **Step 1: Write the failing test**

```python
def test_copy_path_astc():
    dev = source("src/vulkan/dxvm/dxvm_device.c")
    assert "dxvm_transcode_bcn_to_astc" in dev
    assert "dxvm_bcn_astc_block_count" in dev
    assert "layerCount > 1" in dev
    assert "VK_ACCESS_HOST_WRITE_BIT" in dev
    assert "RecordBCnArtifacts" in dev.split("if (dump_artifacts)")[-1]
    assert "ValidateBCn" not in dev.split("if (wimg->is_bcn_astc)")[1].split("if (!wimg->is_bcn_astc)")[0]
    legacy = dev.split("if (!dxvm_bcn_astc_enabled())")[1].split("// --- Decompression Path ---")[0]
    assert "use_compute_shader = false" in legacy
    assert "use_image_view = false" in legacy
```

- [ ] **Step 2: Run test to verify it fails**

Run: `python3 tests/dxvm/test_bcn_astc.py::test_copy_path_astc`  
Expected: FAIL.

- [ ] **Step 3: Implement copy path**

For `wimg->is_bcn_astc`: allocate staging as `dxvm_bcn_astc_block_count(width, height) * 16`; map source, call `dxvm_transcode_bcn_to_astc()` with `src_row_stride_in_blocks` derived from `bufferRowLength`; flush with `VK_ACCESS_HOST_WRITE_BIT`; copy to image with `bufferRowLength = 0`. Log and skip on `layerCount > 1` or `depth > 1`. Disable compute and image-view paths for ASTC. When `dump_artifacts` is set, dump source BC blocks and output ASTC blocks; skip the old `ValidateBCn()` RGBA8 equality check for ASTC. Keep legacy path only under `CHECK_FLAG("DXVM_BCN_LEGACY")`.

- [ ] **Step 4: Run test to verify it passes**

Run: `python3 tests/dxvm/test_bcn_astc.py::test_copy_path_astc`  
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add src/vulkan/dxvm/dxvm_device.c tests/dxvm/test_bcn_astc.py
git commit -m "feat(dxvm): transcode BCn uploads to ASTC blocks" -m "Generated-by: LLM"
```

## Task 6: Documentation and full verification

**Files:**
- Modify: `README.md`, `README.id.md`
- Test: all `tests/dxvm/*.py`

**Interfaces:**
- Consumes: all prior tasks.

- [ ] **Step 1: Write the failing test**

```python
def test_documented_snorm_delta():
    en = source("README.md")
    idn = source("README.id.md")
    assert "BC4/BC5 SNORM" in en
    assert "ASTC UNORM" in en
    assert "BC4/BC5 SNORM" in idn
    assert "ASTC UNORM" in idn
```

- [ ] **Step 2: Run test to verify it fails**

Run: `python3 tests/dxvm/test_bcn_astc.py::test_documented_snorm_delta`  
Expected: FAIL.

- [ ] **Step 3: Document limitation and format table**

Add the accepted BC4/BC5 SNORM delta and the BCn → ASTC 4x4 mapping to both READMEs, with the `DXVM_BCN_LEGACY=1` debug flag.

- [ ] **Step 4: Run all contract tests**

Run: `python3 tests/dxvm/test_ahb_wsi_contract.py && python3 tests/dxvm/test_dxvm_dispatch_duplicates.py && python3 tests/dxvm/test_bcn_astc.py`  
Expected: all PASS.

- [ ] **Step 5: Build and package checks**

Run host smoke build, Android aarch64 build with the existing cross file, then `python3 /tmp/opencode/package_dxvm.py`. Expected: `libvulkan_wrapper.so` produced and package created.

- [ ] **Step 6: Commit and hand off for device verification**

```bash
git add README.md README.id.md docs/superpowers/specs/2026-11-29-bcn-to-astc-design.md docs/superpowers/plans/2026-11-29-bcn-to-astc.md
git commit -m "docs(dxvm): document BCn to ASTC limitation" -m "Generated-by: LLM"
```

Device verification on Mali-G615 MC2 (D3D8/9/10/11 render, HUD `DXVM(Mali-G615 MC2)`, VRAM measurement, visual QA for SNORM) remains with the partner after this plan is executed.
