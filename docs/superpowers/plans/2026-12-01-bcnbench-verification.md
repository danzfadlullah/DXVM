# BCnBench Verification Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Turn BCnBench from a visual demo into a measurement tool: upload BCn textures through D3D11, render them 1:1 into a float render target, read the pixels back, and compare them against a CPU decode of the exact blocks that were uploaded, emitting one machine-readable `RESULT` per case and a `SUMMARY` with an exit code.

**Architecture:** Three new pure modules (reference decode + delta, option parsing, result formatting) are host-compiled and unit-tested on Linux; one Windows-only module drives D3D11 (textures, shaders, float RT, staging readback) and calls the pure modules. `BCnBench.cpp` keeps its interactive benchmark untouched and only dispatches the verification pass when a CLI flag is present. DXVM is not modified.

**Tech Stack:** C++17, Win32 + D3D11 (MinGW-w64 cross-compile), `bcdec` (MIT, vendored) as the reference decoder, inline HLSL compiled through the app's existing dynamic `D3DCompile` loader, GitHub Actions for the two Windows binaries, plain `g++` for host unit tests.

**Spec:** `/root/workspace/mesa/docs/superpowers/specs/2026-12-01-bcnbench-test-design.md` (section 6). The spec lives in the Mesa docs tree; every other path below is relative to the working copy.

**Working copy:** `/root/workspace/BCnBench` — a shallow clone of `https://github.com/danzfadlullah/BCnBench`. All paths below are relative to that directory.

## Global Constraints

- Windows build (CI, and locally if MinGW is installed):
  `x86_64-w64-mingw32-g++ -O2 -std=c++17 native/*.cpp -o release/windows/BCnBench_x64.exe -static -static-libgcc -static-libstdc++ -mwindows -ld3d11 -ldxgi -lgdi32 -luser32`
  and the same with `i686-w64-mingw32-g++` for `BCnBench_x32.exe`.
- Host unit tests: `g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/<test>.cpp native/<module>.cpp -o /tmp/<test> && /tmp/<test>`; they must not include `<d3d11.h>` or `<windows.h>`.
- `native/bcdec.h` has no include guard and must be included from exactly one translation unit (`native/bcn_verify.cpp`), with `#define BCDEC_IMPLEMENTATION` immediately before it.
- The reference value is the CPU decode of the **bytes that were uploaded**, never a decode of the source RGBA image. No re-encoding between upload and reference.
- The app is a `-mwindows` PE: no stdout. Result lines go to `BCnBench_RESULT.txt` in the working directory and to `OutputDebugStringA`.
- Interactive behaviour (no verification flag) must be byte-for-byte unchanged: no message box, no auto-exit, no file writes beyond the existing `S` report.
- Exit codes: `0` no failures; `1` any `fail`; `2` a required case was `skipped`.
- DXVM is not modified by this plan, and no DXVM limitation is hidden: anything the bench cannot exercise is `skipped` with a `reason=`, anything DXVM does differently is `known_limitation=` or `note=`.
- D3D11 cannot express a sub-rectangle `buffer→image` upload (`UpdateSubresource` always uploads a whole subresource), so the sub-rect case reports `skipped reason=d3d11_no_subrect_update`. Row padding is attempted through an oversized `SrcRowPitch` and confirmed from the DXVM `stride=` marker.
- Keep the existing `bcn::` namespace and header-only style for `bcn_core.hpp`; new pure modules use a `.hpp` + `.cpp` pair so the Windows-only code stays out of the host tests.

## Review Focus

- Uploaded bytes and reference-decoded bytes are the same allocation — a re-encode or a second encoding pass anywhere between them invalidates every `max_delta`.
- Orientation and pitch: D3D11 row 0 is the top row, the readback stride is in floats not bytes, and the reference must not be flipped.
- SRGB: the sampled value is linear and the reference must be linearised once (`srgb_to_linear`), never twice and never on UNORM cases.
- SNORM: the `2u-1` transform is applied exactly once, chosen from the measured `raw_min/raw_max`, and the chosen path is printed.
- Mip/array/3D subresource indexing: `m + layer * mips` for arrays, `SrcDepthPitch` for 3D, and one SRV per verified slice instead of sampling the wrong level.

---

### Task 1: Reference decode and delta module

**Files:**
- Create: `native/bcdec.h` (vendored, MIT, unmodified)
- Create: `native/bcn_verify.hpp`
- Create: `native/bcn_verify.cpp`
- Test: `native/tests/bcn_verify_test.cpp`
- Modify: `.github/workflows/build-native.yml` (add a host-test step)

