#include "engine.hpp"

#include "hash.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#  include <windows.h>
#  include <shellapi.h>
#endif

#include "module_loader.hpp"

namespace nebula {
namespace {

// Two digits, so a log line reads the same on every month and every hour.
std::string two_digits(int value) {
  return value < 10 ? "0" + std::to_string(value) : std::to_string(value);
}

std::string now_stamp() {
  const std::time_t now = std::time(nullptr);
  std::tm parts{};
#ifdef _WIN32
  localtime_s(&parts, &now);
#else
  localtime_r(&now, &parts);
#endif
  // Not snprintf: a format string with %04d gives the compiler a truncation
  // warning it cannot prove wrong, and this text is built from integers that
  // are already known to be small.
  return std::to_string(parts.tm_year + 1900) + "-" + two_digits(parts.tm_mon + 1) + "-" +
         two_digits(parts.tm_mday) + " " + two_digits(parts.tm_hour) + ":" +
         two_digits(parts.tm_min) + ":" + two_digits(parts.tm_sec);
}

#ifdef _WIN32
// UTF-16 -> UTF-8. Every path the launcher keeps is UTF-8, and every Windows
// call converts back; the ANSI code page is never part of a path here.
std::string to_utf8(std::wstring_view wide) {
  if (wide.empty()) return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                      nullptr, 0, nullptr, nullptr);
  if (size <= 0) return {};
  std::string utf8(static_cast<size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), size,
                      nullptr, nullptr);
  return utf8;
}
#endif

const char* level_name(int level) {
  switch (level) {
    case NEBULA_LOG_DEBUG: return "debug";
    case NEBULA_LOG_INFO: return "info";
    case NEBULA_LOG_WARN: return "warn";
    default: return "error";
  }
}

bool read_file(const std::string& path, std::string& out) {
  std::ifstream stream(fs_path(path), std::ios::binary);
  if (!stream) return false;
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  out = buffer.str();
  return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// Folders
// ---------------------------------------------------------------------------
std::string executable_dir() {
#ifdef _WIN32
  std::wstring buffer(MAX_PATH, L'\0');
  for (;;) {
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0) return {};
    if (length < buffer.size()) {
      buffer.resize(length);
      break;
    }
    buffer.resize(buffer.size() * 2);
  }
  const size_t slash = buffer.find_last_of(L"\\/");
  const std::wstring dir = slash == std::wstring::npos ? buffer : buffer.substr(0, slash);
  return to_utf8(dir);
#else
  std::error_code error;
  const auto path = std::filesystem::read_symlink("/proc/self/exe", error);
  if (error) return std::filesystem::current_path().string();
  return path.parent_path().string();
#endif
}

std::string default_data_dir() {
#ifdef _WIN32
  wchar_t buffer[1024];
  const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, 1024);
  std::wstring base = length > 0 ? std::wstring(buffer, length) : std::wstring();
  if (base.empty()) {
    const DWORD home = GetEnvironmentVariableW(L"USERPROFILE", buffer, 1024);
    if (home > 0) base = std::wstring(buffer, home);
  }
  base += L"\\Nebula";
  return to_utf8(base);
#else
  const char* xdg = std::getenv("XDG_DATA_HOME");
  if (xdg != nullptr && *xdg != '\0') return std::string(xdg) + "/nebula";
  const char* home = std::getenv("HOME");
  return std::string(home == nullptr ? "." : home) + "/.local/share/nebula";
#endif
}

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------
Engine::Engine() {
  core_version_ = NEBULA_CORE_VERSION;
  host_.struct_size = sizeof(NebulaHost);
  host_.abi_version = NEBULA_ABI_VERSION;
  host_.core_version = NEBULA_LIT(NEBULA_CORE_VERSION);
  host_.impl = this;
  host_.log = &Engine::host_log;
  host_.emit = &Engine::host_emit;
  host_.subscribe = &Engine::host_subscribe;
  host_.unsubscribe = &Engine::host_unsubscribe;
  host_.post = &Engine::host_post;
  host_.cancel = &Engine::host_cancel;
  host_.cancelled = &Engine::host_cancelled;
  host_.query = &Engine::host_query;
  host_.path = &Engine::host_path;
  host_.setting = &Engine::host_setting;
  host_.available = &Engine::host_available;
  host_.call = &Engine::host_call;
}

Engine::~Engine() { stop(); }

