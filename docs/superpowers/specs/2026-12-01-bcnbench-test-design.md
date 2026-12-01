# BCnBench — Spesifikasi Uji BCn → ASTC (DXVM v0.3.0)

Tanggal: 2026-12-01
Status: disetujui; belum diimplementasikan

## 1. Latar belakang

DXVM v0.3.0 men-transcode BCn ke ASTC 4x4 di jalur copy, dengan bukti runtime berupa
marker `[BCN-ASTC] ... transcode=ok` dari `DXVM_BCN_ASTC_DIAG=1`.

Bukti yang sudah ada:

- Need for Speed Most Wanted: 16.352 upload, 32.704 marker `=ok`, 0 `=fail`, tanpa crash.
  Format yang terpakai hanya BC1_RGBA_UNORM, BC2_UNORM, BC3_UNORM.
- BCnBench versi sekarang: 4 tekstur 256x256 (BC1_RGBA_UNORM, BC3_UNORM, BC5_UNORM,
  BC7_UNORM), satu mip level, satu upload, ~5.000 frame, tanpa verifikasi nilai.

Jalur yang belum pernah dieksekusi di perangkat: BC4 UNORM, BC4/BC5 SNORM, BC6H
UFLOAT/SFLOAT, varian SRGB, mip chain, array/3D, copy sub-rectangle, dan row padding.
Marker `=ok` juga hanya berarti "tidak gagal", bukan "nilainya benar" — bug SNORM yang
baru diperbaiki lolos tanpa terdeteksi karena itu.

Sumber BCnBench yang sekarang tidak ada di workspace ini (yang tersedia hanya log
hasil run). Spesifikasi ini menganggap aplikasi tersebut milikmu dan bisa dikembangkan;
kalau ternyata harus dibuat ulang, bagian 7 dimulai dari proyek Win32/D3D11 kosong
dengan kontrak laporan di bagian 6.7.

## 2. Tujuan

BCnBench menjadi bukti objektif bahwa setiap jalur transcode menghasilkan texel yang
benar di perangkat Mali-G615 MC2, tanpa bergantung pada penglihatan manusia, dan
hasilnya bisa dibaca dari log saja.

## 3. Non-tujuan

- Benchmark FPS, suhu, atau daya.
- UI, animasi, atau scene 3D yang kompleks.
- Menguji jalur non-BCn (R8G8B8A8, R16G16B16A16, dsb.).
- Mengubah DXVM di luar tiga perbaikan yang disepakati di 6.9. Perbaikan itu
  dikerjakan lebih dulu supaya bench bisa menuntut `ok=1` untuk array, 3D, dan
  row padding.
- Uji ketahanan (fuzzing, resource exhaustion).

## 4. Batasan

- Win32 PE, D3D11 feature level 11.0, dijalankan lewat Wine + DXVK 1.10.3 di Bannerlator.
- Harus bisa dibangun sebagai x32 dan x64; hasil keduanya dibandingkan.
- Konten tekstur deterministik (hash dicetak) supaya log antar-run bisa dibandingkan.
- BC1_RGB tidak terjangkau lewat D3D11: DXVK memetakan `DXGI_FORMAT_BC1_UNORM` ke
  `VK_FORMAT_BC1_RGBA_UNORM_BLOCK`. Menguji BC1_RGB memerlukan varian Vulkan-native,
  jadi ditandai `skipped` sampai varian itu ada.
- Readback dan join marker DXVM dilakukan dari host (log `Wrapper/dxvm_log_*.txt`),
  bukan oleh proses Win32.
- Sumber BCnBench: `https://github.com/danzfadlullah/BCnBench`. Build Windows memakai
  MinGW-w64 cross-compiler (`x86_64-w64-mingw32-g++`, `i686-w64-mingw32-g++`) dengan
  `-mwindows -static`; CI `.github/workflows/build-native.yml` menghasilkan kedua `.exe`
  sebagai artefak.
- Lingkungan kerja ini belum punya MinGW dan tidak punya Wine. MinGW tersedia di repo
  paket dan dipakai untuk verifikasi kompilasi; verifikasi runtime tetap di perangkat.
- Aplikasi sekarang adalah launcher GUI + mesh berputar (bukan alat CLI). Verifikasi
  nilai ditambahkan sebagai pass terpisah yang tetap menulis file hasil, supaya tidak
  bergantung pada tampilan layar.

## 5. Pendekatan yang dipertimbangkan

