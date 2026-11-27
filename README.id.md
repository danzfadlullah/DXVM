# DXVM

[Bahasa Indonesia] | [English](README.md)

DXVM adalah ICD Vulkan-on-Vulkan eksperimental untuk Winlator / Bannerlator.
Modul ini membungkus driver Vulkan yang sudah ada (blob Mali atau PanVK), lalu
mengiklankan fitur yang dibutuhkan DXVK 3.x dan meniru (emulasi) kekurangannya
saat runtime.

Modul ini berada di Mesa sebagai `src/vulkan/dxvm/`. Bukan Vulkan layer: loader
melihat DXVM sebagai ICD, lalu DXVM meneruskan kerja ke driver asli.

## Status

- Perangkat target: Mali-G615 MC2 (`vendorID 0x13b5`, `deviceID 0xb8a31030`),
  Vulkan 1.4.0 di level driver (beberapa layer melaporkan 1.3.247), driver Mali
  `v1.r44p1-01eac0...`.
- Juga mendeteksi PanVK dan driver lain lewat
  `VkPhysicalDeviceDriverProperties` (`DXVM_DRIVER_MALI`, `DXVM_DRIVER_PANVK`,
  `DXVM_DRIVER_OTHER`).
- Masih eksperimental. Belum divalidasi di perangkat nyata.

## Yang ditiru

| Bagian | Strategi |
|---|---|
| BC1–BC7 | Shader decode berbasis compute (`s3tc`, `bc6`, `bc7`) |
| `dualSrcBlend` | Diklankan; faktor dual-source ditulis ulang jadi single-source |
| `fillModeNonSolid` | Diklankan; mode line/point dipetakan ke fill |
| `multiViewport` | Diklankan; jumlah viewport dibatasi maksimum driver |
| `shaderClipDistance` / `shaderCullDistance` | Diklankan; penurunan SPIR-V bila SPIRV-Tools patch tersedia |
| `VK_EXT_depth_clip_enable` | Depth-clip-disable dipetakan ke depth clamping bawaan |
| `VK_EXT_robustness2` | `robustBufferAccess` bawaan + substitusi resource dummy untuk null descriptor |
| `VK_KHR_load_store_op_none` | Operasi load/store `NONE` diterjemahkan ke `DONT_CARE` |
| `VK_KHR_maintenance5` / `VK_KHR_maintenance6` | Perintah baru diteruskan ke ekuivalen inti |

Lihat [matrix kekurangan](docs/dxvm/gap-matrix.md) dan
[hasil probe perangkat](docs/dxvm/vkprobe_Mali-G615_MC2.txt).

## Pasang di Winlator / Bannerlator

