// The engine host: everything a module needs before it can do anything, and
// everything the launcher does before a module exists.
//
// It is a static library linked into Nebula.exe on purpose. The manifest check,
// the digest checks, the log, the event bus and the worker pool have to work
// before a single DLL is loaded — a host that needs the module it is about to
// validate cannot validate anything.
//
// It is plain C++20 and Win32, no Qt: Qt is loaded by Nebula.UI.dll, so a
// missing or damaged UI shows a message box instead of an empty window.
#ifndef NEBULA_ENGINE_HPP
#define NEBULA_ENGINE_HPP

#include "abi.hpp"
#include "text.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace nebula {

// One module the manifest names, and what the loader found out about it.
struct ModuleEntry {
  std::string name;
  std::string file;
  std::string version;
  std::string sha256;
  std::string core_min;
  std::string iface;
  bool required = false;
  uint64_t bytes = 0;
  std::vector<std::pair<std::string, std::string>> dependencies;  // name -> min version

  // Filled by the loader.
  bool present = false;
  bool loaded = false;
  std::string problem;  // a sentence the window can show
};

// A component that could not be used. A required one stops the launcher; an
// optional one only turns its own feature off.
struct ComponentProblem {
  std::string component;
  std::string message;
  std::string file;
  bool required = false;
  bool corrupt = false;
};

class Engine {
 public:
  Engine();
  ~Engine();

  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // Reads the manifest, verifies every digest, loads every module, and returns
  // false when a required component is missing, damaged or incompatible.
  // `install_dir` is the folder Nebula.exe sits in; never the current
  // directory, which is whatever a shortcut happened to set.
  bool start(const std::string& install_dir, std::string& failure);

  // Unloads every module in reverse load order. Safe to call twice.
  void stop();

  const NebulaHost* host() const { return &host_; }
  const std::string& install_dir() const { return install_dir_; }
  const std::string& data_dir() const { return data_dir_; }
  const std::string& log_path() const { return log_path_; }
  const std::vector<ComponentProblem>& problems() const { return problems_; }
  const std::vector<ModuleEntry>& modules() const { return modules_; }

  bool available(std::string_view module) const;
  void* query(std::string_view module, std::string_view iface, uint32_t version) const;
  // Runs one command on a loaded module with the module's own instance. Used by
  // the bootstrap for the window, which is the one caller that must speak to a
  // module without holding a pointer to its object.
  bool run_module(std::string_view module, std::string_view command, std::string_view args,
                  std::string& answer, std::string& error);

  // Emitted on the bus as "nebula:modules" after start, for the window.
  std::string availability_json() const;

  // Logging is public so the bootstrap can record what happened before the
  // first module exists.
  void log(int level, std::string_view text);
  std::string log_file() const { return log_path_; }

  // Reads a build-time setting; used by the bootstrap and by the window's
  // about page when a module cannot answer.
  bool setting(std::string_view key, std::string& value) const;

 private:
  // Host callbacks. Every one of them takes the Engine as `impl`.
  static void NEBULA_CALL host_log(void* impl, int32_t level, NebulaStr text);
  static void NEBULA_CALL host_emit(void* impl, NebulaStr name, NebulaStr json);
  static void* NEBULA_CALL host_subscribe(void* impl, NebulaStr name, NebulaEventFn fn, void* user);
  static void NEBULA_CALL host_unsubscribe(void* impl, void* subscription);
  static void* NEBULA_CALL host_post(void* impl, NebulaStr name, NebulaTaskFn fn, void* user);
  static void NEBULA_CALL host_cancel(void* impl, void* task);
  static int32_t NEBULA_CALL host_cancelled(void* impl, void* task);
  static void* NEBULA_CALL host_query(void* impl, NebulaStr module, NebulaStr iface, uint32_t version);
  static NebulaStr NEBULA_CALL host_path(void* impl, NebulaStr which);
  static int32_t NEBULA_CALL host_setting(void* impl, NebulaStr key, NebulaSink out, void* user);
  static int32_t NEBULA_CALL host_available(void* impl, NebulaStr module);
  static int32_t NEBULA_CALL host_call(void* impl, NebulaStr module, NebulaStr command,
                                       NebulaStr args, NebulaSink out, void* user);

