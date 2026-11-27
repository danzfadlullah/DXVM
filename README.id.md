# DXVM

[English](README.md) | **Bahasa Indonesia**

DXVM adalah ICD Vulkan-on-Vulkan untuk Winlator / Bannerlator. DXVM membungkus
driver Vulkan asli perangkat (blob Mali atau PanVK), mengiklankan fitur yang
dibutuhkan DXVK, dan mengemulasi kekurangannya saat runtime. Ini bukan Vulkan
layer: loader melihat DXVM sebagai ICD.

## Status

Terverifikasi di Mali-G615 MC2 dengan **DXVK 1.10.3**: D3D8, D3D9, D3D10 dan
D3D11 semuanya berjalan dan menghasilkan gambar. Dukungan DXVK 3.x masih
eksperimen.

## Pasang

1. Unduh `dxvm-vX.Y.Z.tzst` terbaru dari [Releases](https://github.com/danzfadlullah/DXVM/releases).
2. Import lewat Wrapper Manager di aplikasi (atau ekstrak `usr/` ke root imagefs container).
3. Pilih **DXVM** sebagai Vulkan wrapper untuk container/game.

Detail: [install.id.md](docs/install.id.md).

## Isi repository

```
src/vulkan/dxvm/   modul ICD (disalin/dipatch ke checkout Mesa)
tests/dxvm/        pengecekan entrypoint dan dispatch table
scripts/           helper build, package, release, verifikasi
patches/           patch Meson kecil untuk revisi Mesa yang diuji
docs/              panduan dan catatan detail
```

## Build dan package

Lihat [build.id.md](docs/build.id.md). Cross-build Android memakai cross-file
dan patch Meson di `patches/`.

## Detail

- [Instalasi](docs/install.id.md)
- [Build](docs/build.id.md)
- [Changelog](CHANGELOG.md) · [Riwayat hotfix](docs/hotfix-history.id.md)
- [Gap matrix](docs/gap-matrix.id.md) · [English](docs/gap-matrix.md)
- [Verifikasi](docs/verification.id.md)
- [Probe perangkat](docs/device-probe.txt)

## Kredit

Kode di-port dari Mesa, bionic-vulkan-wrapper karya leegao, SPIRV-Tools, dan
Vulkan Loader. Tidak ada commit upstream yang di-cherry-pick ke repository ini.
Lihat [riwayat hotfix](docs/hotfix-history.id.md) untuk daftar lengkap perubahan
selama porting.

Bagian yang dihasilkan AI diberi trailer commit `Generated-by: LLM`.

## Lisensi

Lihat [LICENSE](LICENSE). Komponen upstream tetap menggunakan lisensi masing-masing.
