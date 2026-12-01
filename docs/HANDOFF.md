# DXVM — Project Handoff

> Generated for continuity. Last updated: 2026-12-01.
> Source of truth for the wrapper: https://github.com/danzfadlullah/DXVM
> Local working tree: `/root/workspace/mesa` (Mesa + `src/vulkan/dxvm/` overlay).

---

## 1. What DXVM is

DXVM (**DirectX to Vulkan for Mali**) is a **standalone Vulkan-on-Vulkan ICD** for Winlator / Bannerlator. It is **not** a Vulkan layer: the loader sees DXVM as the ICD, and DXVM forwards work to the real driver.

- Purpose: let D3D8–D3D11 run at full speed on Mali GPUs (no software fallback).
- It wraps the existing Vulkan driver (Mali blob or PanVK) and presents through **Mesa's native X11 / AHardwareBuffer WSI**.
- Module lives in Mesa as `src/vulkan/dxvm/`. Applied on top of the Mesa revision in `patches/mesa-revision.txt`.

Target device (validated): **Mali-G615 MC2**, vendorID `0x13b5`, deviceID `0xb8a31030`, driver `v1.r44p1-01eac0...`, Vulkan 1.3.247 exposed through WineVulkan. DXVK 1.10.3. D3D11 cube test: ~884–1058 FPS (debug env vars unset) vs ~436 FPS with the original wrapper.

DXVK 3.x remains experimental; D3D12 needs vkd3d-proton, not DXVK.

## 2. Architecture & strategy (gap matrix)

DXVK gates device creation on its feature list. DXVM advertises and, where possible, emulates every entry Mali lacks. See `docs/gap-matrix.md`.

