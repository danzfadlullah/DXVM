#!/usr/bin/env python3
"""Fase 3 Slice 4: pipelines are tracked DXVM objects; create path owns the adjust logic.

Break caught: VkPipeline handles were bare downstream handles; the
fillMode/geometry adjustments and the DX9 pipe guard lived inline in
DXVM_CreateGraphicsPipelines with no DXVM object to attach to. Slice 4
tracks created pipelines as dxvm_pipeline objects (bind point + origin
cache keyed by downstream handle) recorded on successful
graphics/compute creation, with an own DXVM_DestroyPipeline and unwrap
in CmdBindPipeline. The adjustment/guard logic stays in the native
create path with identical gates: fill-mode rewrite only when the
downstream lacks fillModeNonSolid, geometry-stage strip only when it
lacks geometryShader, DX9 guard on every non-PanVK downstream.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
objects_h = (ROOT / "src/vulkan/dxvm/dxvm_objects.h").read_text(errors="replace")
objects_c = (ROOT / "src/vulkan/dxvm/dxvm_objects.c").read_text(errors="replace")
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
gen = (ROOT / "src/vulkan/dxvm/vk_dxvm_trampolines_gen.py").read_text(errors="replace")

assert "struct dxvm_pipeline {" in objects_h, "dxvm_pipeline missing"
assert "pipeline_map" in objects_h
assert "dxvm_pipeline_create(struct dxvm_device *device" in objects_c
assert "dxvm_pipeline_create(wdev" in device_c, "pipeline creation does not record objects"
assert "DXVM_DestroyPipeline(VkDevice device" in device_c, "own destroy missing"
assert "dxvm_pipeline_destroy" in device_c
assert "'DestroyPipeline'" in gen, "DestroyPipeline not in SKIP_WRAPPERS"

graphics = device_c[device_c.index("dxvm_create_graphics_pipelines_impl("):device_c.index("DXVM_CreateComputePipelines(")]
assert "base_supported_features.fillModeNonSolid" in graphics, "fillMode gate lost in native create"
assert "base_supported_features.geometryShader" in graphics, "geometry gate lost in native create"
assert "DXVM_DRIVER_PANVK" in graphics, "DX9 guard PanVK gate lost in native create"
assert "DXVM_NO_DX9_PIPE_GUARD" in graphics, "DX9 guard kill-switch lost"

print("PASS: pipelines tracked as DXVM objects; adjust/guard gates preserved in native create (Fase 3 slice 4)")
