#!/usr/bin/env python3
"""Fase 4 Slice 3: image/buffer lifecycle formalized on the Mesa bases.

Break caught: dxvm_buffer objects were registered even when the
downstream CreateBuffer had failed (no result check before
dxvm_buffer_create), leaking a tracked object for a handle that never
existed; and the registry destroy macros freed objects without finishing
their Mesa bases. Slice 3 makes registration success-only for both
image and buffer, and finishes the vk_image/vk_buffer bases in destroy
before freeing. Transcode/copy behavior is unchanged.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
objects_c = (ROOT / "src/vulkan/dxvm/dxvm_objects.c").read_text(errors="replace")
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
image_c = (ROOT / "src/vulkan/dxvm/dxvm_image.c").read_text(errors="replace")

assert "vk_image_finish(&obj->vk)" in objects_c, "image base finish missing in destroy"
assert "vk_buffer_finish(&obj->vk)" in objects_c, "buffer base finish missing in destroy"

buf_start = device_c.index("DXVM_CreateBuffer(")
buf_end = device_c.index("DXVM_DestroyBuffer(", buf_start)
buf = device_c[buf_start:buf_end]
assert "result != VK_SUCCESS" in buf, "buffer registration is not success-gated"
assert buf.index("result != VK_SUCCESS") < buf.index("dxvm_buffer_create"), (
    "buffer object still created before the success check"
)

img_start = image_c.index("DXVM_CreateImage(")
img_call = image_c.index("dxvm_image_create(device, create_info, *pImage)", img_start)
img_create = image_c[img_start:img_call]
assert "result != VK_SUCCESS" in img_create, "image create failure path missing"
assert img_create.index("result != VK_SUCCESS") < len(img_create)

print("PASS: image/buffer registration is success-only and bases are finished on destroy (Fase 4 slice 3)")
