#!/usr/bin/env python3
"""Contract test for the DXVM hitch-style wait diagnostics.

Reads the DXVM sources and asserts that DXVM_HITCH_DIAG=1 times the
handwritten acquire/present/wait entrypoints into app_wait, acquire, and
present categories, emits long-call and window lines over the DXVM_HITCH_MS
threshold, and dumps a one-second heartbeat with the currently-inside site.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def source(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(errors="replace")


log_c = source("src/vulkan/dxvm/dxvm_log.c")
log_h = source("src/vulkan/dxvm/dxvm_log.h")
instance_c = source("src/vulkan/dxvm/dxvm_instance.c")
present_c = source("src/vulkan/dxvm/dxvm_present.c")
semaphore_c = source("src/vulkan/dxvm/dxvm_semaphore.c")

assert "DXVM_HITCH_DIAG" in log_c, "hitch diag gate missing in log"
assert "DXVM_HITCH_MS" in log_c, "hitch threshold env missing in log"
assert "dxvm_hitch_init(void)" in log_c, "hitch init not defined"
assert "dxvm_hitch_init" in log_h, "hitch init not declared"
assert "dxvm_hitch_init()" in instance_c, "hitch init not started"
assert "DXVM_HITCH_APP_WAIT" in log_h, "app_wait category missing"
assert "DXVM_HITCH_ACQUIRE" in log_h, "acquire category missing"
assert "DXVM_HITCH_PRESENT" in log_h, "present category missing"

assert "[HITCH] alive" in log_c, "heartbeat line missing"
assert "[HITCH] window" in log_c, "window line missing"
assert "[HITCH] long" in log_c, "long-call line missing"
assert "dxvm_hitch_heartbeat" in log_c, "heartbeat thread missing"

assert "dxvm_hitch_begin(DXVM_HITCH_ACQUIRE)" in present_c, \
    "acquire entrypoint is not timed"
assert "dxvm_hitch_begin(DXVM_HITCH_PRESENT)" in present_c, \
    "present entrypoint is not timed"
assert "dxvm_hitch_on_present" in present_c, \
    "present window accounting missing"
assert semaphore_c.count("DXVM_HITCH_APP_WAIT") >= 2, \
    "fence and semaphore waits are not timed"

print("PASS: DXVM hitch diagnostic contract holds")