// ---------------------------------------------------------------------------
// Start
// ---------------------------------------------------------------------------
bool Engine::start(const std::string& install_dir, std::string& failure) {
  install_dir_ = install_dir;
  if (install_dir_.empty()) {
    failure = "the launcher does not know the folder it was started from";
    return false;
  }
  if (!resolve_paths(failure)) return false;
  open_log();
  log(NEBULA_LOG_INFO, "Nebula " + core_version_ + " starting from " + install_dir_);
  load_settings(failure);

  const std::string manifest_path = path_join(install_dir_, "manifest.json");
  std::string why;
  if (!read_manifest(manifest_path, why)) {
    failure = why;
    report(ComponentProblem{"manifest.json", why, manifest_path, true, false});
    return false;
  }

  // Every digest is checked before anything is loaded: a module whose bytes do
  // not match the manifest is treated as damaged, and a damaged required module
  // is the same as a missing one.
  for (ModuleEntry& entry : modules_) {
    bool missing = false;
    bool corrupt = false;
    if (!verify_module(entry, missing, corrupt)) {
      ComponentProblem problem;
      problem.component = entry.name;
      problem.file = path_join(install_dir_, entry.file);
      problem.required = entry.required;
      problem.corrupt = true;
      problem.message = entry.problem;
      report(problem);
      entry.present = !missing;
      entry.loaded = false;
    }
  }

  // Dependency order: a module is loaded only after every module it names.
  // A module whose dependency has not been loaded *yet* is retried on the next
  // pass instead of being marked failed: the manifest does not have to list a
  // dependency before the module that needs it, and a cycle is what no progress
  // in a whole pass means.
  size_t guard = 0;
  size_t loaded_count = 0;
  while (loaded_count < modules_.size() && guard++ < modules_.size() + 1) {
    bool progress = false;
    for (ModuleEntry& entry : modules_) {
      if (entry.loaded || !entry.present || !entry.problem.empty()) continue;
      bool ready = true;
      bool failed = false;
      std::string why_dep;
      for (const auto& dependency : entry.dependencies) {
        bool found = false;
        for (const ModuleEntry& other : modules_) {
          if (other.name != dependency.first) continue;
          found = true;
          if (!other.loaded) {
            // A dependency that is missing or already known to be broken is a
            // failure of this module; one that is merely later in the manifest
            // is not, and the next pass will find it loaded.
            if (!other.present || !other.problem.empty()) {
              ready = false;
              failed = true;
              why_dep = "it needs " + dependency.first + " " + dependency.second;
            } else {
              ready = false;
            }
          } else if (!version_at_least(other.version, dependency.second)) {
            ready = false;
            failed = true;
            why_dep = "it needs " + dependency.first + " " + dependency.second;
          }
          break;
        }
        if (!found) {
          ready = false;
          failed = true;
          why_dep = "the manifest does not carry " + dependency.first;
        }
        if (failed) break;
      }
      if (!ready) {
        if (failed) {
          entry.problem = why_dep;
          if (entry.required) {
            report(ComponentProblem{entry.name, why_dep, path_join(install_dir_, entry.file), true,
                                    false});
          }
        }
        continue;
      }
      if (load_module(entry)) {
        ++loaded_count;
        progress = true;
      } else if (entry.required) {
        report(ComponentProblem{entry.name, entry.problem, path_join(install_dir_, entry.file), true,
                                false});
      }
    }
    if (!progress) break;
  }
  for (ModuleEntry& entry : modules_) {
    if (!entry.loaded && entry.problem.empty()) {
      entry.problem = "it was not loaded";
      if (entry.required) {
        report(ComponentProblem{entry.name, entry.problem, path_join(install_dir_, entry.file), true,
                                false});
      }
    }
  }

  if (!problems_.empty()) {
    for (const ComponentProblem& problem : problems_) {
      if (problem.required) {
        failure = problem.component + ": " + problem.message;
        log(NEBULA_LOG_ERROR, "required component unusable: " + failure);
        return false;
      }
    }
  }

  // The optional modules that failed are a notification, not a failure: their
  // own features say so and the rest of the launcher works.
  for (const ComponentProblem& problem : problems_) {
    if (!problem.required) {
      log(NEBULA_LOG_WARN, "optional component " + problem.component + " is off: " + problem.message);
    }
  }

  emit_availability();
  log(NEBULA_LOG_INFO, std::to_string(loaded_.size()) + " of " + std::to_string(modules_.size()) +
                           " modules are loaded");
  return true;
}

