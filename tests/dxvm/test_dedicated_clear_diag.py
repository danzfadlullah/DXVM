#!/usr/bin/env python3
"""Diagnostic: DXVM_NO_DEDICATED_CLEAR=1 keeps Mali's original preference."""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
src = (MESA_ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
assert src.count('if (!CHECK_FLAG("DXVM_NO_DEDICATED_CLEAR"))') == 2
print("PASS: dedicated-clear diagnostic switch present")
