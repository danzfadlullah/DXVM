# DXVM

**English** | [Bahasa Indonesia](README.id.md)

DXVM (DirectX to Vulkan for Mali) is an optimized Vulkan-on-Vulkan ICD for Winlator / Bannerlator. It wraps
the existing Vulkan driver (Mali blob or PanVK) and presents through Mesa's
native X11/AHardwareBuffer WSI, so D3D8–D3D11 can run at full speed without a
software fallback.

The module lives in Mesa as `src/vulkan/dxvm/`. It is not a Vulkan layer: the
loader sees DXVM as the ICD, and DXVM forwards work to the real driver.

## Status

`v0.2.45` is the validated hotfix of the 0.2.x line. It replaces the asset
under the existing `dxvm-v0.2.30` release tag; the filename stays
`dxvm-v0.2.30.tzst`.

- Root fix: `shaderClipDistance` / `shaderCullDistance` remain advertised
  (required by DXVK 1.10.3 at FL 9.1) and are now lowered with patched
  SPIRV-Tools instead of reaching Mali as raw `BuiltIn` SPIR-V.
- Hiding those features made every D3D11 feature level unsupported; passing
  them through unlowered produced a black image even though present succeeded.
- Validated on Mali-G615 MC2 with DXVK 1.10.3: **AIO Graphics Test** and **NFS
  Most Wanted Black Edition** now render.
- Device: Mali-G615 MC2 (`vendorID 0x13b5`, `deviceID 0xb8a31030`), driver
  `v1.r44p1-01eac0...`, Vulkan 1.3.247 exposed through WineVulkan.
- D3D11 cube test reached **884–1058 FPS** with debug env vars unset, versus
  about **436 FPS** with the original wrapper on the same device.
- DXVK/HUDs see the device as `DXVM(Mali-G615 MC2)`.
- DXVK 3.x remains experimental; D3D12 needs vkd3d-proton, not DXVK.

## Install

1. Download `dxvm-v0.2.30.tzst` from
   [Releases](https://github.com/danzfadlullah/DXVM/releases). The asset has
   been overwritten in place with the `v0.2.45` hotfix.
2. Import it in the in-app Wrapper Manager, or extract `usr/` into the
   container imagefs root.
3. Select **DXVM** as the Vulkan wrapper for the container/game.

Package contents:

```
usr/lib/libvulkan_wrapper.so
usr/lib/libdxvm_wsi_layer.so        # inert; no layer env vars needed
usr/lib/libadrenotools.so
usr/lib/lib{file_redirect_hook,hook_impl,main_hook,gsl_alloc_hook}.so
usr/lib/libc++_shared.so
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
```

## Environment variables

Native AHardwareBuffer WSI is **on by default**; no `DXVM_WSI_AHB` entry is
required.

| Variable | Meaning |
|---|---|
| `DXVM_WSI_AHB` | `1` (default) forces native AHB WSI; `0` opts into Mesa software WSI |
| `ADRENOTOOLS_DRIVER_PATH` | Directory/file of the real Vulkan driver |
| `ADRENOTOOLS_DRIVER_NAME` | Driver filename inside that directory |
| `ADRENOTOOLS_HOOKS_PATH` | Directory with adrenotools hook libraries |
| `USE_VVL` | Enable intercepted Vulkan Validation Layers path |
| `DXVM_LOG_LEVEL` / `DXVM_CMD_LOG_LEVEL` | Debug logging only; unset for maximum FPS |
| `DXVK_LOG_LEVEL` / `DXVK_HUD` | Debug/HUD only; unset for maximum FPS |
| `MESA_LOG` / `MESA_LOG_FILE` | Optional Mesa WSI diagnostics |

For a clean validation run, leave Environment Variables empty. In particular
unset `DXVK_HUD`, `DXVK_LOG_LEVEL`, `DXVM_LOG_LEVEL` and `DXVM_CMD_LOG_LEVEL`.

Do **not** set `VK_INSTANCE_LAYERS`, `VK_LOADER_LAYERS_ENABLE`,
`VK_LOADER_LAYERS_ALLOW`, `VK_LOADER_LAYERS_DISABLE`, or
`MESA_VK_WSI_DEBUG`: the current build handles those internally.

For stability on Mali, the following `dxvk.conf` is recommended:

```ini
dxvk.numCompilerThreads = 1
dxvk.numAsyncThreads = 1
dxvk.enableStateCache = True
```

## What it emulates

| Area | Strategy |
|---|---|
| BC1–BC7 | Compute-shader decode (`s3tc`, `bc6`, `bc7`) |
| `dualSrcBlend` | Rewritten to single-source factors with deep-copied state |
| `fillModeNonSolid` | Line/point modes map to fill |
| `multiViewport` | Clamped at command time |
| `shaderClipDistance` / `shaderCullDistance` | Advertised to DXVK 1.10.3 (required) and lowered with patched SPIRV-Tools (`DXVM_USE_PATCHED_SPIRV_TOOLS`) |
| `VK_EXT_robustness2` | Core robustness + dummy-resource substitution |
| `VK_KHR_load_store_op_none` | `NONE` translated to `DONT_CARE` |
| `VK_KHR_maintenance5/6` | Forwarded to core equivalents |
| AHB swapchain | XSync fences, PID-namespaced fence IDs, no extra SCM_RIGHTS fd |
| Depth clip | Emulated only for DXVK 3.x; hidden from DXVK 1.10.3 to match the original wrapper |

Never hide clip/cull features from DXVK 1.10.3: it rejects FL 11_0, 10_1 and
10_0 when they are `false`. Lowering, not feature removal, is the fix for Mali.

See [gap matrix](docs/gap-matrix.md) and the
[device probe](docs/device-probe.txt).

## Build from source

This repository stores the DXVM ICD module, Mesa patches, packaging scripts and
the validation contract test. Apply it on top of the Mesa revision recorded in
`patches/mesa-revision.txt`:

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
  --out dxvm-v0.2.30.tzst
```

A host smoke build and the entrypoint/dispatch/contract tests are also
available; see `tests/dxvm/` and `scripts/verify_dxvm.sh`.

## Branches and releases

- `main` — v0.2.45 hotfix source line.
- `0.2.x` — previous v0.2.30 line.
- `v0.1-line` — historical v0.1 line.
- Release tag `dxvm-v0.2.30` was overwritten in place with the v0.2.45 hotfix
  asset; earlier failed prereleases were removed.

## Credits and license

Ported from [Mesa](https://gitlab.freedesktop.org/mesa/mesa),
[leegao/bionic-vulkan-wrapper](https://github.com/leegao/bionic-vulkan-wrapper),
SPIRV-Tools and Vulkan Loader. AI-generated portions carry the `Generated-by:
LLM` commit trailer as required by Mesa's `AGENTS.md`. DXVM follows the
licenses of its upstream sources; see SPDX headers in individual files.
