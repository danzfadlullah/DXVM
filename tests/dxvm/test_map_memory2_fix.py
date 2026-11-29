#!/usr/bin/env python3
"""Regression test: DXVM must not advertise VK_KHR_map_memory2.

WineVulkan's 32-bit thunk auto-enables KHR_map_memory2 on the host device when
the ICD advertises it. Mesa rejects it under ANDROID_STRICT with
ANDROID_API_LEVEL < 35, causing DXVK device creation to fail (NFS Most Wanted
Black Edition). Core vkMapMemory2 needs no extension advertisement.
"""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
dev = (MESA_ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")

start = dev.index("const struct vk_device_extension_table dxvm_device_extensions")
end = dev.index("const struct vk_device_extension_table dxvm_filter_extensions")
table = dev[start:end]

assert "KHR_map_memory2" not in table.replace(
    "Do not advertise VK_KHR_map_memory2", ""
).replace("this extension to the host device create info", ""), (
    "dxvm_device_extensions must not advertise KHR_map_memory2"
)

print("PASS: KHR_map_memory2 not advertised")
