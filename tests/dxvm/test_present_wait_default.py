#!/usr/bin/env python3
"""Regression: KHR_present_wait must be off by default.

DXVK 2.x/3.x call vkWaitForPresentKHR as soon as the extension is advertised,
and that path faults natively on the Mali blob. NO_PRESENT_WAIT used to be an
opt-in workaround (NO_PRESENT_WAIT=1); it is now the default, and
NO_PRESENT_WAIT=0 re-enables the extension.
"""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
phys = (MESA_ROOT / "src/vulkan/dxvm/dxvm_physical_device.c").read_text(errors="replace")

assert 'check_flag("NO_PRESENT_WAIT", true)' in phys, \
    "present_wait must be disabled by default (check_flag default true)"
assert 'CHECK_FLAG("NO_PRESENT_WAIT")' not in phys, \
    "the old opt-in CHECK_FLAG form must be gone"
assert "supported_features->presentWait = supported_features->timelineSemaphore &&" in phys, \
    "the presentWait feature must follow the extension switch"
assert "set NO_PRESENT_WAIT=0 to enable" in phys, \
    "the log must document how to re-enable present_wait"

print("PASS: KHR_present_wait is disabled by default")
