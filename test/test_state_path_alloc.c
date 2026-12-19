// Copyright 2026 Jean-Michaël Celerier <jeanmichael.celerier@gmail.com>
// SPDX-License-Identifier: ISC

/*
  Checks which allocator the paths that lilv gives a plug-in come from, and
  which free_path() it pairs them with (glibc only).

  This executable exports its own malloc(), as a host with a private
  allocator or AddressSanitizer does.  It forwards to glibc and records the
  pointers it returns.  With the default build, every path must come from it
  and be released through it.  With LILV_SYSTEM_ALLOCATOR, none may: they must
  come from and go back to glibc's own allocator, which a plug-in's free()
  reaches when the host's malloc() is not visible to it.
*/

#undef NDEBUG

#include "lilv_test_utils.h"

#include <lilv/lilv.h>
#include <lv2/core/lv2.h>
#include <lv2/state/state.h>
#include <lv2/urid/urid.h>
#include <zix/filesystem.h>
#include <zix/path.h>

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LILV_TEST_SYSTEM_ALLOCATOR
#  error "LILV_TEST_SYSTEM_ALLOCATOR must be defined to 0 or 1"
#endif

#define TEST_PLUGIN_URI "http://example.org/lilv-test-plugin"
#define MAX_LIVE 8192U

#ifdef __clang__
#  pragma clang diagnostic push
#  pragma clang diagnostic ignored "-Wreserved-identifier"
#endif

extern void*
__libc_malloc(size_t);
extern void*
__libc_calloc(size_t, size_t);
extern void*
__libc_realloc(void*, size_t);
extern void
__libc_free(void*);

#ifdef __clang__
#  pragma clang diagnostic pop
#endif

/* Allocations made through this executable's malloc() and not yet freed.
   lilv does not start threads, so this needs no synchronization. */
static void*  live[MAX_LIVE];
static size_t n_live = 0U;

static void* last_freed = NULL;

static void
track(void* const ptr)
{
  if (!ptr) {
    return;
  }

  for (size_t i = 0U; i < n_live; ++i) {
    if (!live[i]) {
      live[i] = ptr;
      return;
    }
  }

  if (n_live == MAX_LIVE) {
    static const char msg[] = "test_state_path_alloc: too many allocations\n";
    fwrite(msg, 1, sizeof(msg) - 1U, stderr);
    abort();
  }

  live[n_live++] = ptr;
}

static bool
untrack(void* const ptr)
{
  for (size_t i = 0U; i < n_live; ++i) {
    if (live[i] == ptr) {
      live[i] = NULL;
      return true;
    }
  }

  return false;
}

static bool
is_tracked(const void* const ptr)
{
  for (size_t i = 0U; i < n_live; ++i) {
    if (live[i] == ptr) {
      return true;
    }
  }

  return false;
}

void*
malloc(size_t size)
{
  void* const ptr = __libc_malloc(size);
  track(ptr);
  return ptr;
}

void*
calloc(size_t n, size_t size)
{
  void* const ptr = __libc_calloc(n, size);
  track(ptr);
  return ptr;
}

void*
realloc(void* ptr, size_t size)
{
  const bool  was_tracked = ptr && untrack(ptr);
  void* const new_ptr     = __libc_realloc(ptr, size);
  if (new_ptr) {
    if (was_tracked || !ptr) {
      track(new_ptr);
    }
  } else if (was_tracked && size) {
    track(ptr);
  }
  return new_ptr;
}

void
free(void* ptr)
{
  if (ptr) {
    untrack(ptr);
    last_freed = ptr;
  }
  __libc_free(ptr);
}

// The test "plug-in", in this executable

typedef enum {
  PATH_EMPTY,
  PATH_NEW,
  PATH_MAPPED,
  PATH_ABS,
  PATH_MADE
} PathKind;

#define N_PATHS 5U

typedef struct {
  const char* file;             ///< Existing file to map
  bool        save;             ///< True to save, false to restore
  bool        has_free_path;    ///< Whether free_path() was given
  bool        host_free_path;   ///< Whether it was the host's own
  bool        got[N_PATHS];     ///< Whether each path was returned
  bool        tracked[N_PATHS]; ///< Whether it came from the exe's malloc()
  bool        freed[N_PATHS];   ///< Whether its release reached the exe
} Probe;

static Probe probe;

static void
host_free_path(LV2_State_Free_Path_Handle handle, char* path)
{
  (void)handle;
  free(path);
}

static void
release(const LV2_State_Free_Path* const free_path,
        const PathKind                   kind,
        char* const                      path)
{
  probe.got[kind]     = path != NULL;
  probe.tracked[kind] = is_tracked(path);
  last_freed          = NULL;

  if (free_path) {
    free_path->free_path(free_path->handle, path);
  } else {
    // A plug-in older than state:freePath calls free(), which in a host with
    // a private malloc() binds to the C library's.  The bookkeeping must
    // still forget a host path released that way, since glibc reuses it.
    untrack(path);
    __libc_free(path);
  }

  probe.freed[kind] = last_freed == path;
}