**Interfaces:**
- Produces:
  - `enum bcn::Fmt { FMT_BC1, FMT_BC2, FMT_BC3, FMT_BC4U, FMT_BC4S, FMT_BC5U, FMT_BC5S, FMT_BC6HU, FMT_BC6HS, FMT_BC7, FMT_COUNT }`
  - `const char *bcn::FmtName(Fmt)`, `int bcn::FmtBlockBytes(Fmt)` (8 for BC1/BC4*, 16 otherwise)
  - `struct bcn::RefImage { int w, h; std::vector<float> rgba; bool snorm; }`
  - `bool bcn::DecodeReference(Fmt fmt, const uint8_t *blocks, size_t bytes, int w, int h, int row_pitch_bytes, RefImage *out)`
  - `enum bcn::SnormMode { SNORM_NONE, SNORM_REMAP_2U_MINUS_1 }`
  - `struct bcn::Delta { float max_v[4]; float mean_v[4]; int pixels; }`
  - `Delta bcn::ComputeDelta(const float *gpu, int w, int h, int row_floats, const RefImage &ref, unsigned channels, SnormMode mode)`
  - `unsigned bcn::ChannelsRGB()` = `1|2|4`, `unsigned bcn::ChannelsRGBA()` = `1|2|4|8`

- [ ] **Step 1: Write the failing host test**

Create `native/tests/bcn_verify_test.cpp` with hand-authored blocks and exact expectations:

```cpp
// BC1 solid red: c0 = c1 = 0xF800, indices 0
const uint8_t red_bc1[8] = {0x00,0xF8, 0x00,0xF8, 0,0,0,0};
// BC1 with 4-colour interpolation: c0 = white, c1 = black, indices 0,1,2,3 per row
const uint8_t ramp_bc1[8] = {0xFF,0xFF, 0x00,0x00, 0x00,0x01,0x02,0x03};
// BC4 UNORM: e0 = 255, e1 = 0, indices 0..7 (8-value mode)
const uint8_t bc4u[8] = {255,0, 0x00,0x12,0x34,0x56,0x78};
// BC4 SNORM: e0 = 127, e1 = -127, indices 0..7
const uint8_t bc4s[8] = {127,0x81, 0x00,0x12,0x34,0x56,0x78};
```

Assertions:
- `FmtBlockBytes` is 8 for `FMT_BC1`/`FMT_BC4U`/`FMT_BC4S`, 16 for `FMT_BC2`/`FMT_BC3`/`FMT_BC5U`/`FMT_BC7`.
- `DecodeReference(FMT_BC1, red_bc1, 8, 4, 4, 8, &ref)` yields `(1,0,0,1)` on every texel.
- `ramp_bc1` row 0 texels 0..3 are white (index 0), black (index 1), `2/3` (index 2), `1/3` (index 3), in that order.
- `bc4u` decodes to `{1.0, 0.0, 6/7, 5/7, 4/7, 3/7, 2/7, 1/7}` mapped onto the 4x4 block.
- `bc4s` produces `snorm == true` and values `{1, -1, 5/7, 3/7, 1/7, -1/7, -3/7, -5/7}` at the corresponding indices (single-channel value replicated into R,G,B; A = 1).
- `DecodeReference` returns false for a byte count smaller than `blocks * block_bytes`.
- `ComputeDelta` of an identical buffer is zero; of a buffer with one channel off by 0.25 it reports `max_v[0] == 0.25f` and `pixels == w*h`.
- `ComputeDelta(..., SNORM_REMAP_2U_MINUS_1)` maps a sampled `0.0` to `-1` and `1.0` to `+1` before comparing.

Run it and confirm it fails to compile because the module does not exist.

- [ ] **Step 2: Vendor `bcdec.h` and implement the module**

Copy `bcdec.h` from `https://github.com/iOrange/bcdec` (MIT licence header intact). In `native/bcn_verify.cpp`:

```cpp
#define BCDEC_IMPLEMENTATION
#include "bcdec.h"
#include "bcn_verify.hpp"
```

Decode rules:
- BC1/BC2/BC3/BC7: call `bcdec_bc1/bc2/bc3/bc7` into an RGBA8 scratch row, then convert `u8 / 255.0f`.
- BC4U/BC5U: `bcdec_bc4/bc5` into a single/two-channel `uint8_t` scratch, then `/255.0f`.
- BC4S/BC5S: do **not** use the UNORM decoder. Sign-extend endpoints (`(int8_t)byte`), interpolate with the BC4 8-value rule when `e0 > e1` as **signed** comparison, then store `value / 127.0f` with `snorm = true`.
- BC6HU/BC6HS: `bcdec_bc6h_float` into 3 floats per texel (A = 1). Task 7 supplies the block generator; the decode path belongs here so the reference and the upload share one decoder.
- Return `false` when `bytes < ceil(w/4) * ceil(h/4) * FmtBlockBytes(fmt)`; honour `row_pitch_bytes` when it is larger than the tight row pitch.

`ComputeDelta` walks `h` rows of `w` texels, `4` floats per GPU texel and `4` floats per reference texel, applies `SNORM_REMAP_2U_MINUS_1` to the GPU value before comparison, and only accumulates channels present in `channels`.

