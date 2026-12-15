# DXVM

**DirectX to Vulkan for Mali.** A Vulkan-on-Vulkan ICD that lets DXVK run on Mali GPUs, built for Winlator and Bannerlator.

[![Release](https://img.shields.io/github/v/release/danzfadlullah/DXVM?label=release)](https://github.com/danzfadlullah/DXVM/releases)
[![License](https://img.shields.io/github/license/danzfadlullah/DXVM?label=license)](LICENSE)
[![Platform](https://img.shields.io/badge/platform-Android%20arm64-555)](docs/device-probe.txt)
[![DXVK](https://img.shields.io/badge/DXVK-3.1.1-478AD6)](https://github.com/doitsujin/dxvk)

**English** · [Bahasa Indonesia](README.id.md) · [中文](README.zh.md) · [العربية](README.ar.md) · [Русский](README.ru.md) · [हिन्दी](README.hi.md)

[What it is](#what-it-is) · [Status](#status) · [Install](#quick-start) · [Supported](#supported) · [Covers](#what-it-covers) · [Limitations](#known-limitations)

## What it is

DXVM sits between DXVK and the real driver, which is either the Mali blob or PanVK. It is a native Mesa-style ICD: every Vulkan object it exposes (sync, descriptors, pipelines, shader modules, images, buffers, memory, queries, events) is a Mesa object owned by DXVM and backed by a downstream handle. It covers the Vulkan features Mali does not expose, including block-compressed textures, clip and cull distance, dual-source blend and multi-viewport. On a PanVK downstream it keeps PanVK's native paths instead of forcing Mali emulation onto it. It presents through Mesa's X11 WSI, software by default, with the native AHardwareBuffer path opt-in through `DXVM_WSI_AHB=1`.

DXVM is not a Vulkan layer. The loader sees it as the ICD, and DXVM forwards work to the real driver.

![A Windows game's D3D9, D3D11, D3D12 or OpenGL calls are translated to Vulkan, pass through the DXVM ICD, and reach either the Mali blob or a PanVK downstream driver](docs/architecture-final.svg)

## Status

**v0.6.0** is the current release (DXVK 2.x/3.x support line).

- **Native sync objects (v0.5.20).** `VkSemaphore` and `VkFence` are now Mesa objects owned by DXVM whose permanent sync is backed by a downstream semaphore or fence (phase 1 of `docs/architecture-native-driver.md`). Mesa WSI attaches its temporary to DXVM's own objects, so the acquire semaphore is signalled natively and the manual signal is gone. Submit conversion forwards downstream handles and drops waits on WSI temporaries, which stand for already-signalled. Validated on PanVK (DX9 32/0, DX11 69/3) and on the Mali blob with no per-case regressions against the v0.5.15 baseline.
- **Native-driver architecture complete (v0.6.0, phases 1–5).** Every object type is now a Mesa object owned by DXVM with a downstream backing handle: sync (phase 1), descriptor pools/layouts/sets and the push-descriptor pool model (phase 2), shader modules/pipeline caches/pipelines with chained-module materialization on the native create path (phase 3), query pools/events, memory (both allocation paths tracked) and the image/buffer lifecycle (phase 4). Query/event command entrypoints and pipeline-cache data entrypoints are own implementations that unwrap handles instead of generated passthrough trampolines (phase 5). Two defects found while completing it are fixed in this release: a non-recursive-lock stall when a tracking object was created under the resource lock, and an unmap of fallback (PanVK) memory that never reached the downstream driver, which made every BC readback after the first come back zero. Per-driver gates are unchanged: Mali emulation where the blob needs it, native passthrough where PanVK-capable downstreams provide it. The as-built architecture is documented in `docs/architecture-final.md`.
- **PanVK downstream is safe to use (v0.5.20).** DXVM detects a PanVK downstream and keeps its native paths instead of forcing Mali emulation onto it: robustness2 and BC features follow downstream capabilities, descriptor update/push templates stay native, the allocated-set `vkCmdPushDescriptorSetKHR` emulator is used only when the downstream driver lacks `VK_KHR_push_descriptor`, and push-pool teardown no longer destroys descriptor pools explicitly on PanVK (this fixes the DX12 teardown crash). Mali-specific shader passes, descriptor flushing and the DX9 pipeline guard stay gated to the drivers that need them, so the Mali blob path is unchanged. Validated end-to-end on Mali-G615 with BCnBench Run All: PanVK results now match the original-wrapper PanVK baseline exactly (DX9 32/0, DX11 69/3, DX12 93/1, GL 42/42, Vulkan 59/2; the remaining failures are baseline-known cases, not DXVM regressions). The Mali blob remains fully validated as before (GL 42/42).
- **Legacy pure path repaired (v0.5.18).** The `pure` BCn path (CPU decode to RGBA8) again handles BC6H/BC7, odd sizes and 3D uploads correctly; BC7 sRGB views land on the sRGB format. Remaining pure-only quirks: `lifecycle`/`image_to_image` cases fail.
- **BCn path selector (v0.5.17).** `DXVM_BCN_PATH=full|hybrid|pure` chooses the emulation path (default `full`); the hybrid RGBA8 route for array/3D textures remains opt-in for full-array SRV sampling, which the ASTC path also handles. Legacy aliases `DXVM_BCN_LEGACY=1` (=pure) and `DXVM_NO_ARRAY_RGBA=1` (=full) still work.
- **Array/3D BCn textures route to RGBA8 by default (v0.5.16).** Sampled reads of arrayed ASTC images return zero on the Mali blob, and per-layer SRV sampling of BC arrays stays black in every form; arrayed/3D BC textures are therefore decoded to RGBA8 images instead (kill-switch `DXVM_NO_ARRAY_RGBA=1`). Full-array SRV sampling validates correctly; 2D BCn textures keep the full ASTC transcode.
- **DX9 no longer dies on FFP/instancing pipelines (v0.5.15).** DXVK-D3D9 fixed-function pipelines with many dummy attributes on an instance-rate binding crashed the Mali compiler; the wrapper now refuses that exact signature gracefully (kill-switch `DXVM_NO_DX9_PIPE_GUARD=1`), so the DX9 suite completes with those cases failing instead of the process dying. DX11/DX12 are unaffected.
- **DXVK 3.1.1 runs on Mali.** D3D11 and D3D9 titles start, render, and present. Validated with [BCnBench](https://github.com/danzfadlullah/BCnBench) x64 (DX11 and DX9) and Need for Speed Most Wanted Black Edition (D3D9).
- **BCn textures now sample correctly on Mali (v0.5.14).** End-to-end BC-to-ASTC sampling validated with BCnBench DX11 (BC1/2/3/4/6H/7). Fix: the wrapper re-issues tracked uniform-buffer descriptors right before graphics binds, compensating for the Mali driver's bind-time descriptor snapshot.
- **BCn capability is reported through `vkGetPhysicalDeviceFormatProperties2`**, which is where DXVK 2.x/3.x queries block-compressed support.
- **sRGB BCn views are preserved.** D3D9 enables sRGB with a sampler state on a UNORM resource. The ASTC rewrite now keeps the UNORM and sRGB view formats and translates the requested view, restoring the sRGB decode.
- **Maintenance5 layout queries are emulated.** The Mali blob lacks `vkGetDeviceImageSubresourceLayoutKHR`, which DXVK 3.x calls unchecked for DIRECT-map textures; the wrapper now answers it from a temporary image. This fixed a crash in Naruto Storm 3 (DX11). The release package is also stripped and built with `-Os` (~4.9 MB).
- **Direct3D 12 works through vkd3d-proton.** Device creation at FL 12.1 succeeds on Mali: the wrapper presents the surface vkd3d-proton hard-requires (vertex attribute divisor, push descriptors, descriptor indexing with 1M update-after-bind limits) and emulates push descriptors. Validated with the BCnBench DX12 suite; mesh shaders and ray tracing remain unsupported on this GPU.
- **Want to validate it yourself?** Grab [BCnBench](https://github.com/danzfadlullah/BCnBench), the BCn texture benchmark used for the DX9/DX11 checks above.
- **`VK_KHR_present_wait` is off by default** because the Mali blob faults in `vkWaitForPresentKHR`. Set `NO_PRESENT_WAIT=0` to re-enable it.
- **`vkCmdPipelineBarrier2` stencil-aspect fixup**, plus wider maintenance5/6 forwarding needed by DXVK 2.x/3.x.
- **BCn upload reads go through the app's own mapping**, and staging buffers are destroyed only after the queue drains. That removed intermittent texture corruption and flicker under DXVK 3.1.1.
- The validated DXVK 1.10.3 path still works.

### BCn emulation paths

DXVM emulates BCn textures on Mali, which has no BC support, by converting them on upload. `DXVM_BCN_PATH` selects the strategy (default `full`); the legacy aliases `DXVM_BCN_LEGACY=1` (= `pure`) and `DXVM_NO_ARRAY_RGBA=1` (= `full`) still work:

| Path | How it works | Benefits | Drawbacks |
|---|---|---|---|
| `full` (default) | Every BCn texture is transcoded to ASTC 4x4 on upload (BC6H to ASTC HDR). | Lowest memory (16 bytes per 4x4 block, same as BCn); sampling speed of native ASTC; full-array SRV sampling works. | Per-layer SRV sampling of BC arrays and 3D volume sampling return black/garbage on the Mali blob (see Known limitations). |
| `hybrid` | 2D textures use the full ASTC transcode; arrayed/3D BCn textures are decoded to RGBA8 images instead (BC6H stays on ASTC). | Keeps full-array SRV sampling working through RGBA8 images, as a hedge for configurations where ASTC array sampling misbehaves. | 4x memory for array/3D BCn textures; per-layer SRV and 3D sampling remain broken on this driver, so no measured advantage over `full` today. |
| `pure` | Every BCn texture is decoded to RGBA8 on the CPU (RGBA16F for BC6H); no ASTC anywhere. | Exact decode with no transcode loss (the BC5 edge artifact disappears); works where the ASTC path is unavailable. | Highest memory (64 bytes per 4x4 block, 128 for BC6H); legacy-path quirks remain (`lifecycle`/`image_to_image` cases fail). |

Validated device: Mali-G615 MC2 (`vendorID 0x13b5`, `deviceID 0xb8a31030`), driver `v1.r44p1-01eac0...`, Vulkan 1.3.247 via WineVulkan. DXVK and HUDs see the device as `DXVM(Mali-G615 MC2) 0.6.0`. The same device was also validated with a PanVK downstream driver (Mesa PanVK via `mali_kbase`), where DXVM now matches the original-wrapper PanVK baseline across the full BCnBench suite.

*DXVM is currently validated only on the device above. Results on other Mali GPUs or driver versions may differ and should be treated as experimental; please report what you observe.*

## Quick start

1. Download `dxvm-v0.6.0.tzst` from [Releases](https://github.com/danzfadlullah/DXVM/releases).
2. Import it in the in-app Wrapper Manager, or extract `usr/` into the container imagefs root.
3. Select **DXVM** as the Vulkan wrapper for the container or game.

<details>
<summary>Package contents</summary>

```text
usr/lib/libvulkan_wrapper.so
usr/lib/libdxvm_wsi_layer.so        # inert; no layer env vars needed
usr/lib/libadrenotools.so
usr/lib/lib{file_redirect_hook,hook_impl,main_hook,gsl_alloc_hook}.so
usr/lib/libc++_shared.so
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
usr/share/vulkan/explicit_layer.d/VkLayer_DXVM_WSI.json
```

</details>

## Supported

| DXVK | D3D9 | D3D11 | D3D12 |
|---|---|---|---|
| 3.1.1 | validated | validated | validated (vkd3d) |
| 1.10.3 | validated | validated | not supported |

DXVK 3.1.1 is validated with [BCnBench](https://github.com/danzfadlullah/BCnBench) x64 and NFS Most Wanted. DXVK 1.10.3 stays on its validated path.

## What it covers

| Area | Strategy |
|---|---|
| BC1 to BC7 | BCn to ASTC transcode at 4x4 via the basisu path; the legacy compute-shader path is opt-in with `DXVM_BCN_LEGACY=1` |
| BCn capability query | `vkGetPhysicalDeviceFormatProperties2` translated from BCn to ASTC, so DXVK 2.x/3.x sees support |
| sRGB BCn views | ASTC sRGB view over a UNORM image kept as a compatible view format |
| Cbuffer descriptors (DXVK 3.x) | Tracked per set and re-issued right before graphics `CmdBindDescriptorSets2` (the Mali driver snapshots descriptor sets at bind time) |
| `dualSrcBlend` | Rewritten to single-source factors with deep-copied state |
| `fillModeNonSolid` | Line and point modes map to fill |
| `multiViewport` | Clamped at command time |
| `shaderClipDistance` / `shaderCullDistance` | Advertised to DXVK 1.10.3 (required) and lowered with SPIRV-Tools (Mali passes ported to upstream v2026.5) |
| `VK_EXT_robustness2` | Core robustness plus dummy-resource substitution |
| `VK_KHR_load_store_op_none` | `NONE` translated to `DONT_CARE` |
| `VK_KHR_maintenance5/6` | Forwarded to core equivalents |
| `VK_KHR_present_wait` | Disabled by default; the Mali blob faults in `vkWaitForPresentKHR` |
| Presentation | Mesa software WSI by default; native AHB WSI opt-in with `DXVM_WSI_AHB=1` (can freeze NFS MW on DXVK 3.1.1) |
| Depth clip | Emulated for DXVK 3.x only; hidden from DXVK 1.10.3 to match the original wrapper |

Never hide clip/cull features from DXVK 1.10.3: it rejects FL 11_0, 10_1, and 10_0 when they are false. Lowering, not removal, is the fix for Mali.

See the [gap matrix](docs/gap-matrix.md) and the [device probe](docs/device-probe.txt).

<details>
<summary>Environment variables</summary>

Mesa software WSI is on by default; no `DXVM_WSI_AHB` entry is required. Set `DXVM_WSI_AHB=1` only for the native AHB present path.

| Variable | Values | Meaning |
|---|---|---|
| `DXVM_WSI_AHB` | `1`, `0` (default) | `1` forces the native AHB present path; `0` or unset uses Mesa software WSI |
| `DXVM_BCN_PATH` | `full` (default), `hybrid`, `pure` | `full`: every BCn texture is transcoded to ASTC. `pure`: CPU decode to RGBA8. `hybrid` is still parsed but currently lands on `full` |
| `DXVM_BCN_LEGACY` | `1`, `0` (default) | `1` selects the legacy compute-shader path, same as `DXVM_BCN_PATH=pure` |
| `DXVM_NO_ARRAY_RGBA` | `1`, `0` (default) | `1` forces `DXVM_BCN_PATH=full` |
| `DXVM_NO_BINDFLUSH` | `1`, `0` (default) | `1` skips the uniform-buffer descriptor flush before graphics binds (troubleshooting kill-switch) |
| `DXVM_BCN_ASTC_DIAG` | `1`, `0` (default) | `1` prints `[BCN-ASTC]` transcode markers |
| `DXVM_BCN_ARTIFACTS` | `1`, `0` (default) | `1` writes transcode artifacts to disk |
| `ADRENOTOOLS_DRIVER_PATH` | directory or file path | Where the real Vulkan driver is: a directory, or the driver file itself |
| `ADRENOTOOLS_DRIVER_NAME` | driver file name, for example `libvulkan_panvk.so` | Name of the driver inside `ADRENOTOOLS_DRIVER_PATH` |
| `ADRENOTOOLS_HOOKS_PATH` | directory path | Where the adrenotools hook libraries are |
| `USE_VVL` | `1`, `0` (default) | `1` routes through the intercepted Vulkan Validation Layers |
| `DXVM_LOG_LEVEL` | `error` (default), `trace`, `debug`, `verbose`, `all` | Wrapper log verbosity. Unset means `error`; any other value disables the log |
| `DXVM_CMD_LOG_LEVEL` | `none` (default), `name`, `all` | Command log detail. `name` logs entrypoint names, `all` also dumps arguments and costs a lot of frame time |
| `DXVK_HUD` | `0` (default), `1`, or a DXVK HUD list | DXVK heads-up display. Leave it unset for maximum frame rate |
| `DXVK_LOG_LEVEL` | DXVK levels, for example `none`, `error`, `warn`, `info`, `debug` | DXVK log verbosity |
| `MESA_LOG` | comma-separated Mesa debug flags, for example `wsi` | Mesa diagnostics |
| `MESA_LOG_FILE` | file path | File that receives the Mesa log |

Boolean variables read exactly `1` and `0`. Any other text, or leaving the variable unset, keeps the default.

For a clean run, leave Environment Variables empty. Unset `DXVK_HUD`, `DXVK_LOG_LEVEL`, `DXVM_LOG_LEVEL`, and `DXVM_CMD_LOG_LEVEL`.

Do not set `VK_INSTANCE_LAYERS`, `VK_LOADER_LAYERS_ENABLE`, `VK_LOADER_LAYERS_ALLOW`, `VK_LOADER_LAYERS_DISABLE`, or `MESA_VK_WSI_DEBUG`. This build handles those internally.

Recommended `dxvk.conf` for Mali stability:

```ini
dxvk.numCompilerThreads = 1
dxvk.numAsyncThreads = 1
dxvk.enableStateCache = True
```

</details>

<details>
<summary>Build from source</summary>

The repository holds the DXVM ICD module, Mesa patches, packaging scripts, and the validation tests. Apply it on top of the Mesa revision in `patches/mesa-revision.txt`:

```sh
git clone https://gitlab.freedesktop.org/mesa/mesa
git clone https://github.com/danzfadlullah/DXVM
cd mesa
git checkout 681b4df9a55dd94315f87011ea9a6ec27d3a96bb
git am ../DXVM/patches/mesa-681b4df9/*.patch
# place the SPIRV-Tools static libs (upstream v2026.5 + Mali passes) in src/vulkan/dxvm/lib/
# (see docs/build.md for prerequisites)

meson setup build-dxvm-android --cross-file ../DXVM/scripts/meson-android-aarch64.txt \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms=android,x11 -Dandroid-stub=true -Dllvm=false \
  -Dplatform-sdk-version=35 -Ddxvm-patched-spirv-tools=true
ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so
python3 ../DXVM/scripts/package_dxvm.py \
  --so build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so \
  --out dxvm-v0.6.0.tzst
```

Host smoke builds and the entrypoint, dispatch, and contract tests live in `tests/dxvm/` and `scripts/verify_dxvm.sh`.

</details>

## Known limitations

- BC4 and BC5 (ATI1/ATI2) verification on D3D9 still reports a mismatch. The BCn to ASTC transcode itself is verified correct; the difference is in the D3D9 sampling and readback path.
- BCn texture-array and 3D views sampled through per-layer SRVs still render black; full-array SRV sampling works on the ASTC path (v0.5.19 default) and via the RGBA8 route (`DXVM_BCN_PATH=hybrid`). 2D BCn sampling is correct.
- Native AHB present (`DXVM_WSI_AHB=1`) can freeze Need for Speed Most Wanted under DXVK 3.1.1. Leave the default software WSI for that title.
- D3D12 needs vkd3d-proton, not DXVK.

## Branches and releases

- `main`: v0.6.0, the DXVK 2.x/3.x source line.
- `mesa`: full Mesa tree with the DXVM patches applied; this builds the wrapper.
- Release tag `dxvm-v0.6.0` is the current release.

## Credits and license

Ported from [Mesa](https://gitlab.freedesktop.org/mesa/mesa), [leegao/bionic-vulkan-wrapper](https://github.com/leegao/bionic-vulkan-wrapper), SPIRV-Tools, and the Vulkan Loader. DXVM follows the licenses of its upstream sources; see the SPDX headers in individual files, [LICENSE](LICENSE), and [NOTICE](NOTICE) for upstream derivation and AI-authorship notes.
