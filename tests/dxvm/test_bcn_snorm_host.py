#!/usr/bin/env python3
"""Host test for BC4/BC5 SNORM block decoding in DXVM.

Compiles dxvm_bcn_snorm.h on the host and checks that signed normalized
texels are mapped onto UNORM [0,1] the way a normal-map shader expects:
sampled value u satisfies 2*u - 1 ~= original SNORM value.

Usage:
    python3 tests/dxvm/test_bcn_snorm_host.py
"""
from pathlib import Path
import subprocess
import sys
import tempfile


MESA_ROOT = Path(__file__).resolve().parents[2]
DXVM_DIR = MESA_ROOT / "src" / "vulkan" / "dxvm"
ASTC_CPP = DXVM_DIR / "dxvm_astc.cpp"

HOST_SOURCE = r"""
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dxvm_bcn_snorm.h"

static int failures;

static void check(const char *what, int got, int want)
{
   if (got != want) {
      printf("  FAIL %s: got %d, want %d\n", what, got, want);
      failures++;
   }
}

/* Endpoints only; every index in the block is 0, so all 16 texels use e0. */
static void bc4_block(unsigned char b[8], int e0, int e1)
{
   memset(b, 0, 8);
   b[0] = (unsigned char)(signed char)e0;
   b[1] = (unsigned char)(signed char)e1;
}

/* Same as bc4_block(), but every texel selects palette entry `index`. */
static void bc4_block_indices(unsigned char b[8], int e0, int e1, int index)
{
   unsigned long long bits = 0;
   int i;

   for (i = 0; i < 16; i++)
      bits |= (unsigned long long)index << (i * 3);

   memset(b, 0, 8);
   b[0] = (unsigned char)(signed char)e0;
   b[1] = (unsigned char)(signed char)e1;
   for (i = 0; i < 6; i++)
      b[2 + i] = (unsigned char)((bits >> (i * 8)) & 0xFF);
}

static void test_bc4_extremes(void)
{
   unsigned char blk[8];
   unsigned char px[64];

   bc4_block(blk, -127, 127);
   dxvm_decode_bc_block(blk, px, 0, 1);
   check("BC4 -127 R", px[0], 0);
   check("BC4 -127 G", px[1], 0);
   check("BC4 -127 B", px[2], 0);
   check("BC4 -127 A", px[3], 255);

   bc4_block(blk, 127, -127);
   dxvm_decode_bc_block(blk, px, 0, 1);
   check("BC4 +127 R", px[0], 255);

   bc4_block(blk, 0, 0);
   dxvm_decode_bc_block(blk, px, 0, 1);
   check("BC4 0 R", px[0], 128);
}

static void test_bc4_unorm_unchanged(void)
{
   unsigned char blk[8];
   unsigned char px[64];

   /* Unsigned blocks must keep their texel values untouched. */
   bc4_block(blk, 200, 50);
   dxvm_decode_bc_block(blk, px, 0, 0);
   check("BC4 UNORM R", px[0], 200);
   check("BC4 UNORM G", px[1], 200);
   check("BC4 UNORM B", px[2], 200);
   check("BC4 UNORM A", px[3], 255);
}

static void test_bc5_channels(void)
{
   unsigned char blk[16];
   unsigned char px[64];

   /* Red plane: all texels -127. Green plane: all texels +127. */
   bc4_block(blk, -127, 127);
   bc4_block(blk + 8, 127, -127);

   dxvm_decode_bc_block(blk, px, 1, 1);
   check("BC5 R", px[0], 0);
   check("BC5 G", px[1], 255);
   check("BC5 B", px[2], 0);
   check("BC5 A", px[3], 255);
}

static void test_bc4_interpolated(void)
{
   unsigned char blk[8];
   unsigned char px[64];

   /* e0=127, e1=-127 selects the 6-value (interpolated) mode under the
    * signed comparison the format requires. Index 2 resolves to
    * (6*127 + 1*(-127))/7 ~= 90.7, i.e. UNORM 219 after 2*u-1 recovery.
    *
    * On targets where plain char is unsigned (AArch64), the decoder used to
    * read the endpoints as unsigned, pick the 4-value mode instead, and
    * emit 255 here. */
   bc4_block_indices(blk, 127, -127, 2);
   dxvm_decode_bc_block(blk, px, 0, 1);
   check("BC4 interpolated R", px[0], 219);
}

static void test_roundtrip(void)
{
   unsigned char blk[8];
   unsigned char px[64];
   double worst = 0.0;
   int v;

   for (v = -127; v <= 127; v++) {
      double reconstructed, delta;

      bc4_block(blk, v, v);
      dxvm_decode_bc_block(blk, px, 0, 1);

      reconstructed = 2.0 * (px[0] / 255.0) - 1.0;
      delta = fabs(reconstructed - v / 127.0);
      if (delta > worst)
         worst = delta;
   }

   /* One UNORM step is 2/255 ~= 0.0078; allow that single quantization step. */
   if (worst > 2.0 / 255.0 + 1e-9) {
      printf("  FAIL roundtrip: worst delta %.6f exceeds one UNORM step\n", worst);
      failures++;
   } else {
      printf("  roundtrip worst delta: %.6f (limit %.6f)\n", worst, 2.0 / 255.0);
   }
}

int main(void)
{
   test_bc4_extremes();
   test_bc4_interpolated();
   test_bc4_unorm_unchanged();
   test_bc5_channels();
   test_roundtrip();

   if (failures) {
      printf("FAILED: %d check(s)\n", failures);
      return 1;
   }
   printf("PASS: SNORM block decode maps [-1,1] onto [0,1]\n");
   return 0;
}
"""


