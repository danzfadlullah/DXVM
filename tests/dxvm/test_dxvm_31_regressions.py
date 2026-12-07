#!/usr/bin/env python3
"""Regressions fixed in v0.4.31 (DXVK 3.1.1 on Mali).

1. BCn upload sources must be read through the wrapper-cached (placed)
   mapping the app wrote through. A second, driver-created alias read back
   stale all-zero spans under load, corrupting ASTC textures.
2. Staging buffers must not be destroyed at parent-image destruction:
   pending GPU copies raced the free and read recycled memory. They now
   retire into a graveyard drained only after vkQueueWaitIdle.
3. Mesa software WSI is the default. The native AHardwareBuffer present
   path intermittently froze the display under DXVK 3.1.1; AHB is opt-in
   via DXVM_WSI_AHB=1.
"""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
dxvm = MESA_ROOT / "src/vulkan/dxvm"
device = (dxvm / "dxvm_device.c").read_text(errors="replace")
instance = (dxvm / "dxvm_instance.c").read_text(errors="replace")
objects = (dxvm / "dxvm_objects.c").read_text(errors="replace")

# 1. Cached-alias source read in the ASTC transcode path.
assert "dxvm_device_memory_from_handle(_device, astc_wbuf->memory)" in device, \
    "transcode must look up the cached placed mapping for the source memory"
assert "src_mem->map_address" in device, \
    "transcode must read through the cached mapping when one exists"

# 2. Bounded staging graveyard drained after QueueWaitIdle, not freed live.
assert "DXVM_STAGING_GRAVEYARD_MAX" in objects, \
    "staging resources must retire into the bounded graveyard"
assert "QueueWaitIdle(device->graphics_queue->dispatch_handle)" in objects, \
    "graveyard must only be drained after the queue is idle"

# 3. Software WSI default; AHB only on explicit DXVM_WSI_AHB=1.
assert 'if (ahb && strcmp(ahb, "1") == 0)' in instance, \
    "AHB must require an explicit DXVM_WSI_AHB=1"
assert 'if (!ahb || strcmp(ahb, "0") == 0)' in instance, \
    "unset DXVM_WSI_AHB must select Mesa software WSI"

print("PASS: v0.4.31 regressions covered (alias reads, staging deferral, SW WSI default)")
