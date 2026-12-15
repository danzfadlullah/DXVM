# Desain arsitektur: DXVM sebagai native Mesa driver

Status: **draft untuk review** (belum ada kode yang diubah). Konteks: setelah
rilis v0.5.19 (translator trampoline + dukungan downstream PanVK eksperimental
tervalidasi). Dokumen ini merancang perubahan arsitektur penuh yang disepakati
pengguna: DXVM menjadi driver Mesa asli seperti wrapper original, bukan lagi
ICD translator yang meneruskan hampir semua panggilan lewat trampoline.

Versi Inggris menyusul setelah desain disetujui.

## 1. Latar belakang dan bukti

### 1.1 Wrapper original adalah driver Mesa penuh

Dekompilasi `libvulkan_wrapper.so` asli (5.438 fungsi, lihat
`/tmp/opencode/original-decompiled/SUMMARY-WSI.md`) membuktikan:

- Seluruh jalur WSI (X11/DRI3 + AHardwareBuffer) adalah `wsi_common` Mesa
  yang terkompilasi di dalam binary, dengan semaphore/fence milik drivernya
  sendiri sebagai objek `vk_semaphore`/`vk_fence` Mesa.
- Init physical device-nya mengisi `supported_sync_types` dengan daftar
  tipe sync miliknya sendiri (terbaca di `get_semaphore_sync_type` dan
  `wsi_create_sync_for_dma_buf_wait`), termasuk tipe dma_buf dengan
  `import_sync_file` yang dipakai WSI untuk explicit sync.
- Explicit sync **tidak pernah aktif untuk gambar AHB** (`explicit_sync`
  selalu false di jalur Android); sinkronisasi berjalan lewat idle-fence
  XCB + dma_buf semaphore implicit-sync klasik.
- Tidak ada lapisan rewrite apa pun di jalur pipeline: ia driver langsung,
  sehingga cache pipeline downstream selalu kena.

### 1.2 DXVM saat ini adalah translator trampoline

Arsitektur sekarang (`src/vulkan/dxvm/`):

- Entrypoints generate (`vk_dxvm_trampolines_gen.py`, `vk_entrypoints.py`)
  membuat dispatch `dxvm_*` untuk semua command Vulkan; tipe yang di-wrap
  (`WrappedStructs`) hanya `VkPhysicalDevice`, `VkDevice`, `VkCommandBuffer`,
  `VkQueue`. Sisanya (image, buffer, semaphore, fence, pipeline, descriptor
  sets, query pool, event) adalah handle passthrough downstream yang
  diteruskan trampoline dengan unwrap via hash table sementara.
- Beberapa tipe sudah punya implementasi sendiri sebagian: device, queue,
  command buffer/pool, image (`dxvm_image` + registry), buffer, present
  (WSI via `wsi_device_init` Mesa), shader module (dengan pass lowering SPIRV),
  graphics/compute pipeline (wrapper dengan chained modules + guard).
- Perilaku khusus Mali dipertahankan sebagai workarounds berlapis:
  spoofing fitur/extension (`dxvm_setup_device_extensions/features`),
  transcode BC→ASTC (interceptor compute), bindflush deskriptor UBO
  (snapshot saat bind di blob), DX9 pipeline guard, renumbering tipe
  deskriptor header Mesa 27, dan — sejak 0.5.19 — sinyal manual semaphore
  acquire WSI karena `supported_sync_types` tidak pernah diisi DXVM
  sehingga `wsi_signal_semaphore_for_image` selalu no-op.

### 1.3 Masalah yang memotivasi perubahan

1. **Sinyal WSI tidak native.** Tanpa `supported_sync_types`, sinyal acquire
   Mesa WSI tidak pernah terjadi untuk handle passthrough; sinyal manual di
   `dxvm_AcquireNextImageKHR` adalah workaround, bukan model Mesa.
2. **Overhead per-device yang tidak perlu di downstream non-Mali.**
   Interceptor BC (3 pipeline compute) di-compile di setiap `CreateDevice`
   dan bindflush dijalankan di setiap bind grafis, bahkan saat downstream
   (PanVK) tidak membutuhkannya (diag48 sudah meng-gate keduanya untuk
   PanVK, tetapi modelnya tetap tambalan).
