#!/usr/bin/env python3
"""Contract test for the DMABUF breadcrumbs-only diagnostic gate.

Reads the DXVM sources and asserts that breadcrumbs can be enabled without the
full AHB crash diagnostic heartbeat.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def source(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(errors="replace")


log_c = source("src/vulkan/dxvm/dxvm_log.c")
present_c = source("src/vulkan/dxvm/dxvm_present.c")
device_c = source("src/vulkan/dxvm/dxvm_device.c")

assert "DXVM_DMABUF_DIAG_BREADCRUMB" in log_c, "breadcrumb diag gate missing in log"
assert "DXVM_DMABUF_DIAG_BREADCRUMB" in present_c, "present path lacks breadcrumb gate"
assert "DXVM_DMABUF_DIAG_BREADCRUMB" in device_c, "submit path lacks breadcrumb gate"
assert "ahb_diag_heartbeat" in log_c, "heartbeat helper missing"
assert "DXVM_AHB_CRASH_DIAG" in log_c, "full diag gate missing"

print("PASS: DMABUF breadcrumb diagnostic contract holds")