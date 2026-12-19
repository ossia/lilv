// Copyright 2026 Jean-Michaël Celerier <jeanmichael.celerier@gmail.com>
// SPDX-License-Identifier: ISC

#include "state_path_alloc.h"

#include <stdlib.h>

#if defined(LILV_SYSTEM_ALLOCATOR) && LILV_SYSTEM_ALLOCATOR

#  if defined(__GLIBC__)

#    ifdef __clang__
#      pragma clang diagnostic push
#      pragma clang diagnostic ignored "-Wreserved-identifier"
#    endif

// glibc's own allocator, which an executable defining malloc() doesn't replace
extern void*
__libc_malloc(size_t);

extern void
__libc_free(void*);

#    ifdef __clang__
#      pragma clang diagnostic pop
#    endif

void*
lilv_state_path_malloc(const size_t size)
{
  return __libc_malloc(size);
}

void
lilv_state_path_free(void* const ptr)
{
  __libc_free(ptr);
}

#  elif defined(__APPLE__)

#    include <malloc/malloc.h>

void*
lilv_state_path_malloc(const size_t size)
{
  return malloc_zone_malloc(malloc_default_zone(), size);
}

void
lilv_state_path_free(void* const ptr)
{
  // free() finds the zone that owns ptr
  free(ptr);
}

#  elif defined(_WIN32)

#    include <windows.h>

typedef void* (*MallocFunc)(size_t);
typedef void (*FreeFunc)(void*);

typedef struct {
  MallocFunc malloc_func;
  FreeFunc   free_func;
} PluginAllocator;

static INIT_ONCE       plugin_allocator_once = INIT_ONCE_STATIC_INIT;
static PluginAllocator plugin_allocator      = {NULL, NULL};

// The UCRT's own exports: plug-in DLLs import malloc() and free() from it,
// while the executable can define and import-patch these names itself.
// Loaded rather than looked up, so the choice doesn't depend on whether
// something else loaded the UCRT before the first call, and resolved once,
// so that both functions always come from the same place.
static BOOL CALLBACK
init_plugin_allocator(PINIT_ONCE once, PVOID param, PVOID* context)
{
  (void)once;
  (void)param;
  (void)context;

  const HMODULE ucrt = LoadLibraryW(L"ucrtbase.dll");
  const FARPROC m    = ucrt ? GetProcAddress(ucrt, "malloc") : NULL;
  const FARPROC f    = ucrt ? GetProcAddress(ucrt, "free") : NULL;
  if (m && f) {
    plugin_allocator.malloc_func = (MallocFunc)(void (*)(void))m;
    plugin_allocator.free_func   = (FreeFunc)(void (*)(void))f;
  } else {
    plugin_allocator.malloc_func = malloc;
    plugin_allocator.free_func   = free;
  }

  return TRUE;
}

static const PluginAllocator*
get_plugin_allocator(void)
{
  InitOnceExecuteOnce(
    &plugin_allocator_once, init_plugin_allocator, NULL, NULL);
  return &plugin_allocator;
}

void*
lilv_state_path_malloc(const size_t size)
{
  return get_plugin_allocator()->malloc_func(size);
}

void
lilv_state_path_free(void* const ptr)
{
  get_plugin_allocator()->free_func(ptr);
}

#  else
#    error "LILV_SYSTEM_ALLOCATOR is not supported on this platform"
#  endif

#else

void*
lilv_state_path_malloc(const size_t size)
{
  return malloc(size);
}

void
lilv_state_path_free(void* const ptr)
{
  free(ptr);
}

#endif
