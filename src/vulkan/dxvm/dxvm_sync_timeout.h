/*
 * Copyright 2026 DXVM contributors
 * SPDX-License-Identifier: MIT
 *
 * Pure deadline classification for vk_sync wait callbacks. Mesa passes an
 * absolute nanosecond deadline; 0 is a non-blocking probe and UINT64_MAX is
 * the practical infinite deadline. Vulkan wait timeouts are also nanoseconds,
 * so the remaining time must never be divided by 1000.
 */

#ifndef DXVM_SYNC_TIMEOUT_H
#define DXVM_SYNC_TIMEOUT_H

#include <stdint.h>

enum dxvm_sync_wait_result {
   DXVM_SYNC_WAIT_PROBE,
   DXVM_SYNC_WAIT_INFINITE,
   DXVM_SYNC_WAIT_EXPIRED,
   DXVM_SYNC_WAIT_TIMEOUT_NS,
};

static inline enum dxvm_sync_wait_result
dxvm_sync_classify_wait(uint64_t abs_timeout_ns, uint64_t now_ns,
                        uint64_t *timeout_ns)
{
   *timeout_ns = 0;

   if (abs_timeout_ns == 0)
      return DXVM_SYNC_WAIT_PROBE;

   if (abs_timeout_ns == UINT64_MAX)
      return DXVM_SYNC_WAIT_INFINITE;

   if (abs_timeout_ns <= now_ns)
      return DXVM_SYNC_WAIT_EXPIRED;

   *timeout_ns = abs_timeout_ns - now_ns;
   return DXVM_SYNC_WAIT_TIMEOUT_NS;
}

#endif /* DXVM_SYNC_TIMEOUT_H */