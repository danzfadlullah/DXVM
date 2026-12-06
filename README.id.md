# DXVM

[Bahasa Indonesia] | [English](README.md)

DXVM adalah ICD Vulkan-on-Vulkan yang dioptimasi untuk Winlator / Bannerlator.
Modul ini membungkus driver Vulkan yang ada (blob Mali atau PanVK) lalu
menggunakan WSI X11/AHardwareBuffer asli Mesa, sehingga D3D8–D3D11 bisa jalan
dengan kecepatan penuh tanpa fallback software.

Modul ini berada di Mesa sebagai `src/vulkan/dxvm/`. Bukan Vulkan layer: loader
melihat DXVM sebagai ICD, lalu DXVM meneruskan kerja ke driver asli.

## Status

`v0.4.14` adalah rilis saat ini (jalur dukungan DXVK 2.x/3.x).

Poin utama sejak v0.3.4:

- **DXVK 3.1.1 kini jalan di Mali**: game D3D11 dan D3D9 terbuka, render, dan
  present dengan kecepatan penuh. Tervalidasi dengan BCnBench x64 (DX11 dan
  DX9) dan Need for Speed Most Wanted Black Edition (D3D9).
- **Dukungan BCn dilaporkan lewat `vkGetPhysicalDeviceFormatProperties2`**,
  tempat DXVK 2.x/3.x menanyakan dukungan block-compressed. Menerjemahkan hanya
  query v1 membuat semua format BC tampak tidak didukung oleh DXVK 3.x.
- **View sRGB BCn dipertahankan**: D3D9 mengaktifkan sRGB lewat sampler state
  pada resource UNORM, jadi DXVK membuat view sRGB di atas image BCn UNORM.
  Rewrite ASTC kini menyimpan format ASTC UNORM dan sRGB di daftar view-format
  image sekaligus menerjemahkan format view yang diminta, sehingga decode sRGB
  kembali benar.
- **`VK_KHR_present_wait` dimatikan secara default**: blob Mali fault di
  `vkWaitForPresentKHR`. Set `NO_PRESENT_WAIT=0` untuk mengaktifkan kembali.
- **Perbaikan aspek stencil `vkCmdPipelineBarrier2`** plus penerusan
  maintenance5/6 yang lebih luas (bind/index buffer 2, copy-buffer-to-image 2)
  yang dibutuhkan DXVK 2.x/3.x.
- Jalur DXVK 1.10.3 yang sudah tervalidasi tetap berjalan.
- Transcode BCn → ASTC tetap default (BC1–BC7 → ASTC 4×4, BC6H →
  `VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK`), mendukung image multi-slice / array / 3D
  dan pitch buffer berpadding.

Perangkat tervalidasi: Mali-G615 MC2 (`vendorID 0x13b5`, `deviceID 0xb8a31030`),
driver `v1.r44p1-01eac0...`, Vulkan 1.3.247 lewat WineVulkan, dengan DXVK 3.1.1
dan DXVK 1.10.3. DXVK/HUD melihat device sebagai `DXVM(Mali-G615 MC2)`.

Batasan yang diketahui: verifikasi BC4/BC5 (ATI1/ATI2) di **D3D9** masih
melaporkan selisih. Transcode BCn→ASTC-nya sendiri terverifikasi benar; bedanya
ada di jalur sampling/readback D3D9. D3D12 butuh vkd3d-proton, bukan DXVK.

## Pasang

