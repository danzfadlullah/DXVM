# DXVM

**DirectX ke Vulkan untuk Mali.** ICD Vulkan-on-Vulkan yang membuat DXVK jalan di GPU Mali, untuk Winlator dan Bannerlator.

[![Release](https://img.shields.io/github/v/release/danzfadlullah/DXVM?label=release)](https://github.com/danzfadlullah/DXVM/releases)
[![License](https://img.shields.io/github/license/danzfadlullah/DXVM?label=license)](LICENSE)
[![Platform](https://img.shields.io/badge/platform-Android%20arm64-555)](docs/device-probe.txt)
[![DXVK](https://img.shields.io/badge/DXVK-3.1.1-478AD6)](https://github.com/doitsujin/dxvk)

[English](README.md) · **Bahasa Indonesia** · [中文](README.zh.md) · [العربية](README.ar.md) · [Русский](README.ru.md) · [हिन्दी](README.hi.md)

[Apa ini](#apa-ini) · [Status](#status) · [Pasang](#pasang-cepat) · [Dukungan](#dukungan) · [Cakupan](#yang-ditangani) · [Batasan](#batasan-yang-diketahui)

## Apa ini

DXVM berada di antara DXVK dan driver sebenarnya, yaitu Mali blob atau PanVK. Ia adalah ICD bergaya driver Mesa: setiap objek Vulkan yang dieksposnya (sync, deskriptor, pipeline, shader module, image, buffer, memori, query, event) adalah objek Mesa milik DXVM dengan handle downstream sebagai pendukung. Ia menutupi fitur Vulkan yang tidak dibuka Mali, termasuk tekstur block-compressed, clip dan cull distance, dual-source blend, dan multi-viewport. Pada downstream PanVK ia mempertahankan jalur native PanVK dan tidak memaksakan emulasi Mali. Presentasi memakai WSI X11 dari Mesa, software secara default, dengan jalur AHardwareBuffer native sebagai opt-in lewat `DXVM_WSI_AHB=1`.

DXVM bukan Vulkan layer. Loader melihatnya sebagai ICD, dan DXVM meneruskan kerja ke driver asli.

![Panggilan D3D9, D3D11, D3D12, atau OpenGL sebuah game Windows diterjemahkan ke Vulkan, melewati DXVM ICD, lalu sampai ke driver Mali blob atau PanVK](docs/architecture-final.svg)

## Status

`v0.6.0` adalah rilis saat ini (jalur dukungan DXVK 2.x/3.x).

- **Objek sync native (v0.5.20).** `VkSemaphore` dan `VkFence` kini objek Mesa milik DXVM yang sync permanennya didukung semaphore atau fence downstream (fase 1 di `docs/architecture-native-driver.md`). Mesa WSI menempelkan temporary-nya ke objek DXVM sendiri, sehingga semaphore acquire disinyalkan secara native dan sinyal manual sudah tidak ada. Konversi submit meneruskan handle downstream dan membuang wait pada temporary WSI, yang berarti sudah tersinyal. Tervalidasi di PanVK (DX9 32/0, DX11 69/3) dan di blob Mali tanpa regresi per-kasus terhadap baseline v0.5.15.
- **Arsitektur native-driver selesai (v0.6.0, fase 1–5).** Setiap tipe objek kini objek Mesa milik DXVM dengan handle downstream pendukung: sync (fase 1), pool/layout/set deskriptor dan model pool push-descriptor (fase 2), shader module/pipeline cache/pipeline dengan materialisasi modul berantai di jalur create native (fase 3), query pool/event, memori (kedua jalur alokasi tercatat) dan lifecycle image/buffer (fase 4); entrypoint command query/event dan data pipeline-cache kini implementasi sendiri yang meng-unwrap handle, bukan trampoline passthrough (fase 5). Dua cacat yang ditemukan saat menyelesaikannya diperbaiki di rilis ini: stall akibat kunci non-rekursif ketika objek tracking dibuat di bawah kunci resource, dan unmap memori fallback (PanVK) yang tidak pernah sampai ke driver downstream sehingga setiap readback BC setelah kasus pertama kembali nol. Gate per-driver tidak berubah. Arsitektur as-built: `docs/architecture-final.md`.
- **Dukungan driver eksternal (PanVK) masih eksperimental (v0.5.20).** Dengan downstream PanVK DXVM kini mencapai hasil setara baseline native (BCnBench DX9 32/0, DX11 69/3, DX12 93/1), tetapi jalurnya tetap eksperimental: tekstur BC dan pembuatan pipeline mengandalkan jalur native PanVK lewat passthrough DXVM (pass shader khusus Mali, flushing deskriptor, dan DX9 pipe guard tetap digate ke driver yang membutuhkannya), iklan extension disaring ke set Android-allowed runtime agar downstream Mesa yang ketat menerima pembuatan device, dan semaphore acquire WSI disinyalkan secara native melalui objek sync milik DXVM. Wajar bila masih ada gerigi di jalur khusus PanVK (mis. kompilasi dingin pertama yang lambat dalam satu proses); blob Mali tetap menjadi target utama yang tervalidasi.
- **Jalur pure legacy diperbaiki (v0.5.18).** Jalur BCn `pure` (decode CPU ke RGBA8) kini menangani BC6H/BC7, ukuran ganjil, dan upload 3D dengan benar; view sRGB BC7 mendarat pada format sRGB. Sisa keanehan khusus pure: kasus `lifecycle`/`image_to_image` gagal.
- **Pemilih jalur BCn (v0.5.17).** `DXVM_BCN_PATH=full|hybrid|pure` memilih jalur emulasi (default `full`); jalur hybrid RGBA8 untuk tekstur array/3D tetap tersedia sebagai opt-in untuk sampling SRV full-array, yang juga ditangani jalur ASTC. Alias lama `DXVM_BCN_LEGACY=1` (=pure) dan `DXVM_NO_ARRAY_RGBA=1` (=full) tetap bekerja.
- **Tekstur BCn array/3D di-routing ke RGBA8 secara default (v0.5.16).** Pembacaan tersampling dari image ASTC arrayed mengembalikan nol di blob Mali, dan sampling SRV per-layer pada array BC tetap hitam di semua bentuk; karena itu tekstur BC arrayed/3D kini didecode ke image RGBA8 (kill-switch `DXVM_NO_ARRAY_RGBA=1`). Sampling SRV full-array tervalidasi benar; tekstur BCn 2D tetap memakai transcode ASTC penuh.
- **DX9 tidak lagi mati pada pipeline FFP/instancing (v0.5.15).** Pipeline fixed-function DXVK-D3D9 dengan banyak atribut dummy pada binding instance-rate membuat compiler Mali crash; wrapper kini menolak signature persis itu secara graceful (kill-switch `DXVM_NO_DX9_PIPE_GUARD=1`), sehingga suite DX9 selesai dengan kasus-kasus itu gagal, bukan proses yang mati. DX11/DX12 tidak terpengaruh.
- **DXVK 3.1.1 jalan di Mali.** Game D3D11 dan D3D9 terbuka, render, dan present. Tervalidasi dengan [BCnBench](https://github.com/danzfadlullah/BCnBench) x64 (DX11 dan DX9) dan Need for Speed Most Wanted Black Edition (D3D9).
- **Tekstur BCn kini tersampling dengan benar di Mali (v0.5.14).** Sampling BC-ke-ASTC tervalidasi end-to-end dengan BCnBench DX11 (BC1/2/3/4/6H/7). Perbaikan: wrapper menerbitkan ulang descriptor uniform-buffer yang terlacak tepat sebelum bind graphics, mengompensasi snapshot descriptor driver Mali saat bind.
- **Dukungan BCn dilaporkan lewat `vkGetPhysicalDeviceFormatProperties2`**, tempat DXVK 2.x/3.x menanyakan dukungan block-compressed.
- **View sRGB BCn dipertahankan.** D3D9 mengaktifkan sRGB lewat sampler state pada resource UNORM. Rewrite ASTC kini menyimpan format view UNORM dan sRGB sekaligus menerjemahkan view yang diminta, sehingga decode sRGB kembali benar.
- **Query layout maintenance5 diemulasi.** Blob Mali tidak memiliki `vkGetDeviceImageSubresourceLayoutKHR`, yang dipanggil DXVK 3.x tanpa cek NULL untuk tekstur DIRECT-map; wrapper kini menjawabnya dari image temporer. Ini memperbaiki crash di Naruto Storm 3 (DX11). Paket rilis juga di-strip dan dibangun dengan `-Os` (~4,9 MB).
- **Direct3D 12 bekerja lewat vkd3d-proton.** Pembuatan device FL 12.1 berhasil di Mali: wrapper menyajikan permukaan yang diwajibkan vkd3d-proton (divisor atribut vertex, push descriptor, pengindeksan deskriptor dengan limit update-after-bind 1M) dan mengemulasi push descriptor. Tervalidasi dengan suite DX12 BCnBench; mesh shader dan ray tracing tetap tidak didukung di GPU ini.
- **Mau validasi sendiri?** Ambil [BCnBench](https://github.com/danzfadlullah/BCnBench), benchmark tekstur BCn yang dipakai untuk pemeriksaan DX9/DX11 di atas.
- **`VK_KHR_present_wait` dimatikan secara default** karena blob Mali fault di `vkWaitForPresentKHR`. Set `NO_PRESENT_WAIT=0` untuk mengaktifkan kembali.
- **Perbaikan aspek stencil `vkCmdPipelineBarrier2`**, plus penerusan maintenance5/6 yang lebih luas untuk DXVK 2.x/3.x.
- **Pembacaan upload BCn melewati mapping aplikasi itu sendiri**, dan buffer staging hanya dihancurkan setelah antrian GPU selesai. Itu menghilangkan kerusakan tekstur sesekali pada DXVK 3.1.1.
- Jalur DXVK 1.10.3 yang sudah tervalidasi tetap berjalan.

### Jalur emulasi BCn

DXVM mengemulasi tekstur BCn di Mali, yang tidak mendukung BC, dengan mengonversinya saat upload. `DXVM_BCN_PATH` memilih strateginya (default `full`); alias lama `DXVM_BCN_LEGACY=1` (= `pure`) dan `DXVM_NO_ARRAY_RGBA=1` (= `full`) tetap bekerja:

| Jalur | Cara kerja | Manfaat | Kekurangan |
|---|---|---|---|
| `full` (default) | Setiap tekstur BCn di-transcode ke ASTC 4x4 saat upload (BC6H ke ASTC HDR). | Memori terendah (16 byte per blok 4x4, sama seperti BCn); kecepatan sampling ASTC native; sampling SRV full-array bekerja. | Sampling SRV per-layer pada array BC dan sampling volume 3D mengembalikan hitam/sampah di blob Mali (lihat Known limitations). |
| `hybrid` | Tekstur 2D memakai transcode ASTC penuh; tekstur BCn arrayed/3D didecode ke image RGBA8 (BC6H tetap di ASTC). | Sampling SRV full-array tetap bekerja melalui image RGBA8, sebagai hedge untuk konfigurasi di mana sampling array ASTC bermasalah. | Memori 4x untuk tekstur BCn array/3D; sampling per-layer SRV dan 3D tetap rusak di driver ini, jadi tidak ada keunggulan terukur atas `full` saat ini. |
| `pure` | Setiap tekstur BCn didecode ke RGBA8 di CPU (RGBA16F untuk BC6H); tidak ada ASTC sama sekali. | Decode eksak tanpa kehilangan transcode (artefak tepi BC5 hilang); bekerja di tempat jalur ASTC tidak tersedia. | Memori tertinggi (64 byte per blok 4x4, 128 untuk BC6H); keanehan jalur legacy tersisa (kasus `lifecycle`/`image_to_image` gagal). |

Perangkat tervalidasi: Mali-G615 MC2 (`vendorID 0x13b5`, `deviceID 0xb8a31030`), driver `v1.r44p1-01eac0...`, Vulkan 1.3.247 lewat WineVulkan. DXVK dan HUD melihat device sebagai `DXVM(Mali-G615 MC2) 0.6.0`.

*DXVM saat ini hanya tervalidasi di perangkat di atas. Hasil di GPU Mali atau versi driver lain mungkin berbeda dan harus dianggap eksperimental; silakan laporkan apa yang kamu amati.*

## Pasang cepat

1. Unduh `dxvm-v0.6.0.tzst` dari [Releases](https://github.com/danzfadlullah/DXVM/releases).
2. Impor lewat Wrapper Manager di aplikasi, atau ekstrak `usr/` ke root imagefs container.
3. Pilih **DXVM** sebagai Vulkan wrapper untuk container atau game.

<details>
<summary>Isi paket</summary>

```text
usr/lib/libvulkan_wrapper.so
usr/lib/libdxvm_wsi_layer.so        # tidak aktif; tidak perlu env layer
usr/lib/libadrenotools.so
usr/lib/lib{file_redirect_hook,hook_impl,main_hook,gsl_alloc_hook}.so
usr/lib/libc++_shared.so
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
usr/share/vulkan/explicit_layer.d/VkLayer_DXVM_WSI.json
```

</details>

## Dukungan

| DXVK | D3D9 | D3D11 | D3D12 |
|---|---|---|---|
| 3.1.1 | tervalidasi | tervalidasi | tervalidasi (vkd3d) |
| 1.10.3 | tervalidasi | tervalidasi | tidak didukung |

DXVK 3.1.1 tervalidasi dengan [BCnBench](https://github.com/danzfadlullah/BCnBench) x64 dan NFS Most Wanted. DXVK 1.10.3 tetap di jalur yang sudah tervalidasi.

## Yang ditangani

| Bagian | Strategi |
|---|---|
| BC1 sampai BC7 | Transcode BCn ke ASTC 4x4 lewat jalur basisu; jalur compute shader lama opsional dengan `DXVM_BCN_LEGACY=1` |
| Query dukungan BCn | `vkGetPhysicalDeviceFormatProperties2` diterjemahkan dari BCn ke ASTC, agar DXVK 2.x/3.x melihat dukungan |
| View sRGB BCn | View ASTC sRGB di atas image UNORM disimpan sebagai format view yang kompatibel |
| Descriptor cbuffer (DXVK 3.x) | Dilacak per set dan diterbitkan ulang tepat sebelum `CmdBindDescriptorSets2` graphics (driver Mali men-snapshot descriptor set saat bind) |
| `dualSrcBlend` | Faktor dual-source ditulis ulang jadi single-source dengan state deep-copy |
| `fillModeNonSolid` | Mode line dan point dipetakan ke fill |
| `multiViewport` | Jumlah viewport dibatasi saat command |
| `shaderClipDistance` / `shaderCullDistance` | Tetap diiklankan ke DXVK 1.10.3 (wajib) dan diturunkan memakai SPIRV-Tools patch |
| `VK_EXT_robustness2` | Robustness inti plus substitusi resource dummy |
| `VK_KHR_load_store_op_none` | `NONE` diterjemahkan ke `DONT_CARE` |
| `VK_KHR_maintenance5/6` | Diteruskan ke ekuivalen inti |
| `VK_KHR_present_wait` | Dimatikan secara default; blob Mali fault di `vkWaitForPresentKHR` |
| Presentasi | WSI software Mesa secara default; WSI AHB native opt-in dengan `DXVM_WSI_AHB=1` (dapat membekukan NFS MW di DXVK 3.1.1) |
| Depth clip | Hanya ditiru untuk DXVK 3.x; disembunyikan dari DXVK 1.10.3 seperti wrapper original |

Jangan pernah menyembunyikan fitur clip/cull dari DXVK 1.10.3: ia menolak FL 11_0, 10_1, dan 10_0 jika keduanya false. Solusinya lowering, bukan penghapusan fitur.

Lihat [matrix kekurangan](docs/gap-matrix.md) dan [hasil probe perangkat](docs/device-probe.txt).

<details>
<summary>Variabel lingkungan</summary>

WSI software Mesa aktif secara default; tidak perlu menambahkan `DXVM_WSI_AHB`. Setel `DXVM_WSI_AHB=1` hanya untuk jalur present AHB native.

| Variabel | Nilai | Fungsi |
|---|---|---|
| `DXVM_WSI_AHB` | `1`, `0` (default) | `1` memaksa jalur present AHB native; `0` atau tidak diset memakai WSI software Mesa |
| `DXVM_BCN_PATH` | `full` (default), `hybrid`, `pure` | `full`: semua tekstur BCn ditranscode ke ASTC. `pure`: decode CPU ke RGBA8. `hybrid` masih diterima tetapi saat ini berakhir di `full` |
| `DXVM_BCN_LEGACY` | `1`, `0` (default) | `1` memakai jalur compute shader lama, sama dengan `DXVM_BCN_PATH=pure` |
| `DXVM_NO_ARRAY_RGBA` | `1`, `0` (default) | `1` memaksa `DXVM_BCN_PATH=full` |
| `DXVM_NO_BINDFLUSH` | `1`, `0` (default) | `1` melewati flush descriptor uniform-buffer sebelum bind graphics (kill-switch troubleshooting) |
| `DXVM_BCN_ASTC_DIAG` | `1`, `0` (default) | `1` mencetak penanda transcode `[BCN-ASTC]` |
| `DXVM_BCN_ARTIFACTS` | `1`, `0` (default) | `1` menulis artifact transcode ke disk |
| `ADRENOTOOLS_DRIVER_PATH` | path direktori atau file | Lokasi driver Vulkan asli: direktori, atau file drivernya langsung |
| `ADRENOTOOLS_DRIVER_NAME` | nama file driver, misalnya `libvulkan_panvk.so` | Nama driver di dalam `ADRENOTOOLS_DRIVER_PATH` |
| `ADRENOTOOLS_HOOKS_PATH` | path direktori | Lokasi library hook adrenotools |
| `USE_VVL` | `1`, `0` (default) | `1` melewati Vulkan Validation Layers yang di-intercept |
| `DXVM_LOG_LEVEL` | `error` (default), `trace`, `debug`, `verbose`, `all` | Tingkat detail log wrapper. Tidak diset berarti `error`; nilai lain mematikan log |
| `DXVM_CMD_LOG_LEVEL` | `none` (default), `name`, `all` | Detail log perintah. `name` hanya nama entrypoint, `all` juga membuang argumen dan sangat membebani frame |
| `DXVK_HUD` | `0` (default), `1`, atau daftar HUD DXVK | HUD DXVK. Biarkan kosong untuk FPS maksimal |
| `DXVK_LOG_LEVEL` | level DXVK, misalnya `none`, `error`, `warn`, `info`, `debug` | Tingkat detail log DXVK |
| `MESA_LOG` | flag debug Mesa dipisah koma, misalnya `wsi` | Diagnostik Mesa |
| `MESA_LOG_FILE` | path file | Berkas tujuan log Mesa |

Variabel boolean hanya membaca `1` dan `0`. Nilai lain, atau tidak diset, memakai default.

Untuk pengujian bersih, biarkan Environment Variables kosong. Matikan `DXVK_HUD`, `DXVK_LOG_LEVEL`, `DXVM_LOG_LEVEL`, dan `DXVM_CMD_LOG_LEVEL`.

Jangan set `VK_INSTANCE_LAYERS`, `VK_LOADER_LAYERS_ENABLE`, `VK_LOADER_LAYERS_ALLOW`, `VK_LOADER_LAYERS_DISABLE`, atau `MESA_VK_WSI_DEBUG`. Build ini menangani semuanya secara internal.

`dxvk.conf` yang disarankan untuk stabilitas di Mali:

```ini
dxvk.numCompilerThreads = 1
dxvk.numAsyncThreads = 1
dxvk.enableStateCache = True
```

</details>

<details>
<summary>Build dari source</summary>

Repository menyimpan modul ICD DXVM, patch Mesa, script packaging, dan test validasi. Terapkan di atas revisi Mesa yang tercatat di `patches/mesa-revision.txt`:

```sh
git clone https://gitlab.freedesktop.org/mesa/mesa
git clone https://github.com/danzfadlullah/DXVM
cd mesa
git checkout 681b4df9a55dd94315f87011ea9a6ec27d3a96bb
git am ../DXVM/patches/mesa-681b4df9/*.patch
# letakkan lib statis SPIRV-Tools yang sudah dipatch di src/vulkan/dxvm/lib/
# (lihat docs/build.md untuk prasyarat)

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

Build smoke di host dan test entrypoint, dispatch, serta kontrak ada di `tests/dxvm/` dan `scripts/verify_dxvm.sh`.

</details>

## Batasan yang diketahui

- Verifikasi BC4 dan BC5 (ATI1/ATI2) di D3D9 masih melaporkan selisih. Transcode BCn ke ASTC-nya sendiri terverifikasi benar; bedanya ada di jalur sampling dan readback D3D9.
- View texture-array dan 3D BCn yang disampling melalui SRV per-layer masih hitam; sampling SRV full-array bekerja pada jalur ASTC (default v0.5.19) dan melalui jalur RGBA8 (`DXVM_BCN_PATH=hybrid`). Sampling BCn 2D sudah benar.
- Present AHB native (`DXVM_WSI_AHB=1`) dapat membekukan Need for Speed Most Wanted di DXVK 3.1.1. Biarkan software WSI default untuk game tersebut.
- D3D12 butuh vkd3d-proton, bukan DXVK.

## Branch dan rilis

- `main`: v0.6.0, jalur source DXVK 2.x/3.x.
- `mesa`: pohon Mesa lengkap dengan patch DXVM; dipakai membangun wrapper.
- Tag rilis `dxvm-v0.6.0` adalah rilis saat ini.

## Kredit dan lisensi

Di-port dari [Mesa](https://gitlab.freedesktop.org/mesa/mesa), [leegao/bionic-vulkan-wrapper](https://github.com/leegao/bionic-vulkan-wrapper), SPIRV-Tools, dan Vulkan Loader. DXVM mengikuti lisensi upstream; lihat header SPDX pada masing-masing file, [LICENSE](LICENSE), dan [NOTICE](NOTICE) untuk catatan derivasi upstream dan kepenulisan AI.
