# Installation

[Bahasa Indonesia](install.id.md)

## On Winlator / Bannerlator

1. Download `dxvm-v0.2.30.tzst` from the
   [Releases page](https://github.com/danzfadlullah/DXVM/releases).
2. Import it with the in-app Wrapper Manager, or extract `usr/` into the
   container imagefs root.
3. Select **DXVM** as the Vulkan wrapper for the container/game.

The manifest path is:

```
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
```

and points to `libvulkan_wrapper.so` in `usr/lib/`.

## Package contents

```
usr/lib/libvulkan_wrapper.so
usr/lib/libadrenotools.so
usr/lib/lib{file_redirect_hook,hook_impl,main_hook,gsl_alloc_hook}.so
usr/lib/libc++_shared.so
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
usr/share/vulkan/explicit_layer.d/VkLayer_DXVM_WSI.json
```

The extra WSI layer manifests are inert in the current build; no Vulkan layer
environment variables are needed.

## Environment variables

| Variable | Meaning |
|---|---|
| `ADRENOTOOLS_DRIVER_PATH` | Directory or file of the real Vulkan driver |
| `ADRENOTOOLS_DRIVER_NAME` | Driver filename inside that directory |
| `ADRENOTOOLS_HOOKS_PATH` | Directory containing the adrenotools hook libraries |
| `USE_VVL` | Enable intercepted Vulkan Validation Layers |
| `DXVM_WSI_AHB` | Optional: `1` (default) native AHB WSI; `0` software WSI |
| `DXVM_LOG_LEVEL` | DXVM log level (`all`, `trace`, `debug`, `verbose`, `error`) |
| `DXVM_CMD_LOG_LEVEL` | Command log level (`all`, `name`, `none`) |

Without the driver variables, DXVM resolves known Mali/PanVK paths and loads
the driver through Adrenotools using the hooks next to `libvulkan_wrapper.so`.

Do **not** set `VK_INSTANCE_LAYERS`, `VK_LOADER_LAYERS_ENABLE`,
`VK_LOADER_LAYERS_ALLOW`, `VK_LOADER_LAYERS_DISABLE`, or
`MESA_VK_WSI_DEBUG`: the current build handles those internally.
