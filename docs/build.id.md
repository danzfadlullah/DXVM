# Build dari source

[English](build.md)

DXVM adalah modul ICD Mesa. Repository ini tidak menyertakan Mesa; isinya adalah
modul, test, script, dan patch Meson kecil untuk build yang diuji.

## Build rilis (CI)

Rilis dibangun oleh `.github/workflows/build.yml` di GitHub Actions, bukan di
mesin lokal:

```sh
gh workflow run build -f spirv_tools_ref=v2024.4
gh run watch
```

Workflow menghasilkan satu artifact, `dxvm-v<versi>.tzst` plus file
`sha256sum`-nya, dengan `<versi>` diambil dari `DXVM_BRAND_VERSION` di
`src/vulkan/dxvm/dxvm_private.h`. Artifact itulah paket yang bisa dikirim.
Push tag `dxvm-v*` membangun dengan cara yang sama lalu mengunggah paket ke
release yang memakai tag tersebut (`gh release upload --clobber`); run manual
hanya menyentuh release kalau dijalankan pada tag dengan `publish_release`
diaktifkan.

Build lokal (resep di bawah) hanya untuk eksperimen: hasilnya bergantung pada
path di luar repository (`/tmp/opencode/...`), jadi tidak reproducible dan tidak
layak dikirim. Workflow memakai cache untuk NDK Android, arsip SPIRV-Tools, dan
ccache, tetapi flag kompilasinya sama dengan resep lokal, sehingga binernya
tidak berubah karena cache.

Workflow memasang Meson `MESON_VERSION` (1.7.0) dari PyPI: revisi Mesa
membutuhkan Meson >= 1.7.0, sedangkan Ubuntu 24.04 menyediakan 1.3.2. Untuk
build lokal, pakai Meson yang setidaknya sama baru.

## Prasyarat

- Checkout Mesa pada revisi di `patches/mesa-revision.txt`
- Python 3, Meson, Ninja
- Clang/LLD 18 untuk cross-build Android
- Sysroot NDK r27c + header/static library libc++
- Static SPIRV-Tools (`opt`, `link`, `diff`, core), dibangun oleh
  `scripts/build_spirv_tools.sh`
- Helper library dari wrapper original untuk packaging. Lima file `.so`
  di-vendor di `vendor/helpers/`; `libc++_shared.so` diambil dari sysroot NDK

## Siapkan Mesa

```sh
cd /path/to/mesa
git checkout 681b4df9a55dd94315f87011ea9a6ec27d3a96bb
git am /path/to/DXVM/patches/mesa-681b4df9/*.patch
```

Deret patch menambahkan modul ICD Vulkan `dxvm`, integrasi Meson, dan dukungan
WSI AHardwareBuffer. Terapkan pada revisi Mesa yang tercatat di
`patches/mesa-revision.txt`.

## Smoke build host

```sh
meson setup build-dxvm \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms= -Dllvm=false
ninja -C build-dxvm
python3 tests/dxvm/test_dxvm_entrypoints.py \
  build-dxvm/src/vulkan/dxvm/libvulkan_wrapper.so
```

## Cross-build Android

Cross-file Meson di-render dari `scripts/meson-android-aarch64.txt.in`, jadi
tidak ada absolute path khusus mesin yang di-commit lebih dari sekali:

```sh
scripts/gen_android_cross_file.sh build-android-cross.txt   # render dengan default lokal
meson setup build-dxvm-android \
  --cross-file build-android-cross.txt \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms=android,x11 -Dandroid-stub=true \
  -Dandroid-libbacktrace=disabled -Dplatform-sdk-version=35 \
  -Dllvm=false -Dpanfrost-rust=false -Dgallium-rusticl=false \
  -Dshader-cache=false -Db_lundef=false \
  -Degl=disabled
ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so
python3 tests/dxvm/test_dxvm_dispatch_duplicates.py \
  build-dxvm-android build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so
```

