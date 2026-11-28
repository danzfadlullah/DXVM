#!/usr/bin/env python3
"""Contract test for the native AHardwareBuffer WSI ABI surface.

Reads the Mesa WSI sources and asserts that the declarations required by the
AHardwareBuffer swapchain path are present.  Later tasks append assertions
here as the implementation grows, so this stays the single contract test.

Usage:
    python3 /root/workspace/mesa/tests/dxvm/test_ahb_wsi_contract.py
"""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]


def source(relative_path: str) -> str:
    return (MESA_ROOT / relative_path).read_text(errors="replace")


private_h = source("src/vulkan/wsi/wsi_common_private.h")
common_h = source("src/vulkan/wsi/wsi_common.h")
meson_build = source("src/vulkan/wsi/meson.build")

assert "WSI_IMAGE_TYPE_AHB" in private_h
assert "struct AHardwareBuffer_Desc *ahardware_buffer_desc" in private_h
assert "struct AHardwareBuffer *ahardware_buffer" in private_h
assert "bool wants_ahardware_buffer" in common_h
assert "GetAndroidHardwareBufferPropertiesANDROID" in common_h
assert "wsi_common_ahardware_buffer.c" in meson_build

print("PASS: AHB WSI ABI surface")
