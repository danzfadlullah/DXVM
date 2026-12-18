#!/usr/bin/env python3
"""Contract test for the DMABUF handler-only diagnostic gate.

Reads dxvm_log.c and asserts that a signal-handler-only diagnostic mode can be
enabled without turning on the full AHB crash diagnostic breadcrumbs.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def source(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(errors="replace")


log_c = source("src/vulkan/dxvm/dxvm_log.c")

assert "DXVM_DMABUF_DIAG_HANDLER" in log_c, "handler-only diag gate missing"
assert 'CHECK_FLAG("DXVM_DMABUF_DIAG_HANDLER")' in log_c, \
    "handler-only diag gate not read from environment"
assert "SIGSEGV" in log_c, "signal handler not installed"
assert "sa_sigaction" in log_c, "signal handler does not chain"

print("PASS: DMABUF handler diagnostic contract holds")