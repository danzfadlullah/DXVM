# BCn → ASTC reimplementation on the v0.2.45 baseline

## Intent and why

DXVM currently emulates BC1–BC7 by decoding to RGBA8/RGBA16F on upload. Mali-G615
MC2 has no native BC decode but has ASTC LDR/HDR. Transcoding BC blocks to ASTC
4x4 keeps emulated textures compressed: 16 bytes per 4x4 block instead of 64
(BC1–BC5/BC7) or 128 (BC6H). The user chose to reimplement the paused feature
from its existing plan rather than port or merge the old `bcn-astc` branch.

## Approaches

1. **Reimplement from the approved plan on the current baseline (chosen).**
   Follow `2026-11-29-bcn-to-astc.md` task-by-task with TDD, using the existing
   design decisions, but write fresh files on `bcn-astc-v03` branched from
   `fix-nfs-mapmemory2` (v0.2.45). No code is copied from the old branch.
2. Selective port of feature files from `bcn-astc` (rejected by user).
3. Wholesale merge/rebase of `bcn-astc` (rejected: ~76k lines of unrelated Mesa
   noise and risk to validated v0.2.45 fixes).

## Goals

- BC1–BC5 and BC7 use `VK_FORMAT_ASTC_4x4_*` images; no app/DXVK changes.
- Keep all v0.2.45 fixes intact: SPIR-V clip/cull lowering, memory-type mask,
  dedicated-OPTIMAL skip, AHB WSI diagnostics, API 35 build.
- Legacy BGRA8/RGBA16F path remains available only via `DXVM_BCN_LEGACY=1`.
- New branch and a v0.3.0 test build; no GitHub release or tag yet.

## Non-goals / anti-goals

- No GPU-compute ASTC encoder in this iteration.
- BC6H must also use ASTC: map BC6H UFLOAT/SFLOAT to
  `VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK`. Basis v2_50 lacks a BC6H unpack/HDR encode
  path, so this needs an explicit custom or extended code path; no silent
  `R16G16B16A16_SFLOAT` fallback is allowed.
- No regression of D3D8/9/10/11 rendering, AHB WSI handshake, fence namespacing,
  pipeline deep-copy, or depth-clip parity.
- No silent BGRA8 fallback, no forbidden layer env vars, no Mesa upstream posts.

## Constraints and accepted deltas

- Source lives in `src/vulkan/dxvm/`; Mesa `AGENTS.md` restricted directories
  are untouched; assistant commits carry `Generated-by: LLM`.
- ASTC 4x4 supports sampled/transfer only: emulated BC images request
  `TRANSFER_DST | SAMPLED`, not `COLOR_ATTACHMENT` or `STORAGE`.
- BC4/BC5 SNORM is stored as ASTC UNORM and read as `[0,1]`; the lighting delta
  is accepted and documented.
- BC6H UFLOAT/SFLOAT maps to `VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK`. If signed range
  handling needs clamping or bias, log it explicitly instead of silently
  falling back to RGBA16F.
- Staging is `ceil(w/4)*ceil(h/4)*16`; unaligned source pitches are read at
  padded stride and written tightly, never downgraded mid-image.
- `layerCount > 1` or `imageExtent.depth > 1` is guarded/logged.
- Basis compile defines: `BASISD_SUPPORT_KTX2=0`,
  `BASISD_SUPPORT_KTX2_ZSTD=0`, `-fno-strict-aliasing`.

## Observability

- `DXVM_BCN_ASTC_DIAG=1` must emit a grep-able runtime marker
  `[BCN-ASTC] format=<vkformat> blocks=<n> staging=<bytes> stride=<blocks> transcode=ok|fail`
  for every ASTC upload, so device testing can prove the compressed path is
  active rather than inferring it from a rendered image.
- `DXVM_BCN_ARTIFACTS=1` reuses the existing artifact dumper to write the source
  BC blocks and output ASTC blocks for comparison.
- Device acceptance includes grepping `Wrapper/dxvm_log_*.txt` for the marker,
  confirming the game's device feature dump still shows clip/cull = 1, and
  reporting measured VRAM bytes for an identical texture set.

## Verification

- TDD per plan task: source-contract tests first, then minimal implementation.
- Full `tests/dxvm` suite, Android aarch64 Meson build, package as
  `dxvm-v0.3.0-bcn-astc.tzst` for device testing.
- Success on device: AIO Graphics Test and NFS Most Wanted Black Edition still
  render, HUD shows `DXVM(Mali-G615 MC2)`, no forbidden env required.
- VRAM reduction target: >=3x for LDR BC and >=6x for BC6H versus the legacy
  RGBA16F path; measured after user device test.

## Left to the implementer

- Exact Basis function selection in v2_50 for BC1/BC3 latent paths and BC7 fast
  path, the BC6H unpack/ASTC HDR packing approach, log wording, and final flag
  spelling (`DXVM_BCN_LEGACY` unless the plan says otherwise).
