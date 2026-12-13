#!/usr/bin/env python3
"""Regression: native push-descriptor support must not be emulated.

Break caught: DXVM_GetDeviceProcAddr returned the allocated-set emulator for
vkCmdPushDescriptorSetKHR on every downstream driver. On PanVK, which exposes
VK_KHR_push_descriptor natively, that synthetic pipeline-layout bind can make
root UAV descriptor writes (for example vkd3d-proton ClearUAV on a texture)
land nowhere. The Mali blob has no push descriptors, so emulation must remain
available only when the downstream driver does not report the extension.
"""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
src = (MESA_ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")

marker = 'strcmp(pName, "vkCmdPushDescriptorSetKHR") == 0'
start = src.index(marker)
block_start = src.rfind("if (", 0, start)
block_end = src.index("return (PFN_vkVoidFunction) dxvm_emulated_CmdPushDescriptorSetKHR;", start)
block = src[block_start:block_end]

assert "base_supported_extensions.KHR_push_descriptor" in block, (
    "vkCmdPushDescriptorSetKHR emulation must be gated on downstream "
    "VK_KHR_push_descriptor support; native-downstream drivers such as "
    "PanVK must keep the native entrypoint"
)
assert "dxvm_emulated_CmdPushDescriptorSetKHR" in src[block_end:block_end + 80]

print("PASS: push-descriptor emulation is limited to drivers without native support")