3. **Cache pipeline miss permanen lewat DXVM.** Identitas device yang
   dispoof + lapisan dispatch membuat kunci cache vkd3d/PanVK tidak pernah
   sama dengan native; compile dingin pertama di dalam proses GUI terlihat
   seperti stall puluhan detik (teramati berulang di DX12 PanVK).
4. **Permukaan trampoline sangat luas.** Setiap command baru dari DXVK/
   vkd3d menuntut audit unwrap manual; tipe passthrough tidak punya tempat
   menyimpan state DXVM (mis. tracker UBO untuk bindflush hidup di hash
   table terpisah).

## 2. Tujuan dan non-tujuan

**Tujuan**

- DXVM menjadi driver Mesa sungguhan: setiap objek Vulkan yang dilihat
  aplikasi adalah objek Mesa (`vk_*`) milik DXVM, dengan backing object
  downstream 1:1 yang disimpan di dalam wrapper struct driver.
- Mekanisme sync Mesa bekerja native: `supported_sync_types` DXVM terisi,
  temporary sync WSI menempel di objek DXVM sendiri, dan konversi
  wait/signal terjadi di jalur submit DXVM sendiri — tanpa sinyal manual.
- Semua perilaku Mali yang sudah tervalidasi dipertahankan persis:
  transcode BC→ASTC, bindflush snapshot, DX9 guard, lowering
  clip/cull + pass Mali (digate per-driverID/kemampuan seperti sekarang),
  BCN path selector (`full` default), dan semua kill-switch env yang ada.
- Hasil device tidak berubah dalam regresi: baseline Mali
  (DX9 23/6, DX11 62/6, DX12 89/3) dan PanVK (DX9 29/0, DX11 65/3,
  DX12 91/2 dengan burst aktif) adalah gerbang tiap fase.

**Non-tujuan**

- Bukan rewrite total dari nol: generated entrypoints, WSI, pass SPIRV,
  interceptor BC, dan logika compat yang sudah ada dipakai ulang.
- Bukan menghilangkan downstream: DXVM tetap driver di atas driver
  (seperti Zink di atas lavapipe), menemu-kan downstream lewat loader
  yang sama (`vk_icdGetInstanceProcAddr` + known-path/adrenotools).
- Tidak mengubah API/ABI yang terlihat aplikasi di luar perbaikan
  perilaku yang didokumentasikan per fase.

## 3. Arsitektur target

Prinsip berlapis, mengikuti model driver Mesa pada umumnya
(PanVK/Zink sebagai referensi pola):

1. **Satu struct driver per tipe objek Vulkan**, menanam base struct Mesa
   (`vk_semaphore`, `vk_fence`, `vk_image`, ...) sebagai member pertama,
   diikuti state driver (handle downstream, registry data, dsb).
   Pola ini sudah dipakai `dxvm_queue`/`dxvm_physical_device`/`dxvm_device`.
2. **Create/Destroy native**: implementasi `dxvm_Create*`/`dxvm_Destroy*`
   mengalokasikan objek driver, meng-init base Mesa (`vk_object_zalloc` +
   init dari runtime), lalu membuat backing object downstream via dispatch
   downstream dan menyimpannya.
3. **Dispatch generate tetap dipakai**, tetapi untuk tipe yang sudah
   wrapped, generate menghasilkan unwrap `dxvm_<type>_from_handle` →
   `dispatch_handle` untuk panggilan passthrough yang masih diteruskan,
   dan implementasi driver sendiri untuk operasi yang perlu konversi
   (submit, present, wait, signal, bind, copy — sama seperti hari ini
   untuk queue/cmdbuf/device).
