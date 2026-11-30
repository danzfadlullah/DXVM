#!/usr/bin/env python3
"""DXVM_USE_RGBA8=1 enables physical RGBA8 AHB + virtual BGRA8 swapchain."""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]

h = (MESA_ROOT / "src/vulkan/wsi/wsi_common.h").read_text(errors="replace")
assert "bool use_rgba8;" in h

common = (MESA_ROOT / "src/vulkan/wsi/wsi_common.c").read_text(errors="replace")
assert 'os_get_option("DXVM_USE_RGBA8")' in common
assert "info.imageFormat = VK_FORMAT_R8G8B8A8_UNORM" in common
assert "info->create.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT" in common

x11 = (MESA_ROOT / "src/vulkan/wsi/wsi_common_x11.c").read_text(errors="replace")
assert "VK_FORMAT_R8G8B8A8_UNORM," in x11
assert "wsi_device->use_rgba8" in x11

ahb = (MESA_ROOT / "src/vulkan/wsi/wsi_common_ahardware_buffer.c").read_text(errors="replace")
assert "probe_format = wsi->use_rgba8" in ahb
print("PASS: RGBA8/BGRA8 virtual swapchain switch present")
