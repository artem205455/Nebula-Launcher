/* The Nebula module ABI.
 *
 * Everything that crosses a DLL boundary is a C type with a fixed size, and
 * every module is reached through one command entry point. That is deliberate:
 * a C++ class, an std::string or an exception across a boundary ties two
 * modules to one compiler, one CRT and one build, and a launcher whose modules
 * must be rebuilt together is not a modular launcher.
 *
 * Strings are UTF-8, a pointer and a length, never NUL terminated.
 *
 * Results are written through a NebulaSink, so the module that allocates a
 * buffer is always the module that owns it, and a caller only accumulates
 * bytes. No allocator crosses the boundary either.
 *
 * Versioning:
 *   NEBULA_ABI_VERSION  the shape of this header. A module states the version
 *                       it was built against; the host refuses any other.
 *   NebulaModuleInfo    the module's own version, the minimum host version it
 *                       needs, and the modules it depends on.
 *   NebulaModule        the interface version of the command set. A host asks
 *                       for a version and gets 0 when the module has none.
 *
 * This file is C99 and C++20 clean and is the only header a module must have.
 */
#ifndef NEBULA_ABI_H
#define NEBULA_ABI_H

#include <stdint.h>

#define NEBULA_ABI_VERSION 1u

/* Status codes. A module returns one of these from every entry point. */
#define NEBULA_OK             0
#define NEBULA_E_ARGUMENT     1
#define NEBULA_E_STATE        2
#define NEBULA_E_NETWORK      3
#define NEBULA_E_IO           4
#define NEBULA_E_INTEGRITY    5
#define NEBULA_E_NOT_FOUND    6
#define NEBULA_E_UNSUPPORTED  7
#define NEBULA_E_CANCELLED    8
#define NEBULA_E_INTERNAL     9

/* Log levels, the same order as the engine's own. */
#define NEBULA_LOG_DEBUG 0
#define NEBULA_LOG_INFO  1
#define NEBULA_LOG_WARN  2
#define NEBULA_LOG_ERROR 3

#if defined(_WIN32)
#  define NEBULA_EXPORT __declspec(dllexport)
#  define NEBULA_CALL   __cdecl
#else
#  define NEBULA_EXPORT __attribute__((visibility("default")))
#  define NEBULA_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NebulaStr {
  const char* data; /* UTF-8, may be NULL only when size is 0 */
  uint32_t    size;
} NebulaStr;

/* A single-character literal helper for C code; C++ uses NEBULA_LIT below. */
#define NEBULA_STR_LITERAL(lit) { (lit), (uint32_t)(sizeof(lit) - 1) }

/* Accumulates a module's answer. `user` belongs to the caller. */
typedef void (NEBULA_CALL* NebulaSink)(void* user, const char* data, uint32_t size);

typedef void (NEBULA_CALL* NebulaEventFn)(void* user, NebulaStr name, NebulaStr json);
typedef void (NEBULA_CALL* NebulaTaskFn)(void* user);

typedef struct NebulaHost NebulaHost;

/* The host every module is given. All of it is optional to use, none of it is
 * optional to provide: a host that leaves a pointer null is refused by the
 * module's create call, so a half-built host cannot look like a working one. */
struct NebulaHost {
  uint32_t   struct_size;
  uint32_t   abi_version;
  NebulaStr  core_version; /* the engine host's version, for core_min */
  void*      impl;         /* the host's own pointer, never dereferenced by a module */

  void (NEBULA_CALL* log)(void* impl, int32_t level, NebulaStr text);

  /* Events: name is a stable string ("launcher:state"), json an object. */
  void (NEBULA_CALL* emit)(void* impl, NebulaStr name, NebulaStr json);
  void* (NEBULA_CALL* subscribe)(void* impl, NebulaStr name, NebulaEventFn fn, void* user);
  void (NEBULA_CALL* unsubscribe)(void* impl, void* subscription);

  /* Tasks: fn runs on a worker thread, never on the caller's. */
  void* (NEBULA_CALL* post)(void* impl, NebulaStr name, NebulaTaskFn fn, void* user);
  void (NEBULA_CALL* cancel)(void* impl, void* task);
  int32_t (NEBULA_CALL* cancelled)(void* impl, void* task);

  /* Interface lookup: returns the module's command entry point, or NULL. */
  void* (NEBULA_CALL* query)(void* impl, NebulaStr module, NebulaStr iface, uint32_t version);

  /* Folders the host owns: "install", "data", "logs", "cache", "config". */
  NebulaStr (NEBULA_CALL* path)(void* impl, NebulaStr which);

  /* Build-time configuration: NEBULA_OK with the value written to `out`,
   * NEBULA_E_NOT_FOUND when this build does not carry that key. */
  int32_t (NEBULA_CALL* setting)(void* impl, NebulaStr key, NebulaSink out, void* user);

  /* Whether an optional module is present and usable. */
  int32_t (NEBULA_CALL* available)(void* impl, NebulaStr module);

  /* One module using another: runs `command` on `module` and writes its answer
   * to `out`, which belongs to the caller. A module that is not loaded, a command
   * it does not have and a damaged module all answer NEBULA_E_NOT_FOUND, so the
   * caller never reaches into another DLL. */
  int32_t (NEBULA_CALL* call)(void* impl, NebulaStr module, NebulaStr command, NebulaStr args,
                              NebulaSink out, void* user);
};

/* One dependency of a module: a module name and the minimum version accepted. */
typedef struct NebulaDep {
  NebulaStr name;
  NebulaStr min_version;
} NebulaDep;

typedef struct NebulaModuleInfo {
  uint32_t       struct_size;
  uint32_t       abi_version;   /* must equal NEBULA_ABI_VERSION */
  NebulaStr      name;          /* "Nebula.Network" */
  NebulaStr      version;       /* the module's own version */
  NebulaStr      core_min;      /* the oldest host this module accepts */
  uint32_t       dependency_count;
  const NebulaDep* dependencies; /* static, owned by the module */
  uint32_t       optional;      /* 1: the launcher runs without this module */
  NebulaStr      iface;         /* the command set it answers */
} NebulaModuleInfo;

/* The command entry point of one loaded module. `instance` is the object the
 * module created; `out` receives the answer and `user` belongs to the caller. */
typedef struct NebulaModule {
  uint32_t struct_size;
  uint32_t version; /* interface version of the command set */
  int32_t (NEBULA_CALL* run)(void* instance, NebulaStr command, NebulaStr args, NebulaSink out,
                             void* user);
} NebulaModule;

/* The five symbols every module exports, and their shapes. */
typedef uint32_t (NEBULA_CALL* NebulaAbiFn)(void);
typedef const NebulaModuleInfo* (NEBULA_CALL* NebulaInfoFn)(void);
typedef int32_t (NEBULA_CALL* NebulaCreateFn)(const NebulaHost* host, void** instance, NebulaSink error);
typedef int32_t (NEBULA_CALL* NebulaGetFn)(void* instance, const NebulaModule** module);
typedef void (NEBULA_CALL* NebulaDestroyFn)(void* instance);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* NEBULA_ABI_H */