- [ ] **Step 3: Run the test to verify it passes**

```
cd /root/workspace/BCnBench
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_verify_test.cpp native/bcn_verify.cpp -o /tmp/bcn_verify_test
/tmp/bcn_verify_test
```

Expected: exit 0, one line per assertion group.

- [ ] **Step 4: Add the host test to CI**

In `.github/workflows/build-native.yml`, add a `host-tests` job on `ubuntu-latest` that runs the three host tests (this one plus the ones from Tasks 2 and 4) with `-Wall -Wextra -Werror`.

- [ ] **Step 5: Commit**

```bash
git add native/bcdec.h native/bcn_verify.cpp native/bcn_verify.hpp native/tests/bcn_verify_test.cpp .github/workflows/build-native.yml
git commit -m "native: add CPU reference decode and delta module"
```

---

### Task 2: Options and result formatting modules

**Files:**
- Create: `native/bcn_options.hpp`
- Create: `native/bcn_result.hpp`
- Create: `native/bcn_result.cpp`
- Test: `native/tests/bcn_options_test.cpp`
- Test: `native/tests/bcn_result_test.cpp`

**Interfaces:**
- Produces:
  - `struct bcn::Options { bool quick; bool full; bool legacy; bool verify; std::string formats; const char *error; }`
  - `Options bcn::ParseOptions(int argc, char **argv)`
  - `bool bcn::FormatEnabled(const Options &, const char *name)` — true when `formats` is empty or contains `name` as a comma-separated token
  - `struct bcn::ResultRow { std::string case_name, fmt, vke, mode, note, reason; int w, h, mips, layers; bool skipped, known_limitation; float raw_min, raw_max, max_delta, limit; int ms; }`
  - `std::string bcn::FormatResult(const ResultRow &)` — `RESULT ` line with `ok=0|1` derived from `max_delta <= limit` unless `skipped`
  - `std::string bcn::FormatSummary(int pass, int fail, int skipped, int limited, int uploads)`
  - `int bcn::ExitCode(int fail, int required_skipped)`

- [ ] **Step 1: Write the failing tests**

`native/tests/bcn_options_test.cpp`:
- `{}` → `verify == false`, `error == nullptr`.
- `--quick` → `quick == true`, `verify == true`.
- `--full` → `full == true`, `verify == true`.
- `--formats=BC1_UNORM,BC7_SRGB` → `FormatEnabled("BC7_SRGB")` true, `FormatEnabled("BC3_UNORM")` false.
- `--legacy` → `legacy == true`.
- `--bogus` → `error != nullptr` and no crash.
- `--formats=BC1 --full` → both flags survive.

`native/tests/bcn_result_test.cpp`:
- A `ResultRow` for `BC5_SNORM_mips9` with `max_delta = 0.0118`, `limit = 0.0157`, `raw_min = 0`, `raw_max = 1`, `mips = 9`, `w = h = 256`, `ms = 38` formats exactly as:

```
RESULT case=BC5_SNORM_mips9 fmt=BC5_SNORM vke=BC5_SNORM_BLOCK size=256x256 mips=9 layers=1 mode=shader raw=0.000..1.000 ok=1 max_delta=0.0118 limit=0.0157 ms=38
```

- A `skipped` row prints `skipped=1 reason=d3d11_no_subrect_update` and no `ok=`.
- A `known_limitation` row prints `known_limitation=first_layer_only note=layer0_ok=1`.
- A `note` row prints `note=block_average`.
- `FormatSummary(13,0,1,3,42)` prints `SUMMARY pass=13 fail=0 skipped=1 limited=3 uploads=42 exit=0`.
- `ExitCode(0,0) == 0`, `ExitCode(2,0) == 1`, `ExitCode(0,1) == 2`.

- [ ] **Step 2: Implement both modules**

`FormatResult` field order is fixed by the examples above (`case fmt vke size mips layers mode raw ok max_delta limit [note|reason] ms`). Floats use `%.4f`. `size` is `WxH`. `raw=` prints `%.3f..%.3f`. `FormatSummary` appends `exit=<ExitCode(...)>`.

- [ ] **Step 3: Run the tests**

```
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_options_test.cpp -o /tmp/bcn_options_test && /tmp/bcn_options_test
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_result_test.cpp native/bcn_result.cpp -o /tmp/bcn_result_test && /tmp/bcn_result_test
```

Expected: both exit 0.

- [ ] **Step 4: Commit**

```bash
git add native/bcn_options.hpp native/bcn_result.hpp native/bcn_result.cpp native/tests/bcn_options_test.cpp native/tests/bcn_result_test.cpp
git commit -m "native: add CLI options and RESULT/SUMMARY formatting"
```

---

### Task 3: D3D11 readback harness with one BC1 case

**Files:**
- Create: `native/bcn_bench_verify.hpp`
- Create: `native/bcn_bench_verify.cpp`
- Modify: `native/BCnBench.cpp` (WinMain dispatch + `#include`)
- Modify: `.github/workflows/build-native.yml` (compile every `native/*.cpp`)

