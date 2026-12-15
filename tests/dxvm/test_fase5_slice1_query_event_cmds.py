#!/usr/bin/env python3
"""Fase 5 Slice 1: query/event command entrypoints unwrap via own impls.

Break caught: query/event command entrypoints (CmdBeginQuery, CmdEndQuery,
CmdResetQueryPool, CmdWriteTimestamp, CmdCopyQueryPoolResults,
GetQueryPoolResults, GetEventStatus) still went through generated
passthrough trampolines. Fase 4 slice 1 made pools/events DXVM objects,
so these must unwrap to the downstream backing handle in own DXVM
entrypoints (added to SKIP_WRAPPERS). CmdCopyQueryPoolResults also
unwraps the destination buffer. Behavior is otherwise unchanged.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
gen = (ROOT / "src/vulkan/dxvm/vk_dxvm_trampolines_gen.py").read_text(errors="replace")

OWN = [
    "DXVM_GetQueryPoolResults(VkDevice device",
    "DXVM_CmdBeginQuery(VkCommandBuffer commandBuffer",
    "DXVM_CmdEndQuery(VkCommandBuffer commandBuffer",
    "DXVM_CmdResetQueryPool(VkCommandBuffer commandBuffer",
    "DXVM_CmdWriteTimestamp(VkCommandBuffer commandBuffer",
    "DXVM_CmdCopyQueryPoolResults(VkCommandBuffer commandBuffer",
    "DXVM_GetEventStatus(VkDevice device",
]
for sig in OWN:
    assert sig in device_c, f"own impl missing: {sig}"
for name in ("GetQueryPoolResults", "CmdBeginQuery", "CmdEndQuery", "CmdResetQueryPool",
             "CmdWriteTimestamp", "CmdCopyQueryPoolResults", "GetEventStatus"):
    assert f"'{name}'" in gen, f"{name} not in SKIP_WRAPPERS"

assert "get_dxvm_query_pool(wdev, queryPool)" in device_c, "query pool unwrap missing"
assert "get_dxvm_event(wdev, event)" in device_c, "event unwrap missing"

print("PASS: query/event command entrypoints unwrap via own impls (Fase 5 slice 1)")
