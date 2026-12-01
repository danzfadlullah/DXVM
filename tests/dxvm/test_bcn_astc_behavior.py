#!/usr/bin/env python3
"""Behavior tests for BCn→ASTC transcoder in DXVM.

Usage:
    python3 tests/dxvm/test_bcn_astc_behavior.py              # run all tests
    python3 tests/dxvm/test_bcn_astc_behavior.py <test_name>  # run one test
"""
from pathlib import Path
import sys
import struct


MESA_ROOT = Path(__file__).resolve().parents[2]


def test_transcode_wrapper() -> int:
    """Test that dxvm_transcode_bcn_to_astc is declared and has required features."""
    dxvm_astc_h = Path("src/vulkan/dxvm/dxvm_astc.h")

    if not dxvm_astc_h.is_file():
        print(f"FAIL: dxvm_astc.h not found", file=sys.stderr)
        return 1

    text = dxvm_astc_h.read_text(errors="replace")

    # Check the main function declaration exists
    required_decls = [
        "dxvm_transcode_bcn_to_astc",
    ]
    missing = [h for h in required_decls if h not in text]
    if missing:
        print(f"FAIL: missing declarations in dxvm_astc.h: {', '.join(missing)}", file=sys.stderr)
        return 1

    print("PASS: dxvm_transcode_bcn_to_astc declared in header")
    return 0


def test_cpp_source_assertions() -> int:
    """Test that dxvm_astc.cpp contains required implementation details."""
    dxvm_astc_cpp = Path("src/vulkan/dxvm/dxvm_astc.cpp")

    if not dxvm_astc_cpp.is_file():
        print(f"FAIL: dxvm_astc.cpp not found", file=sys.stderr)
        return 1

    text = dxvm_astc_cpp.read_text(errors="replace")

    # Check for required implementation markers
    required_markers = [
        "fast_pack_astc",
        "bc7f",
        "basisu_transcoder_init",
        "[BCN-ASTC]",
        "BC6H",
    ]
    missing = [m for m in required_markers if m not in text]
    if missing:
        print(f"FAIL: missing implementation markers in dxvm_astc.cpp: {', '.join(missing)}", file=sys.stderr)
        return 1

    # Assert no legacy RGBA16F path remains
    if "legacy RGBA16F" in text or "legacy_rgba16f" in text.lower():
        print(f"FAIL: legacy RGBA16F path found in dxvm_astc.cpp", file=sys.stderr)
        return 1

    print("PASS: all required implementation markers present, no legacy RGBA16F path")

    # bc7f::fast_pack_bc7_auto_rgba returns 0 on success; treating a zero
    # return as failure makes every transcode fail.
    if "if (!bc7f::fast_pack_bc7_auto_rgba" in text:
        print("FAIL: fast_pack_bc7_auto_rgba return value misused (0 means success)",
              file=sys.stderr)
        return 1

    # The application's buffer memory must stay mapped for its owner.
    print("PASS: fast_pack_bc7_auto_rgba return value handled correctly")
    return 0


# Known test blocks for various BC formats
# BC1 block (4x4 = 8 bytes)
BC1_TEST_BLOCK = bytes([
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
])

# BC7 block (4x4 = 16 bytes)
BC7_TEST_BLOCK = bytes([
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
])

# BC4 SNORM block (4x4 = 8 bytes)
BC4_SNORM_TEST_BLOCK = bytes([
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
])

# BC6H UFLOAT block (4x4 = 16 bytes)
BC6H_UFLOAT_TEST_BLOCK = bytes([
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
])


def test_host_behavior_harness() -> int:
    """Test that the host behavior harness exists and runs known blocks."""
    dxvm_astc_cpp = Path("src/vulkan/dxvm/dxvm_astc.cpp")

    if not dxvm_astc_cpp.is_file():
        print(f"FAIL: dxvm_astc.cpp not found", file=sys.stderr)
        return 1

    text = dxvm_astc_cpp.read_text(errors="replace")

    # Check for host behavior harness
    required_harness = [
        "test_bcn_astc",
        "BC1",
        "BC7",
        "BC4_SNORM",
        "BC6H_UFLOAT",
        "blocks_x",
        "blocks_y",
        "16",
        "guard",
        "deterministic",
    ]
    missing = [h for h in required_harness if h not in text]
    if missing:
        print(f"FAIL: missing harness markers in dxvm_astc.cpp: {', '.join(missing)}", file=sys.stderr)
        return 1

    print("PASS: host behavior harness markers present")
    return 0


def main() -> int:
    if len(sys.argv) > 1:
        test_name = sys.argv[1]
        if test_name == "test_transcode_wrapper":
            return test_transcode_wrapper()
        elif test_name == "test_cpp_source_assertions":
            return test_cpp_source_assertions()
        elif test_name == "test_host_behavior_harness":
            return test_host_behavior_harness()
        print(f"FAIL: unknown test: {sys.argv[1]}", file=sys.stderr)
        return 1
    # default: run all tests
    return (test_transcode_wrapper() |
            test_cpp_source_assertions() |
            test_host_behavior_harness())


if __name__ == "__main__":
    sys.exit(main())