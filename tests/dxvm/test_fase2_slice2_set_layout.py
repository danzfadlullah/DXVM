#!/usr/bin/env python3
"""Fase 2 Slice 2: descriptor set layouts are tracked DXVM Mesa objects.

Break caught: VkDescriptorSetLayout handles were bare downstream handles.
Slice 2 wraps them as struct dxvm_descriptor_set_layout embedding the Mesa
vk_descriptor_set_layout base (initialized via the runtime zalloc helper,
same pattern as dxvm_image/dxvm_buffer), keyed by downstream handle in a new
descriptor_set_layout_map. An own DXVM_DestroyDescriptorLayoutSupport path
forgets the object and forwards the destroy. App-visible handles unchanged;
the existing DXVM_BCN_ASTC_DIAG binding-type rewrite in create is preserved.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
objects_h = (ROOT / "src/vulkan/dxvm/dxvm_objects.h").read_text(errors="replace")
objects_c = (ROOT / "src/vulkan/dxvm/dxvm_objects.c").read_text(errors="replace")
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
trampolines_gen = (ROOT / "src/vulkan/dxvm/vk_dxvm_trampolines_gen.py").read_text(errors="replace")

assert "struct dxvm_descriptor_set_layout {" in objects_h, "dxvm_descriptor_set_layout missing"
assert "struct vk_descriptor_set_layout vk;" in objects_h, "Mesa base not embedded"
assert "descriptor_set_layout_map" in objects_h, "device map missing"
assert "dxvm_descriptor_set_layout_create(struct dxvm_device *device" in objects_c
assert "vk_descriptor_set_layout_zalloc" in objects_c, "runtime zalloc init missing"
assert "dxvm_descriptor_set_layout_create(wdev" in device_c, "create does not record the layout object"
assert "DXVM_DestroyDescriptorSetLayout(VkDevice device" in device_c, "own destroy missing"
assert "dxvm_descriptor_set_layout_destroy" in device_c, "destroy does not forget the tracked object"
assert "'DestroyDescriptorSetLayout'" in trampolines_gen, "DestroyDescriptorSetLayout not in SKIP_WRAPPERS"

print("PASS: descriptor set layouts are formalized as DXVM Mesa objects (Fase 2 slice 2)")
