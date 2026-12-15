#!/usr/bin/env python3
"""Fase 4 Slice 1: query pools and events are tracked DXVM objects.

Break caught: VkQueryPool and VkEvent handles were bare downstream
handles. Slice 1 wraps query pools as dxvm_query_pool objects embedding
the Mesa vk_query_pool base (vk_query_pool_init/finish from the runtime),
and events as dxvm_event tracking objects (the runtime has no generic
vk_event base; events stay downstream-backed). Both are keyed by
downstream handle with own create/destroy entrypoints forwarding to the
downstream dispatch. App-visible handles are unchanged.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
objects_h = (ROOT / "src/vulkan/dxvm/dxvm_objects.h").read_text(errors="replace")
objects_c = (ROOT / "src/vulkan/dxvm/dxvm_objects.c").read_text(errors="replace")
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
gen = (ROOT / "src/vulkan/dxvm/vk_dxvm_trampolines_gen.py").read_text(errors="replace")

assert "struct dxvm_query_pool {" in objects_h, "dxvm_query_pool missing"
assert "struct vk_query_pool vk;" in objects_h, "Mesa query-pool base not embedded"
assert "struct dxvm_event {" in objects_h, "dxvm_event missing"
assert "query_pool_map" in objects_h and "event_map" in objects_h
assert "vk_query_pool_init" in objects_c and "vk_query_pool_finish" in objects_c, "runtime init/finish missing"
assert "DXVM_CreateQueryPool(VkDevice device" in device_c
assert "DXVM_DestroyQueryPool(VkDevice device" in device_c
assert "DXVM_CreateEvent(VkDevice device" in device_c
assert "DXVM_DestroyEvent(VkDevice device" in device_c
for name in ("CreateQueryPool", "DestroyQueryPool", "CreateEvent", "DestroyEvent"):
    assert f"'{name}'" in gen, f"{name} not in SKIP_WRAPPERS"

print("PASS: query pools (Mesa base) and events (tracking) formalized as DXVM objects (Fase 4 slice 1)")