**Interfaces:**
- Consumes: `bcn::Options`, `bcn::ResultRow`, `bcn::FormatResult`, `bcn::FormatSummary`, `bcn::DecodeReference`, `bcn::ComputeDelta`, `bcn::ExitCode`.
- Produces:
  - `struct bcn::VerifyCase { Fmt fmt; bool srgb; int w, h, mips, layers, depth; int src_row_pitch_pad; const char *name; bool subrect_skipped; };` — deliberately **no** `DXGI_FORMAT`: the header stays Windows-free and the `.cpp` maps `(fmt, srgb)` to a DXGI format.
  - `const std::vector<VerifyCase> &bcn::VerificationCases(const Options &)`
  - `const char *bcn::PsSource()`
  - `int bcn::RunVerification(ID3D11Device *dev, ID3D11DeviceContext *ctx, const Options &opt, const char *out_path);` — returns the process exit code and writes `BCnBench_RESULT.txt`.

- [ ] **Step 1: Write the failing host test for the shader source and case table**

The D3D11 module cannot run on Linux, so pin the parts that can be wrong silently, in `native/tests/bcn_bench_verify_test.cpp`:

- `bcn::VerificationCases(Options{})` contains the BC1 baseline case `{fmt=FMT_BC1, srgb=false, w=256, h=256, mips=1, layers=1, depth=1, name="BC1_UNORM"}`.
- `bcn::VerificationCases(options_with_formats("BC7_UNORM"))` is empty.
- `bcn::PsSource()` contains `SampleLevel`, `nointerpolation`, and a division by the texture size (search for `/ size` or `1.0f /` next to a size uniform), proving the sample point is the texel centre rather than an interpolated UV.
- A compile-time assertion that `VerifyCase` has no `DXGI_FORMAT` member is not expressible; instead assert the file `native/bcn_bench_verify.hpp` does not contain the strings `<windows.h>` or `<d3d11.h>` (read it with `std::ifstream`).

- [ ] **Step 2: Implement the harness**

