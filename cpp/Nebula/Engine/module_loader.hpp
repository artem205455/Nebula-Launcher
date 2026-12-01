// Loading one module DLL from one controlled path.
//
// The load is deliberately narrow: the manifest has already checked the bytes,
// and the loader asks the system for exactly that file in exactly that folder.
// No current directory, no PATH, no "the DLL next to the process" — the three
// places a planted DLL is normally picked up from.
#ifndef NEBULA_MODULE_LOADER_HPP
#define NEBULA_MODULE_LOADER_HPP

#include "abi.h"
#include "text.hpp"

#include <string>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <dlfcn.h>
#endif

namespace nebula {

class ModuleLoader {
 public:
  ModuleLoader() = default;
  ~ModuleLoader() {
    if (handle_ != nullptr) close();
  }
  ModuleLoader(const ModuleLoader&) = delete;
  ModuleLoader& operator=(const ModuleLoader&) = delete;

  bool open(const std::string& path, std::string& error) {
    if (handle_ != nullptr) {
      error = "the loader already holds a module";
      return false;
    }
#ifdef _WIN32
    static bool directories_ready = false;
    if (!directories_ready) {
      // Only System32 and folders the launcher itself adds. Without this a
      // system-wide DLL search path is used, which is what a hijack relies on.
      SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_USER_DIRS);
      directories_ready = true;
    }
    const std::string folder = parent_path(path);
    if (!folder.empty() && added_.find(folder) == std::string::npos) {
      const std::wstring wide = widen(folder);
      if (!wide.empty()) {
        AddDllDirectory(wide.c_str());
        added_ = folder;
      }
    }
    const std::wstring wide_path = widen(path);
    if (wide_path.empty()) {
      error = "the module path cannot be represented on this machine";
      return false;
    }
    handle_ = static_cast<void*>(LoadLibraryExW(wide_path.c_str(), nullptr,
                                                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                                    LOAD_LIBRARY_SEARCH_DEFAULT_DIRS |
                                                    LOAD_LIBRARY_SEARCH_USER_DIRS));
    if (handle_ == nullptr) {
      error = "Windows refused to load it (error " + std::to_string(GetLastError()) + ")";
      return false;
    }
    auto symbol = [this](const char* name) -> void* {
      return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle_), name));
    };
#else
    handle_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle_ == nullptr) {
      const char* message = dlerror();
      error = message == nullptr ? "dlopen failed" : message;
      return false;
    }
    auto symbol = [this](const char* name) -> void* { return dlsym(handle_, name); };
#endif
    abi_ = reinterpret_cast<NebulaAbiFn>(symbol("nebula_module_abi"));
    info_ = reinterpret_cast<NebulaInfoFn>(symbol("nebula_module_info"));
    create_ = reinterpret_cast<NebulaCreateFn>(symbol("nebula_module_create"));
    get_ = reinterpret_cast<NebulaGetFn>(symbol("nebula_module_get"));
    destroy_ = reinterpret_cast<NebulaDestroyFn>(symbol("nebula_module_destroy"));
    if (abi_ == nullptr || info_ == nullptr || create_ == nullptr || get_ == nullptr ||
        destroy_ == nullptr) {
      error = "it is not a Nebula module: one of the five exports is missing";
      close();
      return false;
    }
    return true;
  }

  uint32_t abi() const { return abi_ == nullptr ? 0u : abi_(); }

  const NebulaModuleInfo* info() const { return info_ == nullptr ? nullptr : info_(); }

  // The module's own destructor, called while its image is still loaded.
  NebulaDestroyFn destroy_function() const { return destroy_; }

  int32_t create(const NebulaHost* host, void** instance, std::string& error) const {
    if (create_ == nullptr) {
      error = "the module cannot be created";
      return NEBULA_E_STATE;
    }
    struct Collector {
      std::string text;
      static void NEBULA_CALL sink(void* user, const char* data, uint32_t size) {
        if (user != nullptr && data != nullptr) static_cast<Collector*>(user)->text.append(data, size);
      }
    } collector;
    const int32_t status = create_(host, instance, &Collector::sink);
    error = collector.text;
    return status;
  }

  int32_t get(void* instance, const NebulaModule** out) const {
    if (get_ == nullptr) return NEBULA_E_STATE;
    return get_(instance, out);
  }

  void destroy(void* instance) const {
    if (destroy_ != nullptr && instance != nullptr) destroy_(instance);
  }

  // Hands the handle to the engine, which keeps it until stop().
  void* release() {
    void* handle = handle_;
    handle_ = nullptr;
    return handle;
  }

  static void destroy_handle(void* handle, void* instance) {
    if (handle == nullptr) return;
#ifdef _WIN32
    auto* module = static_cast<HMODULE>(handle);
    // The instance is destroyed by the engine through the module's own export
    // before this runs; this only releases the image.
    (void)instance;
    FreeLibrary(module);
#else
    (void)instance;
    dlclose(handle);
#endif
  }

 private:
  void close() {
#ifdef _WIN32
    if (handle_ != nullptr) FreeLibrary(static_cast<HMODULE>(handle_));
#else
    if (handle_ != nullptr) dlclose(handle_);
#endif
    handle_ = nullptr;
  }

#ifdef _WIN32
  static std::wstring widen(const std::string& text) {
    // The engine's paths are UTF-8; Windows wants UTF-16. The ANSI code page is
    // never used: it cannot name a folder called "Игры" on a machine whose
    // system locale is not Russian.
    if (text.empty()) return {};
    const int size =
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
  }
  std::string added_;
#endif

  void* handle_ = nullptr;
  NebulaAbiFn abi_ = nullptr;
  NebulaInfoFn info_ = nullptr;
  NebulaCreateFn create_ = nullptr;
  NebulaGetFn get_ = nullptr;
  NebulaDestroyFn destroy_ = nullptr;
};

}  // namespace nebula

#endif  // NEBULA_MODULE_LOADER_HPP
