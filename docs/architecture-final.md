# Arsitektur final DXVM (as-built, Fase 1–5)

Dokumen ini menggambarkan arsitektur yang **benar-benar terpasang** di kandidat
final, bukan rencana. Rencana awal dan alasannya tetap ada di
[`architecture-native-driver.md`](architecture-native-driver.md); berkas ini
menggantikannya sebagai acuan status akhir.

Status: Fase 1–5 selesai dan tervalidasi di dua downstream (Mali blob dan
PanVK/Mesa). Angka gate ada di §9.

## 1. Prinsip inti

1. **Setiap tipe objek Vulkan punya pemilik DXVM**, berupa struct driver dengan
   state DXVM (handle downstream, registry, staging), bukan lagi tabel hash
   handle-telanjang yang tersebar.
2. **Handle yang dilihat aplikasi tetap handle downstream.** Aplikasi tidak
   pernah menerima pointer internal DXVM; `dispatch_handle` di objek DXVM sama
   dengan handle yang dikembalikan downstream. Ini menjaga ABI/ABI-perilaku dan
   membuat objek yang dibuat driver internal (mis. `vk_meta` PanVK) tetap sah
   tanpa didaftarkan.
3. **Tiga jalur dispatch, dipilih per entrypoint:**
   - *own-impl*: DXVM melakukan lookup objek → meneruskan `dispatch_handle` →
     memanggil dispatch downstream. Dipakai untuk tipe yang dibungkus dan
     operasi yang butuh konversi (submit, present, bind, copy, destroy).
   - *trampoline passthrough*: untuk entrypoint yang tidak butuh state DXVM;
     tetap dihasilkan generator.
   - *emulasi/kompat*: hanya untuk downstream yang membutuhkannya, digerbang
     per-driver (Mali), tidak pernah dipaksakan ke PanVK.
4. **Gate per-driver dipertahankan apa adanya**, kini sebagai logika internal
   driver: deteksi `DXVM_DRIVER_MALI/PANVK/OTHER`, snapshot
   `base_supported_features/extensions` dari enumerasi asli, dan flag
   `needs_bc1/bc4_emulation`.

## 2. Model objek

Registry terpusat per tipe, di-key oleh handle downstream. `Mesa base` berarti
objek DXVM menanam base runtime Mesa (`vk_*`) yang di-init/di-finish lewat
runtime; `tracking` berarti objek hanya menyimpan state DXVM.

| Tipe | Struct pemilik | Mesa base | Fase |
|---|---|---|---|
| `VkSemaphore`, `VkFence` | objek sync (`dxvm_sync` + `vk_semaphore`/`vk_fence`) | `vk_sync` | 1 |
| `VkDescriptorPool` | `dxvm_descriptor_pool` | tracking | 2/3 |
| `VkDescriptorSetLayout` | `dxvm_descriptor_set_layout` | `vk_descriptor_set_layout` | 2 |
| `VkDescriptorSet` | `dxvm_descriptor_set` | tracking | 2/4 |
| `VkShaderModule` | `dxvm_shader_module` | `vk_shader_module` | 3/1 |
| `VkPipelineCache` | `dxvm_pipeline_cache` | `vk_pipeline_cache` | 3/3 |
| `VkPipeline` | `dxvm_pipeline` | tracking | 3/4 |
| `VkQueryPool` | `dxvm_query_pool` | `vk_query_pool` | 4/1 |
| `VkEvent` | `dxvm_event` | tracking | 4/1 |
| `VkDeviceMemory` | `dxvm_device_memory` | `vk_device_memory` | 4/2 |
| `VkImage`, `VkBuffer` | `dxvm_image`, `dxvm_buffer` | `vk_image`, `vk_buffer` | 4/3 |
| `VkCommandPool`, `VkCommandBuffer` | `dxvm_command_pool`, `dxvm_command_buffer` | tidak ada | 1 (pra-fase) |

