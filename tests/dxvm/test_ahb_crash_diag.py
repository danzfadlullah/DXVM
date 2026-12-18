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

# Liveness and cause capture: a heartbeat every second shows whether the
# process was alive while idle or dead, and fatal-signal breadcrumbs record
# the signal, fault address and thread before chaining to the old handler.
instance_c = source("src/vulkan/dxvm/dxvm_instance.c")
assert "dxvm_ahb_diag_init()" in instance_c, "ahb diag watchdog not started"
assert "void dxvm_ahb_diag_init(void)" in log_c, "ahb diag watchdog not defined"
assert "[AHB-DIAG] alive" in log_c, "no liveness heartbeat"
assert "[AHB-DIAG] signal=%d" in log_c, "no fatal-signal breadcrumb"
assert "handled=%d" in log_c, "signal breadcrumb does not mark handled faults"
assert "SIGSEGV" in log_c, "signal handler not installed"
assert "SA_SIGINFO" in log_c and "siginfo_t" in log_c, "signal handler lacks siginfo"
assert "sa_sigaction" in log_c, "signal handler does not chain"
assert "si_addr" in log_c, "signal breadcrumb lacks fault address"

# Handled faults (Wine page-protection emulation) must not exhaust the log
# budget that a later fatal signal needs: separate counters, and a marker
# when handled-fault logging is capped.
assert "dxvm_ahb_handled_signals" in log_c, "handled faults share the fatal cap"
assert "[AHB-DIAG] signal-capped" in log_c, "capped handled faults are silent"

# The heartbeat carries the monotonic call counters so a session that ran
# past the marker cap still shows whether presents keep advancing.
assert "present=%u" in log_c, "heartbeat lacks present progress"
assert "dxvm_ahb_present_seq" in log_c, "heartbeat lacks present counter"
assert "dxvm_ahb_submit2_seq" in log_c, "heartbeat lacks submit counter"

# Markers must cover long sessions: 200000 frames is over an hour at 60 fps.
assert "DXVM_AHB_DIAG_MAX_PRESENTS 200000u" in present_c, "present marker cap too low"
assert "DXVM_AHB_DIAG_MAX_SUBMITS 200000u" in device_c, "submit marker cap too low"

print("PASS: AHB crash diagnostic contract holds")
