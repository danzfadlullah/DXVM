#!/usr/bin/env python3
"""Diagnostic switch: DXVM_ORIGINAL_BRAND=1 reports Wrapper(<GPU>)."""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
src = (MESA_ROOT / "src/vulkan/dxvm/dxvm_physical_device.c").read_text(errors="replace")
assert 'CHECK_FLAG("DXVM_ORIGINAL_BRAND")' in src
assert '"Wrapper" : "DXVM"' in src
print("PASS: original-brand diagnostic switch present")