Objek yang dibuat driver downstream sendiri (pipeline/descriptor internal
`vk_meta` PanVK) tidak melewati jalur ini sama sekali: ia memakai dispatch
internal downstream, sehingga lookup DXVM mengembalikan NULL dan pemanggil
meneruskan handle apa adanya.

## 3. Registri dan penguncian

Dua kunci, sengaja dipisah:

- `registry_mutex` untuk registry Fase 2–4: pool, set-layout, set, shader module,
  pipeline cache, pipeline, query pool, event.
- `resource_mutex` untuk registry lama dan inventaris resource: `image_map`,
  `buffer_map`, `command_pool_map`, `device_memory_list`,
  `command_buffer_list`, serta daftar staging/push pool.

Alasannya bukan estetika: satu mutex bersama membuat pembuatan objek tracking
di dalam jalur yang sudah memegang `resource_mutex` (mis. emulator push
descriptor yang membuat pool) menunggu dirinya sendiri, karena `simple_mtx` Mesa
tidak rekursif. Gejalanya stall deterministik di device, bukan crash. Aturan
yang dipegang: **tidak ada lookup/insert registry di bawah kunci yang sama
yang dipakai pemanggil**, dan getter selalu mengambil kuncinya sendiri.

## 4. Memori

Dua jalur, dipilih dari kemampuan downstream:

- **Emulasi `map_memory_placed` (Mali).** Memory host-visible dialokasikan
  lewat dmabuf → dma_heap → AHB, lalu `MapMemory2` DXVM yang `mmap` di alamat
  yang diminta. DXVM pemilik mapping (`map_address`, `map_size`).
- **Fallback (PanVK).** PanVK tidak mengekspos `memoryMapPlaced`, jadi
  alokasi diteruskan ke downstream dan tetap mendapat objek tracking agar
  setiap handle milik aplikasi tercatat. Objek seperti ini **tidak punya**
  mapping DXVM.

Konsekuensi yang menjadi bug nyata dan sudah diperbaiki: `UnmapMemory2` tidak
boleh memilih cabang emulasi hanya karena objek tracking ada. Cabang emulasi
 hanya sah bila DXVM pemilik mapping; selain itu unmap **wajib** diteruskan ke
downstream. Tanpa aturan itu, unmap aplikasi ditelan, mapping downstream tetap
hidup, dan `MapMemory` berikutnya pada memori yang sama gagal
`VK_ERROR_MEMORY_MAP_FAILED`. Gejalanya readback nol pada kasus setelah yang
pertama. Aturan ini ditegakkan `tests/dxvm/test_fallback_unmap_forward.py`.

Destroy: objek memori melepas fd/mapping lalu meneruskan `FreeMemory` hanya
bila ia memegang `dispatch_handle`; dedicated image OPTIMAL tidak pernah
dialihkan ke dmabuf (kalau tidak, Mali menulis ke memori yang tidak dipakai
present).

## 5. Push descriptor

PanVK punya `VK_KHR_push_descriptor` native, Mali tidak. Karena itu:

- Prosedur push-descriptor diekspos sebagai emulator **hanya** bila downstream
  tidak mendukungnya; pada PanVK `vkGetDeviceProcAddr` mengembalikan fungsi
  native.
- Emulator membuat `dxvm_descriptor_pool` yang merupakan objek tracking yang
  sama, dipensiunkan lewat `retire_link`/`in_push_list` dan dikuras
  `dxvm_free_push_pools` setelah antrean idle.
- Saat kuras di PanVK, pool downstream **tidak** dieksplisitkan
  `DestroyDescriptorPool` (teardown internal PanVK yang menanganinya); Mali
  tetap menghancurkan eksplisit pagar keselamatan blob. Perbedaan ini disengaja
  dan digerbang per-driver.

## 6. Shader, pipeline, pipeline cache

- `CreateShaderModule` melakukan lowering per-driver (clip/cull, spec-constant,
  optimization barrier) lalu menyimpan `vk_shader_module` dari create-info
  **asli/pre-lowering**. Driver yang tidak butuh lowering menerima bytecode
  yang identik dengan native.