4. **Sync types DXVM** (`dxvm_sync.c` baru): dua tipe `vk_sync_type`
   (binary dan timeline) yang membungkus semaphore downstream sejenis.
   Operasinya meneruskan wait/signal ke semaphore downstream yang
   bersangkutan; `move`/`import`/`export` mengikuti kemampuan downstream
   (opaque fd / sync file / win32 bila tersedia — untuk explicit sync
   WSI bila kelak diaktifkan). `supported_sync_types` physical device
   diisi dari daftar ini (ditambah `vk_sync_dummy_type` sebagai fallback
   internal) untuk **semua** driver, menggantikan kondisi NULL sekarang.
   Timeline mode kemudian menjadi native bila downstream mendukung
   timeline (PanVK) atau emulated/assisted sesuai tipe yang terpilih —
   ditentukan `get_timeline_mode` runtime dari daftar yang sama,
   persis seperti driver Mesa asli.
5. **WSI tidak berubah antarmuka**: `wsi_device_init` tetap dipakai;
   karena semaphore/fence kini objek DXVM sendiri, temporary sync WSI
   menempel di tempat yang benar dan submit DXVM mengonversinya lewat
   `vk_sync_submit_wait/signal` sebelum meneruskan submit (pola submit
   driver Mesa). Sinyal manual di acquire dihapus pada akhir fase 1.
6. **Gate per-driver/kemampuan dipertahankan apa adanya**: deteksi
   `DXVM_DRIVER_MALI/PANVK/OTHER`, snapshot `base_supported_*` dari
   enumerasi downstream asli, dan semua flag `needs_*_emulation`.
   Workaround Mali (bindflush, guard, transcode, lowering) tetap
   aktif hanya di driver yang membutuhkannya — kini sebagai logika
   internal driver native, bukan intercept trampoline.

## 4. Rencana per fase

### Fase 1 — Semaphore & Fence (fondasi sync)

File baru/ubahan utama:

- `dxvm_objects.h`: `struct dxvm_semaphore { struct vk_semaphore vk; VkSemaphore dispatch_handle; }`
  dan `struct dxvm_fence { struct vk_fence vk; VkFence dispatch_handle; }`
  + handle casts mengikuti pola `dxvm_queue`.
- `dxvm_semaphore.c` (baru): `dxvm_CreateSemaphore/DestroySemaphore`,
  `dxvm_CreateFence/DestroyFence`, implementasi `vk_sync_type` binary dan
  timeline DXVM (create/finish/wait_many/signal/move/import/export
  meneruskan ke semaphore downstream; timeline initial value dari
  downstream `GetSemaphoreCounterValue`), instalasi
  `supported_sync_types` di `enumerate_physical_device` setelah deteksi
  driver (daftar: timeline type bila downstream mendukung timeline,
  binary type, dummy).
- `dxvm_device.c`: `DXVM_QueueSubmit`/`DXVM_QueueSubmit2` (sudah own impl)
  diperluas mengonversi waits/signals: untuk setiap semaphore yang
  di-wrap, bila `vk_semaphore_get_active_sync()` menunjuk temporary,
  tunggu/sinyalkan lewat jalur `vk_sync_submit_wait/signal` runtime
  sebelum meneruskan submit yang sudah di-unwrap ke handle downstream.
  Fence waits (`WaitForFences` own impl atau trampoline yang di-skip)
  menunggu temporary fence secara CPU bila ada, lalu meneruskan ke
  fence downstream. `SignalSemaphore`/`WaitSemaphores`/
  `GetSemaphoreCounterValue` menjadi own impl tipis yang meneruskan ke
  dispatch downstream dengan handle yang sudah benar (objek DXVM).
- `vk_entrypoints.py`: `WrappedStructs` += `VkSemaphore`, `VkFence`;
  `vk_dxvm_trampolines_gen.py`: tambah `CreateSemaphore`, `DestroySemaphore`,
  `CreateFence`, `DestroyFence` ke `SKIP_WRAPPERS` (dispatch memakai
  implementasi DXVM); regenerate entrypoints/trampolines/unwrapper dan
  audit diff-nya (perintah yang menyentuh semaphore/fence harus
  meng-unwrap ke `dispatch_handle`).
- `dxvm_present.c`: hapus sinyal manual acquire (eksperimen fase 1
  membuktikan konversi temporary menggantikannya) — hanya setelah
  validasi present PanVK hijau.
- Env diagnostik lama (`DXVM_BCN_ASTC_DIAG` dst.) tidak disentuh.

Kriteria lolos fase 1:

- Host test + build hijau; tidak ada perubahan perilaku di jalur
  non-present (suite DX11/DX12 Mali tidak berubah angka).
- Device PanVK: DX9 tab tuntas termasuk fase dx9ex present
  (sebelumnya stall), DX12 tab tuntas dengan burst on/off,
  hasil sama dengan baseline masing-masing.
- Device Mali: DX9 tab tuntas (present bekerja tanpa sinyal manual),
  DX11 BC matrix tetap 62/6, DX12 tetap 89/3.
- Sinyal manual acquire dihapus hanya setelah dua kriteria di atas hijau.

Risiko utama fase 1: ordering destroy (semaphore/fence tidak boleh
dimusnahkan saat submit yang di-record masih memakainya — pola yang sama
dengan graveyard/pool management yang sudah ada untuk buffer/deskriptor),
dan semantik move untuk binary semaphore temporaries WSI (temporary
dimiliki semaphore, bukan permanent sync).

### Fase 2 — Descriptor objects

- Wrap `VkDescriptorPool`, `VkDescriptorSetLayout`, `VkDescriptorSet`
  (pool DXVM menampung pool downstream per set seperti emulasi push
  descriptor hari ini, diformalkan sebagai objek driver).
- Pindahkan logika compat dari `dxvm_compat.c` (renumbering tipe
  Mesa-27 vs standar, substitusi null-descriptor, tracking untuk
  bindflush) ke jalur create/update native; bindflush tetap digate
  non-PanVK seperti diag48.
- Push descriptor emulasi menjadi jalur native (pool per-push yang sama,
  tetapi sebagai bagian dari model pool DXVM).
- Gate validasi: DX11 BC matrix Mali tetap hijau penuh (jalur deskriptor
  sampled-image adalah yang paling sensitif), PanVK DX11 tetap 65/3.

### Fase 3 — Pipeline & shader module

- `VkShaderModule`: sudah own impl (dengan lowering per-driver);
  formalisasi sebagai objek `vk_shader_module` + downstream module,
  dan chained-module materialisasi (maintenance5) menjadi jalur create
  native (bukan resolve per-pipeline di wrapper).
- `VkPipeline`/`VkPipelineCache`: wrap dengan backing downstream;
  guard DX9 dan penyesuaian fillMode/geometry dipindah ke native create.
- Kriteria: tidak ada perubahan bytecode yang diteruskan ke downstream
  untuk driver yang tidak butuh lowering (hash shader sama dengan
  native — terverifikasi dari cache hit rate / waktu compile burst).

### Fase 4 — Image, Buffer, Query, Event, Memory

- Formalisasi `dxvm_image`/`dxvm_buffer` yang ada ke basis
  `vk_image`/`vk_buffer` + alokasi memori via runtime Mesa
  (`vk_alloc_memory` mengikuti pola driver: downstream allocate →
  wrap `VkDeviceMemory`), menggantikan registry hash ad-hoc secara
  bertahap per tipe (satu tipe per sub-fase agar regresi terisolasi).
- Query pools/events native dengan backing downstream.
- Kriteria: suite lengkap ketiga API di kedua downstream sesuai baseline.

### Fase 5 — Pensiun trampoline

- Untuk tiap tipe yang sudah native, hapus jalur trampoline passthrough
  (generate ulang, audit unwrap yang tersisa hanya untuk command langka).
- Hapus fallback yang tidak lagi terpakai (sinyal manual acquire sudah
  pensiun di fase 1; `temporary_objects` menyusut).
- Dokumentasikan arsitektur final di `docs/architecture-final.svg` + README.

## 5. Gate kompatibilitas yang dipertahankan

Semua gate berikut sudah ada hari ini dan **tidak berubah perilakunya**,
hanya berpindah implementasi dari intercept ke native path:

| Mekanisme | Gate hari ini | Di arsitektur target |
|---|---|---|
| Transcode BC→ASTC | `needs_bc1/bc4_emulation` (kemampuan downstream) | sama, di create image native |
| Lowering clip/cull | `!base_supported_features.shaderClipDistance` | sama, di create shader module native |
| Spec-constant composite fix | driverID ARM proprietary | sama |
| Optimization barriers | driverID ARM/Qualcomm | sama |
| Bindflush deskriptor | non-PanVK + graphics only | sama, di bind native |
| DX9 pipe guard | non-PanVK (failsafe) | sama, di create pipeline native |
| Extension advertisement filter | tabel android-allowed SDK35 | sama, di setup physical device |
| Spoof fitur inti | `supported_features` setelah snapshot base | sama, sebagai deklarasi kemampuan driver |