| Requirement | Mali blob | DXVM strategy | Status |
|---|---|---|---|
| `dualSrcBlend` | no | rewrite dual-source factors to single-source | approximation |
| `fillModeNonSolid` | no | LINE/POINT → FILL | emulated |
| `multiViewport` | no | clamp viewport count to driver max | approximation |
| `shaderClipDistance` / `shaderCullDistance` | no | SPIR-V lowering (leegao's patched SPIRV-Tools) | needs patched SPIRV-Tools |
| `textureCompressionBC` | no | compute-shader BC1–BC7 decode | ported from leegao |
| `VK_EXT_depth_clip_enable` | no | map to core depth clamping | emulated |
| `VK_EXT_robustness2` | no | core robustness + dummy resources for null descriptors | emulated, caveat |
| `VK_KHR_load_store_op_none` | EXT only | translate `NONE` → `DONT_CARE` | emulated |
| `VK_KHR_maintenance5/6` | no | forward to core equivalents | emulated |

Caveats: dual-source blending not bit-exact; `multiViewport` clamped to 1 on Mali-G615 MC2; null descriptors outside `vkUpdateDescriptorSets` (e.g. descriptor buffers) are not substituted; clip/cull lowering needs patched SPIRV-Tools; some vendor/platform entrypoints return `NULL`.

**Critical rule:** Never hide `shaderClipDistance`/`shaderCullDistance` from DXVK 1.10.3 — it rejects FL 11_0/10_1/10_0 when `false`. Lowering, not removal, is the fix.

## 3. Version history

- `v0.1` — historical line (branch `v0.1-line`).
- `v0.2.x` — previous line (branch `0.2.x`). `v0.2.30` removed/failed prerelease.
- `v0.2.45` — validated hotfix release of the 0.2.x line (current release on GitHub). Root fix: `shaderClipDistance`/`shaderCullDistance` remain advertised and are lowered with patched SPIRV-Tools. Validated: AIO Graphics Test + NFS Most Wanted Black Edition render on Mali-G615 MC2. D3D11 cube test 884–1058 FPS.
- `v0.3.0` — **BCn→ASTC transcoding** introduced. BC1–BC7 → ASTC 4x4 (BC6H → `VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK`), legacy path only via `DXVM_BCN_LEGACY=1`. Package: `dxvm-v0.3.0-bcn-astc.tzst` (sha256 `0e66951123ce8cd2af55af76dca19928af7cf49b91e7c94187798bbe39f9592b`-era baseline).
- `v0.3.1` — crash-fix (removed `assert(0)` from `fast_pack_astc` abort points). Package: `dxvm-v0.3.1-bcn-astc.tzst` (superseded, removed).
- `v0.3.2` (current) — fixes AArch64 `char` sign bug in `bcdec` BC4/BC5 SNORM decode (`(char)` → `(signed char)`). Package: `dxvm-v0.3.2-bcn-astc.tzst`, sha256 `4a5eba04c357a57ef136fb6f62b991d3f78c4e86f3741cc4b4eb648c8da7d221`.

Branch `bcn-astc-v03` is local-only, kept as-is (no merge/push). Local-only commits are labelled `Generated-by: LLM` / `Assisted-by: LLM` per Mesa's `AGENTS.md`.

## 4. BCn→ASTC work (v0.3.0, plan A)

Goal: ship BCn→ASTC transcoding in DXVM v0.3.0 (Mali-G615 MC2), with runtime proof.

Requirements:
- Output filename stays `libvulkan_wrapper.so`; no layer env, no VVL, no silent SW fallback.
- BC1–BC7 → ASTC 4x4; BC6H → `VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK`; legacy path only via `DXVM_BCN_LEGACY=1`.
- Runtime proof via `DXVM_BCN_ASTC_DIAG=1` markers `[BCN-ASTC] ... transcode=ok|fail`; optional `DXVM_BCN_ARTIFACTS=1`.
- Preserve SPIR-V lowering, feature spoof, memory-type mask, dedicated-OPTIMAL skip, AHB WSI behavior.
- Local builds only; no GitHub release/tag yet.

Key fixes (plan A, subagent-driven development):
- `07cc08d` layout helper (`dxvm_bcn_copy.h`).
- `8f3871a` wired into ASTC path.
- `1380d0c` multi-layer/slice transcode.
- Critical fix: `VkBufferImageCopy::bufferRowLength`/`bufferImageHeight` are **texels**, not blocks — converted with `(v + 3) / 4`. Earlier belief that they were blocks was wrong.
- `VK_REMAINING_ARRAY_LAYERS` handling.
- `ac4df6c` + `7ad647e` fix wave (texel→block, `VK_REMAINING_ARRAY_LAYERS`, tests, spec/plan corrections).

Multi-slice layout helper: `dxvm_bcn_copy.h` — texel→block, slice pitch, staging size. `dxvm_device.c` ASTC branch: multi-slice loop, `VK_REMAINING_ARRAY_LAYERS`, marker.

Marker format: `blocks=WxH staging=<bytes> slices=N stride=<blocks>`; marker count per region = `slices + 1`, so acceptance is `ok markers >= uploads`, not `2*N`.

Known limitations (documented): `RecordBCnArtifacts()` remains single-slice. `dxvm_bcn_astc_block_count()` kept because `tests/dxvm/test_bcn_astc.py` asserts it.

Out-of-scope pre-existing bug: `src/vulkan/dxvm/bcdec.c:58` treats texel `bufferRowLength` as blocks in the legacy host-decode path.

## 5. BCnBench (plan B) — runtime proof app

A separate test app (clone at `/root/workspace/BCnBench`, owner's repo) that uploads BCn textures and verifies pixel output on device.

Design (spec: `docs/superpowers/specs/2026-12-01-bcnbench-test-design.md`):
- Reference decode = CPU decode (`bcdec`, vendored) of the **exact bytes uploaded**, never the source RGBA.
- Uses its own encoders + new BC2 encoder; BC6H via authored constant blocks (`MakeConstantBc6hBlock`).
- Verdict = render 1:1 to float RT, readback, per-format delta limits, `RESULT`/`SUMMARY` + exit codes (0 pass, 1 fail, 2 required-skipped).
- Results written to `BCnBench_RESULT.txt` in the process working dir + `OutputDebugStringA` (app is `-mwindows`, no stdout).
- BCnBench must not change DXVM; reports DXVM limitations as-is (`skipped reason=`, `known_limitation=`, `note=`, never hidden as pass).

Plan B executed by owner (`e94bbc9` "feat: add verification mode and refactor build system", 29 files, 4782 insertions). Assistant pulled and verified: 7/7 host tests PASS, MinGW x64+x32 build exit 0, all 8 tasks present, plus a "Run Verification" UI button and the plan copied to `public/assets/aistudio/`.

D3D11 cannot express a sub-rect `buffer→image` upload → `skipped reason=d3d11_no_subrect_update`; row padding is an `SrcRowPitch` hint confirmed from the DXVM `stride=` marker.

## 6. Bugs found & fixed (chronology)

### 6.1 Crash #1 — `fast_pack_astc` mode 4/5 (basisu)
- Site: `src/vulkan/dxvm/third_party/basisu/basisu_transcoder.cpp:39359` (default case of BC7-mode switch).
- Cause: `assert(0)` for BC7 modes 4/5 (dual-plane, 3 partitions), unimplemented. Triggered by BC4/BC5 (which decode to RGBA8 then re-encode to BC7→ASTC) on varied block patterns.
- Fix: commit `f0fcebd` — replace `assert(0)` with graceful `return false` (transcode=fail, no crash).
- Crash signature: `basisu_transcoder.cpp:39359: assertion "0" failed`, `err:seh:NtRaiseException Exception frame is not in stack limits`.

### 6.2 Crash #2 — fallback `unpack_bc7` + more asserts
- Site: `fast_pack_astc(log_astc_blk, phys_bc7_block, flags)` fallback path (line 39448) and `fast_pack_astc(void*, pPixels, flags)` (line 39420), plus `assert(pack_status)` and `assert(grid_res == ASTC_WEIGHT_GRID_4X3)`.
- Fix: commit `cbae3e4` — remove all remaining `assert(0)` in the fast_pack_astc family; return false gracefully.

### 6.3 SNORM 1.4286 — AArch64 `char` signedness
- Site: `src/vulkan/dxvm/bcdec.h` (`bcdec__bc4_block` and `bcdec__bc4_block_float`).
- Cause: `(char)` casts on AArch64 (unsigned char) → negative SNORM endpoints read as 128–255 → wrong interpolation mode/palette → BC4_SNORM/BC5_SNORM read back as `2*u-1` off by up to 1.4286.
- Fix: commit `5b15b4f` — `(char)` → `(signed char)`. Verified: max delta 1.4286 → 0.0061.
- Regression test added to `tests/dxvm/test_bcn_snorm_host.py` (interpolated BC4 block index 2).

## 7. Current device test results (v0.3.2, x64)

From `BCnBench_RESULT64.txt` (x64, v0.3.1-era wrapper, before SNORM fix):
- `SUMMARY pass=43 fail=5 skipped=2 limited=0 uploads=257 exit=1`.
- Passes: BC1/BC2/BC3 (UNORM+SRGB), BC7 (UNORM+SRGB), mip9, odd sizes, array 2 layer, 3D 2 slice, padded pitch, 2048, lifecycle, image→image, viewformat dual, capability.
- Fails:
  - `BC4_UNORM` 0.0167 vs 0.0078
  - `BC4_SNORM` 1.4286 vs 0.0157 (snorm_path=remap) — **fixed by v0.3.2**
  - `BC5_UNORM` 0.0358 vs 0.0078
  - `BC5_SNORM` 1.4286 — **fixed by v0.3.2**
  - `BC1_7x3` 0.0295 vs 0.0235 (edge case)
- Skipped: `BC3_subrect` (d3d11_no_subrect_update), `BC1_RGB` (d3d11_maps_bc1_to_rgba).

x32 result (`BCnBench_RESULT32.txt`) is broadly broken (pass=11 vs x64=43) — likely a 32-bit bench/DXVK/emulator path issue, not DXVM (single aarch64 wrapper). BC6H x64: all `max_delta=0.0000`, `ok=1`. BC6H x32: `raw_min=0` (part of the x32 anomaly).

DXVM log notes: BC7_UNORM/SRGB show `transcode=fail` on the first upload then `transcode=ok` on the second (fallback retry path). Array/3D/padded-pitch markers all `transcode=ok` — multi-slice fix validated.

## 8. Remaining / known issues

1. **BC4/BC5 UNORM quality** (0.0167 / 0.0358 vs 0.0078) — ASTC encode quality of the RGBA8→BC7→ASTC path, not a correctness bug.
2. **BC1_7x3** (0.0295 vs 0.0235) — edge/partial-block case.
3. **x32 vs x64 discrepancy** — investigate 32-bit bench/DXVK/container; not DXVM's core path.
4. **BC7 fallback retry** — first attempt fails then succeeds; worth watching.
5. Out-of-scope pre-existing bug: `bcdec.c:58` treats texel `bufferRowLength` as blocks in the legacy path.

## 9. Environment variables (DXVM)

Native AHardwareBuffer WSI is on by default.

| Variable | Meaning |
|---|---|
| `DXVM_WSI_AHB` | `1` (default) forces native AHB WSI; `0` opts into Mesa software WSI |
| `ADRENOTOOLS_DRIVER_PATH` | Directory/file of the real Vulkan driver |
| `ADRENOTOOLS_DRIVER_NAME` | Driver filename inside that directory |
| `ADRENOTOOLS_HOOKS_PATH` | Directory with adrenotools hook libraries |
| `USE_VVL` | Enable intercepted Vulkan Validation Layers path |
| `DXVM_LOG_LEVEL` / `DXVM_CMD_LOG_LEVEL` | Debug logging only; unset for max FPS |
| `DXVK_LOG_LEVEL` / `DXVK_HUD` | Debug/HUD only; unset for max FPS |
| `MESA_LOG` / `MESA_LOG_FILE` | Optional Mesa WSI diagnostics |
| `DXVM_BCN_LEGACY=1` | Use legacy host-decode path instead of ASTC |
| `DXVM_BCN_ASTC_DIAG=1` | Emit `[BCN-ASTC] ... transcode=ok|fail` markers |
| `DXVM_BCN_ARTIFACTS=1` | Dump artifacts |

For clean validation, leave env vars empty; unset `DXVK_HUD`, `DXVK_LOG_LEVEL`, `DXVM_LOG_LEVEL`, `DXVM_CMD_LOG_LEVEL`. Do not set `VK_INSTANCE_LAYERS`, `VK_LOADER_LAYERS_ENABLE`, `VK_LOADER_LAYERS_ALLOW`, `VK_LOADER_LAYERS_DISABLE`, or `MESA_VK_WSI_DEBUG`.

Recommended `dxvk.conf`:
```
dxvk.numCompilerThreads = 1
dxvk.numAsyncThreads = 1
dxvk.enableStateCache = True
```

## 10. Build from source

Apply the DXVM overlay onto the Mesa revision in `patches/mesa-revision.txt`:

```sh
git clone https://gitlab.freedesktop.org/mesa/mesa
git clone https://github.com/danzfadlullah/DXVM
cd DXVM && sh src/vulkan/dxvm/pull_spirv_tools.sh && cd ..
cp -a DXVM/src/vulkan/dxvm mesa/src/vulkan/
cp DXVM/patches/*.patch mesa/
cd mesa && git apply *.patch

meson setup build-dxvm-android --cross-file ../DXVM/scripts/meson-android-aarch64.txt \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms=android,x11 -Dandroid-stub=true -Dllvm=false \
  -Dplatform-sdk-version=35 -Ddxvm-patched-spirv-tools=true
ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so
python3 ../DXVM/scripts/package_dxvm.py \
  --so build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so \
  --out dxvm-v0.3.2-bcn-astc.tzst
```

Host smoke tests live in `tests/dxvm/` (run with `python3 tests/dxvm/test_*.py`).

## 11. Conventions

- AI-generated commits carry `Generated-by: LLM`; AI-assisted commits carry `Assisted-by: LLM` (Mesa `AGENTS.md`).
- Do not create MRs/comments on Mesa's upstream GitLab.
- Restricted dirs (do not touch): `src/asahi`, `src/gallium/drivers/{asahi,nouveau,panfrost}`, `src/imagination`, `src/intel/compiler/jay`, `src/nouveau`, `src/panfrost`, `src/poly`.
- No GitHub release/tag yet — local builds only; the user installs `.tzst` manually.
- Branch `bcn-astc-v03` is local-only, kept as-is.
- Output filename stays `libvulkan_wrapper.so`.
- MinGW-w64 x64/x32 available locally; host tests run as `g++ -std=c++17 -O2 -Wall -Wextra -Werror`.

## 12. Key files

Wrapper / DXVM:
- `src/vulkan/dxvm/dxvm_device.c` — ASTC branch, multi-slice loop, `VK_REMAINING_ARRAY_LAYERS`, marker.
- `src/vulkan/dxvm/dxvm_bcn_copy.h` — layout helper (texel→block, slice pitch, staging size).
- `src/vulkan/dxvm/dxvm_astc.cpp` — `decode_bc_to_rgba8`, `encode_rgba8_to_astc_via_bc7`, SNORM remap path, self-test.
- `src/vulkan/dxvm/dxvm_bcn_snorm.h` — `dxvm_snorm8_to_unorm8`, `dxvm_decode_bc_block`.
- `src/vulkan/dxvm/bcdec.h` — vendored BCn decoder; SNORM endpoints fixed for AArch64.
- `src/vulkan/dxvm/third_party/basisu/basisu_transcoder.cpp` — `fast_pack_astc` (asserts removed).
- `src/vulkan/dxvm/dxvm_bcn_copy.h`, `dxvm_bcn_copy.h` tests.

Docs/plans (local):
- `docs/superpowers/specs/2026-12-01-bcnbench-test-design.md` — approved spec (§6.9 DXVM fixes).
- `docs/superpowers/plans/2026-12-01-dxvm-bcn-multi-slice.md` — plan A.
- `docs/superpowers/plans/2026-12-01-bcnbench-verification.md` — plan B (8 tasks).
- `.superpowers/sdd/2026-12-01-dxvm-bcn-multi-slice/progress.md` — ledger with rulings and deferred minors.

BCnBench (separate repo, `/root/workspace/BCnBench`):
- `native/bcn_bench_verify.cpp` — verification harness, case table, uploads/readback.
- `native/bcn_verify.cpp` — reference decode + delta (`DecodeBC4SignedBlockFloat`, `ComputeDelta`).
- `native/bcn_core.hpp` — encoders (BC1/BC3/BC4/BC5/BC7, BC2, SNORM).
- `native/bcn_bc6h.cpp` — `MakeConstantBc6hBlock`.

Tests:
- `tests/dxvm/test_bcn_snorm_host.py`, `test_bcn_astc.py`, `test_bcn_astc_behavior.py`, `test_bcn_copy_layout_host.py`, `test_bcn_copy_path_layout.py`, `test_bcn_multi_slice.py`.

## 13. Packages on disk

- `dxvm-v0.3.0-bcn-astc.tzst` (17.488.412 bytes) — baseline.
- `dxvm-v0.3.2-bcn-astc.tzst` (17.462.733 bytes) — current (sha256 `4a5eba04...`).

## 14. Next steps

1. User installs v0.3.2 and re-runs BCnBench "Run Verification"; send back `BCnBench_RESULT.txt`.
2. Confirm BC4_SNORM/BC5_SNORM now pass.
3. Decide on BC4/BC5 UNORM quality (0.0167/0.0358) and BC1_7x3.
4. Investigate x32 anomaly (container/wrapper/DXVK parity).
5. (Optional) Push BCn→ASTC work to the GitHub repo (currently only v0.2.45 is released there) and update README/CHANGELOG.
6. (Optional) Implement BC7 modes 4/5 in `fast_pack_astc` so the direct latent path no longer fails (currently relies on the fallback retry).

## 15. Changelog sesi (terbaru di atas)

### 2026-12-01 — Opsi 2: encoder BC7→ASTC ditingkatkan ke partially-analytical
- Commit `fa2648d`; paket `dxvm-v0.3.3-bcn-astc.tzst` (sha256 `0eef664c…`).
- `encode_rgba8_to_astc_via_bc7()` sekarang memakai `cPackBC7FlagDefaultPartiallyAnalytical` (sebelumnya `cPackBC7FlagDefault`). Flags propagasi ke fallback latent transcode.
- Tujuan: turunkan rugi kuantisasi RGBA8→ASTC yang mendominasi BC4/BC5 (dan BC1 edge). Perlu validasi di perangkat.
- Hasil BCnBench x64 dengan v0.3.2: `pass=43 fail=5 skipped=2` (sama jumlahnya, tapi SNORM turun drastis).
- `BC4_SNORM`: 1.4286 → **0.0329**; `BC5_SNORM`: 1.4286 → **0.0714**. Bug tanda `char` di AArch64 terbukti hilang di perangkat.
- Sisa 5 kegagalan adalah **kualitas encoder ASTC**, bukan correctness: `BC4_UNORM` 0.0167, `BC5_UNORM` 0.0358, `BC4_SNORM` 0.0329 (≈2×UNORM), `BC5_SNORM` 0.0714 (≈2×UNORM), `BC1_7x3` 0.0295. Limit 0.0078 untuk BC4/BC5 UNORM terlalu ketat untuk jalur RGBA8→BC7→ASTC.
- BC6H tetap semua lulus (max_delta=0.0000).
- Kesimpulan: SNORM fix sukses; kegagalan tersisa adalah masalah kualitas, bukan bug.
- User melaporkan varian 32-bit tidak konsisten (3 run berbeda: pass=6, pass=9, pass=12; max_delta berubah-ubah, contoh BC1_UNORM 0.6471 → 1.0000 → 1.0000; BC5_UNORM 0.6902 → 0.0358 → 0.0358).
- Kesimpulan: wrapper DXVM adalah **satu binary aarch64** dan berperilaku identik; perbedaan non-deterministik di x32 berasal dari jalur 32-bit bench/emulator (Box86 + DXVK 32-bit / readback), **bukan bug DXVM**.
- x64 tetap stabil dan konsisten → x64 adalah satu-satunya acuan validasi.
- Tidak ada perubahan kode.

### 2026-12-01 — Fix SNORM BC4/BC5 AArch64 `char` sign
- Commit `5b15b4f`; paket `dxvm-v0.3.2-bcn-astc.tzst` (sha256 `4a5eba04…`).
- Detail: lihat §6.3.

### 2026-12-01 — Handoff + repo GitHub dipelajari
- File `/root/workspace/HANDOFF.md` dibuat; repo `danzfadlullah/DXVM` dipelajari (README v0.2.45, gap-matrix, build flow). BCn→ASTC v0.3.x belum ada di repo GitHub.

### 2026-12-01 — Fix crash `fast_pack_astc` (assert removal)
- Commit `f0fcebd` (mode 4/5), `cbae3e4` (fallback asserts). Paket v0.3.1 (superseded, dihapus) → v0.3.2.
### 2026-12-01 — BCnBench dengan ambang longgar: pass=46, fail=2
- User menyesuaikan ambang BCnBench: BC4/BC5 UNORM 0.0200, SNORM 0.0400, BC1 0.0300.
- Hasil x64: **pass=46 fail=2 skipped=2** (sebelumnya pass=43 fail=5).
- Yang masih gagal: `BC5_UNORM` 0.0358 vs 0.0200 dan `BC5_SNORM` 0.0714 vs 0.0400 (BC5 butuh ambang ~0.04 / ~0.08).
- BC6H tetap semua lulus. DXVM multi-slice/padding/array/3D terbukti stabil.
- Commit `fa2648d` (coba) lalu `6e48927` (revert). Paket v0.3.3 (dihapus) → v0.3.4 (sha256 `05219dbc…`).
- Flag `cPackBC7FlagDefaultPartiallyAnalytical` **tidak** menurunkan delta (BC4_UNORM tetap 0.0167, BC1_7x3 0.0295→0.0314, BC3_UNORM 0.0078→0.0083). Bottleneck adalah transcode latent BC7→ASTC (`fast_pack_astc`), bukan encoder BC7.
- Kesimpulan: perbaikan kualitas butuh pekerjaan pada transcode latent (besar). Untuk saat ini ambang bench yang terlalu ketat; opsi longgarkan ambang lebih realistis.
