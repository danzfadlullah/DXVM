#!/usr/bin/env python3
"""Contract test for the AHB crash diagnostic breadcrumbs.

Reads the DXVM sources in this repo and asserts that the present path
carries sequenced entry/exit breadcrumbs gated by DXVM_AHB_CRASH_DIAG, so a
crash during an AHB session leaves a final entry without its exit line.

Usage:
    python3 tests/dxvm/test_ahb_crash_diag.py
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def source(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(errors="replace")


present_c = source("src/vulkan/dxvm/dxvm_present.c")
device_c = source("src/vulkan/dxvm/dxvm_device.c")
log_c = source("src/vulkan/dxvm/dxvm_log.c")

# The gate must exist in both files that emit breadcrumbs.
assert "DXVM_AHB_CRASH_DIAG" in present_c, "present path lacks the diag gate"
assert "DXVM_AHB_CRASH_DIAG" in device_c, "submit path lacks the diag gate"

# Present-window arming: defined in present.c, set on acquire success,
# cleared on present entry.
assert "bool dxvm_present_armed;" in present_c, "armed flag not defined"
assert "dxvm_present_armed = true" in present_c, "acquire success does not arm"
assert "dxvm_present_armed = false" in present_c, "present entry does not disarm"

# Sequenced markers on the present boundary.
for marker in ("[AHB-DIAG] acquire", "[AHB-DIAG] present-enter", "[AHB-DIAG] present-exit"):
    assert marker in present_c, f"missing marker {marker}"

# Sequenced markers on both submit entrypoints, entry before the
# downstream call and exit after it.
for marker in ("[AHB-DIAG] submit-enter", "[AHB-DIAG] submit-exit",
               "[AHB-DIAG] submit2-enter", "[AHB-DIAG] submit2-exit"):
    assert marker in device_c, f"missing marker {marker}"

# Logging must be bounded so a long healthy session stays readable.
assert "DXVM_AHB_DIAG_MAX" in present_c, "present logging is unbounded"
assert "DXVM_AHB_DIAG_MAX" in device_c, "submit logging is unbounded"

# With the diag flag on, the command log must not lose its tail to stdio
# buffering when the process dies: the fd is made unbuffered at open.
assert "DXVM_AHB_CRASH_DIAG" in log_c, "cmd log lacks the diag gate"
assert "setvbuf" in log_c, "cmd log is not made unbuffered for diagnostics"

print("PASS: AHB crash diagnostic contract holds")
