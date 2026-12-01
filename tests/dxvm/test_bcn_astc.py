#!/usr/bin/env python3
"""Test BCn to ASTC format mapping and block helpers."""

from pathlib import Path
import sys

MESA_ROOT = Path(__file__).resolve().parents[2]
DXVM_PRIVATE = MESA_ROOT / "src/vulkan/dxvm/dxvm_private.h"


def test_format_mapping() -> int:
    """Test that BCn to ASTC format helpers are declared."""
    if not DXVM_PRIVATE.is_file():
        print(f"FAIL: dxvm_private.h not found: {DXVM_PRIVATE}", file=sys.stderr)
        return 1

    text = DXVM_PRIVATE.read_text(errors="replace")

    # Check the three helper function declarations exist
    required_helpers = [
        "dxvm_bcn_to_astc_format",
        "dxvm_bcn_astc_block_count",
        "dxvm_bcn_astc_enabled",
    ]
    missing = [h for h in required_helpers if h not in text]
    if missing:
        print(f"FAIL: missing helper declarations: {', '.join(missing)}", file=sys.stderr)
        return 1

    # Check specific ASTC format mappings
    required_formats = [
        "VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK",
        "VK_FORMAT_ASTC_4x4_SRGB_BLOCK",
        "BC4_SNORM",
    ]
    missing = [f for f in required_formats if f not in text]
    if missing:
        print(f"FAIL: missing format references: {', '.join(missing)}", file=sys.stderr)
        return 1

    # Check block count formula
    if "((width + 3) / 4) * ((height + 3) / 4)" not in text:
        print("FAIL: block count formula not found", file=sys.stderr)
        return 1

    print("PASS: all BCn to ASTC helpers present")
    return 0


def main() -> int:
    if len(sys.argv) < 2:
        print(f"usage: {sys.argv[0]} <test_name>", file=sys.stderr)
        return 2
    test_name = sys.argv[1]
    if test_name == "test_format_mapping":
        return test_format_mapping()
    print(f"FAIL: unknown test: {test_name}", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())