**A. Smoke test saja (perluas matriks format).** Murah, tapi tetap tidak bisa membedakan
hasil benar dari hasil salah; bug SNORM/BC6H tetap lolos. Ditolak sebagai tujuan akhir,
tetap dipakai sebagai `--quick`.

**B. Render 1:1 lalu readback dan hitung delta terhadap referensi (dipilih).**
Tekstur uji digambar ke render target float dengan sampling point 1:1, dibaca kembali ke
CPU, lalu dibandingkan dengan nilai referensi. Memberi angka objektif per format, bisa
dijalankan tanpa melihat layar, dan bisa memberi exit code.

**C. Screenshot compare dengan gambar emas.** Rapuh terhadap driver/kompositor/Wine, dan
tidak menangkap selisih kecil yang justru jadi ciri bug transcode. Ditolak.

### 5.1 Dari mana "nilai referensi" berasal

Tekstur BCn tidak bisa di-upload dari texel mentah, dan encoder milik bench akan
menambah galat sendiri. Supaya `max_delta` hanya mengukur DXVM:

1. Bench meng-encode tekstur uji dengan encoder yang sudah ada di
   `native/bcn_core.hpp` (BC1, BC3, BC4, BC5, BC7), ditambah encoder baru untuk BC2 dan
   varian SNORM BC4/BC5. BC6H tidak butuh encoder karena yang diuji hanya blok
   konstan: bloknya disusun langsung agar men-decode ke nilai half tertentu.
2. Referensi = **decode CPU dari blok yang bench upload** (bukan dari tekstur RGBA
   asli), memakai decoder integer deterministik `bcdec` (MIT) yang di-vendor ke
   `native/`. Galat encoder bench karena itu hilang dari `max_delta`, dan hasilnya
   identik di x32 dan x64 karena semua perhitungan integer.
3. Konsekuensinya `max_delta` murni mengukur decode + encode ulang oleh DXVM.

## 6. Spesifikasi

### 6.1 Matriks format

| DXGI (dibuat bench) | VkFormat yang diharapkan DXVM terima | Target ASTC | Status |
|---|---|---|---|
| `BC1_UNORM` | `BC1_RGBA_UNORM_BLOCK` | 4x4 UNORM | wajib |
| `BC1_UNORM_SRGB` | `BC1_RGBA_SRGB_BLOCK` | 4x4 SRGB | wajib |
| `BC2_UNORM` / `_SRGB` | `BC2_UNORM` / `BC2_SRGB` | 4x4 UNORM/SRGB | wajib |
| `BC3_UNORM` / `_SRGB` | `BC3_UNORM` / `BC3_SRGB` | 4x4 UNORM/SRGB | wajib |
| `BC4_UNORM` | `BC4_UNORM_BLOCK` | 4x4 UNORM | wajib |
| `BC4_SNORM` | `BC4_SNORM_BLOCK` | 4x4 UNORM | wajib |
| `BC5_UNORM` | `BC5_UNORM_BLOCK` | 4x4 UNORM | wajib |
| `BC5_SNORM` | `BC5_SNORM_BLOCK` | 4x4 UNORM | wajib |
| `BC6H_UF16` | `BC6H_UFLOAT_BLOCK` | 4x4 SFLOAT | wajib |
| `BC6H_SF16` | `BC6H_SFLOAT_BLOCK` | 4x4 SFLOAT | wajib |
| `BC7_UNORM` / `_SRGB` | `BC7_UNORM` / `BC7_SRGB` | 4x4 UNORM/SRGB | wajib |
| `BC1` jalur RGB | `BC1_RGB_UNORM_BLOCK` | 4x4 UNORM | skipped (butuh Vulkan-native) |

Kalau `CheckFormatSupport` menolak sebuah format, atau marker `[BCN-ASTC]` di log DXVM
menyebut format lain, kasus itu ditandai `skipped` beserta alasannya dan dihitung di
ringkasan.

### 6.2 Tekstur uji dan nilai referensi

Format 8-bit (BC1/BC2/BC3/BC7):

- 32 pita horizontal, tiap pita 8 baris: R = 0, 8, 16, ..., 248; G = 255 - R;
  B = (R * 7) & 0xFF; A = 255.
- Satu kuadran gradien horizontal 0..255.
- Satu blok 4x4 pola index 0..3 pada tiap mode endpoint untuk menguji interpolasi.