bool Engine::resolve_paths(std::string& failure) {
  data_dir_ = default_data_dir();
  log_dir_ = path_join(data_dir_, "logs");
  cache_dir_ = path_join(data_dir_, "cache");
  config_dir_ = path_join(install_dir_, "config");
  log_path_ = path_join(log_dir_, "launcher.log");
  std::error_code error;
  for (const std::string& dir : {data_dir_, log_dir_, cache_dir_}) {
    std::filesystem::create_directories(fs_path(dir), error);
    if (error) {
      failure = "the launcher cannot create " + dir + ": " + error.message();
      return false;
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// Log
// ---------------------------------------------------------------------------
void Engine::open_log() {
  std::lock_guard<std::mutex> lock(log_mutex_);
  rotate_log();
  log_file_.open(fs_path(log_path_), std::ios::app | std::ios::binary);
  std::error_code error;
  const auto size = std::filesystem::file_size(fs_path(log_path_), error);
  log_bytes_ = error ? 0 : static_cast<uint64_t>(size);
}

void Engine::rotate_log() {
  std::error_code error;
  const std::string previous = log_path_ + ".1";
  const auto size = std::filesystem::file_size(fs_path(log_path_), error);
  if (error || size < (4u << 20)) return;
  std::filesystem::remove(fs_path(previous), error);
  std::filesystem::rename(fs_path(log_path_), fs_path(previous), error);
}

void Engine::close_log() {
  std::lock_guard<std::mutex> lock(log_mutex_);
  if (log_file_.is_open()) log_file_.close();
}

void Engine::log(int level, std::string_view text) {
  const std::string line = now_stamp() + " [" + level_name(level) + "] " + std::string(text) + "\n";
  std::lock_guard<std::mutex> lock(log_mutex_);
  if (!log_file_.is_open()) return;
  if (log_bytes_ + line.size() > (4u << 20)) {
    log_file_.close();
    rotate_log();
    log_file_.open(fs_path(log_path_), std::ios::app | std::ios::binary);
    log_bytes_ = 0;
    if (!log_file_.is_open()) return;
  }
  log_file_.write(line.data(), static_cast<std::streamsize>(line.size()));
  log_file_.flush();
  log_bytes_ += line.size();
}

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------
bool Engine::load_settings(std::string& failure) {
  settings_.clear();
  // The defaults are the contract's constants: they are the same values the Go
  // launcher carries, so a migration cannot silently move a URL or a version.
  settings_["product.name"] = "Nebula";
  settings_["version.launcher"] = "1.0.0";
  settings_["channel"] = "stable";
  settings_["minecraft.version"] = "1.8.9";
  settings_["forge.version"] = "11.15.1.2318";
  settings_["forge.fullVersion"] = "1.8.9-11.15.1.2318-1.8.9";
  settings_["version.dir"] = "1.8.9-forge";
  settings_["forge.tweakClass"] = "net.minecraftforge.fml.common.launcher.FMLTweaker";
  settings_["launcher.entrypoint"] = "Nebula.exe";
  settings_["client.metadataDir"] = ".nebula";
  settings_["client.record"] = "client.json";
  settings_["client.files"] = "client-files.json";
  settings_["client.filesInPackage"] = "nebula-files.json";
  settings_["client.staging"] = ".nebula-client-staging";
  settings_["client.modPrefix"] = "NebulaClient-";
  settings_["install.markerDir"] = ".nebula";
  settings_["install.marker"] = "install.json";
  settings_["install.updateDir"] = ".nebula-update";
  settings_["url.launcherManifest"] =
      "https://installer.nebula.xyz.ci/launcher/stable/launcher-manifest.json";
  settings_["url.clientManifest"] =
      "https://installer.nebula.xyz.ci/client/stable/client-manifest.json";
  settings_["url.skins"] = "https://nebula.xyz.ci/api/skins";
  settings_["url.panel"] = "";
  settings_["microsoft.clientId"] = "ff21113e-815a-4837-bd33-5b32978c4e19";
  settings_["microsoft.tenantId"] = "5907b0b9-1bec-40b3-bfdd-403f8a8e1764";
  settings_["url.mojangManifest"] = "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json";
  settings_["url.mojangLibraries"] = "https://libraries.minecraft.net/";
  settings_["url.mojangResources"] = "https://resources.download.minecraft.net/";
  settings_["url.forgeMaven"] = "https://maven.minecraftforge.net";
  settings_["url.adhoptiumApi"] =
      "https://api.adoptium.net/v3/assets/latest/8/hotspot?architecture=x64&image_type=jre&os=windows&vendor=eclipse";
  settings_["devMode"] = "0";

  // A build or an operator may override any of them from config/launcher.json,
  // which is the file the installer ships and the launcher only reads.
  const std::string config_path = path_join(config_dir_, "launcher.json");
  std::string body;
  if (!read_file(config_path, body)) return true;  // absent is the shipped state
  std::string error;
  const auto parsed = parse_json(body, &error);
  if (!parsed || !parsed->is_object()) {
    failure = "config/launcher.json is not a JSON object: " + error;
    log(NEBULA_LOG_WARN, failure);
    return true;  // a damaged override file costs a setting, not a launch
  }
  for (const auto& entry : parsed->object) {
    if (entry.second.is_string()) settings_[entry.first] = entry.second.text;
    else if (entry.second.is_bool()) settings_[entry.first] = entry.second.boolean ? "1" : "0";
    else if (entry.second.is_number()) settings_[entry.first] = entry.second.text;
  }
  return true;
}

bool Engine::setting(std::string_view key, std::string& value) const {
  const auto found = settings_.find(std::string(key));
  if (found == settings_.end()) return false;
  value = found->second;
  return true;
}

// ---------------------------------------------------------------------------
// Manifest
// ---------------------------------------------------------------------------
bool Engine::read_manifest(const std::string& path, std::string& failure) {
  std::string body;
  if (!read_file(path, body)) {
    failure = "manifest.json is missing: the installation is incomplete";
    return false;
  }
  std::string error;
  const auto parsed = parse_json(body, &error);
  if (!parsed || !parsed->is_object()) {
    failure = "manifest.json cannot be read: " + error;
    return false;
  }
  const int64_t schema = parsed->integer_or("schema", 0);
  if (schema != 1) {
    failure = "manifest.json is schema " + std::to_string(schema) + "; this launcher needs schema 1";
    return false;
  }
  const std::string product = parsed->string_or("product");
  if (!equal_fold(product, "Nebula")) {
    failure = "manifest.json names a different product: " + product;
    return false;
  }
  const std::string core = parsed->string_or("coreVersion");
  if (!version_at_least(core_version_, core)) {
    failure = "the launcher is " + core_version_ + " and this installation needs " + core;
    return false;
  }
  const JsonValue* modules = parsed->get("modules");
  if (modules == nullptr || !modules->is_array() || modules->array.empty()) {
    failure = "manifest.json names no modules";
    return false;
  }

  modules_.clear();
  for (const JsonValue& value : modules->array) {
    ModuleEntry entry;
    entry.name = value.string_or("name");
    entry.file = value.string_or("file");
    entry.version = value.string_or("version");
    entry.sha256 = lower(value.string_or("sha256"));
    entry.core_min = value.string_or("coreMin");
    entry.iface = value.string_or("iface");
    entry.required = value.bool_or("required", false);
    entry.bytes = static_cast<uint64_t>(value.integer_or("bytes", 0));
    if (entry.name.empty() || entry.file.empty()) {
      failure = "manifest.json has a module with no name or no file";
      return false;
    }
    // A module file is a plain name next to Nebula.exe: a path in the manifest
    // would let a manifest load a DLL from anywhere on the disk.
    if (entry.file.find('/') != std::string::npos || entry.file.find('\\') != std::string::npos ||
        entry.file.find("..") != std::string::npos) {
      failure = "manifest.json names " + entry.file + ", which is not a module next to Nebula.exe";
      return false;
    }
    if (!is_hex_digest(entry.sha256)) {
      failure = "manifest.json has no valid SHA-256 for " + entry.name;
      return false;
    }
    const JsonValue* dependencies = value.get("dependencies");
    if (dependencies != nullptr && dependencies->is_array()) {
      for (const JsonValue& dependency : dependencies->array) {
        entry.dependencies.emplace_back(dependency.string_or("name"),
                                        dependency.string_or("minVersion"));
      }
    }
    if (!version_at_least(core_version_, entry.core_min)) {
      failure = entry.name + " needs core " + entry.core_min + ", this launcher is " + core_version_;
      return false;
    }
    modules_.push_back(std::move(entry));
  }
  return true;
}

bool Engine::verify_module(ModuleEntry& entry, bool& missing, bool& corrupt) {
  const std::string path = path_join(install_dir_, entry.file);
  std::error_code error;
  const auto size = std::filesystem::file_size(fs_path(path), error);
  if (error) {
    entry.problem = "the file is missing";
    missing = true;
    corrupt = false;
    return false;
  }
  entry.present = true;
  if (entry.bytes != 0 && size != entry.bytes) {
    entry.problem = "the file is " + std::to_string(size) + " bytes, the manifest says " +
                    std::to_string(entry.bytes);
    corrupt = true;
    return false;
  }
  std::string digest;
  digest = file_digest(path, DigestKind::Sha256);
  if (digest.empty()) {
    entry.problem = "the file cannot be read";
    corrupt = true;
    return false;
  }
  if (!constant_time_equal(digest, entry.sha256)) {
    entry.problem = "the file does not match its SHA-256";
    corrupt = true;
    return false;
  }
  return true;
}

bool Engine::load_module(ModuleEntry& entry) {
  const std::string path = path_join(install_dir_, entry.file);
  ModuleLoader loader;
  std::string why;
  if (!loader.open(path, why)) {
    entry.problem = why;
    return false;
  }
  if (loader.abi() != NEBULA_ABI_VERSION) {
    entry.problem = "it was built against module ABI " + std::to_string(loader.abi()) +
                    ", this launcher speaks " + std::to_string(NEBULA_ABI_VERSION);
    return false;
  }
  const NebulaModuleInfo* info = loader.info();
  if (info == nullptr || info->struct_size != sizeof(NebulaModuleInfo)) {
    entry.problem = "it does not describe itself";
    return false;
  }
  if (view(info->name) != entry.name) {
    entry.problem = "it calls itself " + std::string(view(info->name)) + ", the manifest says " +
                    entry.name;
    return false;
  }
  if (!version_at_least(std::string(view(info->version)), entry.version)) {
    entry.problem = "it is " + std::string(view(info->version)) + ", the manifest needs " +
                    entry.version;
    return false;
  }
  if (!version_at_least(core_version_, std::string(view(info->core_min)))) {
    entry.problem = "it needs core " + std::string(view(info->core_min)) + ", this is " +
                    core_version_;
    return false;
  }

  std::string error;
  void* instance = nullptr;
  if (loader.create(&host_, &instance, error) != NEBULA_OK || instance == nullptr) {
    entry.problem = error.empty() ? "it refused to start" : error;
    return false;
  }
  const NebulaModule* api = nullptr;
  if (loader.get(instance, &api) != NEBULA_OK || api == nullptr || api->run == nullptr) {
    entry.problem = "it has no command entry point";
    loader.destroy(instance);
    return false;
  }
  entry.loaded = true;
  Loaded loaded;
  loaded.entry = &entry;
  loaded.handle = loader.release();
  loaded.instance = instance;
  loaded.destroy = loader.destroy_function();
  loaded.api = const_cast<NebulaModule*>(api);
  std::lock_guard<std::mutex> lock(module_mutex_);
  loaded_.push_back(loaded);
  log(NEBULA_LOG_INFO, "loaded " + entry.name + " " + entry.version);
  return true;
}

bool Engine::check_dependencies(const ModuleEntry& entry, std::string& why) const {
  for (const auto& dependency : entry.dependencies) {
    bool found = false;
    for (const ModuleEntry& other : modules_) {
      if (other.name != dependency.first) continue;
      found = true;
      if (!other.loaded) why = dependency.first + " is not loaded";
      else if (!version_at_least(other.version, dependency.second)) why = dependency.first + " is older than " + dependency.second;
      break;
    }
    if (!found) why = "the manifest does not carry " + dependency.first;
    if (!why.empty()) return false;
  }
  return true;
}

void Engine::report(ComponentProblem problem) {
  problems_.push_back(problem);
  std::string line = "component " + problem.component + ": " + problem.message;
  if (!problem.file.empty()) line += " (" + problem.file + ")";
  log(problem.required ? NEBULA_LOG_ERROR : NEBULA_LOG_WARN, line);
}

void Engine::emit_availability() {
  std::string json = "{\"modules\":[";
  bool first = true;
  for (const ModuleEntry& entry : modules_) {
    if (!first) json += ",";
    first = false;
    json += "{\"name\":" + json_quote(entry.name);
    json += ",\"version\":" + json_quote(entry.version);
    json += ",\"required\":";
    json += entry.required ? "true" : "false";
    json += ",\"loaded\":";
    json += entry.loaded ? "true" : "false";
    if (!entry.problem.empty()) json += ",\"problem\":" + json_quote(entry.problem);
    json += "}";
  }
  json += "]}";
  emit("nebula:modules", json);
}

// ---------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------
bool Engine::available(std::string_view module) const {
  std::lock_guard<std::mutex> lock(module_mutex_);
  for (const Loaded& loaded : loaded_) {
    if (std::string_view(loaded.entry->name) == module) return true;
  }
  return false;
}

void* Engine::query(std::string_view module, std::string_view iface, uint32_t version) const {
  std::lock_guard<std::mutex> lock(module_mutex_);
  for (const Loaded& loaded : loaded_) {
    if (!equal_fold(loaded.entry->name, module)) continue;
    if (!iface.empty() && !equal_fold(loaded.entry->iface, iface)) continue;
    if (version != 0 && loaded.api->version < version) return nullptr;
    return loaded.api;
  }
  return nullptr;
}

bool Engine::run_module(std::string_view module, std::string_view command, std::string_view args,
                        std::string& answer, std::string& error) {
  NebulaModule* api = nullptr;
  void* instance = nullptr;
  {
    std::lock_guard<std::mutex> lock(module_mutex_);
    for (const Loaded& loaded : loaded_) {
      if (equal_fold(loaded.entry->name, module)) {
        api = loaded.api;
        instance = loaded.instance;
        break;
      }
    }
  }
  if (api == nullptr || api->run == nullptr) {
    error = "the module " + std::string(module) + " is not loaded";
    return false;
  }
  Sink sink;
  const int32_t status =
      api->run(instance, nebula::ref(command), nebula::ref(args), &Sink::callback, &sink);
  answer = sink.take();
  if (status != NEBULA_OK) {
    error = answer.empty() ? "the module refused the command" : answer;
    return false;
  }
  return true;
}

std::string Engine::availability_json() const {
  std::string json = "{\"modules\":[";
  bool first = true;
  for (const ModuleEntry& entry : modules_) {
    if (!first) json += ",";
    first = false;
    json += "{\"name\":" + json_quote(entry.name) + ",\"loaded\":";
    json += entry.loaded ? "true" : "false";
    json += ",\"required\":";
    json += entry.required ? "true" : "false";
    json += "}";
  }
  json += "],\"problems\":[";
  first = true;
  for (const ComponentProblem& problem : problems_) {
    if (!first) json += ",";
    first = false;
    json += "{\"component\":" + json_quote(problem.component) + ",\"message\":" +
            json_quote(problem.message) + ",\"required\":";
    json += problem.required ? "true" : "false";
    json += "}";
  }
  json += "]}";
  return json;
}

void Engine::stop() {
  {
    std::lock_guard<std::mutex> lock(module_mutex_);
    for (auto it = loaded_.rbegin(); it != loaded_.rend(); ++it) {
      if (it->instance != nullptr) {
        // The module's own object is destroyed while its image is loaded, and
        // only then is the image released: a destructor called after dlclose
        // would run code that is no longer in the process.
        if (it->destroy != nullptr) it->destroy(it->instance);
        if (it->handle != nullptr) ModuleLoader::destroy_handle(it->handle, it->instance);
        it->instance = nullptr;
        it->handle = nullptr;
      }
    }
    loaded_.clear();
  }
  {
    std::lock_guard<std::mutex> lock(task_mutex_);
    stopping_ = true;
    for (auto& task : task_queue_) task->cancelled = true;
    task_queue_.clear();
    task_handles_.clear();
  }
  task_wake_.notify_all();
  for (std::thread& worker : workers_) {
    if (worker.joinable()) worker.join();
  }
  workers_.clear();
  {
    std::lock_guard<std::mutex> lock(event_mutex_);
    subscriptions_.clear();
    by_name_.clear();
  }
  close_log();
}

// ---------------------------------------------------------------------------
// Host callbacks
// ---------------------------------------------------------------------------
void NEBULA_CALL Engine::host_log(void* impl, int32_t level, NebulaStr text) {
  static_cast<Engine*>(impl)->log(level, view(text));
}
void NEBULA_CALL Engine::host_emit(void* impl, NebulaStr name, NebulaStr json) {
  static_cast<Engine*>(impl)->emit(view(name), view(json));
}
void* NEBULA_CALL Engine::host_subscribe(void* impl, NebulaStr name, NebulaEventFn fn, void* user) {
  if (fn == nullptr) return nullptr;
  return static_cast<Engine*>(impl)->subscribe(view(name), fn, user);
}
void NEBULA_CALL Engine::host_unsubscribe(void* impl, void* subscription) {
  static_cast<Engine*>(impl)->unsubscribe(subscription);
}
void* NEBULA_CALL Engine::host_post(void* impl, NebulaStr name, NebulaTaskFn fn, void* user) {
  return static_cast<Engine*>(impl)->post_task(view(name), fn, user);
}
void NEBULA_CALL Engine::host_cancel(void* impl, void* task) {
  static_cast<Engine*>(impl)->cancel_task(task);
}
int32_t NEBULA_CALL Engine::host_cancelled(void* impl, void* task) {
  return static_cast<Engine*>(impl)->task_cancelled(task) ? 1 : 0;
}
void* NEBULA_CALL Engine::host_query(void* impl, NebulaStr module, NebulaStr iface, uint32_t version) {
  return static_cast<Engine*>(impl)->query(view(module), view(iface), version);
}
NebulaStr NEBULA_CALL Engine::host_path(void* impl, NebulaStr which) {
  auto* self = static_cast<Engine*>(impl);
  const std::string key = lower(view(which));
  if (key == "install") return nebula::ref(self->install_dir_);
  if (key == "data") return nebula::ref(self->data_dir_);
  if (key == "logs") return nebula::ref(self->log_dir_);
  if (key == "cache") return nebula::ref(self->cache_dir_);
  if (key == "config") return nebula::ref(self->config_dir_);
  return NebulaStr{};
}
int32_t NEBULA_CALL Engine::host_setting(void* impl, NebulaStr key, NebulaSink out, void* user) {
  std::string value;
  if (!static_cast<Engine*>(impl)->setting(view(key), value)) return NEBULA_E_NOT_FOUND;
  if (out != nullptr && !value.empty()) out(user, value.data(), static_cast<uint32_t>(value.size()));
  return NEBULA_OK;
}
int32_t NEBULA_CALL Engine::host_available(void* impl, NebulaStr module) {
  return static_cast<Engine*>(impl)->available(view(module)) ? 1 : 0;
}

// One module calling another. The pointer is taken under the lock and used
// outside it, so a module that calls back into the host cannot deadlock the
// loader, and a module that is not loaded is a plain "not found".
int32_t NEBULA_CALL Engine::host_call(void* impl, NebulaStr module, NebulaStr command,
                                      NebulaStr args, NebulaSink out, void* user) {
  auto* self = static_cast<Engine*>(impl);
  if (self == nullptr || out == nullptr) return NEBULA_E_ARGUMENT;
  NebulaModule* api = nullptr;
  void* instance = nullptr;
  {
    std::lock_guard<std::mutex> lock(self->module_mutex_);
    const std::string_view name = view(module);
    for (const Loaded& loaded : self->loaded_) {
      if (loaded.entry == nullptr || loaded.api == nullptr || loaded.instance == nullptr) continue;
      if (std::string_view(loaded.entry->name) != name) continue;
      api = loaded.api;
      instance = loaded.instance;
      break;
    }
  }
  if (api == nullptr || api->run == nullptr) return NEBULA_E_NOT_FOUND;
  return api->run(instance, command, args, out, user);
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
void* Engine::subscribe(std::string_view name, NebulaEventFn fn, void* user) {
  if (fn == nullptr) return nullptr;
  auto subscription = std::make_unique<Subscription>();
  subscription->fn = fn;
  subscription->user = user;
  subscription->name = std::string(name);
  Subscription* raw = subscription.get();
  std::lock_guard<std::mutex> lock(event_mutex_);
  by_name_[subscription->name].push_back(raw);
  subscriptions_.push_back(std::move(subscription));
  return raw;
}

void Engine::unsubscribe(void* handle) {
  if (handle == nullptr) return;
  std::lock_guard<std::mutex> lock(event_mutex_);
  auto* target = static_cast<Subscription*>(handle);
  auto& list = by_name_[target->name];
  list.erase(std::remove(list.begin(), list.end(), target), list.end());
  for (auto it = subscriptions_.begin(); it != subscriptions_.end(); ++it) {
    if (it->get() == target) {
      subscriptions_.erase(it);
      break;
    }
  }
}

void Engine::emit(std::string_view name, std::string_view json) {
  std::vector<std::pair<NebulaEventFn, void*>> targets;
  {
    std::lock_guard<std::mutex> lock(event_mutex_);
    const auto found = by_name_.find(std::string(name));
    if (found == by_name_.end()) return;
    targets.reserve(found->second.size());
    for (Subscription* subscription : found->second) {
      targets.emplace_back(subscription->fn, subscription->user);
    }
  }
  const NebulaStr event_name = nebula::ref(name);
  const NebulaStr payload = nebula::ref(json);
  for (const auto& target : targets) {
    target.first(target.second, event_name, payload);
  }
}

// ---------------------------------------------------------------------------
// Tasks
// ---------------------------------------------------------------------------
void* Engine::post_task(std::string_view name, NebulaTaskFn fn, void* user) {
  if (fn == nullptr) return nullptr;
  auto task = std::make_shared<Task>();
  task->fn = fn;
  task->user = user;
  void* handle = nullptr;
  {
    std::lock_guard<std::mutex> lock(task_mutex_);
    if (stopping_) return nullptr;
    // Retire the handles of tasks that finished long ago before adding one, so
    // a session that posts many short tasks does not grow a map forever.
    reap_tasks_locked(std::chrono::steady_clock::now());
    task_queue_.push_back(task);
    handle = task.get();
    task_handles_[handle] = task;
    if (workers_.empty()) {
      const unsigned hardware = std::thread::hardware_concurrency();
      const unsigned count = hardware == 0 ? 2u : (hardware > 4 ? 4u : hardware);
      for (unsigned i = 0; i < count; ++i) workers_.emplace_back([this] { worker_loop(); });
    }
  }
  task_wake_.notify_one();
  log(NEBULA_LOG_DEBUG, "task queued: " + std::string(name));
  // The handle stays valid while the task runs and for a grace period after it
  // finishes; the engine retires it then, and a module that asks about a
  // retired handle is told the task is no longer cancellable.
  return handle;
}

void Engine::worker_loop() {
  for (;;) {
    std::shared_ptr<Task> task;
    {
      std::unique_lock<std::mutex> lock(task_mutex_);
      task_wake_.wait(lock, [this] { return stopping_ || !task_queue_.empty(); });
      if (stopping_ && task_queue_.empty()) return;
      task = task_queue_.front();
      task_queue_.pop_front();
    }
    if (task->cancelled) {
      std::lock_guard<std::mutex> lock(task_mutex_);
      task->finished = true;
      task->finished_at = std::chrono::steady_clock::now();
      continue;
    }
    try {
      task->fn(task->user);
    } catch (...) {
      log(NEBULA_LOG_ERROR, "a background task threw an exception");
    }
    std::lock_guard<std::mutex> lock(task_mutex_);
    task->finished = true;
    task->finished_at = std::chrono::steady_clock::now();
    reap_tasks_locked(task->finished_at);
  }
}

void Engine::cancel_task(void* handle) {
  if (handle == nullptr) return;
  std::lock_guard<std::mutex> lock(task_mutex_);
  const auto found = task_handles_.find(handle);
  if (found != task_handles_.end() && found->second != nullptr) {
    found->second->cancelled = true;
  }
}

bool Engine::task_cancelled(void* handle) {
  if (handle == nullptr) return true;
  std::lock_guard<std::mutex> lock(task_mutex_);
  const auto found = task_handles_.find(handle);
  // A handle the engine no longer holds is a task that has finished and been
  // retired: there is nothing left to cancel, which is the honest answer.
  if (found == task_handles_.end() || found->second == nullptr) return true;
  return found->second->cancelled;
}

void Engine::reap_tasks_locked(std::chrono::steady_clock::time_point now) {
  for (auto it = task_handles_.begin(); it != task_handles_.end();) {
    const std::shared_ptr<Task>& task = it->second;
    if (task != nullptr && task->finished &&
        now - task->finished_at > std::chrono::minutes(5)) {
      it = task_handles_.erase(it);
    } else {
      ++it;
    }
  }
}

}  // namespace nebula