1. Unduh `dxvm-v0.4.14.tzst` dari
   [Releases](https://github.com/danzfadlullah/DXVM/releases).
2. Impor lewat Wrapper Manager di aplikasi, atau ekstrak direktori `usr/` ke
   root imagefs container.
3. Pilih **DXVM** sebagai Vulkan wrapper untuk container/game.

Isi paket:

```
usr/lib/libvulkan_wrapper.so
usr/lib/libdxvm_wsi_layer.so        # tidak aktif; tidak perlu env layer
usr/lib/libadrenotools.so
usr/lib/lib{file_redirect_hook,hook_impl,main_hook,gsl_alloc_hook}.so
usr/lib/libc++_shared.so
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
```

## Variabel lingkungan

WSI AHardwareBuffer **aktif secara default**; tidak perlu menambahkan
`DXVM_WSI_AHB`.

| Variabel | Fungsi |
|---|---|
| `DXVM_WSI_AHB` | `1` (default) memaksa WSI AHB; `0` memilih WSI software Mesa |
| `ADRENOTOOLS_DRIVER_PATH` | Direktori/file driver Vulkan asli |
| `ADRENOTOOLS_DRIVER_NAME` | Nama file driver di direktori tersebut |
| `ADRENOTOOLS_HOOKS_PATH` | Direktori berisi library hook adrenotools |
| `USE_VVL` | Aktifkan jalur Vulkan Validation Layers yang di-intercept |
| `DXVM_LOG_LEVEL` / `DXVM_CMD_LOG_LEVEL` | Logging debug saja; matikan untuk FPS maksimal |
| `DXVK_LOG_LEVEL` / `DXVK_HUD` | Debug/HUD saja; matikan untuk FPS maksimal |
| `MESA_LOG` / `MESA_LOG_FILE` | Diagnostik WSI Mesa opsional |

Untuk pengujian bersih, biarkan Environment Variables kosong. Khususnya matikan
`DXVK_HUD`, `DXVK_LOG_LEVEL`, `DXVM_LOG_LEVEL` dan `DXVM_CMD_LOG_LEVEL`.

Jangan set `VK_INSTANCE_LAYERS`, `VK_LOADER_LAYERS_ENABLE`,
`VK_LOADER_LAYERS_ALLOW`, `VK_LOADER_LAYERS_DISABLE`, atau
`MESA_VK_WSI_DEBUG`: build ini menangani semuanya secara internal.

Untuk stabilitas di Mali, disarankan `dxvk.conf` berikut:

```ini
dxvk.numCompilerThreads = 1
dxvk.numAsyncThreads = 1
dxvk.enableStateCache = True
```

## Yang ditiru

| Bagian | Strategi |
|---|---|
| BC1–BC7 | BCn→ASTC transcode (4×4) lewat jalur basisu; compute shader lama opsional (`DXVM_BCN_LEGACY=1`) |
| Query dukungan BCn | `vkGetPhysicalDeviceFormatProperties2` diterjemahkan BCn→ASTC agar DXVK 2.x/3.x melihat dukungan |
| View sRGB BCn | View ASTC sRGB di atas image UNORM disimpan sebagai format view yang kompatibel |
| `VK_KHR_present_wait` | Dimatikan secara default (blob Mali fault di `vkWaitForPresentKHR`) |
| `dualSrcBlend` | Faktor dual-source ditulis ulang jadi single-source dengan state deep-copy |
| `fillModeNonSolid` | Mode line/point dipetakan ke fill |
| `multiViewport` | Jumlah viewport dibatasi saat command |
| `shaderClipDistance` / `shaderCullDistance` | Tetap diiklankan ke DXVK 1.10.3 (wajib) dan diturunkan memakai SPIRV-Tools patch (`DXVM_USE_PATCHED_SPIRV_TOOLS`) |
| `VK_EXT_robustness2` | Robustness inti + substitusi resource dummy |
| `VK_KHR_load_store_op_none` | `NONE` diterjemahkan ke `DONT_CARE` |
| `VK_KHR_maintenance5/6` | Diteruskan ke ekuivalen inti |
| Swapchain AHB | XSync fence, ID fence dinamespace per-PID, tanpa fd SCM_RIGHTS tambahan |
| Depth clip | Hanya ditiru untuk DXVK 3.x; disembunyikan dari DXVK 1.10.3 seperti wrapper original |

Jangan pernah menyembunyikan fitur clip/cull dari DXVK 1.10.3: ia menolak FL
11_0, 10_1 dan 10_0 jika keduanya `false`. Solusinya adalah lowering, bukan
penghapusan fitur.

Lihat [matrix kekurangan](docs/gap-matrix.md) dan
[hasil probe perangkat](docs/device-probe.txt).

## Build dari source

Repository ini menyimpan modul ICD DXVM, patch Mesa, script packaging, dan test
kontrak validasi. Terapkan di atas revisi Mesa yang tercatat di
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
  --out dxvm-v0.4.14.tzst
```

Build smoke di host dan test entrypoint/dispatch/kontrak ada di `tests/dxvm/`
dan `scripts/verify_dxvm.sh`.

## Branch dan rilis

- `main` — source v0.4.14 jalur DXVK 2.x/3.x.
- `mesa` — pohon Mesa lengkap dengan patch DXVM (dipakai membangun wrapper).
- `0.2.x` — jalur v0.2.30 sebelumnya.
- `v0.1-line` — jalur v0.1 historis.
- Tag rilis `dxvm-v0.4.14` adalah rilis saat ini.

## Kredit dan lisensi

Di-port dari [Mesa](https://gitlab.freedesktop.org/mesa/mesa),
[leegao/bionic-vulkan-wrapper](https://github.com/leegao/bionic-vulkan-wrapper),
SPIRV-Tools dan Vulkan Loader. Bagian yang dibuat AI memakai trailer commit
`Generated-by: LLM` sesuai `AGENTS.md` Mesa. DXVM mengikuti lisensi upstream;
lihat header SPDX pada masing-masing file.
