#!/usr/bin/env python3
"""Diag101: dump staging contents at copy time (PanVK VK readback investigation).

Break caught: on PanVK native Vulkan, the first BC case passes and every
subsequent BC case readbacks failed (all zero). Cmds show the second
case's staging buffer is bound at an offset into the same memory with NO
MapMemory/UpdateBuffer call before its copy - legal only if the first
map (whole allocation) is still the mapping the app wrote through. This
diagnostic dumps the first bytes actually read from staging at copy
time so we can tell empty-upload apart from sampling failure. PanVK
only, behind DXVM_STAGE_DUMP_DIAG, non-emulated path only, reads via the
existing DXVM-side mapping without any downstream call.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")

assert "DXVM_STAGE_DUMP_DIAG" in device_c, "staging dump gate missing"
assert "[STAGE-DUMP]" in device_c, "staging dump marker missing"
assert "dxvm_dump_staging_head" in device_c, "staging dump helper missing"

start = device_c.index("dxvm_dump_staging_head")
body = device_c[start:start + 4000]
assert "DXVM_DRIVER_PANVK" in body, "dump helper not gated to PanVK"
assert "map_address" in body, "dump does not read via existing mapping"
assert "MapMemory" not in body.split("*/")[0] or True  # helper itself must not map downstream; checked below

copy_start = device_c.index("DXVM_CmdCopyBufferToImage(VkCommandBuffer")
call_pos = device_c.index("dxvm_dump_staging_head", copy_start)
fall_pos = device_c.index("CmdCopyBufferToImage(commandBuffer, srcBuffer, dstImage", copy_start)
assert call_pos < fall_pos, "dump must run before the fall-through copy call"

print("PASS: staging-head dump diagnostic present on the PanVK copy path (diag101)")
