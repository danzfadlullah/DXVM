#!/usr/bin/env python3
"""Regression test: DXVM must advertise VK_KHR_map_memory2.

WineVulkan's 32-bit thunk needs VK_KHR_map_memory2 + VK_EXT_map_memory_placed
to place host mappings at 32-bit addresses. Mesa rejects map_memory2 under
ANDROID_STRICT unless ANDROID_API_LEVEL >= 35, so the build must use
-Dplatform-sdk-version=35.
"""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
dev = (MESA_ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")

start = dev.index("const struct vk_device_extension_table dxvm_device_extensions")
end = dev.index("const struct vk_device_extension_table dxvm_filter_extensions")
table = dev[start:end]

assert ".KHR_map_memory2 = true" in table, (
    "dxvm_device_extensions must advertise KHR_map_memory2 for 32-bit WineVulkan"
)
assert ".EXT_map_memory_placed = true" in table, (
    "dxvm_device_extensions must advertise EXT_map_memory_placed"
)

ninja = (MESA_ROOT / "build-dxvm-android/build.ninja").read_text(errors="replace")
assert "-DANDROID_API_LEVEL=35" in ninja, (
    "build must use -Dplatform-sdk-version=35 for ANDROID_STRICT map_memory2"
)

print("PASS: map_memory2/placed advertised and API 35 build")
