# Verification

[Bahasa Indonesia](verification.id.md)

## Environment

- Device: Mali-G615 MC2, `vendorID 0x13b5`, `deviceID 0xb8a31030`
- Driver: `v1.r44p1-01eac0...`, Vulkan 1.3.247 at device level
- Wrapper: DXVM + DXVK 1.10.3
- Host: Winlator / Bannerlator imagefs

## Static checks

```sh
python3 tests/dxvm/test_dxvm_entrypoints.py \
  build-dxvm/src/vulkan/dxvm/libvulkan_wrapper.so
python3 tests/dxvm/test_dxvm_dispatch_duplicates.py \
  build-dxvm-android build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so
```

Last Android build result:

```
PASS: instance: 12 entrypoints, no duplicate slots
PASS: physical_device: 63 entrypoints, no duplicate slots
PASS: device: 583 entrypoints, no duplicate slots
```

## Release asset

```
sha256  18d217eec298214539186f406eab42a44db685841af9a481f743b79c6008948d
size    15,629,843 bytes
libvulkan_wrapper.so
sha256  4b360e7665a53437e89311b0446d497ef66d36f9aa0fae491e90baa78cb6a701
```

The asset is a prerelease under the existing `dxvm-v0.1` tag. The release
download was verified against the hash above with `gh release download`.

## Runtime result

The AIO Graphics Test was run for each API:

| API | Result |
|---|---|
| D3D8 | starts, renders |
| D3D9 | starts, renders |
| D3D10 | starts, renders |
| D3D11 | starts, renders |

No `vkCreateInstance`, `vkCreateSwapchainKHR`, `vkQueuePresentKHR` or teardown
exception remains in that test run. That runtime result is the v0.1 baseline;
v0.2.0 is a performance-only rebuild that still needs a device retest. DXVK 3.x
is not part of this verification.
