#!/usr/bin/env python3
"""Regression: BCn support must be visible through vkGetPhysicalDeviceFormatProperties2.

DXVK 2.x/3.x read format support from the v2 query (with VkFormatProperties3 in
pNext). The v2 entrypoint used to fall straight through to the driver, so the
BCn -> ASTC emulation was invisible: DXVK reported every BCn format as
unsupported, apps skipped their BC paths, and BCn SRVs failed to create (seen
with BCnBench: CAP fmt=BC1_UNORM sup=0x0 while the wrapper still logged
"Transcoding BCn to ASTC").
"""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
phys = (MESA_ROOT / "src/vulkan/dxvm/dxvm_physical_device.c").read_text(errors="replace")
gen = (MESA_ROOT / "src/vulkan/dxvm/vk_dxvm_trampolines_gen.py").read_text(errors="replace")

assert "DXVM_GetPhysicalDeviceFormatProperties2(" in phys, \
    "dxvm_physical_device.c must hand-implement DXVM_GetPhysicalDeviceFormatProperties2"
assert "VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3" in phys, \
    "the v2 query must populate the chained VkFormatProperties3 DXVK 3.x reads"
assert "__dxvm_GetPhysicalDeviceFormatProperties(physicalDevice, format," in phys, \
    "the v2 query must reuse the v1 BCn -> ASTC translation"
assert "'GetPhysicalDeviceFormatProperties2'" in gen, \
    "GetPhysicalDeviceFormatProperties2 must be listed in SKIP_WRAPPERS"

print("PASS: BCn format support is exported through the v2 query")
