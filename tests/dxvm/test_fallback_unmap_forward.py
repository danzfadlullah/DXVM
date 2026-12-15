#!/usr/bin/env python3
"""Fallback memory: unmap must reach the downstream driver.

Break caught: PanVK native Vulkan on device passed the first BC case and
then every later BC readback came back all zero, with dispatch->MapMemory
failing VK_ERROR_MEMORY_MAP_FAILED (-5) in the wrapper log.

Cause: DXVM_UnmapMemory2 decided between "DXVM owns this mapping" and
"forward it" purely on whether a dxvm_device_memory tracking object
existed. Since Fase 4 slice 2 every fallback allocation carries a
tracking object (PanVK uses the fallback path because it exposes no
memoyMapPlaced), so the unmap of an app mapping that DXVM never created
was swallowed: DXVM munmap'ed a NULL address and never called the
downstream UnmapMemory. The downstream mapping stayed live, so later
vkMapMemory calls on the same memory failed with
VK_ERROR_MEMORY_MAP_FAILED and readbacks read zeros.

The emulated branch may only run when DXVM actually holds the mapping
(map_address set by the placed-map path); otherwise forward downstream.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
mem_c = (ROOT / "src/vulkan/dxvm/dxvm_device_memory.c").read_text(errors="replace")

start = mem_c.index("DXVM_UnmapMemory2(")
body = mem_c[start:start + 1600]

assert "!mem || !mem->map_address" in body, (
    "unmap still forwards only when no tracking object exists; a tracked "
    "fallback memory without a DXVM mapping must also be forwarded")

forward = body.index("!mem || !mem->map_address")
munmap_call = body.index("munmap(mem->map_address, mem->map_size)")
assert forward < munmap_call, "forward decision must precede the emulated munmap"

# The emulated branch must stay intact for real placed/dma-buf mappings.
for keep in ("VK_MEMORY_UNMAP_RESERVE_BIT_EXT", "mem->map_address = NULL",
             "mem->map_size = 0"):
    assert keep in body, f"emulated unmap branch lost '{keep}'"

print("PASS: fallback memory unmap forwards downstream unless DXVM owns the mapping")