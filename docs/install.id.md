# Instalasi

[English](install.md)

## Di Winlator / Bannerlator

1. Unduh `dxvm-v0.2.30.tzst` dari
   [halaman Releases](https://github.com/danzfadlullah/DXVM/releases).
2. Import lewat Wrapper Manager di aplikasi, atau ekstrak `usr/` ke root imagefs
   container.
3. Pilih **DXVM** sebagai Vulkan wrapper untuk container/game.

Path manifest:

```
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
```

dan menunjuk ke `libvulkan_wrapper.so` di `usr/lib/`.

## Isi paket

```
usr/lib/libvulkan_wrapper.so
usr/lib/libadrenotools.so
usr/lib/lib{file_redirect_hook,hook_impl,main_hook,gsl_alloc_hook}.so
usr/lib/libc++_shared.so
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
usr/share/vulkan/explicit_layer.d/VkLayer_DXVM_WSI.json
```

Manifest layer WSI tambahan tidak aktif pada build saat ini; tidak perlu env
variabel Vulkan layer.

## Variabel lingkungan

| Variabel | Fungsi |
|---|---|
| `ADRENOTOOLS_DRIVER_PATH` | Direktori atau file driver Vulkan asli |
| `ADRENOTOOLS_DRIVER_NAME` | Nama file driver di dalam direktori tersebut |
| `ADRENOTOOLS_HOOKS_PATH` | Direktori berisi hook library adrenotools |
| `USE_VVL` | Aktifkan jalur Vulkan Validation Layer yang di-intercept |
| `DXVM_WSI_AHB` | Opsional: `1` (default) WSI AHB asli; `0` WSI software |
| `DXVM_LOG_LEVEL` | Level log DXVM (`all`, `trace`, `debug`, `verbose`, `error`) |
| `DXVM_CMD_LOG_LEVEL` | Level log perintah (`all`, `name`, `none`) |

Tanpa variabel driver, DXVM mencari path Mali/PanVK yang dikenal dan memuat
driver melalui Adrenotools dengan hook di sebelah `libvulkan_wrapper.so`.

Jangan set `VK_INSTANCE_LAYERS`, `VK_LOADER_LAYERS_ENABLE`,
`VK_LOADER_LAYERS_ALLOW`, `VK_LOADER_LAYERS_DISABLE`, atau
`MESA_VK_WSI_DEBUG`: build saat ini menangani semuanya secara internal.
