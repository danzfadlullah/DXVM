#!/usr/bin/env python3
"""Tests for BCn→ASTC transcoder vendoring in DXVM.

This test validates that the Basis Universal transcoder subset has been
properly vendored into the Mesa source tree.

Usage:
    python3 tests/dxvm/test_bcn_astc.py              # run all tests
    python3 tests/dxvm/test_bcn_astc.py <test_name>  # run one test
"""
import sys
from pathlib import Path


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


def test_basisu_vendored() -> int:
    """Test that Basis Universal transcoder is properly vendored."""
    dxvm_root = Path("src/vulkan/dxvm")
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
        fpath = basisu_dir / fname
        if not fpath.is_file():
            missing_files.append(fname)
    if missing_files:
        print(f"FAIL: Missing Basis files: {', '.join(missing_files)}", file=sys.stderr)
        return 1

    # Check meson.build contains dxvm_basisu target and required defines
    if not meson_build.is_file():
        print(f"FAIL: meson.build not found: {meson_build}", file=sys.stderr)
        return 1
    meson_text = meson_build.read_text()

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


def main() -> int:
    if len(sys.argv) > 1 and sys.argv[1] == "test_basisu_vendored":
        return test_basisu_vendored()
    # default: run all tests
    return test_basisu_vendored()


if __name__ == "__main__":
    sys.exit(main())