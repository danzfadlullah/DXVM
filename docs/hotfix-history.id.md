# Riwayat hotfix

[English](hotfix-history.md)

Aset tetap memakai tag `dxvm-v0.1` dan ditimpa di tempat. Halaman ini merangkum
urutan hotfix yang menghasilkan build terverifikasi.

## #5–#15 — Ekstensi instance dan loader

- Memaksa `VK_KHR_win32_surface` masuk daftar ekstensi instance DXVM walau
  filter `ANDROID_STRICT` Mesa aktif.
- Menyembunyikan `VK_EXT_surface_maintenance1` dan
  `VK_KHR_surface_protected_capabilities`.
- Menambah lalu berulang kali memperbaiki manifest `VK_LAYER_DXVM_WSI`: export
  interface loader, `library_path` absolut, `explicit_layer.d`, tanpa field
  khusus implicit.
- Akhirnya layer tidak diperlukan; build saat ini tidak memakai env variabel
  Vulkan layer.

## #16–#21 — XLIB WSI

- Mengganti shim surface headless dengan XLIB WSI asli Mesa
  (`platforms=android,x11`, header xcb/X11, `libxcb`/`libX11-xcb` di-resolve
  saat runtime).
- Berhenti meneruskan query surface WSI dan perintah swapchain level device ke
  ICD Android; tabel WSI Mesa yang melayani.
- Mengaktifkan X11 DRM (`dri-platform=drm`) agar `wsi_common_x11.c` bisa membuat
  swapchain; ICD kini mencatat `libdrm.so` sebagai dependency runtime.

## #22–#26 — Pembuatan image swapchain

- Mencatat `VkImageCreateInfo` yang gagal dengan `VK_ERROR_FORMAT_NOT_SUPPORTED`.
- Membuang `VkImageUsageFlags2CreateInfoKHR` dari `pNext` sebelum diteruskan ke
  driver Mali lama, lalu menggabungkan `usage`-nya ke field legacy.
- Menambah penanganan struct privat Mesa
  `VK_STRUCTURE_TYPE_WSI_IMAGE_CREATE_INFO_MESA` di penyalin pNext.
- Menulis ulang filter sebagai traversal linked-list langsung dan mengosongkan
  `pNext` lama pada node salinan.

## #27–#29 — Present path dan teardown

- Memaksa jalur WSI CPU/SHM (`MESA_VK_WSI_DEBUG=sw`) dari dalam ICD karena
  jalur DRM masih menolak image swapchain di driver ini.
- Membuat penamaan objek debug dan penghancuran swapchain/surface menjadi no-op;
  keduanya crash saat driver asli melihat objek buatan WSI.
- Menambah log `QueuePresentKHR` / `AcquireNextImageKHR`. Ini menunjukkan
  perbedaan terakhir: entrypoint present butuh wrapper tulisan tangan yang
  memanggil WSI Mesa langsung.

## Hasil terverifikasi

Dengan perubahan terakhir itu, DXVK 1.10.3 merender D3D8, D3D9, D3D10 dan
D3D11. Lihat [verification.id.md](verification.id.md). DXVK 3.x masih
eksperimen dan D3D12 butuh vkd3d-proton, bukan DXVK.

## v0.2.0 — rilis performa

- Menghapus log per-frame `QueuePresentKHR` / `AcquireNextImageKHR`. Wrapper WSI
  langsung tetap dipakai, tapi tidak lagi menulis satu baris log per frame.
- Mengembalikan jalur X11 DRM WSI asli Mesa sebagai default. Fallback CPU/SHM
  tetap tersedia lewat `MESA_VK_WSI_DEBUG=sw`.
- Menurunkan pesan filter `VkImageUsageFlags2CreateInfoKHR` dari error ke debug.

Mulai rilis ini versi memakai semver; `v0.1` dibiarkan apa adanya.
