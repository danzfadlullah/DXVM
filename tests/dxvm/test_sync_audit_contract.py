#!/usr/bin/env python3
"""Contract test for DXVM sync wait timeout and feature audit.

Reads src/vulkan/dxvm/dxvm_semaphore.c and asserts that the vk_sync wait
callbacks use the nanosecond classifier, do not divide by 1000, and that the
sync type feature sets match the audit decision.
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]


def source(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(errors="replace")


def function_body(text: str, name: str) -> str:
    start = text.index(name + "(")
    brace = text.index("{", start)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[brace:i + 1]
    raise AssertionError(f"unterminated body for {name}()")


def struct_body(text: str, name: str) -> str:
    start = text.index(name)
    brace = text.index("{", start)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[brace:i + 1]
    raise AssertionError(f"unterminated body for {name}")


semaphore_c = source("src/vulkan/dxvm/dxvm_semaphore.c")

assert '#include "dxvm_sync_timeout.h"' in semaphore_c

timeline_wait = function_body(semaphore_c, "dxvm_timeline_wait")
fence_wait = function_body(semaphore_c, "dxvm_fence_sync_wait")

for name, body in (("dxvm_timeline_wait", timeline_wait),
                   ("dxvm_fence_sync_wait", fence_wait)):
    assert "dxvm_sync_classify_wait" in body, f"{name} does not use classifier"
    assert "/ 1000ull" not in body, f"{name} still divides timeout by 1000"

# The classified nanosecond timeout must reach the downstream Vulkan wait
# unchanged. This cannot host-mock the dispatch table without a test seam, so
# pin the call shape instead.
assert "&info, timeout)" in timeline_wait, \
    "timeline wait does not pass the classified timeout downstream"
assert ", timeout)" in fence_wait, \
    "fence wait does not pass the classified timeout downstream"

# Binary fence sync has wait_value 0; comparing the fetched value against
# wait_value would report an unsignaled fence as signaled.
assert "value != 0" in fence_wait, \
    "fence probe does not test the binary fence value"
assert "value >= wait_value" not in fence_wait, \
    "fence probe compares against wait_value, wrong for binary sync"
assert "value >= wait_value" in timeline_wait, \
    "timeline probe should compare against wait_value"

timeline_type = struct_body(semaphore_c, "dxvm_timeline_type")
fence_type = struct_body(semaphore_c, "dxvm_fence_type")
binary_type = struct_body(semaphore_c, "dxvm_binary_type")

assert "VK_SYNC_FEATURE_WAIT_ANY" not in timeline_type
assert "VK_SYNC_FEATURE_WAIT_PENDING" not in timeline_type, \
    "timeline advertises WAIT_PENDING without a pending-submitted implementation"
assert "VK_SYNC_FEATURE_WAIT_ANY" not in fence_type
assert "VK_SYNC_FEATURE_WAIT_PENDING" not in fence_type, \
    "fence advertises WAIT_PENDING without a pending-submitted implementation"
assert "VK_SYNC_FEATURE_WAIT_BEFORE_SIGNAL" in timeline_type, \
    "timeline must keep WAIT_BEFORE_SIGNAL for vk_sync_type_validate"

assert "VK_SYNC_FEATURE_BINARY" in binary_type
assert "VK_SYNC_FEATURE_GPU_WAIT" in binary_type
for forbidden in ("VK_SYNC_FEATURE_CPU_WAIT", "VK_SYNC_FEATURE_WAIT_ANY",
                  "VK_SYNC_FEATURE_WAIT_PENDING"):
    assert forbidden not in binary_type

print("PASS: DXVM sync audit contract holds")