static LV2_State_Status
run_probe(const LV2_Feature* const* const features)
{
  const LV2_State_Map_Path*  map_path  = NULL;
  const LV2_State_Make_Path* make_path = NULL;
  const LV2_State_Free_Path* free_path = NULL;
  for (size_t i = 0U; features && features[i]; ++i) {
    if (!strcmp(features[i]->URI, LV2_STATE__mapPath)) {
      map_path = (const LV2_State_Map_Path*)features[i]->data;
    } else if (!strcmp(features[i]->URI, LV2_STATE__makePath)) {
      make_path = (const LV2_State_Make_Path*)features[i]->data;
    } else if (!strcmp(features[i]->URI, LV2_STATE__freePath)) {
      free_path = (const LV2_State_Free_Path*)features[i]->data;
    }
  }

  probe.has_free_path  = free_path != NULL;
  probe.host_free_path = free_path && free_path->free_path == host_free_path;
  assert(map_path);

  void* const h = map_path->handle;
  if (probe.save) {
    release(free_path, PATH_EMPTY, map_path->abstract_path(h, ""));

    char* const apath = map_path->abstract_path(h, probe.file);
    char* const again = map_path->abstract_path(h, probe.file);
    release(free_path, PATH_ABS, map_path->absolute_path(h, apath));
    release(free_path, PATH_NEW, apath);
    release(free_path, PATH_MAPPED, again);

    if (make_path) {
      release(free_path, PATH_MADE, make_path->path(make_path->handle, "f"));
    }
  } else {
    release(free_path, PATH_ABS, map_path->absolute_path(h, "f"));
  }

  return LV2_STATE_SUCCESS;
}

static LV2_State_Status
probe_save(LV2_Handle                instance,
           LV2_State_Store_Function  store,
           LV2_State_Handle          handle,
           uint32_t                  flags,
           const LV2_Feature* const* features)
{
  (void)instance;
  (void)store;
  (void)handle;
  (void)flags;

  return run_probe(features);
}

static LV2_State_Status
probe_restore(LV2_Handle                  instance,
              LV2_State_Retrieve_Function retrieve,
              LV2_State_Handle            handle,
              uint32_t                    flags,
              const LV2_Feature* const*   features)
{
  (void)instance;
  (void)retrieve;
  (void)handle;
  (void)flags;

  return run_probe(features);
}

static const void*
probe_extension_data(const char* uri)
{
  static const LV2_State_Interface state = {probe_save, probe_restore};

  return !strcmp(uri, LV2_STATE__interface) ? &state : NULL;
}

static const LV2_Descriptor probe_descriptor = {
  TEST_PLUGIN_URI,
  NULL,
  NULL,
  NULL,
  NULL,
  NULL,
  NULL,
  probe_extension_data,
};

static LV2_URID
map_uri(LV2_URID_Map_Handle handle, const char* uri)
{
  (void)handle;
  (void)uri;
  return 1U;
}

// A host's own path, from the allocator that lilv's free_path() pairs with
static char*
host_path(const char* const path)
{
  const size_t size = strlen(path) + 1U;
  char* const  copy =
    (char*)(LILV_TEST_SYSTEM_ALLOCATOR ? __libc_malloc(size) : malloc(size));
  assert(copy);
  memcpy(copy, path, size);
  return copy;
}

static char*
host_abstract_path(LV2_State_Map_Path_Handle handle, const char* path)
{
  (void)handle;
  return host_path(path);
}

static char*
host_make_path(LV2_State_Make_Path_Handle handle, const char* path)
{
  (void)handle;
  return host_path(path);
}

typedef struct {
  char* top;
  char* dir;
  char* file;
} Dirs;

static Dirs
make_dirs(void)
{
  char* const top_link = lilv_create_temporary_directory("lilv_XXXXXX");
  assert(top_link);

  Dirs dirs = {NULL, NULL, NULL};
  dirs.top  = zix_canonical_path(NULL, top_link);
  dirs.dir  = zix_path_join(NULL, dirs.top, "state.lv2");
  dirs.file = zix_path_join(NULL, dirs.top, "file.txt");
  free(top_link);

  FILE* const f = fopen(dirs.file, "w");
  assert(f);
  fprintf(f, "file\n");
  fclose(f);

  return dirs;
}

static void
remove_file(const char* path, const char* name, void* data)
{
  (void)data;

  char* const full_path = zix_path_join(NULL, path, name);
  zix_remove(full_path);
  free(full_path);
}

