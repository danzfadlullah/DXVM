# Verifikasi

[English](verification.md)

## Lingkungan

- Perangkat: Mali-G615 MC2, `vendorID 0x13b5`, `deviceID 0xb8a31030`
- Driver: `v1.r44p1-01eac0...`, Vulkan 1.3.247 di level device
- Wrapper: DXVM + DXVK 1.10.3
- Host: imagefs Winlator / Bannerlator

## Pengecekan statis

```sh
python3 tests/dxvm/test_dxvm_entrypoints.py \
  build-dxvm/src/vulkan/dxvm/libvulkan_wrapper.so
python3 tests/dxvm/test_dxvm_dispatch_duplicates.py \
  build-dxvm-android build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so
```

Hasil build Android terakhir:

```
PASS: instance: 12 entrypoints, no duplicate slots
PASS: physical_device: 63 entrypoints, no duplicate slots
PASS: device: 583 entrypoints, no duplicate slots
```

## Aset rilis

```
sha256  3a80e1f959b509bd43c0ef663de8fbe301385e7c3143b05f85ba4949e92e3756
size    15,642,424 byte
libvulkan_wrapper.so
sha256  67a418a65cbf37a89520082ec0a73f94b7e4d9d6ce38d98c37546961ad6e3067
```

Aset adalah prerelease pada tag `dxvm-v0.1` yang sudah ada. Download rilis
diverifikasi terhadap hash di atas dengan `gh release download`.

## Hasil runtime

AIO Graphics Test dijalankan untuk setiap API:

| API | Hasil |
|---|---|
| D3D8 | berjalan, menghasilkan gambar |
| D3D9 | berjalan, menghasilkan gambar |
| D3D10 | berjalan, menghasilkan gambar |
| D3D11 | berjalan, menghasilkan gambar |

Tidak ada exception tersisa di `vkCreateInstance`, `vkCreateSwapchainKHR`,
`vkQueuePresentKHR`, atau teardown pada run tersebut. DXVK 3.x tidak termasuk
dalam verifikasi ini.