BC4/BC5 UNORM: pita 0, 32, 64, ..., 255. BC4/BC5 SNORM: pita -127, -96, -64, -32, 0,
32, 64, 96, 127. BC6H: nilai konstan per blok 4x4 (0.0, 0.05, 0.25, 1, 4, 16, 64, 256,
1024) karena DXVM meng-encode BC6H sebagai void-extent rata-rata per blok.

### 6.3 Ukuran dan struktur

| Kasus | Ekspektasi | Tujuan |
|---|---|---|
| 256x256 dengan 9 mip level, tiap level di-upload terpisah | pass | offset/staging per level, `blocks = ceil(w/4)` |
| 1x1, 2x2, 7x3, 15x17, 130x66 | pass | pembulatan blok tepi |
| sub-rectangle 32x32 di tengah 64x64, `bufferOffset`/`RowPitch` tidak nol | skipped | `UpdateSubresource` D3D11 tidak bisa menyatakan sub-rect buffer→image |
| `SrcRowPitch` berlebih (row padding) | attempted | DXVK boleh mengabaikannya; hasil dipastikan dari field `stride=` di marker DXVM |
| array 2 layer 64x64 | pass | transcode semua layer (6.9) |
| 3D depth 2 slice 64x64 | pass | transcode semua slice (6.9) |
| tekstur 2048x2048 BC1 | pass | alokasi staging besar |

### 6.4 Readback dan perhitungan delta

1. Buat tekstur BCn (`D3D11_USAGE_DEFAULT`, `D3D11_BIND_SHADER_RESOURCE`), upload lewat
   `UpdateSubresource`/`Map` seperti aplikasi biasa.
2. Gambar ke RTV `R32G32B32A32_FLOAT` berukuran sama, quad full-screen, sampler point,
   koordinat tepat di pusat texel, tanpa tone mapping. BC6H memakai
   `R16G16B16A16_SFLOAT`; kalau RTV float 32-bit bermasalah di Mali, semua kasus
   memakai half-float dan ambangnya diturunkan ke ~1/1024.
3. Copy RT ke buffer `D3D11_USAGE_STAGING`, `Map`, hitung `max_delta`/`mean_delta` per
   kanal (0..1).
4. Untuk BC4/BC5 SNORM: bench mencetak `raw_min`/`raw_max` hasil sampling. Kalau nilai
   berada di [0,1], DXVM sudah memetakan SNORM ke UNORM dan shader menerapkan
   `m = 2*u - 1` **sekali**; jika sudah di [-1,1], shader memakai nilai apa adanya.
   `delta = |m - v/127|`. Deteksi otomatis ini wajib dicetak supaya terlihat jalur mana
   yang dipakai.

Ambang:

| Kelompok | Ambang `max_delta` |
|---|---|
| BC1, BC2, BC3 (RGB) | 6/255 |
| BC3, BC7 (alpha) | 4/255 |
| BC4/BC5 UNORM | 2/255 |
| BC4/BC5 SNORM (`2u-1`) | 2/127 |
| BC6H (blok konstan) | 5% relatif, minimum 1/1024 |
| SRGB setelah decode ke linear | 6/255 |

### 6.5 Uji khusus

| Uji | Cara (D3D11) | Yang dibuktikan |
|---|---|---|
| View format ganda | tekstur `*_TYPELESS`, buat dua SRV: `*_UNORM` dan `*_UNORM_SRGB` | regresi crash akibat DXVM menulis ulang `pViewFormats`; sekaligus mengukur apakah view SRGB didukung |
| SRGB vs UNORM | tekstur identik sebagai `_UNORM` dan `_SRGB`, sampling keduanya | view/format SRGB tidak diperlakukan sebagai UNORM |
| Siklus hidup | buat + hancurkan 200 tekstur kecil, lalu satu tekstur besar | staging buffer dibebaskan, tidak use-after-free |
| Kontrak kapabilitas | `ID3D11Device::CheckFormatSupport` untuk 14 format, cetak flag | format yang dilaporkan didukung memang ditranscode |
| Image → image | salin tekstur BCn yang sudah di-upload ke tekstur kedua, lalu readback | jalur copy selain `CopyBufferToImage` |

Catatan: DXVM memaksa `pViewFormats` menjadi satu format ASTC (`dxvm_image.c:137-140`),
jadi view SRGB dari image BCn UNORM kemungkinan ditolak driver. Hasil itu dicatat
sebagai `srv_srgb=error` dan dilaporkan, bukan dihitung `fail`.

### 6.6 Perilaku DXVM yang menjadi acuan bench (per r4)

