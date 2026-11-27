/* SPDX-License-Identifier: MIT
 * Host-side (non-Android) stubs so the ICD can be built and exercised by the
 * mock-driver test harness without an Android NDK or adrenotools. */
#include <stdarg.h>
#include <stdio.h>

#include "dxvm_private.h"

#ifndef __ANDROID__
int
__android_log_print(int prio, const char *tag, const char *fmt, ...)
{
   va_list ap;
   va_start(ap, fmt);
   fprintf(stderr, "[%s] ", tag ? tag : "DXVM");
   vfprintf(stderr, fmt, ap);
   fputc('\n', stderr);
   va_end(ap);
   return 0;
}

void *
adrenotools_open_libvulkan(int dlopenMode, int featureFlags, const char *tmpLibDir,
                           const char *hookLibDir, const char *customDriverDir,
                           const char *customDriverName, const char *fileRedirectDir,
                           void **userMappingHandle)
{
   (void)dlopenMode; (void)featureFlags; (void)tmpLibDir; (void)hookLibDir;
   (void)customDriverDir; (void)customDriverName; (void)fileRedirectDir;
   (void)userMappingHandle;
   return NULL;
}
#endif