## 6. Matriks validasi per fase

| Fase | Host tests | Mali (DX9/DX11/DX12) | PanVK (DX9/DX11/DX12) |
|---|---|---|---|
| 1 | t3/t11/t12/t15 + test sync baru | 23/6, 62/6, 89/3 | present dx9ex hijau, 29/0, 65/3, 91/2 |
| 2 | + descriptor contract tests | BC matrix penuh hijau | 65/3 tetap |
| 3 | + pipeline cache tests | tidak berubah | burst cold compile membaik terukur |
| 4 | + memory/image tests | tidak berubah | tidak berubah |
| 5 | suite host penuh | tidak berubah | tidak berubah |

Baseline acuan: arsip `baselines/BCnBench_PanVK_baseline_2026-12-12.zip`
dan run Mali 0.5.19 (DX9 23/6, DX11 62/6, DX12 89/3).

## 7. Risiko utama

- **Regenerasi entrypoints**: mengubah `WrappedStructs`/`SKIP_WRAPPERS`
  meng-regenerate dispatch untuk semua command yang menyentuh tipe itu;
  audit diff wajib per fase (pola yang sama seperti diag14-17 dulu).
- **Semantik destroy**: objek native tidak boleh dimusnahkan saat
  command buffer yang di-record masih mereferensikannya; pola
  graveyard/drain yang ada untuk staging buffer adalah presedennya.
- **Timeline semantics**: bila backing memakai `WAIT_BEFORE_SIGNAL`,
  urutan wait/signal di submit conversion harus persis seperti driver
  Mesa (validasi dengan DXVK frame sync di DX9/DX11).
- **External semaphores** (fd/win32 dari DXVK): jalur import/export
  harus tetap bekerja lewat tipe sync DXVM (meneruskan ke downstream
  bila handle type cocok, menolak selainnya dengan error yang sama
  seperti hari ini).
- **Regresi halus di Mali**: setiap fase digate oleh baseline DX11 BC
  yang sensitif (kasus bindflush dulu adalah bukti betapa sunyinya
  jalur ini bila rusak).

## 8. Keputusan yang perlu persetujuan

1. **Urutan**: mulai dari Fase 1 (semaphore/fence) — direkomendasikan.
2. **Backing timeline**: semaphore timeline downstream 1:1 (direkomendasikan,
   PanVK dan blob sama-sama mendukungnya) vs emulasi binary+fence.
3. **Branch kerja**: branch fitur `feature/native-mesa-driver` dari main
   pasca-0.5.19, merge per fase yang tervalidasi (direkomendasikan) vs
   langsung di main dengan paket diag per fase.
4. **Sinyal manual acquire**: pensiun hanya setelah Fase 1 hijau di
   kedua downstream (direkomendasikan), bukan dihapus di muka.

## 9. Referensi

- Dekompilasi wrapper original: `/tmp/opencode/original-decompiled/`
  (`SUMMARY-WSI.md`, fungsi `get_semaphore_sync_type` 0x23490c,
  `wsi_create_sync_for_dma_buf_wait` 0x27195c dan alur present §1–§3).
- Runtime Mesa yang dipakai DXVM: `src/vulkan/runtime/vk_semaphore.h/.c`
  (`vk_common_CreateSemaphore`, `vk_semaphore_reset_temporary`),
  `vk_sync.c` (dummy/timeline/binary types), `vk_device.c`
  (`get_timeline_mode`, validasi `ANDROID_STRICT`).
- Preseden driver Mesa: PanVK mengisi `supported_sync_types` dari
  `sync_types` drivernya sendiri (`panvk_physical_device.c`), Zink
  membungkus sync downstream sebagai tipe `vk_sync` sendiri — pola yang
  sama yang dirancang di sini untuk Fase 1.