- Create the device-side resources once: a fullscreen-triangle vertex shader (`SV_VertexID`), a pixel shader with `Texture2D`, `Texture2DArray`, `Texture3D`, and `uint mode, slice` from a constant buffer, compiled with the app's existing dynamic `D3DCompile` loader pattern (`native/BCnBench.cpp:351-366`).
- Per case: encode blocks with `bcn::EncodeImageBCn`, create the texture (`D3D11_USAGE_DEFAULT`, `BIND_SHADER_RESOURCE`, `MipLevels`/`ArraySize` from the case), upload with `UpdateSubresource` (`SrcRowPitch` from the encoder's pitch, `SrcDepthPitch` for 3D), create an SRV for the verified mip/slice, render into `R32G32B32A32_FLOAT` (BC6H uses `R16G16B16A16_FLOAT`), `CopyResource` into a `D3D11_USAGE_STAGING` texture, `Map` with `D3D11_MAP_READ`, run `DecodeReference` + `ComputeDelta` on the same block buffer, build the `ResultRow`, write it.
- Flip nothing: the PS samples at `(floor(pos.xy) + 0.5) / size` with top-left origin, which matches the reference's row order.
- `RunVerification` writes the header once, one `RESULT` per case, the `SUMMARY`, `FlushFileBuffers`, and returns `ExitCode`. The header is
  `BCnBench 1.0.0 arch=<x64|x86> adapter=<DXGI_ADAPTER_DESC::Description> mode=<full|quick> content=fnv1a:<8 hex> uploads=<N>`,
  where `arch` matches the `_WIN64` macro, `content` is an FNV-1a over the case names and the uploaded block bytes, and `uploads` counts every `UpdateSubresource` call made by the pass.
- In `BCnBench.cpp`, parse `__argc/__argv` with `ParseOptions` before creating the window; if `verify`, create the device off-screen (no window), run, and `ExitProcess(code)`; if `error`, show one `MessageBoxA` and exit 2. Otherwise run the existing interactive path unchanged.

- [ ] **Step 3: Verify the Windows build**

```
sudo apt-get install -y --no-install-recommends g++-mingw-w64-x86-64 mingw-w64-x86-64-dev g++-mingw-w64-i686 mingw-w64-i686-dev
x86_64-w64-mingw32-g++ -O2 -std=c++17 native/*.cpp -o /tmp/BCnBench_x64.exe -static -static-libgcc -static-libstdc++ -mwindows -ld3d11 -ldxgi -lgdi32 -luser32
i686-w64-mingw32-g++ -O2 -std=c++17 native/*.cpp -o /tmp/BCnBench_x32.exe -static -static-libgcc -static-libstdc++ -mwindows -ld3d11 -ldxgi -lgdi32 -luser32
```

Expected: both link with no warnings from the new files.

- [ ] **Step 4: Run the host test**

```
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_bench_verify_test.cpp -o /tmp/bcn_bench_verify_test && /tmp/bcn_bench_verify_test
```

Expected: exit 0.

- [ ] **Step 5: Commit**

```bash
git add native/bcn_bench_verify.hpp native/bcn_bench_verify.cpp native/BCnBench.cpp native/tests/bcn_bench_verify_test.cpp .github/workflows/build-native.yml
git commit -m "native: add D3D11 readback verification pass (BC1 baseline)"
```

---

### Task 4: 8-bit format matrix, BC2 encoder and SRGB variants

**Files:**
- Modify: `native/bcn_core.hpp` (add `EncodeBC2Block`, extend `EncodeImageBCn`)
- Modify: `native/bcn_bench_verify.cpp` (case table + format mapping)
- Test: `native/tests/bcn_core_test.cpp`

**Interfaces:**
- Consumes: `bcn::EncodeImageBCn(TexMode, const std::vector<uint8_t> &rgba, int w, int h)`.
- Produces:
  - `std::vector<uint8_t> bcn::MakeTestImageRGBA(int w, int h)` implementing section 6.2: 32 horizontal bands of 8 rows where `R = band * 8`, `G = 255 - R`, `B = (R * 7) & 0xFF`, `A = 255`; one quadrant replaced by a horizontal `0..255` gradient; one 4x4 block written with indices 0..3 to exercise endpoint interpolation. Pure, deterministic, host-testable.
  - `bcn::MODE_BC2` added to `enum TexMode` with `"BC2 (DXT3)"` in `kModeNames`, and `std::vector<uint8_t> EncodeBC2Image(const std::vector<uint8_t> &rgba, int w, int h)`; the verification case table gains the eight 8-bit formats plus the skipped BC1-RGB row.

- [ ] **Step 1: Write the failing encoder test**

`native/tests/bcn_core_test.cpp`:
- `EncodeBC2Block` of a 4x4 solid `(255,0,0,255)` block produces 16 bytes whose first 8 decode as BC1 red and whose last 4 are `0xFF` (4-bit alpha 0xF for every texel).
- A block with alpha `0x00/0x11/0x22/.../0xFF` encoded and decoded through `DecodeReference(FMT_BC2, ...)` returns alpha within `1/15` of the source.
- `EncodeImageBCn(MODE_BC2, ...)` returns exactly `ceil(w/4)*ceil(h/4)*16` bytes for `w=h=17`.
- Every existing mode still returns its documented size (`MODE_BC1`/`MODE_BC4` 8 bytes/block, others 16).

- [ ] **Step 2: Implement the BC2 encoder and extend the case table**

BC2 layout: 8 bytes of 4-bit alpha (texel order left-to-right, top-to-bottom, `alpha << 4 | alpha`), then the BC1 colour block produced by `EncodeBC1Block`. Reuse `EncodeBC1Block`; do not duplicate it.

Case table entries (name, DXGI format, `bcn::Fmt`, srgb, threshold):

```
BC1_UNORM   DXGI_FORMAT_BC1_UNORM       FMT_BC1  false  6/255
BC1_SRGB    DXGI_FORMAT_BC1_UNORM_SRGB  FMT_BC1  true   6/255
BC2_UNORM   DXGI_FORMAT_BC2_UNORM       FMT_BC2  false  6/255
BC2_SRGB    DXGI_FORMAT_BC2_UNORM_SRGB  FMT_BC2  true   6/255
BC3_UNORM   DXGI_FORMAT_BC3_UNORM       FMT_BC3  false  6/255 (RGB), 4/255 (A)
BC3_SRGB    DXGI_FORMAT_BC3_UNORM_SRGB  FMT_BC3  true   6/255
BC7_UNORM   DXGI_FORMAT_BC7_UNORM       FMT_BC7  false  6/255
BC7_SRGB    DXGI_FORMAT_BC7_UNORM_SRGB  FMT_BC7  true   6/255
BC1_RGB     (never created)             FMT_BC1  false  skipped=1 reason=d3d11_maps_bc1_to_rgba
```

The `BC1_RGB` row is emitted by the harness without any D3D call: DXVK maps `DXGI_FORMAT_BC1_UNORM` to `VK_FORMAT_BC1_RGBA_UNORM_BLOCK`, so `BC1_RGB_UNORM_BLOCK` needs a Vulkan-native client and cannot be reached from D3D11.

Add `MakeTestImageRGBA` cases to `native/tests/bcn_core_test.cpp`: the 32 bands have the stated RGB values at row `band * 8`, the gradient quadrant spans 0 and 255 at its ends, and the 4x4 pattern block contains four distinct values in its top row.

SRGB handling: the sampled GPU value is already linear, so linearise the **reference** once with the sRGB EOTF before `ComputeDelta`. Add `bool srgb_to_linear` to the comparison call, or pre-linearise the `RefImage` in the harness — pick one and use it everywhere.

- [ ] **Step 3: Run the host test and rebuild**

```
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_core_test.cpp -o /tmp/bcn_core_test && /tmp/bcn_core_test
x86_64-w64-mingw32-g++ -O2 -std=c++17 native/*.cpp -o /tmp/BCnBench_x64.exe -static -static-libgcc -static-libstdc++ -mwindows -ld3d11 -ldxgi -lgdi32 -luser32
```

Expected: test exits 0, build links.

- [ ] **Step 4: Commit**

```bash
git add native/bcn_core.hpp native/bcn_bench_verify.cpp native/tests/bcn_core_test.cpp
git commit -m "native: add BC2 encoder and the 8-bit verification matrix"
```

---

### Task 5: BC4/BC5 UNORM and SNORM

**Files:**
- Modify: `native/bcn_core.hpp` (signed BC4 encoder + `MODE_BC4`/`MODE_BC4_SNORM`/`MODE_BC5_SNORM`)
- Modify: `native/bcn_bench_verify.cpp`
- Test: `native/tests/bcn_snorm_test.cpp`

**Interfaces:**
- Produces: `void EncodeBC4ChannelBlockSigned(const int8_t *block, int ch, uint8_t *out)`, `std::vector<int8_t> MakeTestImageSNORM(int w, int h)` implementing the section 6.2 SNORM bands (`-127, -96, -64, -32, 0, 32, 64, 96, 127`) with horizontal gradient and a 4x4 interpolation block, and `std::vector<uint8_t> EncodeBC4SignedImage(const std::vector<int8_t> &channel, int w, int h, int stride)`; case table gains `BC4_UNORM`, `BC4_SNORM`, `BC5_UNORM`, `BC5_SNORM`.

- [ ] **Step 1: Write the failing signed-encoder test**

- A constant `+127` block encodes and decodes (via `DecodeReference(FMT_BC4S)`) to `1.0` on every texel; `-127` to `-1.0`; `0` to `0.0`.
- A ramp `-127..127` round-trips with `max |decoded - v/127| <= 2/127`.
- `e0 > e1` in signed order selects the 8-value interpolation mode, exactly as the UNORM encoder does for `e0 > e1` unsigned.
- `BC5_SNORM` decodes R and G independently and leaves B = 0, A = 1.

- [ ] **Step 2: Implement the signed encoder and the bench case**

- Encode: per block, take min/max of the signed channel, write them as two's-complement bytes, choose the 8-value or 6-value index set by signed order, quantise each texel to the nearest index.
- Bench: after sampling, take `raw_min/raw_max` over the RGB channels; if `raw_min >= -1e-4 && raw_max <= 1+1e-4` use `SNORM_REMAP_2U_MINUS_1`, if `raw_min >= -1-1e-4 && raw_max <= 1+1e-4 && raw_min < -1e-4` use `SNORM_NONE`, otherwise emit `ok=0 reason=snorm_range`; print the chosen path as `note=snorm_path=remap|native`.
- UNORM cases use the R (and G) channel of `MakeTestImageRGBA`; its 32 bands span 0..248 and the gradient quadrant covers 0 and 255, matching section 6.2 closely enough that any 8-bit step error above `2/255` still fails.
- Threshold `2/127` for SNORM, `2/255` for UNORM.

- [ ] **Step 3: Run and build**

```
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_snorm_test.cpp native/bcn_verify.cpp -o /tmp/bcn_snorm_test && /tmp/bcn_snorm_test
x86_64-w64-mingw32-g++ -O2 -std=c++17 native/*.cpp -o /tmp/BCnBench_x64.exe -static -static-libgcc -static-libstdc++ -mwindows -ld3d11 -ldxgi -lgdi32 -luser32
```

- [ ] **Step 4: Commit**

```bash
git add native/bcn_core.hpp native/bcn_bench_verify.cpp native/tests/bcn_snorm_test.cpp
git commit -m "native: add BC4/BC5 SNORM encoders and dual-path verification"
```

---

### Task 6: Sizes, mip chains, array and 3D

**Files:**
- Modify: `native/bcn_bench_verify.cpp` (case generation + upload loops)
- Test: `native/tests/bcn_bench_verify_test.cpp` (extend)

**Interfaces:**
- Consumes: the `VerifyCase` struct and `VerificationCases()` from Task 3.
- Produces: the same `std::vector<VerifyCase> bcn::VerificationCases(const Options &)` extended with the structure cases (no new struct fields; `dxgi` is never part of `VerifyCase`, the `.cpp` maps `(fmt, srgb)` at upload time).

- [ ] **Step 1: Write the failing case-table test**

Assert `VerificationCases(Options{})` contains, by name:
`BC1_mips9` (256x256, mips 9), `BC1_1x1`, `BC1_2x2`, `BC1_7x3`, `BC1_15x17`, `BC1_130x66`, `BC1_2048`, `BC3_array2` (64x64, layers 2), `BC1_3d2` (64x64, depth 2), `BC3_padded_pitch` (64x64, `src_row_pitch_pad = 64`), `BC3_subrect` (`subrect_skipped = true`).
Assert every `BC1_*` case has `fmt == FMT_BC1` and `srgb == false`, and that `mips` never exceeds `floor(log2(max(w,h))) + 1`.

- [ ] **Step 2: Implement uploads and verification per case**

- Mip chain: loop `m` from 0 to `mips-1`, encode that level's dimensions, `UpdateSubresource(tex, m, ...)`, then verify that level through an SRV with `MostDetailedMip = m, MipLevels = 1` rendered into a target of the mip's size.
- Array: `UpdateSubresource(tex, m + layer * mips, ...)`; verify each layer with a `TEXTURE2DARRAY` SRV (`FirstArraySlice = layer, ArraySize = 1`) and the array shader path.
- 3D: `UpdateSubresource(tex, 0, ...)` with `SrcDepthPitch = SrcRowPitch * h`; verify each slice with a `TEXTURE3D` SRV (`FirstWSlice = z, WSize = 1`).
- Padded pitch: `SrcRowPitch = tight + src_row_pitch_pad` and a source buffer allocated at that pitch; publish `pitch=<texels>` in the row as `note=srcpitch=<bytes>` so the host can join it with `stride=` in the DXVM marker.
- Sub-rect: emit `skipped=1 reason=d3d11_no_subrect_update`.
- 2048x2048: single case at the end of the list, memory budget guarded by allocating and freeing the source buffer before creating the texture.

- [ ] **Step 3: Run the host test and build**

```
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_bench_verify_test.cpp -o /tmp/bcn_bench_verify_test && /tmp/bcn_bench_verify_test
x86_64-w64-mingw32-g++ -O2 -std=c++17 native/*.cpp -o /tmp/BCnBench_x64.exe -static -static-libgcc -static-libstdc++ -mwindows -ld3d11 -ldxgi -lgdi32 -luser32
```

- [ ] **Step 4: Commit**

```bash
git add native/bcn_bench_verify.cpp native/tests/bcn_bench_verify_test.cpp
git commit -m "native: verify mip chains, odd sizes, arrays, 3D and padded pitch"
```

---

### Task 7: BC6H constant blocks

**Files:**
- Create: `native/bcn_bc6h.hpp`
- Create: `native/bcn_bc6h.cpp`
- Modify: `native/bcn_bench_verify.cpp` (BC6H cases)
- Test: `native/tests/bcn_bc6h_test.cpp`

**Interfaces:**
- Produces: `std::array<uint8_t,16> bcn::MakeConstantBc6hBlock(float value, bool is_signed);` — a BC6H block that decodes to `value` on all 16 texels.

- [ ] **Step 1: Write the failing constant-block test**

For each `value` in `{0.0f, 0.05f, 0.25f, 1.0f, 4.0f, 16.0f, 64.0f, 256.0f, 1024.0f}` and `is_signed` in `{false, true}`:
- `DecodeReference(FMT_BC6HU|FMT_BC6HS, block.data(), 16, 4, 4, 16, &ref)` succeeds and all 16 texels are within `max(1/1024, 0.05f * value)` of `value` (and of `-value` for some negative signed values `{-1, -16, -256}`).
- The block's mode bits are a single valid mode — decode must not return black/NaN for any value.

This test is the specification of the bit packing; iterate until it passes.

- [ ] **Step 2: Implement the packing**

Use BC6H mode 11 (the endpoint mode that stores all eight endpoints without delta), quantise the target half value to the mode's field widths, set every index to 0, and verify the decode path returns the constant. For `is_signed`, negate the value and set the signed mode's sign bit. Do not implement a general encoder — only constant blocks.

- [ ] **Step 3: Wire the BC6H cases**

`BC6H_UF16` and `BC6H_SF16` cases upload one texture per value (64x64, each 4x4 block filled with `MakeConstantBc6hBlock(value, is_signed)`), render into `R16G16B16A16_SFLOAT`, and compare against `DecodeReference` of those same blocks (which returns the constant). One case per `(fmt, value)` named `<fmt>_<value>`, `mode=blockconst`, `note=block_average`, threshold `max(1/1024, 0.05 * max(|value|, 1))`. No BC6H encoder is written.

- [ ] **Step 4: Run and build**

```
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_bc6h_test.cpp native/bcn_bc6h.cpp native/bcn_verify.cpp -o /tmp/bcn_bc6h_test && /tmp/bcn_bc6h_test
x86_64-w64-mingw32-g++ -O2 -std=c++17 native/*.cpp -o /tmp/BCnBench_x64.exe -static -static-libgcc -static-libstdc++ -mwindows -ld3d11 -ldxgi -lgdi32 -luser32
```

- [ ] **Step 5: Commit**

```bash
git add native/bcn_bc6h.hpp native/bcn_bc6h.cpp native/bcn_bench_verify.cpp native/tests/bcn_bc6h_test.cpp
git commit -m "native: verify BC6H with constant blocks"
```

---

### Task 8: View formats, lifecycle, image→image, capability contract, release wiring

**Files:**
- Modify: `native/bcn_bench_verify.cpp`
- Modify: `native/BCnBench.cpp` (capability printout + report docs)
- Modify: `README.md` (verification section)
- Modify: `.github/workflows/build-native.yml` (artifact names, host tests)

- [ ] **Step 1: Add the special cases**

- `viewformat_dual`: create `DXGI_FORMAT_BC1_TYPELESS`, upload BC1 blocks via `UpdateSubresource`, then create two SRVs (`BC1_UNORM` and `BC1_UNORM_SRGB`). Print `srv_unorm=ok|err srv_srgb=ok|err`; the row is `ok=1` only when the UNORM SRV works, and an SRGB SRV failure sets `note=srv_srgb=err`, never `fail`.
- `srgb_vs_unorm`: identical blocks as `BC1_UNORM` and `BC1_UNORM_SRGB`, both compared against the linear reference; assert the two `max_delta` values are printed in one row.
- `lifecycle`: create and release 200 small BC1 textures, then a 1024x1024 BC7 texture, and verify the last one; report `created=200 released=200`.
- `image_to_image`: upload BC1 to texture A, `CopySubresourceRegion` into texture B, verify B.
- `capability`: for the 14 format list, call `CheckFormatSupport`, print `CAP fmt=<name> sup=0x%x`, and count unsupported required formats as `skipped`.

- [ ] **Step 2: Add `--quick` and run the full local check**

`--quick` keeps the four proven formats (`BC1_UNORM`, `BC3_UNORM`, `BC5_UNORM`, `BC7_UNORM`), one mip level, no odd sizes/arrays/3D, and skips readback: each case still emits a `RESULT` with `mode=visual` and `ok=1` only when the draw completed, and the header prints `mode=quick`. `--full` is the default and runs everything.

Run each host test with its own dependencies (the test files each define `main`, so they must never be linked together):

```
cd /root/workspace/BCnBench
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_verify_test.cpp    native/bcn_verify.cpp -o /tmp/t1 && /tmp/t1
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_result_test.cpp    native/bcn_result.cpp -o /tmp/t2 && /tmp/t2
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_options_test.cpp   -o /tmp/t3 && /tmp/t3
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_core_test.cpp      -o /tmp/t4 && /tmp/t4
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_snorm_test.cpp     native/bcn_verify.cpp -o /tmp/t5 && /tmp/t5
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_bc6h_test.cpp      native/bcn_bc6h.cpp native/bcn_verify.cpp -o /tmp/t6 && /tmp/t6
g++ -std=c++17 -O2 -Wall -Wextra -Werror native/tests/bcn_bench_verify_test.cpp -o /tmp/t7 && /tmp/t7
x86_64-w64-mingw32-g++ -O2 -std=c++17 native/*.cpp -o /tmp/BCnBench_x64.exe -static -static-libgcc -static-libstdc++ -mwindows -ld3d11 -ldxgi -lgdi32 -luser32
i686-w64-mingw32-g++ -O2 -std=c++17 native/*.cpp -o /tmp/BCnBench_x32.exe -static -static-libgcc -static-libstdc++ -mwindows -ld3d11 -ldxgi -lgdi32 -luser32
```

- [ ] **Step 3: Document the device run**

README section: install r6 of the wrapper, run `BCnBench_x64.exe --full` (writes `BCnBench_RESULT.txt`, exits with 0/1/2), `--quick` for a smoke run, `--formats=BC1_UNORM,BC7_SRGB` to narrow, and `--legacy` to tag a `DXVM_BCN_LEGACY=1` run. State that `res_srgb=err` is expected until DXVM stops pinning `pViewFormats`.

- [ ] **Step 4: Commit**

```bash
git add native/bcn_bench_verify.cpp native/BCnBench.cpp README.md .github/workflows/build-native.yml
git commit -m "native: add view-format, lifecycle and capability checks; document runs"
```

---

## Device verification (owner)

1. Install `dxvm-v0.3.0-bcn-astc-r6.tzst` and run `BCnBench_x64.exe --full` with `DXVM_BCN_ASTC_DIAG=1`.
2. `BCnBench_RESULT.txt`: every required case `ok=1` except documented `skipped`/`known_limitation`; `SUMMARY ... exit=0`.
3. `dxvm_log_*.BCnBench_x64.exe.*.txt`: no `transcode=fail`, and at least `uploads` `transcode=ok` markers; for `BC3_padded_pitch` compare `stride=` with the bench's `note=srcpitch=`.
4. Repeat with `BCnBench_x32.exe`; the two result files must match line for line apart from timing (`ms=`).