static void
free_dirs(const Dirs dirs)
{
  zix_dir_for_each(dirs.dir, NULL, remove_file);
  zix_remove(dirs.dir);
  zix_remove(dirs.file);
  zix_remove(dirs.top);
  free(dirs.file);
  free(dirs.dir);
  free(dirs.top);
}

static bool
check_lilv_paths(const bool save, const bool make)
{
  bool ok = true;
  for (unsigned k = 0U; k < N_PATHS; ++k) {
    const bool expected = save ? (k != PATH_MADE || make) : (k == PATH_ABS);
    if (probe.got[k] != expected) {
      fprintf(stderr, "path %u: returned %d\n", k, (int)probe.got[k]);
      ok = false;
    } else if (expected) {
      // From and back to the executable's malloc() by default, never with
      // LILV_SYSTEM_ALLOCATOR
      if (probe.tracked[k] != !LILV_TEST_SYSTEM_ALLOCATOR ||
          probe.freed[k] != !LILV_TEST_SYSTEM_ALLOCATOR) {
        fprintf(stderr,
                "path %u: from exe malloc %d, freed through exe %d\n",
                k,
                (int)probe.tracked[k],
                (int)probe.freed[k]);
        ok = false;
      }
    }
  }
  return ok;
}

static LilvState*
save(const LilvPlugin* const   plugin,
     LilvInstance* const       instance,
     LV2_URID_Map* const       map,
     const Dirs* const         dirs,
     const LV2_Feature* const* features)
{
  memset(&probe, 0, sizeof(probe));
  probe.file = dirs->file;
  probe.save = true;

  return lilv_state_new_from_instance(plugin,
                                      instance,
                                      map,
                                      NULL,
                                      NULL,
                                      NULL,
                                      dirs->dir,
                                      NULL,
                                      NULL,
                                      0U,
                                      features);
}

static void
restore(LilvState* const          state,
        LilvInstance* const       instance,
        const LV2_Feature* const* features)
{
  memset(&probe, 0, sizeof(probe));
  probe.save = false;

  lilv_state_restore(state, instance, NULL, NULL, 0U, features);
}

int
main(void)
{
  LilvWorld* const world     = lilv_world_new();
  LilvNode* const bundle_uri = lilv_new_file_uri(world, NULL, LILV_TEST_BUNDLE);
  LilvNode* const plugin_uri = lilv_new_uri(world, TEST_PLUGIN_URI);
  lilv_world_load_bundle(world, bundle_uri);

  const LilvPlugin* const plugin =
    lilv_plugins_get_by_uri(lilv_world_get_all_plugins(world), plugin_uri);
  assert(plugin);

  LilvInstance instance = {&probe_descriptor, NULL, NULL};
  LV2_URID_Map map      = {NULL, map_uri};
  const Dirs   dirs     = make_dirs();

  // Every path from lilv, released with lilv's free_path()
  LilvState* const state = save(plugin, &instance, &map, &dirs, NULL);
  assert(state);
  assert(probe.has_free_path && !probe.host_free_path);
  assert(check_lilv_paths(true, true));

  restore(state, &instance, NULL);
  assert(probe.has_free_path && !probe.host_free_path);
  assert(check_lilv_paths(false, false));

  // The host's own free_path() is passed through, whatever the option
  LV2_State_Free_Path host_free         = {NULL, host_free_path};
  LV2_Feature         host_free_feature = {LV2_STATE__freePath, &host_free};
  const LV2_Feature* const with_free[]  = {&host_free_feature, NULL};

  LilvState* state2 = save(plugin, &instance, &map, &dirs, with_free);
  assert(probe.has_free_path && probe.host_free_path);
  lilv_state_free(state2);

  // The host's own mapPath or makePath without freePath: lilv's free_path()
  // is offered and must release the host's paths too, which the host
  // allocates accordingly (with the C library's allocator under the option)
  LV2_State_Map_Path host_map = {NULL, host_abstract_path, host_abstract_path};
  LV2_Feature        host_map_feature  = {LV2_STATE__mapPath, &host_map};
  const LV2_Feature* const with_map[]  = {&host_map_feature, NULL};
  LV2_State_Make_Path      host_make   = {NULL, host_make_path};
  LV2_Feature host_make_feature        = {LV2_STATE__makePath, &host_make};
  const LV2_Feature* const with_make[] = {&host_make_feature, NULL};

  state2 = save(plugin, &instance, &map, &dirs, with_map);
  assert(probe.has_free_path && !probe.host_free_path);
  assert(check_lilv_paths(true, true));
  lilv_state_free(state2);

  restore(state, &instance, with_make);
  assert(probe.has_free_path && !probe.host_free_path);
  assert(check_lilv_paths(false, false));

  lilv_state_free(state);
  free_dirs(dirs);
  lilv_node_free(plugin_uri);
  lilv_node_free(bundle_uri);
  lilv_world_free(world);

  return 0;
}