1. Unduh `dxvm-v0.1.tzst` dari halaman
   [Releases](https://github.com/danzfadlullah/DXVM/releases).
2. Impor di Wrapper Manager di dalam aplikasi (atau ekstrak direktori `usr/`
   ke root imagefs container).
3. Pilih **DXVM** sebagai Vulkan wrapper untuk container/game.

Isi paket:

```
usr/lib/libvulkan_wrapper.so
usr/lib/libadrenotools.so
usr/lib/lib{file_redirect_hook,hook_impl,main_hook,gsl_alloc_hook}.so
usr/lib/libc++_shared.so
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
```

### Variabel lingkungan

| Variabel | Fungsi |
|---|---|
| `ADRENOTOOLS_DRIVER_PATH` | Direktori atau file driver Vulkan asli |
| `ADRENOTOOLS_DRIVER_NAME` | Nama file driver di dalam direktori tersebut |
| `ADRENOTOOLS_HOOKS_PATH` | Direktori berisi library hook adrenotools |
| `USE_VVL` | Aktifkan jalur Vulkan Validation Layers yang di-intercept |

Tanpa variabel tersebut, DXVM mencari jalur driver Mali/PanVK yang dikenal
(termasuk `/vendor/lib64/hw/mt6878/vulkan.mali.so`) lalu memuatnya lewat
Adrenotools dengan library hook yang dikirimkan di samping
`libvulkan_wrapper.so`. `dlopen()` langsung dan `/system/lib64/libvulkan.so`
hanya jalur terakhir.

## Build dari source

Checkout Mesa menyediakan modul ICD. Build smoke di host:

```sh
meson setup build-dxvm \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms= -Dllvm=false
ninja -C build-dxvm
python3 tests/dxvm/test_dxvm_entrypoints.py \
  build-dxvm/src/vulkan/dxvm/libvulkan_wrapper.so
```

Untuk Android, lakukan cross-build dengan `host_machine.system = 'android'`,
`-Dplatforms=android`, `-Dandroid-stub=true`, dan library SPIRV-Tools statis
untuk `aarch64-linux-android`. ICD dibangun langsung sebagai
`libvulkan_wrapper.so`, sesuai nama yang dicari Winlator / Bannerlator, dan
paket menulis manifest dengan `library_path` relatif.

## Keterbatasan

- Dual-source blending dan multi-viewport bersifat aproksimasi, bukan bit-exact.
- Penurunan clip/cull distance memerlukan SPIRV-Tools patch dari leegao.
  SPIRV-Tools distro hanya meneruskan modul apa adanya.
- Null descriptor yang dibuat di luar `vkUpdateDescriptorSets` tidak disubstitusi.
- Beberapa entrypoint spesifik platform/vendor (AHB Android, surface Win32/XCB,
  debug callback) mengembalikan `NULL` dari `vkGetDeviceProcAddr`.
- Logging struct print dinonaktifkan; logging perintah masih berfungsi.
- DXVK 3.x selalu mengaktifkan `VK_KHR_win32_surface`. WineVulkan menolak
  `vkCreateInstance` kalau ICD host tidak mengiklankan ekstensi itu. Hotfix #5
  memaksa DXVM melaporkannya meskipun filter `ANDROID_STRICT` Mesa aktif.
  Loader Vulkan Android Bannerlator tetap membuangnya, jadi hotfix #6 menyertakan
  layer implisit kecil `VK_LAYER_DXVM_WSI`. Biarkan `VK_LOADER_LAYERS_DISABLE=*`
  tapi tambahkan `VK_LOADER_LAYERS_ALLOW=VK_LAYER_DXVM_WSI`; kalau tidak, layer
  mati dan DXVK 3.x tidak pernah sampai ke ICD. Hotfix #7 juga memaksa
  `VK_EXT_depth_clip_enable` dan `depthClipEnable=true` masuk daftar ekstensi/
  fitur device, yang dibutuhkan DXVK 3.x sebelum adapter diterima. Hotfix #8
  memaksa `VK_KHR_win32_surface` masuk daftar ekstensi instance ICD sendiri dan
  menyembunyikan `VK_EXT_surface_maintenance1` /
  `VK_KHR_surface_protected_capabilities` walau driver Mali melaporkannya. Layer
  tetap dipakai sebagai cadangan. Hotfix #10 memperbaiki library layer: sekarang
  mengekspor `vkNegotiateLoaderLayerInterfaceVersion`, `vkCreateInstance` dan
  `vkEnumerateInstanceLayerProperties` sehingga loader menerimanya dan
  `vkEnumerateInstanceExtensionProperties`-nya benar-benar menyuntikkan
  `VK_KHR_win32_surface`. Hotfix #11 menghapus field `instance_extensions` dari
  manifest: field itu membuat loader ini melewati layer sama sekali. Hotfix #12
  memperbaiki `library_path` jadi path absolut imagefs Bannerlator
  (`/data/user/0/com.winlator.banner/files/imagefs/usr/lib/libdxvm_wsi_layer.so`);
  hotfix #14 memindahkan manifest ke `explicit_layer.d` sebagai layer eksplisit,
  karena loader ini hanya mencocokkan `VK_INSTANCE_LAYERS` dengan layer
  eksplisit; hotfix #15 menghapus `disable_environment`, yang hanya boleh untuk
  layer implisit dan membuat manifest eksplisit invalid. Pakai
  `VK_LOADER_LAYERS_ENABLE=VK_LAYER_DXVM_WSI` (bukan cuma `..._ALLOW`) bersama
  `VK_LOADER_LAYERS_DISABLE=*`. Hotfix #16 menambahkan shim XLIB: DXVM kini
  mengiklankan `VK_KHR_xlib_surface` dan memetakan `vkCreateXlibSurfaceKHR`
  ke headless surface, mengembalikan jalur win32→xlib yang dipakai WineVulkan.
  Hotfix #17 mengganti query WSI surface dengan jawaban statis supaya WineVulkan
  tidak crash di `vkGetPhysicalDeviceSurfaceSupportKHR` pada surface shim.
  Hotfix #18 mengaktifkan XLIB WSI asli Mesa di build Android
  (`platforms=android,x11`, header xcb/X11, dependency libxcb/libX11-xcb yang
  di-resolve saat runtime) dan menghapus shim headless, mengikuti jalur surface
  XLIB wrapper original. Hotfix #19 menghentikan forwarding query WSI surface ke
  driver Android asli: entrypoint tersebut kini hanya dilayani oleh tabel WSI
  Mesa, bukan trampoline DXVM. Hotfix #20 melakukan hal yang sama untuk entrypoint
  swapchain level device (`CreateSwapchainKHR`, `QueuePresentKHR`, acquire, dll),
  yang masih diteruskan ke driver Android. Hotfix #21 mengaktifkan dukungan DRM
  X11 di build (`dri-platform=drm`) yang dibutuhkan `wsi_common_x11.c` saat
  membuat swapchain; sebelumnya kena `assert("X11 DRM support missing!")`. ICD
  kini mencatat `libdrm.so` sebagai dependency runtime seperti wrapper original.
  Hotfix #22 mencatat `VkImageCreateInfo` yang gagal dengan
  `VK_ERROR_FORMAT_NOT_SUPPORTED` saat membuat image swapchain. Hotfix #23
  membuang `VkImageUsageFlags2CreateInfoKHR` dari `pNext` `VkImageCreateInfo`
  sebelum diteruskan ke driver Mali lama, lalu menggabungkan `usage`-nya ke field
  legacy. Hotfix #24 juga menangani struct privat Mesa
  `VK_STRUCTURE_TYPE_WSI_IMAGE_CREATE_INFO_MESA` di penyalin pNext, menghindari
  assert di `vk_structure_type_size`. Hotfix #25 menulis ulang filter itu sebagai
  traversal linked-list langsung supaya struct usage2 benar-benar terbuang; #26
  mengosongkan `pNext` lama pada node hasil salinan agar node terakhir tidak
  menunjuk kembali ke struct yang sudah dibuang. Hotfix #27 memaksa jalur WSI
  CPU/SHM dan membuat penamaan objek debug menjadi no-op, menghindari crash pada
  objek swapchain buatan WSI. Hotfix #28 juga membuat penghancuran
  swapchain/surface menjadi no-op, menghilangkan crash terakhir saat teardown.
  Untuk build ini, jangan set env var layer. Hotfix #29 mencatat
  `QueuePresentKHR`/`AcquireNextImageKHR`; #30 membatasi logging itu. Hotfix #31
  menginstrumentasi jalur present X11 WSI Mesa, dan #32 mengembalikan default
  WSI CPU/SHM yang hilang saat reorganisasi source tree. D3D10/11 berhasil;
  D3D8/9 masih blank. Hotfix #33 mematikan spoofing fitur DXVK 3.x untuk
  DXVK 1.10.3 supaya D3D9 melihat feature set driver asli, seperti wrapper
  original. Hotfix #33 sudah divalidasi di perangkat dengan DXVK 1.10.3:
  D3D8/9/10/11 semuanya menghasilkan gambar. Ini sekarang mainline yang
  valid. DXVK 3.x masih eksperimental. D3D12 butuh vkd3d-proton, bukan DXVK.

## Kredit

Belum ada commit upstream yang di-cherry-pick ke repository ini. Kode di-port
dari proyek dan pohon referensi berikut:

- [Mesa](https://gitlab.freedesktop.org/mesa/mesa) — Vulkan runtime, dispatch
  table, WSI, dan sistem build.
- [leegao / bionic-vulkan-wrapper](https://github.com/leegao/bionic-vulkan-wrapper)
  — wrapper Vulkan-on-Vulkan asli, decoder BC, edit SPIR-V, integrasi
  adrenotools.
- `fristonerr-wrapper-reference` — referensi wrapper tambahan saat porting.
- [SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools) — pass optimasi
  SPIR-V.
- [Vulkan Loader](https://github.com/KhronosGroup/Vulkan-Loader) — konvensi
  manifest ICD.

Bagian yang dihasilkan AI diberi trailer commit `Generated-by: LLM` sesuai
`AGENTS.md` Mesa.

## Lisensi

DXVM mengikuti lisensi proyek upstream tempat kode ini berasal. Lihat header
SPDX pada masing-masing file source untuk detailnya.
