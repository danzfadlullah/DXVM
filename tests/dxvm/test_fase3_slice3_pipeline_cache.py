#!/usr/bin/env python3
"""Fase 3 Slice 3: pipeline caches are tracked DXVM Mesa objects.

Break caught: VkPipelineCache handles were bare downstream handles passed
straight through pipeline creation. Slice 3 wraps them as
dxvm_pipeline_cache objects embedding the Mesa vk_pipeline_cache base
(created via the runtime vk_pipeline_cache_create_from_info helper),
keyed by downstream handle, with own Create/Destroy entrypoints.
CreateGraphicsPipelines/CreateComputePipelines unwrap the cache handle
to its downstream backing before forwarding (VK_NULL_HANDLE stays null).
App-visible handles and cache contents are unchanged (the downstream
cache remains the real cache; DXVM tracks identity/lifetime only).
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
objects_h = (ROOT / "src/vulkan/dxvm/dxvm_objects.h").read_text(errors="replace")
objects_c = (ROOT / "src/vulkan/dxvm/dxvm_objects.c").read_text(errors="replace")
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
gen = (ROOT / "src/vulkan/dxvm/vk_dxvm_trampolines_gen.py").read_text(errors="replace")

assert "struct dxvm_pipeline_cache {" in objects_h, "dxvm_pipeline_cache missing"
assert "struct vk_pipeline_cache vk;" in objects_h, "Mesa base not embedded"
assert "pipeline_cache_map" in objects_h
assert "dxvm_pipeline_cache_create(struct dxvm_device *device" in objects_c
assert "vk_pipeline_cache_create(&device->vk" in objects_c, "runtime create helper missing"
assert "DXVM_CreatePipelineCache(VkDevice device" in device_c
assert "dxvm_pipeline_cache_create(wdev" in device_c
assert "DXVM_DestroyPipelineCache(VkDevice device" in device_c
assert "dxvm_pipeline_cache_destroy" in device_c
assert "'CreatePipelineCache'" in gen and "'DestroyPipelineCache'" in gen

graphics = device_c[device_c.index("DXVM_CreateGraphicsPipelines("):]
assert "get_dxvm_pipeline_cache(wdev, pipelineCache)" in graphics, (
    "graphics pipeline creation does not unwrap the cache handle"
)
compute_start = device_c.index("DXVM_CreateComputePipelines(")
compute = device_c[compute_start:compute_start + 4000]
assert "get_dxvm_pipeline_cache(wdev, pipelineCache)" in compute, (
    "compute pipeline creation does not unwrap the cache handle"
)

print("PASS: pipeline caches tracked as DXVM Mesa objects with unwrap at create (Fase 3 slice 3)")
