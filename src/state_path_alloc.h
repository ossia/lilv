// Copyright 2026 Jean-Michaël Celerier <jeanmichael.celerier@gmail.com>
// SPDX-License-Identifier: ISC

#ifndef LILV_STATE_PATH_ALLOC_H
#define LILV_STATE_PATH_ALLOC_H

#include <zix/attributes.h>

#include <stddef.h>

/**
   Allocate a path string returned to a plug-in.

   The plug-in releases it with LV2_State_Free_Path, whose implementation in
   lilv is lilv_state_path_free(), or with free() if it predates state:freePath.

   By default this is malloc().  When lilv is built with LILV_SYSTEM_ALLOCATOR
   (meson option system_allocator), it is the C library's own allocator,
   bypassing a malloc() defined in the host executable: glibc's
   __libc_malloc(), the UCRT's malloc() on Windows, and on Apple the default
   zone.  On Apple free() finds the zone that owns a pointer, so a host that
   registers its zone needs no bypass, and one whose zone is the default one
   gets none.  This is for hosts whose executable serves malloc() from a
   private allocator that plug-ins do not see.  It breaks a legacy plug-in's
   free() under a process-wide interposer such as AddressSanitizer or a
   preloaded allocator, so it is off by default.

   Every path a plug-in receives through the state features must then come
   from the C library's allocator, whoever provides the feature, since the
   plug-in releases them all with the same free_path(), or with free().  A
   host that passes its own state:freePath must release with it, and a host
   that passes its own state:mapPath or state:makePath must allocate with it.
*/
ZIX_MALLOC_FUNC void*
lilv_state_path_malloc(size_t size);

/// Free memory from lilv_state_path_malloc()
void
lilv_state_path_free(void* ptr);

#endif // LILV_STATE_PATH_ALLOC_H