def test_snorm_block_decode() -> int:
    """Compile and run the BC4/BC5 SNORM decode checks on the host."""
    header = DXVM_DIR / "dxvm_bcn_snorm.h"
    if not header.is_file():
        print("FAIL: dxvm_bcn_snorm.h not found", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "snorm_test.c"
        exe = Path(tmp) / "snorm_test"
        src.write_text(HOST_SOURCE)

        compile_cmd = [
            "cc", "-std=c99", "-O1", "-Wall", "-Wno-unused-function",
            "-Werror=implicit-function-declaration",
            f"-I{DXVM_DIR}", str(src), "-o", str(exe), "-lm",
        ]
        proc = subprocess.run(compile_cmd, capture_output=True, text=True)
        if proc.returncode != 0:
            print("FAIL: host harness did not compile", file=sys.stderr)
            print(proc.stderr, file=sys.stderr)
            return 1

        proc = subprocess.run([str(exe)], capture_output=True, text=True)
        sys.stdout.write(proc.stdout)
        if proc.returncode != 0:
            print("FAIL: SNORM decode checks failed", file=sys.stderr)
            return 1

    return 0


def test_astc_uses_snorm_helper() -> int:
    """The SNORM transcode path must go through the tested helper."""
    text = ASTC_CPP.read_text(errors="replace")

    for marker in ("BC4_SNORM_BLOCK", "BC5_SNORM_BLOCK"):
        idx = text.find(f"case VK_FORMAT_{marker}:")
        if idx < 0:
            print(f"FAIL: {marker} case missing from dxvm_astc.cpp", file=sys.stderr)
            return 1

    if "dxvm_decode_bc_block" not in text:
        print("FAIL: dxvm_astc.cpp does not use dxvm_decode_bc_block",
              file=sys.stderr)
        return 1

    if 'p[1] = p[0]; // G = R' in text:
        print("FAIL: BC4 SNORM still decoded inline instead of via the helper",
              file=sys.stderr)
        return 1

    print("PASS: SNORM transcode path uses the tested block decoder")
    return 0


def main() -> int:
    return (test_snorm_block_decode() | test_astc_uses_snorm_helper())


if __name__ == "__main__":
    sys.exit(main())