#!/usr/bin/env python3
"""Fase 3 Slice 1: shader modules are formalized DXVM Mesa objects.

Break caught: VkShaderModule handles were bare downstream handles; the
per-driver SPIR-V lowering in DXVM_CreateShaderModule had no DXVM object
to attach to. Slice 1 wraps modules as dxvm_shader_module objects
embedding the Mesa vk_shader_module base (initialized from the ORIGINAL
create info via vk_shader_module_init, before lowering rewrites the code
passed downstream), keyed by downstream handle, with an own
DXVM_DestroyShaderModule that forwards the destroy. Lowering behavior
(clip/cull gated on downstream support, spec-composite and optimization
barriers gated on proprietary driver IDs) must not change: drivers that
need no lowering must keep receiving byte-identical SPIR-V.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
objects_h = (ROOT / "src/vulkan/dxvm/dxvm_objects.h").read_text(errors="replace")
objects_c = (ROOT / "src/vulkan/dxvm/dxvm_objects.c").read_text(errors="replace")
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
gen = (ROOT / "src/vulkan/dxvm/vk_dxvm_trampolines_gen.py").read_text(errors="replace")

assert "struct dxvm_shader_module {" in objects_h, "dxvm_shader_module missing"
assert "struct vk_shader_module vk;" in objects_h, "Mesa base not embedded"
assert "shader_module_map" in objects_h
assert "dxvm_shader_module_create(struct dxvm_device *device" in objects_c
assert "vk_shader_module_init" in objects_c, "runtime init missing"
assert "dxvm_shader_module_create(wdev" in device_c, "create does not record module object"
assert "VK_SUCCESS" in device_c, "create success check missing"
assert "DXVM_DestroyShaderModule(VkDevice device" in device_c, "own destroy missing"
assert "dxvm_shader_module_destroy" in device_c
assert "'DestroyShaderModule'" in gen, "DestroyShaderModule not in SKIP_WRAPPERS"

lowering = device_c[device_c.index("DXVM_CreateShaderModule(VkDevice"):]
assert "needs_clip_distance_emulation" in lowering
assert "needs_spec_composite_constants_emulation" in lowering
assert "needs_optimization_barriers" in lowering

print("PASS: shader modules formalized as DXVM Mesa objects; lowering gates intact (Fase 3 slice 1)")