| Perilaku | Bukti | Perlakuan di bench |
|---|---|---|
| Array/3D: hanya layer/slice 0 di-transcode | `dxvm_device.c:1648-1653` | **diperbaiki** (6.9); setelah itu bench menuntut `ok=1` |
| `bufferImageHeight` diabaikan | jalur transcode hanya memakai `bufferRowLength` | **diperbaiki** (6.9) |
| `pViewFormats` dipin ke format ASTC | `dxvm_image.c:137-140` | di luar lingkup; view SRGB dicatat `error`, bukan `fail` |
| SNORM dipetakan ke ASTC UNORM | commit `47d6f4e` | shader menerapkan `2u-1` sekali |
| BC6H = rata-rata per blok | `dxvm_astc.cpp` void extent | tekstur blok-konstan, `note=block_average` |

### 6.7 Format laporan

Header sekali di awal:

```
BCnBench 1.0.0 arch=x64 adapter=DXVM(Mali-G615 MC2) mode=full content=sha256:9f2c... uploads=42
```

Satu baris per kasus:

```
RESULT case=BC5_SNORM_mips9 fmt=BC5_SNORM vke=BC5_SNORM_BLOCK size=256x256 mips=9 layers=1 mode=shader raw=0.000..1.000 ok=1 max_delta=0.0118 limit=0.0157 ms=38
RESULT case=BC6H_UF16 fmt=BC6H_UF16 vke=BC6H_UFLOAT_BLOCK size=256x256 mips=1 layers=1 mode=blockconst ok=1 max_delta=0.0210 limit=0.0500 note=block_average ms=12
RESULT case=BC1_RGB fmt=BC1_UNORM vke=BC1_RGB_UNORM_BLOCK skipped=1 reason=d3d11_maps_bc1_to_rgba
RESULT case=array2_layer1 fmt=BC1_UNORM vke=BC1_RGBA_UNORM_BLOCK known_limitation=first_layer_only note=layer0_ok=1
```

- `vke=` adalah **perkiraan** format Vulkan dari pemetaan DXGI; format sebenarnya
  dibaca dari marker DXVM di host. Nama field sengaja `vke`, bukan `vk`.
- Aplikasi adalah PE `-mwindows` (tanpa konsol), jadi hasil ditulis ke
  `BCnBench_RESULT.txt` di direktori kerja dan tiap baris juga dikirim lewat
  `OutputDebugStringA` sehingga muncul di `wine_debug.log`. Tidak ada output stdout.
- `uploads=N` = jumlah panggilan upload yang dilakukan bench. Jumlah marker
  `transcode=ok` di log host minimal sama dengan `N` (satu per region, ditambah satu
  per slice setelah 6.9), jadi yang diperiksa adalah `markers >= uploads` dan tidak ada
  `transcode=fail`; angka pastinya dicatat, bukan diharuskan `2*N`.

Ringkasan dan exit code:

```
SUMMARY pass=13 fail=0 skipped=1 limited=3 uploads=42 exit=0
```

Aturan exit code: 0 jika tidak ada `fail`; 1 jika ada `fail`; 2 jika ada kasus wajib
yang `skipped`.

### 6.8 Mode

- `--quick`: 4 format yang sudah pernah diuji + 1 mip level, tanpa readback.
- `--full` (default): seluruh matriks, mip, ukuran aneh, sub-rect, dan readback.
- `--formats=<daftar>`: membatasi ke format tertentu untuk iterasi.
- `--legacy`: menandai run dilakukan dengan `DXVM_BCN_LEGACY=1`, mencetak `legacy=1`
  di header supaya log A/B tidak tertukar.

### 6.9 Perbaikan DXVM yang disepakati

Tiga perubahan pada jalur ASTC di `dxvm_device.c` (`dxvm_CmdCopyBufferToImage`):

1. **Semua layer dan slice di-transcode.** Staging dialokasikan
   `blocks_x * blocks_y * 16 * layerCount * depth`. Tiap layer/slice di-transcode dari
   offset `bufferOffset + z * slicePitch`. Copy akhir memakai region dengan
   `layerCount`/`extent.depth` penuh dan staging yang dipaket rapat per layer.
   Saat ini `local_region = *region` tetap membawa `layerCount`/`depth` asli padahal
   staging hanya berisi satu layer, sehingga copy membaca di luar staging (UB/crash)
   untuk array dan 3D — bukan sekadar data salah.
