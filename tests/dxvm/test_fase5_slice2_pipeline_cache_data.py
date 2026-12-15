#!/usr/bin/env python3
"""Fase 5 Slice 2: pipeline-cache data entrypoints unwrap via own impls.

Break caught: vkGetPipelineCacheData and vkMergePipelineCaches still went
through generated passthrough trampolines, forwarding DXVM tracking
handles downstream. Fase 3 slice 3 made caches DXVM objects, so these
must unwrap to downstream backing handles in own DXVM entrypoints
(added to SKIP_WRAPPERS). Behavior is otherwise unchanged.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
gen = (ROOT / "src/vulkan/dxvm/vk_dxvm_trampolines_gen.py").read_text(errors="replace")

assert "DXVM_GetPipelineCacheData(VkDevice device" in device_c, "own GetPipelineCacheData missing"
assert "DXVM_MergePipelineCaches(VkDevice device" in device_c, "own MergePipelineCaches missing"
for name in ("GetPipelineCacheData", "MergePipelineCaches"):
    assert f"'{name}'" in gen, f"{name} not in SKIP_WRAPPERS"
assert "get_dxvm_pipeline_cache" in device_c, "cache unwrap helper usage missing"

print("PASS: pipeline-cache data entrypoints unwrap via own impls (Fase 5 slice 2)")
