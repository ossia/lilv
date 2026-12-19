// Copyright 2026 Jean-Michaël Celerier <jeanmichael.celerier@gmail.com>
// SPDX-License-Identifier: ISC

#ifndef LILV_STATE_PATH_ALLOC_H
#define LILV_STATE_PATH_ALLOC_H

#include <stddef.h>

/**
   Allocate a path string returned to a plug-in.

   The plug-in releases it with LV2_State_Free_Path, whose implementation in
   lilv is lilv_state_path_free(), or with free() if it predates state:freePath.

   By default this is malloc().  When lilv is built with LILV_SYSTEM_ALLOCATOR
   (meson option system_allocator), it is the C library's own allocator,
   bypassing any malloc() interposed in the host executable: glibc's
   __libc_malloc(), the default zone on Apple, and the UCRT's malloc() on
   Windows.  This is for hosts whose executable serves malloc() from a private
   allocator that plug-ins do not see.  Such a host, if it passes its own
   state:freePath, must release these paths with the C library's allocator
   too.  It breaks a legacy plug-in's free() under a process-wide interposer
   such as AddressSanitizer or a preloaded allocator, so it is off by default.
*/
void*
lilv_state_path_malloc(size_t size);

/// Free memory from lilv_state_path_malloc()
void
lilv_state_path_free(void* ptr);

#endif // LILV_STATE_PATH_ALLOC_H