  bool resolve_paths(std::string& failure);
  bool load_settings(std::string& failure);
  bool read_manifest(const std::string& path, std::string& failure);
  bool verify_module(ModuleEntry& entry, bool& missing, bool& corrupt);
  bool load_module(ModuleEntry& entry);
  bool check_dependencies(const ModuleEntry& entry, std::string& why) const;
  void report(ComponentProblem problem);
  void emit_availability();

  void open_log();
  void close_log();
  void rotate_log();

  // --- events -------------------------------------------------------------
  struct Subscription {
    NebulaEventFn fn = nullptr;
    void* user = nullptr;
    std::string name;
  };
  void emit(std::string_view name, std::string_view json);
  void* subscribe(std::string_view name, NebulaEventFn fn, void* user);
  void unsubscribe(void* handle);

  // --- tasks --------------------------------------------------------------
  struct Task {
    NebulaTaskFn fn = nullptr;
    void* user = nullptr;
    std::atomic<bool> cancelled{false};
    std::atomic<bool> finished{false};
    // When the task finished, so a handle a module still holds can be retired
    // after a grace period instead of living for the whole session.
    std::chrono::steady_clock::time_point finished_at{};
  };
  void* post_task(std::string_view name, NebulaTaskFn fn, void* user);
  void cancel_task(void* handle);
  bool task_cancelled(void* handle);
  void worker_loop();
  void reap_tasks_locked(std::chrono::steady_clock::time_point now);

  // --- loaded modules -----------------------------------------------------
  struct Loaded {
    ModuleEntry* entry = nullptr;
    void* handle = nullptr;             // HMODULE or the non-Windows stand-in
    void* instance = nullptr;           // the object the module created
    NebulaDestroyFn destroy = nullptr;   // its own destructor, before the image goes
    NebulaModule* api = nullptr;        // its command entry point
  };

  mutable std::mutex module_mutex_;
  std::vector<Loaded> loaded_;
  std::vector<ModuleEntry> modules_;
  std::vector<ComponentProblem> problems_;
  std::map<std::string, std::string> settings_;

  std::string install_dir_;
  std::string data_dir_;
  std::string log_dir_;
  std::string cache_dir_;
  std::string config_dir_;
  std::string log_path_;
  std::string core_version_;

  NebulaHost host_{};

  // --- log ----------------------------------------------------------------
  mutable std::mutex log_mutex_;
  // A stream, not a FILE*: a log file next to a folder with a Cyrillic name is
  // opened through std::filesystem, which is the one UTF-16 path on Windows.
  std::ofstream log_file_;
  uint64_t log_bytes_ = 0;

  // --- events -------------------------------------------------------------
  mutable std::mutex event_mutex_;
  std::vector<std::unique_ptr<Subscription>> subscriptions_;
  std::map<std::string, std::vector<Subscription*>> by_name_;

  // --- tasks --------------------------------------------------------------
  mutable std::mutex task_mutex_;
  std::condition_variable task_wake_;
  std::deque<std::shared_ptr<Task>> task_queue_;
  // Every handle a module holds, keyed by the pointer it was given. A handle
  // stays valid after its task finishes — a module may ask whether it was
  // cancelled — and is retired once it has been finished long enough that no
  // caller can still be waiting on it.
  std::map<void*, std::shared_ptr<Task>> task_handles_;
  std::vector<std::thread> workers_;
  bool stopping_ = false;
};

// The install folder Nebula.exe was started from, and the data folder the
// launcher owns. Both are resolved before the engine starts, so a failure can
// still be written down.
std::string executable_dir();
std::string default_data_dir();

}  // namespace nebula

#endif  // NEBULA_ENGINE_HPP
