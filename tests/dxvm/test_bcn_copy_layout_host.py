#!/usr/bin/env python3
"""Host test for the DXVM block-compressed copy layout helper.

Compiles dxvm_bcn_copy.h on the host and checks the source address
arithmetic used for BCn uploads: block counts, row/image-height strides,
per-slice pitch and the staging size covering every array layer and 3D
depth slice.

DXVM headers now resolve from this repo (ROOT) and the Vulkan headers from
DXVM_MESA_ROOT, instead of a hard-coded Mesa checkout.

Usage:
    python3 tests/dxvm/test_bcn_copy_layout_host.py
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_MESA_ROOT = Path("/tmp/opencode/mesa-branch")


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


DXVM_DIR = ROOT / "src" / "vulkan" / "dxvm"
INCLUDE_DIR = mesa_root("include/vulkan/vulkan_core.h") / "include"

HOST_SOURCE = r"""
#include <stdint.h>
#include <stdio.h>

#include "dxvm_bcn_copy.h"

static int failures;

static void check_u32(const char *name, const char *what, uint32_t got,
                      uint32_t want)
{
   if (got != want) {
      printf("  FAIL %s %s: got %u, want %u\n", name, what, got, want);
      failures++;
   }
}

static void check_u64(const char *name, const char *what, uint64_t got,
                      uint64_t want)
{
   if (got != want) {
      printf("  FAIL %s %s: got %llu, want %llu\n", name, what,
             (unsigned long long)got, (unsigned long long)want);
      failures++;
   }
}

/* name, extent, layers, rowLength(texels), imageHeight(texels), blockSize ->
 * rowStride(blocks), imgHeight(blocks), slicePitch, staging */
struct case_def {
   const char *name;
   VkExtent3D extent;
   uint32_t layers;
   uint32_t row_length;
   uint32_t image_height;
   uint32_t block_size;
   uint32_t want_row_stride;
   uint32_t want_image_height;
   uint64_t want_slice_pitch;
   uint64_t want_staging;
};

/* bufferRowLength / bufferImageHeight follow the Vulkan valid usage for
 * block-compressed formats: non-zero values are at least the corresponding
 * extent and a multiple of the 4x4 block extent. */
static const struct case_def cases[] = {
   { "tight-bc1",     {32, 32, 1}, 1,  0,  0,  8,  8,  8,  512,  1024 },
   { "padded-bc3",    {32, 32, 1}, 1, 48, 40, 16, 12, 10, 1920,  1024 },
   { "rowlen-texels", {32, 32, 1}, 1, 36,  0,  8,  9,  8,  576,  1024 },
   { "array2-bc1",    {64, 64, 1}, 2,  0,  0,  8, 16, 16, 2048,  8192 },
   { "array2-padded", {64, 64, 1}, 2, 80, 72,  8, 20, 18, 2880,  8192 },
   { "depth3-bc1",    {16, 16, 3}, 1,  0,  0,  8,  4,  4,  128,   768 },
   { "odd-bc7",       {13,  7, 1}, 1,  0,  0, 16,  4,  2,  128,   128 },
};

static void test_cases(void)
{
   size_t i;

   for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      const struct case_def *c = &cases[i];
      struct dxvm_bcn_copy_layout l;

      l = dxvm_bcn_copy_layout(c->extent, c->layers, c->row_length,
                               c->image_height, c->block_size);

      check_u32(c->name, "row_stride_blocks", l.row_stride_blocks,
                c->want_row_stride);
      check_u32(c->name, "image_height_blocks", l.image_height_blocks,
                c->want_image_height);
      check_u64(c->name, "slice_pitch_bytes", l.slice_pitch_bytes,
                c->want_slice_pitch);
      check_u64(c->name, "staging_bytes", l.staging_bytes, c->want_staging);
      check_u64(c->name, "staging invariant", l.staging_bytes,
                (uint64_t)l.layers * l.depth * l.blocks_x * l.blocks_y * 16);

      check_u64(c->name, "slice_offset(0)", dxvm_bcn_slice_offset(&l, 0), 0);
      check_u64(c->name, "slice_offset(1)", dxvm_bcn_slice_offset(&l, 1),
                c->want_slice_pitch);
   }
}

static void test_zero_layers_depth(void)
{
   VkExtent3D extent = { 16, 16, 3 };
   struct dxvm_bcn_copy_layout l;

   /* layerCount 0 means one layer. */
   l = dxvm_bcn_copy_layout(extent, 0, 0, 0, 8);
   check_u32("zero-layers", "layers", l.layers, 1);
   check_u32("zero-layers", "depth", l.depth, 3);
   check_u64("zero-layers", "staging_bytes", l.staging_bytes, 4 * 4 * 16 * 1 * 3);

   /* depth 0 means one slice. */
   extent.depth = 0;
   l = dxvm_bcn_copy_layout(extent, 2, 0, 0, 8);
   check_u32("zero-depth", "layers", l.layers, 2);
   check_u32("zero-depth", "depth", l.depth, 1);
   check_u64("zero-depth", "staging_bytes", l.staging_bytes, 4 * 4 * 16 * 2 * 1);
}

int main(void)
{
   test_cases();
   test_zero_layers_depth();

   if (failures) {
      printf("FAILED: %d check(s)\n", failures);
      return 1;
   }
   printf("PASS: block-compressed copy layout matches source arithmetic\n");
   return 0;
}
"""


def test_bcn_copy_layout() -> int:
    """Compile and run the block-compressed copy layout checks on the host."""
    header = DXVM_DIR / "dxvm_bcn_copy.h"
    if not header.is_file():
        print("FAIL: dxvm_bcn_copy.h not found", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "copy_layout_test.c"
        exe = Path(tmp) / "copy_layout_test"
        src.write_text(HOST_SOURCE)

        compile_cmd = [
            "cc", "-std=c99", "-O1", "-Wall", "-Wno-unused-function",
            "-Werror=implicit-function-declaration",
            f"-I{DXVM_DIR}", f"-I{INCLUDE_DIR}",
            str(src), "-o", str(exe),
        ]
        proc = subprocess.run(compile_cmd, capture_output=True, text=True)
        if proc.returncode != 0:
            print("FAIL: host harness did not compile", file=sys.stderr)
            print(proc.stderr, file=sys.stderr)
            return 1

        proc = subprocess.run([str(exe)], capture_output=True, text=True)
        sys.stdout.write(proc.stdout)
        if proc.returncode != 0:
            print("FAIL: block-compressed copy layout checks failed",
                  file=sys.stderr)
            return 1

    return 0


def main() -> int:
    return test_bcn_copy_layout()


if __name__ == "__main__":
    sys.exit(main())
