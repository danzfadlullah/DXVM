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
device_c = source("src/vulkan/dxvm/dxvm_device.c")
objects_c = source("src/vulkan/dxvm/dxvm_objects.c")
memory_c = source("src/vulkan/dxvm/dxvm_device_memory.c")

assert "DXVM_HITCH_DIAG" in log_c, "hitch diag gate missing in log"
assert "DXVM_HITCH_MS" in log_c, "hitch threshold env missing in log"
assert "dxvm_hitch_init(void)" in log_c, "hitch init not defined"
assert "dxvm_hitch_init" in log_h, "hitch init not declared"
assert "dxvm_hitch_init()" in instance_c, "hitch init not started"
assert "DXVM_HITCH_APP_WAIT" in log_h, "app_wait category missing"
assert "DXVM_HITCH_ACQUIRE" in log_h, "acquire category missing"
assert "DXVM_HITCH_PRESENT" in log_h, "present category missing"
assert "DXVM_HITCH_SUBMIT" in log_h, "submit category missing"
assert "submit_ms=%llu" in log_c, "submit category not reported"
assert "DXVM_HITCH_PIPELINE" in log_h, "pipeline category missing"
assert "DXVM_HITCH_MAP" in log_h, "map category missing"
assert "DXVM_HITCH_ALLOC" in log_h, "alloc category missing"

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
assert device_c.count("dxvm_hitch_begin(DXVM_HITCH_SUBMIT)") >= 2, \
    "both submit entrypoints are not timed"
assert "DXVM_HITCH_SUBMIT" in objects_c, \
    "staging drain wait is not timed"
assert "dxvm_hitch_begin(DXVM_HITCH_PIPELINE)" in device_c, \
    "graphics pipeline creation is not timed"
assert "dxvm_hitch_begin(DXVM_HITCH_MAP)" in memory_c, \
    "MapMemory2 is not timed"
assert "dxvm_hitch_begin(DXVM_HITCH_ALLOC)" in memory_c, \
    "AllocateMemory is not timed"

# Currently-inside tracking is per site, and a stalled heartbeat dumps the
# process thread snapshot from inside the wrapper.
assert "__hitch_inside[" in log_c, "inside breadcrumb is not per site"
assert "/proc/self/task" in log_c, "thread snapshot path missing"
assert "[HITCH] thread" in log_c, "thread snapshot line missing"

# While the stall lasts the heartbeat repeats the snapshot, bounded, and each
# thread line carries cumulative CPU ticks so a spinning thread keeps growing
# instead of merely appearing once with state R.
assert "DXVM_HITCH_MAX_STALL_DUMPS" in log_c, "stall dump cap missing"
assert "cpu_ticks=" in log_c, "thread CPU ticks missing from snapshot"
assert "__hitch_stall_dumps" in log_c, "stall dump counter missing"

# With hitch diag on, the name-level command log must be unbuffered so its
# tail survives a hang.
assert "setvbuf(__cmd_log_fd" in log_c, "cmd log is not unbuffered under hitch diag"

print("PASS: DXVM hitch diagnostic contract holds")