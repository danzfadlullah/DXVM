#!/usr/bin/env python3
"""Regression: the v2 barrier must apply the same stencil-aspect fix as v1.

DXVK 2.x/3.x record every barrier with vkCmdPipelineBarrier2, so the fixup in
DXVM_CmdPipelineBarrier (strip VK_IMAGE_ASPECT_STENCIL_BIT when the tracked
image has no stencil) never ran for a reduced depth image. The v2 entrypoint
must be hand-implemented and the generic exported wrapper skipped.
"""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
dev = (MESA_ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
gen = (MESA_ROOT / "src/vulkan/dxvm/vk_dxvm_trampolines_gen.py").read_text(errors="replace")

assert "DXVM_CmdPipelineBarrier2(" in dev, \
    "dxvm_device.c must hand-implement DXVM_CmdPipelineBarrier2"
assert "VUID-VkImageMemoryBarrier2-subresourceRange-09601" in dev, \
    "the v2 barrier must strip the stencil aspect like the v1 one"
assert "CHECKV(CmdPipelineBarrier2(commandBuffer, &info))" in dev, \
    "the v2 barrier must forward the patched dependency info"
assert "'CmdPipelineBarrier2'" in gen, \
    "CmdPipelineBarrier2 must be listed in SKIP_WRAPPERS"

print("PASS: vkCmdPipelineBarrier2 stencil-aspect fixup is wired in")
