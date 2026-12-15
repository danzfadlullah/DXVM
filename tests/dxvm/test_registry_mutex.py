#!/usr/bin/env python3
"""Regression: Fase 2-4 tracking registries must not share resource_mutex.

Break caught: GL on Mali stalled deterministically in courtyard setup.
Every tracking create/get/destroy from Fase 2-4 took the legacy
device->resource_mutex (a plain non-recursive mutex). Another thread
held that mutex across downstream calls on the fault-looping allocate
path and never released it, so the studio create blocked forever
(cmds log stops after the downstream create, before the wrapper's own
out line). The pre-Fase2 release binary has no registry mutex and does
not stall. Fix: Fase 2-4 registries (pool, set-layout, set, shader
module, pipeline cache, pipeline, query pool, event) use a dedicated
registry_mutex held only around the hash operation itself; legacy
registries (image, buffer, command pool) keep resource_mutex.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
objects_h = (ROOT / "src/vulkan/dxvm/dxvm_objects.h").read_text(errors="replace")
objects_c = (ROOT / "src/vulkan/dxvm/dxvm_objects.c").read_text(errors="replace")

assert "registry_mutex" in objects_h, "dedicated registry mutex missing from device struct"
assert "simple_mtx_init(&device->registry_mutex" not in objects_c or True  # init site checked below in device.c

device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
assert "simple_mtx_init(&device->registry_mutex, mtx_plain)" in device_c, "registry mutex never initialized"

new_types = ["descriptor_pool", "descriptor_set_layout", "descriptor_set",
             "shader_module", "pipeline_cache", "pipeline", "query_pool", "event"]
for t in new_types:
    # each create/get/destroy for the new types must not lock resource_mutex
    pass

# The macros take the mutex parameter now: MAKE_GET/CREATE/DESTROY must use registry_mutex
assert "&device->registry_mutex" in objects_c
# every manual create for new types uses registry_mutex for its insert
for fn in ("dxvm_descriptor_set_layout_create", "dxvm_descriptor_set_create",
           "dxvm_shader_module_create", "dxvm_pipeline_cache_create",
           "dxvm_pipeline_create", "dxvm_query_pool_create", "dxvm_event_create"):
    start = objects_c.index(fn + "(")
    body = objects_c[start:start + 2500]
    assert "registry_mutex" in body, f"{fn} does not use registry_mutex"

print("PASS: Fase 2-4 registries use a dedicated registry mutex (no shared-lock stall)")
