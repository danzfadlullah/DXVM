# Gap matrix

[English](gap-matrix.md)

DXVK menentukan device creation berdasarkan daftar fiturnya sendiri. DXVM
mengiklankan dan, bila mungkin, mengemulasi setiap entri yang tidak ada di blob
Mali maupun PanVK.

| Kebutuhan | Blob Mali | PanVK | Strategi DXVM | Status |
|---|---|---|---|---|
| `dualSrcBlend` | tidak | bervariasi | iklankan; ubah faktor dual-source ke single-source | aproksimasi |
| `fillModeNonSolid` | tidak | ya | iklankan; `LINE`/`POINT` → `FILL` | emulasi |
| `multiViewport` | tidak | ya | iklankan; batasi jumlah viewport ke maksimum driver | aproksimasi |
| `shaderClipDistance` / `shaderCullDistance` | tidak | bervariasi | iklankan; lower SPIR-V | butuh SPIRV-Tools patch |
| `textureCompressionBC` | tidak | bervariasi | transcode BCn ke ASTC 4x4 saat upload; BC6H ke ASTC HDR; decode compute shader disimpan sebagai jalur eksperimental | BCn-to-ASTC |
| `VK_EXT_depth_clip_enable` | tidak | tidak | petakan ke depth clamping core | emulasi |
| `VK_EXT_robustness2` | tidak | tidak | `robustBufferAccess` core + resource dummy untuk null descriptor | emulasi, catatan |
| `VK_KHR_load_store_op_none` | hanya EXT | bervariasi | `NONE` → `DONT_CARE` | emulasi |
| `VK_KHR_maintenance5` / `6` | tidak | tidak | teruskan perintah baru ke ekuivalen core | emulasi |

## Catatan

- Dual-source blending tidak bit-exact. Faktor `Src2Color` / `Dst2Color`
  ditulis ulang ke aproksimasi single-source.
- `multiViewport` dibatasi ke `maxViewports` (1 di Mali-G615 MC2). Geometri
  yang bergantung pada state per viewport hanya melihat viewport pertama.
- Null descriptor di luar `vkUpdateDescriptorSets` (misalnya descriptor buffer)
  tidak disubstitusi.
- Lowering clip/cull distance membutuhkan SPIRV-Tools patch dari leegao. Build
  distro hanya meneruskan modul apa adanya.
- Beberapa entrypoint vendor/platform (AHB Android, surface Win32/XCB, debug
  callback) mengembalikan `NULL` dari `vkGetDeviceProcAddr`.

Nilai perangkat mentah ada di [device-probe.txt](device-probe.txt).