2. **Satuan buffer untuk format terkompresi.** `VkBufferImageCopy::bufferRowLength` dan
   `bufferImageHeight` tetap dalam satuan **texel** meski formatnya terkompresi (valid usage
   Vulkan mewajibkan nilainya kelipatan 4), jadi keduanya dikonversi ke blok dengan
   `(nilai + 3) / 4`: `stride_blocks = (bufferRowLength + 3) / 4` dan
   `slicePitch = rowLength_blocks * imageHeight_blocks * block_size`, dengan fallback
   `blocks_x`/`blocks_y` bila nilainya 0.
3. **`bufferImageHeight` dihormati** sebagai tinggi gambar dalam texel yang dikonversi ke blok,
   sehingga row padding antar-slice tidak lagi diabaikan.

Acceptance:

- `tests/dxvm` menambah test sumber untuk perhitungan slice pitch dan loop layer/slice,
  serta probe host yang memverifikasi offset tiap slice.
- BCnBench melaporkan `ok=1` untuk array 2 layer, 3D 2 slice, dan row padding.
- Need for Speed Most Wanted tetap tanpa `transcode=fail` dan tanpa crash.
- Tidak ada perubahan pada jalur legacy (`DXVM_BCN_LEGACY=1`).

## 7. Urutan implementasi

**Bagian A — DXVM (dikerjakan lebih dulu):**

1. Perbaiki satuan `bufferRowLength`/`bufferImageHeight` dan perhitungan slice pitch (6.9
   butir 2 dan 3), plus test sumber dan probe host.
2. Transcode semua layer dan slice, staging terpaket, copy akhir per region (6.9 butir 1).
3. Verifikasi: test DXVM hijau, rilis paket uji baru, NFS dan BCnBench lama dijalankan
   ulang untuk memastikan tidak ada regresi.

**Bagian B — BCnBench:**

4. Kerangka verifikasi: device, quad 1:1, RTV float, readback, `bcdec` sebagai referensi,
   penulisan `BCnBench_RESULT.txt`.
5. Format 8-bit (BC1/BC2/BC3/BC4/BC5/BC7) + varian SRGB, dengan mip chain.
6. SNORM (`2u-1`, deteksi `raw_min/raw_max`), ukuran aneh, sub-rect, row padding,
   array/3D.
7. BC6H blok-konstan, siklus hidup, view format ganda, image→image.
8. Metrik tambahan (byte, waktu upload, memori) dan mode `--quick`/`--full`/`--formats`.

## 8. Definisi selesai

- Bagian A: DXVM men-transcode seluruh layer dan slice, menghormati `bufferImageHeight`,
  dan memakai satuan blok yang benar; test DXVM hijau; NFS dan BCnBench lama tanpa
  regresi dan tanpa crash.
- Bagian B: `--full` mencetak satu `RESULT` untuk setiap kasus wajib, semuanya `ok=1`
  pada paket DXVM hasil Bagian A; kasus yang tidak bisa dinyatakan API D3D11 dilaporkan
  `skipped` beserta alasannya dan tidak dihitung `fail`.
- Tidak ada `known_limitation` tersisa untuk array atau 3D; row padding divalidasi dari
  field `stride=` di log DXVM karena DXVK boleh mengabaikan `SrcRowPitch`; sub-rect
  dilaporkan `skipped reason=d3d11_no_subrect_update` sampai ada klien Vulkan-native.
- Log DXVM berisi minimal `uploads` marker `transcode=ok` dan tidak ada `transcode=fail`.
- x32 dan x64 memberi hasil identik.
- Kalau perbaikan SNORM dikembalikan (byte two's complement), bench melaporkan `ok=0`
  pada BC4/BC5 SNORM — bench terbukti bisa menangkap regresi.
- Tidak ada crash.

## 9. Risiko dan catatan

- Toleransi encoder Basis untuk BC1–BC3 sulit diprediksi pada gradien; ambang 6/255
  mungkin perlu dilonggarkan setelah run pertama. Angka final ditentukan dari
  pengukuran, bukan teori.
- Readback float di Mali lewat DXVK perlu diuji lebih dulu; kalau `R32G32B32A32_FLOAT`
  sebagai RTV bermasalah, pakai half-float untuk semua kasus.
- Batasan layer/slice adalah temuan nyata: game D3D11 yang memakai texture array dengan
  BCn akan mendapat data salah (dan berpotensi crash) di layer >= 1. Karena itu
  perbaikannya masuk lingkup (6.9) dan dikerjakan sebelum bench menuntut `ok=1`.
- `--full` memperbesar log DXVM (dua marker per region); gunakan `--formats=` saat
  iterasi cepat.