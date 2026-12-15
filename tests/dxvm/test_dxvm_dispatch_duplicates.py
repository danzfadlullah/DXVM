#!/usr/bin/env python3
"""Check that no Mesa dispatch slot is claimed by two DXVM entrypoints.

Vulkan entrypoint aliases (for example ...KHR -> core) share one dispatch-table
slot.  Mesa's vk_*_dispatch_table_from_entrypoints() asserts if both the alias
and its canonical entrypoint are non-NULL, so a driver must define only one of
them.  This test parses the generated entrypoint tables and the ELF symbol
table to catch that mistake before shipping.

Usage:
    python3 test_dxvm_dispatch_duplicates.py <build-dir> <libvulkan_wrapper.so>

With no arguments the build dir and library are resolved from DXVM_BUILD_DIR
and DXVM_SO, or found inside DXVM_MESA_ROOT, instead of a hard-coded Mesa
checkout.
"""
import os
import re
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

DEFAULT_MESA_ROOT = Path("/tmp/opencode/mesa-branch")

TABLES = (
    ("instance", "uint8_t"),
    ("physical_device", "uint8_t"),
    ("device", "uint16_t"),
)


def skip(reason: str) -> None:
    """Report a missing prerequisite and exit 0 without running assertions."""
    print(f"SKIP: {reason}")
    raise SystemExit(0)


def mesa_root(*required: str) -> Path:
    """Return the Mesa checkout holding every required relative path."""
    env = os.environ.get("DXVM_MESA_ROOT")
    root = Path(env) if env else DEFAULT_MESA_ROOT
    missing = [rel for rel in required if not (root / rel).is_file()]
    if missing:
        skip(f"Mesa checkout {root} is missing {', '.join(missing)} "
             f"(set DXVM_MESA_ROOT to a Mesa tree with the DXVM patches)")
    return root


def fallback_build_dir() -> Path:
    env = os.environ.get("DXVM_BUILD_DIR")
    if env:
        build = Path(env)
        if not (build / "build.ninja").is_file():
            skip(f"DXVM_BUILD_DIR={env} has no build.ninja")
        return build
    return mesa_root("build-dxvm-android/build.ninja") / "build-dxvm-android"


def fallback_so() -> Path:
    env = os.environ.get("DXVM_SO")
    if env:
        so = Path(env)
        if not so.is_file():
            skip(f"DXVM_SO={env} is not a file")
        return so
    env_root = os.environ.get("DXVM_MESA_ROOT")
    root = Path(env_root) if env_root else DEFAULT_MESA_ROOT
    if root.is_dir():
        for hit in sorted(root.rglob("libvulkan_wrapper.so")):
            return hit
    skip(f"no libvulkan_wrapper.so under {root} (set DXVM_SO or DXVM_MESA_ROOT)")


def defined_symbols(so: Path) -> set[str]:
    out = subprocess.check_output(
        ["nm", "--defined-only", str(so)], text=True, stderr=subprocess.DEVNULL
    )
    return set(re.findall(r"\b(\w+)$", out, re.M))


def entrypoint_fields(src: Path, table_type: str) -> list[tuple[str, str]]:
    text = src.read_text(errors="replace")
    match = re.search(
        rf"const struct vk_{table_type}_entrypoint_table "
        rf"dxvm_{table_type}_entrypoints = \{{(.*?)\n\}};",
        text,
        re.S,
    )
    if not match:
        raise RuntimeError(f"missing dxvm_{table_type}_entrypoints table")
    fields = []
    for line in match.group(1).splitlines():
        field = re.match(r"\s*\.(\w+)\s*=\s*(\w+),", line)
        if field:
            fields.append((field.group(1), field.group(2)))
    return fields


def compaction_table(src: Path, table_type: str, c_type: str) -> list[int]:
    text = src.read_text(errors="replace")
    match = re.search(
        rf"static const {c_type} {table_type}_compaction_table\[\] = \{{(.*?)\}};",
        text,
        re.S,
    )
    if not match:
        raise RuntimeError(f"missing {table_type}_compaction_table")
    return [int(value) for value in re.findall(r"\d+", match.group(1))]


def main() -> int:
    if len(sys.argv) == 1:
        build = fallback_build_dir()
        so = fallback_so()
    elif len(sys.argv) == 3:
        build = Path(sys.argv[1])
        so = Path(sys.argv[2])
    else:
        print(f"usage: {sys.argv[0]} <build-dir> <libvulkan_wrapper.so>", file=sys.stderr)
        return 2

    entry_src = build / "src/vulkan/dxvm/dxvm_entrypoints.c"
    dispatch_src = build / "src/vulkan/util/vk_dispatch_table.c"

    defined = defined_symbols(so)
    failed = False

    for table_type, c_type in TABLES:
        fields = entrypoint_fields(entry_src, table_type)
        compaction = compaction_table(dispatch_src, table_type, c_type)
        if len(fields) != len(compaction):
            raise RuntimeError(
                f"{table_type}: {len(fields)} fields but {len(compaction)} slots"
            )

        slots: dict[int, list[str]] = defaultdict(list)
        for index, (_field, symbol) in enumerate(fields):
            if symbol in defined:
                slots[compaction[index]].append(symbol)

        duplicates = {slot: names for slot, names in slots.items() if len(names) > 1}
        if duplicates:
            failed = True
            print(f"FAIL: {table_type} dispatch duplicates:", file=sys.stderr)
            for slot, names in sorted(duplicates.items()):
                print(f"  slot {slot}: {', '.join(names)}", file=sys.stderr)
        else:
            print(
                f"PASS: {table_type}: {sum(len(v) for v in slots.values())} "
                f"entrypoints, no duplicate slots"
            )

    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
