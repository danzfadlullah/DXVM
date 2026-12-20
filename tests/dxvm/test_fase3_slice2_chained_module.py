#!/usr/bin/env python3
"""Fase 3 Slice 2: chained shader modules materialize via the native create path.

Break caught: maintenance5 chained VkShaderModuleCreateInfo structs were
materialized ad-hoc inside the pipeline wrapper (dxvm_resolve_chained_*),
re-implementing module creation per pipeline. Slice 2 formalizes this as
the native shader-module create path: one helper
(dxvm_materialize_chained_shader_module) that both graphics and compute
pipeline creation call, which creates the module through
DXVM_CreateShaderModule (so lowering + tracking from slice 1 apply) and
strips the chained struct from the copied stage chain. Behavior must not
change: module is destroyed by the caller after pipeline creation.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")

assert "dxvm_materialize_chained_shader_module" in device_c, "native materialize helper missing"
assert "dxvm_resolve_chained_shader_module" not in device_c, "old per-pipeline resolve name still present"
assert device_c.count("dxvm_materialize_chained_shader_module(") >= 3, (
    "helper must be defined once and called from both graphics and compute paths"
)

start = device_c.index("dxvm_create_graphics_pipelines_impl(")
end = device_c.index("DXVM_CreateComputePipelines(", start)
graphics = device_c[start:end]
compute = device_c[end:end + 4000]
assert "dxvm_materialize_chained_shader_module" in graphics, "graphics path does not use native materialize"
assert "dxvm_materialize_chained_shader_module" in compute, "compute path does not use native materialize"

helper_start = device_c.index("dxvm_materialize_chained_shader_module(struct dxvm_device *wdev")
helper = device_c[helper_start:helper_start + 4000]
assert "dxvm_CreateShaderModule" in helper, "materialize does not go through the shader-module create path"
assert "FK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO" not in helper  # guard against typos in test itself
assert "VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO" in helper

print("PASS: chained modules materialize through the native shader-module create path (Fase 3 slice 2)")