- Modul berantai `VK_KHR_maintenance5` dimaterialisasi lewat jalur create native
  (`dxvm_materialize_chained_shader_module`), sehingga lowering dan tracking
  berlaku sama, dan struct chained dibuang dari rantai sebelum diteruskan.
- `VkPipelineCache` menanam `vk_pipeline_cache` runtime, tetapi base tracking
  dibuat dengan **create-info kosong**. Meneruskan `pInitialData` aplikasi ke
  deserializer runtime membuat assertion `blob->current < blob->end` (Zink/GL
  mengisi initial data dengan format blob downstream).
- `CreateGraphicsPipelines` tetap memakai guard DX9 (batas 8 atribut
  instance-rate) untuk Mali dan downstream tak dikenal, dan melewatinya di
  PanVK yang terbukti aman; menolak di PanVK justru merusak pembuatan
  vertex-input library GPL DXVK.

## 7. Gate per-driver yang berlaku sekarang

| Mekanisme | Mali blob | PanVK |
|---|---|---|
| `textureCompressionBC`, `robustness2` | diiklankan (spoof) | **native** dari downstream |
| `nullDescriptor`, `robustBufferAccess2/ImageAccess2` | emulasi/spoof | `nullDescriptor` tidak diiklankan, robust mengikuti downstream |
| Push descriptor | emulator DXVM | native |
| teardown push pool | destroy eksplisit | dilewati (internal PanVK) |
| `apiVersion` dilaporkan | apa adanya | dijepit ke Vulkan 1.3.255 |
| Guard pipeline DX9 | aktif | dilewati |
| Transcode BC→ASTC, bindflush, lowering | aktif | tidak dipaksa (native) |

Penjepitan `apiVersion` PanVK bukan kosmetik: tanpa itu Zink memilih jalur
Vulkan 1.4 yang berbeda dari baseline wrapper original dan mengubah perilaku
BC/GL.

## 8. WSI

- Default **Mesa software WSI**. Jalur AHB/DRI3 native intermiten membekukan
  tampilan pada frame pemuatan di bawah DXVK 3.1.1, jadi AHB kini opt-in:
  `DXVM_WSI_AHB=1`. Default software menyetel `MESA_VK_WSI_DEBUG=sw`.
- Nama device: `DXVM(<GPU>) <versi>`, dengan `DXVM_ORIGINAL_BRAND=1` untuk
  ejaan wrapper original saat A/B.
- Semaphore/fence adalah objek DXVM, sehingga temporary sync WSI menempel di
  tempat yang benar dan submit mengonversinya lewat `vk_sync_submit_wait/signal`;
  sinyal manual di acquire sudah dipensiunkan.

## 9. Validasi final

Rilis `dxvm-v0.6.0` (runtime = kandidat diag102 tanpa kode diagnostik).

| API | PanVK | Mali |
|---|---|---|
| DX9 | 32/0/13 | 26/6/13 |
| DX11 | 69/3/2 | 66/6/2 |
| DX12 | 93/1/15 | 91/3/15 |
| GL | 42/0/0 | 42/0/0 |
| VK | 59/2/1 | 59/2/1 |
| Unified | 295/6/31/1 | 283–284/17–18/31 |

PanVK dibandingkan **per kasus** terhadap arsip wrapper original
(`baselines/BCnBench_OriginalWrapper_PanVK_baseline_2026-12-13.zip`): **0 diff
di 333 kasus** (DX9 45, DX11 74, DX12 110, GL 42, VK 62). Mali dibandingkan
dengan baseline diag99; satu-satunya selisih yang pernah muncul adalah flake
berputar `viewformat_dual`/`srgb_vs_unorm`/`lifecycle`/`image_to_image` pada
DX11, yang hilang pada rerun bersih dan bukan regresi deterministik.

Kegagalan yang tersisa dan diterima sebagai limitasi, bukan cacat DXVM:
DX11 `predication`, `dual_src_blend_msaa`, `diag_bc1_3d2_full`; DX12
`indirect_multidraw`; VK `gs_layers_queries`, `tess_perf` (PanVK); plus enam
kegagalan baseline Mali (DX9 PanProbe/present-state, DX11 array/3D BC, DX12
`clear_uav_tex`).

