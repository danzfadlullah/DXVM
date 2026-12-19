#!/usr/bin/env python3
"""Host test for the DXVM sync wait timeout classifier.

Compiles dxvm_sync_timeout.h on the host and checks the deadline classes used
by dxvm_timeline_wait and dxvm_fence_sync_wait: zero-timeout probes, expired
deadlines, infinite deadlines, and nanosecond remaining timeouts without a
microsecond division.

Usage:
    python3 tests/dxvm/test_sync_timeout_host.py
"""
from pathlib import Path
import subprocess
import sys
import tempfile


MESA_ROOT = Path(__file__).resolve().parents[2]
DXVM_DIR = MESA_ROOT / "src" / "vulkan" / "dxvm"

HOST_SOURCE = r"""
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

#include "dxvm_sync_timeout.h"

static int failures;

static void check_u64(const char *what, uint64_t got, uint64_t want)
{
   if (got != want) {
      printf("  FAIL %s: got %" PRIu64 ", want %" PRIu64 "\n",
             what, got, want);
      failures++;
   }
}

static void check_result(const char *what, enum dxvm_sync_wait_result got,
                         enum dxvm_sync_wait_result want)
{
   if (got != want) {
      printf("  FAIL %s: got %d, want %d\n", what, (int) got, (int) want);
      failures++;
   }
}

int main(void)
{
   const uint64_t now = 1000000000ull;
   uint64_t timeout;

   timeout = 12345;
   check_result("probe", dxvm_sync_classify_wait(0, now, &timeout),
                DXVM_SYNC_WAIT_PROBE);
   check_u64("probe timeout", timeout, 0);

   check_result("infinite", dxvm_sync_classify_wait(UINT64_MAX, now, &timeout),
                DXVM_SYNC_WAIT_INFINITE);

   check_result("expired past", dxvm_sync_classify_wait(now - 1, now, &timeout),
                DXVM_SYNC_WAIT_EXPIRED);
   check_result("expired at now", dxvm_sync_classify_wait(now, now, &timeout),
                DXVM_SYNC_WAIT_EXPIRED);

   timeout = 0;
   check_result("one ns", dxvm_sync_classify_wait(now + 1, now, &timeout),
                DXVM_SYNC_WAIT_TIMEOUT_NS);
   check_u64("one ns timeout", timeout, 1);

   timeout = 0;
   check_result("one ms", dxvm_sync_classify_wait(now + 1000000, now, &timeout),
                DXVM_SYNC_WAIT_TIMEOUT_NS);
   check_u64("one ms timeout", timeout, 1000000);

   if (failures) {
      printf("FAILED: %d check(s)\n", failures);
      return 1;
   }
   printf("PASS: sync wait timeout classifier\n");
   return 0;
}
"""


def test_sync_timeout_classifier() -> int:
   header = DXVM_DIR / "dxvm_sync_timeout.h"
   if not header.is_file():
      print("FAIL: dxvm_sync_timeout.h not found", file=sys.stderr)
      return 1

   with tempfile.TemporaryDirectory() as tmp:
      src = Path(tmp) / "sync_timeout_test.c"
      exe = Path(tmp) / "sync_timeout_test"
      src.write_text(HOST_SOURCE)

      compile_cmd = [
          "cc", "-std=c99", "-O1", "-Wall", "-Wno-unused-function",
          "-Werror=implicit-function-declaration",
          f"-I{DXVM_DIR}", str(src), "-o", str(exe),
      ]
      proc = subprocess.run(compile_cmd, capture_output=True, text=True)
      if proc.returncode != 0:
         print("FAIL: host harness did not compile", file=sys.stderr)
         print(proc.stderr, file=sys.stderr)
         return 1

      proc = subprocess.run([str(exe)], capture_output=True, text=True)
      sys.stdout.write(proc.stdout)
      if proc.returncode != 0:
         print("FAIL: sync timeout classifier checks failed", file=sys.stderr)
         return 1

   return 0


def main() -> int:
   return test_sync_timeout_classifier()


if __name__ == "__main__":
   sys.exit(main())