`scripts/meson-android-aarch64.txt` adalah template yang sama yang di-render
dengan default di bawah; jangan diedit manual, render ulang:

```sh
scripts/gen_android_cross_file.sh scripts/meson-android-aarch64.txt
```

| Variabel | Default | Arti |
|---|---|---|
| `DXVM_CC` / `DXVM_CXX` | `clang-18` / `clang++-18` | compiler cross |
| `DXVM_AR` / `DXVM_STRIP` | `llvm-ar-18` / `llvm-strip-18` | binutils |
| `DXVM_TARGET` | `aarch64-linux-android33` | target triple clang |
| `DXVM_SYSROOT` | `/tmp/opencode/android-sysroot/sysroot` | sysroot NDK |
| `DXVM_RESOURCE_DIR` | `/tmp/opencode/android-clang-resource` | resource dir clang |
| `DXVM_X11_PC_DIR` | `/tmp/opencode/x11-pc` | stub `.pc` X11/XCB/libdrm/zlib; isi `""` untuk build tanpa platform x11 |
| `DXVM_FUSE_LD` | `lld-18` | nilai `-fuse-ld=` |
| `DXVM_UNRESOLVED_IGNORE_ALL` | `1` | `-Wl,--unresolved-symbols=ignore-all` pada flag link |
| `DXVM_CCACHE` | `0` | `1` menjalankan kedua compiler sebagai `ccache <compiler>` |

`pkg_config_libdir` berisi direktori pkgconfig sysroot dan, kalau diisi,
direktori stub X11. Cross-file mengharapkan sysroot NDK r27c di
`/tmp/opencode/android-sysroot` dan Clang 18; pakai variabel di atas untuk
mengarahkan ke lokasi lain.

### Resep lokal yang terverifikasi (v0.4.9)

Cross-file: `scripts/meson-android-aarch64.txt`, dengan header X11/XCB di
`/tmp/opencode/x11-deps/usr/include` dan stub library di
`/tmp/opencode/x11-stubs`. Tiga hal mudah salah:

- **Buang `-Wl,--unresolved-symbols=ignore-all` saat Meson melakukan
  konfigurasi.** Dengan flag itu, tes link `cc.has_function()` lulus untuk simbol
  yang tidak dimiliki Android, sehingga `HAVE_QSORT_S`/`HAVE_SECURE_GETENV`
  terdefinisi dan `src/util/os_misc.c` serta `u_qsort.h` gagal dikompilasi.
  Render cross-file dengan `DXVM_UNRESOLVED_IGNORE_ALL=0` dan jangan pakai flag
  itu sama sekali: `-Db_lundef=false` sudah membuat stub XCB/DRM yang kosong
  tetap boleh tidak ter-resolve sambil tetap tercatat sebagai `DT_NEEDED`, dan
  itulah yang dilakukan workflow. Jangan menambahkannya lagi lewat
  `meson configure`, karena perintah itu menjalankan ulang pemeriksaan
  konfigurasi dengan flag tersebut.
- **`-Degl=disabled`** wajib bersama `-Dplatforms=android,x11`, kalau tidak
  `src/egl/meson.build` berhenti dengan error.
- **`-Dplatform-sdk-version=35`**: `ANDROID_STRICT` memeriksa
  `ALLOWED_ANDROID_VERSION` milik Mesa, yang hanya mengizinkan
  `VK_KHR_load_store_op_none` sejak API 35 dan
  `VK_KHR_maintenance7/8/9` serta `VK_KHR_compute_shader_derivatives` sejak
  API 36/37. Filter android-allowed saat setup (patch 0168) memang tidak
  mengiklankan ekstensi ≥ 36, jadi tidak ada pembuatan device D3D yang
  memintanya dan PanVK tetap jalan di 35. Membangun dengan 37 sudah dicoba dan
  meregresi sampling BC DX11 di Mali (semua kasus BC hitam), jadi 35 yang
  dipakai.