## 10. Test kontrak

38 test di `tests/dxvm/`, dijalankan tanpa device. Prasyarat yang tinggal di
pohon Mesa diresolusi lewat env (`DXVM_MESA_ROOT`, `DXVM_BUILD_DIR`,
`DXVM_SO`, `DXVM_SPIRV_OPT_LIB`); `SKIP:` hanya dipakai bila prasyarat
benar-benar tidak ada, dan kegagalan assertion selalu non-zero. Dua SKIP yang
sah: compile-syntax yang butuh header internal Mesa, dan ICD bionic
cross-build yang tidak bisa di-`dlopen` di host glibc (pemeriksaan tabel
dispatch tetap dijalankan lebih dulu).

## 11. Batasan yang diketahui

- BCn pada VK/GL native di Mali tetap lewat emulasi transcode; angka BC di
  sana adalah angka baseline yang sudah lama diterima, bukan target baru.
- Dukungan image/sparse/external-memory tetap mengikuti downstream; DXVM tidak
  menambah tipe yang tidak didukung driver.
- Dokumen ini menjelaskan wrapper; perilaku PanVK sendiri (decode/transcode BC)
  adalah milik driver tersebut.

### 11.1 Transcode ETC2/EAC (ditunda, non-urgent)

Skema transcode yang dipakai PanVK versi lowmem (BC1/2/3 ke ETC2, BC4/5 ke EAC, BC6H ke ASTC HDR) sudah dievaluasi dan **tidak** dijadikan default. Untuk BC2/3/5 ukuran bloknya sama dengan ASTC tetapi mutunya lebih rendah, BC6H sudah ASTC HDR di DXVM, dan BC7 tetap membutuhkan shadow 16 byte. Yang benar-benar untung hanya BC4: 16 byte menjadi 8 byte per blok.

Menjalankannya berarti membangun encoder ETC2/EAC yang belum ada di DXVM (PanVK memakai shader pencarian sekitar 4 ribu baris, divalidasi bit-exact terhadap `texcompress_etc.c` Mesa), menurunkan mutu BC1/BC3/BC7, dan mengubah jalur default sehingga seluruh matriks BC di Mali perlu di-gate ulang. PanVK sendiri menyebut angkanya sebagai kompromi: BC1/BC3 warna 38,7 dB, alfa BC3 49,1 dB, BC4 49,3 dB terhadap decode BC exact.

Bentuk yang disarankan bila nanti dikerjakan: jalur opt-in lewat env untuk BC4/BC5 ke EAC saja, default tetap ASTC, dengan pengukuran kasus BC4/BC5 di BCnBench plus delta mutu dan jejak memori.

## 12. Peta berkas

| Berkas | Isi |
|---|---|
| `src/vulkan/dxvm/dxvm_objects.{c,h}` | struct objek, registry, mutex, push-pool retire |
| `src/vulkan/dxvm/dxvm_device.c` | create/destroy, pipeline, descriptor, query/event, copy, push emulasi |
| `src/vulkan/dxvm/dxvm_device_memory.c` | alokasi dmabuf/heap/AHB, fallback, map/unmap |
| `src/vulkan/dxvm/dxvm_image.c` | create image, keputusan emulasi BC, view, copy |
| `src/vulkan/dxvm/dxvm_semaphore.c` | tipe sync DXVM (binary/timeline/dummy) |
| `src/vulkan/dxvm/dxvm_compat.c` | update deskriptor, substitusi null, bindflush, bind pipeline |
| `src/vulkan/dxvm/dxvm_physical_device.c` | gate kemampuan/ekstensi per-driver, penjepitan API |
| `src/vulkan/dxvm/dxvm_instance.c` | pemilihan jalur WSI per instance |
| `docs/architecture-final.svg` | diagram lapisan (game, penerjemah, DXVM ICD, downstream) |
| `tests/dxvm/` | test kontrak host |