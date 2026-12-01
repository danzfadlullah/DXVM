#!/usr/bin/env python3
"""Tests for BCn→ASTC transcoder in DXVM.

Usage:
    python3 tests/dxvm/test_bcn_astc.py              # run all tests
    python3 tests/dxvm/test_bcn_astc.py <test_name>  # run one test
"""
from pathlib import Path
import sys


REQUIRED_BASIS_FILES = [
    "basisu_transcoder.cpp",
    "basisu_transcoder.h",
    "basisu_transcoder_internal.h",
    "basisu_file_headers.h",
    "basisu_transcoder_uastc.h",
    "basisu.h",
    "basisu_astc_hdr_core.h",
    "basisu_transcoder_tables_astc.inc",
]


MESA_ROOT = Path(__file__).resolve().parents[2]


def test_basisu_vendored() -> int:
    """Test that Basis Universal transcoder is properly vendored."""
    dxvm_root = MESA_ROOT / "src/vulkan/dxvm"
    basisu_dir = dxvm_root / "third_party" / "basisu"
    meson_build = dxvm_root / "meson.build"
    license_file = basisu_dir / "LICENSE"

    # Check that third_party/basisu directory exists
    if not basisu_dir.is_dir():
        print(f"FAIL: Basis Universal directory not found: {basisu_dir}", file=sys.stderr)
        return 1

    # Check LICENSE file exists and contains Apache License
    if not license_file.is_file():
        print(f"FAIL: LICENSE file not found: {license_file}", file=sys.stderr)
        return 1
    license_text = license_file.read_text()
    if "Apache License" not in license_text:
        print(f"FAIL: LICENSE does not contain 'Apache License'", file=sys.stderr)
        return 1

    # Check all required Basis files exist
    missing_files = []
    for fname in REQUIRED_BASIS_FILES:
        fpath = dxvm_root / "third_party" / "basisu" / fname
        if not fpath.is_file():
            missing_files.append(fname)
    if missing_files:
        print(f"FAIL: Missing Basis files: {', '.join(missing_files)}", file=sys.stderr)
        return 1

    # Check meson.build contains dxvm_basisu target and required defines
    if not (MESA_ROOT / "src/vulkan/dxvm/meson.build").is_file():
        print(f"FAIL: meson.build not found", file=sys.stderr)
        return 1
    meson_text = (MESA_ROOT / "src/vulkan/dxvm/meson.build").read_text()

    checks = [
        ("dxvm_basisu", "dxvm_basisu target"),
        ("BASISD_SUPPORT_KTX2=0", "BASISD_SUPPORT_KTX2=0 define"),
        ("BASISD_SUPPORT_KTX2_ZSTD=0", "BASISD_SUPPORT_KTX2_ZSTD=0 define"),
        ("-fno-strict-aliasing", "-fno-strict-aliasing flag"),
        ("DXVM_USE_PATCHED_SPIRV_TOOLS", "DXVM_USE_PATCHED_SPIRV_TOOLS define"),
    ]

    missing_checks = []
    for pattern, desc in checks:
        if pattern not in meson_text:
            missing_checks.append(desc)
    if missing_checks:
        print(f"FAIL: meson.build missing: {', '.join(missing_checks)}", file=sys.stderr)
        return 1

    print("PASS: Basis Universal transcoder properly vendored")
    return 0


def test_format_mapping() -> int:
    """Test that BCn to ASTC format helpers are declared."""
    dxvm_private = Path("src/vulkan/dxvm/dxvm_private.h")

    if not dxvm_private.is_file():
        print(f"FAIL: dxvm_private.h not found", file=sys.stderr)
        return 1

    text = dxvm_private.read_text(errors="replace")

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


def test_transcode_wrapper() -> int:
    """Test that dxvm_transcode_bcn_to_astc is declared."""
    dxvm_astc_h = Path("src/vulkan/dxvm/dxvm_astc.h")

    if not dxvm_astc_h.is_file():
        print(f"FAIL: dxvm_astc.h not found", file=sys.stderr)
        return 1

    text = dxvm_astc_h.read_text(errors="replace")

    # Check the main function declaration exists
    if "dxvm_transcode_bcn_to_astc" not in text:
        print(f"FAIL: dxvm_transcode_bcn_to_astc not declared in dxvm_astc.h", file=sys.stderr)
        return 1

    print("PASS: dxvm_transcode_bcn_to_astc declared in header")
    return 0


def main() -> int:
    if len(sys.argv) > 1:
        test_name = sys.argv[1]
        if test_name == "test_basisu_vendored":
            return test_basisu_vendored()
        elif test_name == "test_format_mapping":
            return test_format_mapping()
        elif test_name == "test_transcode_wrapper":
            return test_transcode_wrapper()
        print(f"FAIL: unknown test: {sys.argv[1]}", file=sys.stderr)
        return 1
    # default: run all tests
    return test_basisu_vendored() | test_format_mapping() | test_transcode_wrapper()


if __name__ == "__main__":
    sys.exit(main())