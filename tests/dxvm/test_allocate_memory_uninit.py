#!/usr/bin/env python3
"""Regression: DXVM_AllocateMemory must not use uninitialized accounting data.

When map_memory_placed is enabled, AllocateMemory takes the emulated dmabuf
path. That path jumps to `tracking:` and previously used an `allocate_info`
local initialized only in the fallback branch, causing stack garbage to index
`allocated_memory[64]` (out-of-bounds write / crash inside vkAllocateMemory).
The unlock must also use the function's `device`, not a possibly-null `mem`.
"""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
src = (MESA_ROOT / "src/vulkan/dxvm/dxvm_device_memory.c").read_text(errors="replace")

start = src.index("dxvm_allocate_memory_impl(")
end = src.index("DXVM_AllocateMemory(", start)
body = src[start:end]

assert "allocate_info = *pAllocateInfo;" in body[:body.index("bool debug") + 400], (
    "allocate_info must be initialized before any branch/goto"
)
assert "mem->device->resource_mutex" not in body, (
    "unlock must use device, not mem (mem may be NULL on create failure)"
)

print("PASS: AllocateMemory accounting and unlock are safe")