- XCB/X11/libdrm/zlib berasal dari file `.pc` stub yang menunjuk direktori di
  atas; `pkg_config_libdir` di cross-file harus tetap mencantumkannya.

Pass SPIR-V Mali (`RemoveClipCullDist`, `FixMaliSpecConstantComposite`,
`MaliOptimizationBarrier`) hanya ada di SPIRV-Tools yang sudah dipatch, jadi
empat static library di `src/vulkan/dxvm/lib/` harus dibangun dari sumber itu:

| Sumber | Revisi |
|---|---|
| `leegao/SPIRV-Tools` branch `main` | `20a5b4305f22d94f78281d7fd9a185ae89590d4f` |
| `KhronosGroup/SPIRV-Headers` | `97e96f9e9defeb4bba3cfbd034dec516671dd7a3` |

`scripts/build_spirv_tools.sh` membangunnya untuk target wrapper, jadi berupa
arsip aarch64/libc++ (ABI `__ndk1`):

```sh
DXVM_SPIRV_TOOLS_URL=https://github.com/leegao/SPIRV-Tools \
CMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
ANDROID_ABI=arm64-v8a ANDROID_PLATFORM=android-33 \
  scripts/build_spirv_tools.sh 20a5b4305f22d94f78281d7fd9a185ae89590d4f \
    src/vulkan/dxvm/lib
```

Script mengambil ref tersebut dan revisi SPIRV-Headers yang cocok dari `DEPS`,
membangun dengan `-DSPIRV_SKIP_TESTS=ON -DSPIRV_SKIP_EXECUTABLES=ON` mode
Release, hanya untuk empat target library, dan gagal kalau ada yang hilang. Ref
yang dipakai harus menyediakan header yang kompatibel dengan salinan vendored
`src/vulkan/dxvm/include/spirv-tools`:
`tests/dxvm/test_spirv_lowering_enabled.py` memverifikasi pass benar-benar
ter-link, dan `-Ddxvm-patched-spirv-tools=true` hanya bisa link kalau pass itu
ada. Membangun dari upstream `KhronosGroup/SPIRV-Tools` tetap bisa untuk bagian
wrapper lain lewat jalur pass-through, tetapi test tersebut gagal.

Kalau repo sumber hilang, pakai fork arsip di bawah `danzfadlullah`:
`SPIRV-Tools`, `bionic-vulkan-wrapper`, `SPIRV-Headers`, `libadrenotools`,
`bcdec`, `vulkan_wrapper_termux-packages`, `compat_layer`, `bcn_layer`, `mesa`.

## Package dan release

`scripts/package_dxvm.py` dan `scripts/release_dxvm_gh.py` memakai default ini,
bisa ditimpa lewat environment variable:

| Variabel | Default |
|---|---|
| `DXVM_SO` | `build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so` |
| `DXVM_LAYER_SO` | `build-wsi/libdxvm_wsi_layer.so` |
| `DXVM_HELPERS` | `vendor/helpers` |
| `DXVM_SYSROOT_LIB` | `/tmp/opencode/android-sysroot/sysroot/usr/lib/aarch64-linux-android` |
| `DXVM_ASSET` | `dxvm-v0.2.0.tzst` |
| `DXVM_GH_REPO` | `danzfadlullah/DXVM` |
| `DXVM_GH_TAG` | `dxvm-v0.2.0` |

`DXVM_HELPERS` berisi lima helper library yang di-vendor
(`libadrenotools.so`, `libfile_redirect_hook.so`, `libhook_impl.so`,
`libmain_hook.so`, `libgsl_alloc_hook.so`); `.gitignore` menjaga
`vendor/helpers/*.so` tetap terlacak meski ada aturan global `*.so`. Release yang
diunggah lewat `scripts/release_dxvm_gh.py` adalah eksperimen lokal; pakai
workflow di atas untuk paket yang layak dikirim.