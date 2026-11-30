// Nebula.Storage: everything the launcher keeps on disk, and the one place that
// knows where it keeps it.
//
// The module is deliberately narrow. It does not decide what a record means: it
// reads and writes the documents another module owns, atomically, inside the
// folders the launcher owns. A path that leaves those folders is refused here,
// not by its caller.
//
// The commands, all JSON in and JSON out through the module ABI:
//
//   selftest                          a real file, written, replaced, read back
//   info                              the folders this launcher owns
//   path        {which}               one of them, resolved
//   read        {path}                a text file
//   write       {path,data}           atomic: a .tmp renamed onto the file
//   remove      {path}                a file or an empty folder
//   exists      {path}
//   stat        {path}
//   list        {dir}
//   mkdir       {path}
//   move        {from,to}
//   settings.load                     <data>/launcher.json, or {}
//   settings.patch {json}             the same document, merged and rewritten
//   settings.get {key}
//   servers.load                      <data>/servers.json
//   servers.save {json}
//   record.load {name}                client: <gamedir>/.nebula/client.json
//                                     install: <install>/.nebula/install.json
//   record.save {name,json}
//   record.remove {name}
//   cache.clear
//   vault.save / vault.load / vault.remove
//                                     forwarded to Nebula.Security, which holds
//                                     the DPAPI key this module does not have
#include "abi.hpp"
#include "text.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace {

using nebula::JsonValue;

// A file larger than this is not a record, a settings document or a server list;
// it is something this module would hold in memory for no reason.
constexpr size_t kMaxDocumentBytes = 8u * 1024u * 1024u;
// A folder listing is a folder a player picked, not a disk scan.
constexpr size_t kMaxListEntries = 4096;

// ---------------------------------------------------------------------------
// The folders
// ---------------------------------------------------------------------------
struct Roots {
  std::string install;
  std::string data;
  std::string config;
  std::string cache;
  std::string logs;
  std::string game;
};

#ifndef _WIN32
std::string env_or_empty(const char* name) {
  const char* value = std::getenv(name);
  return value == nullptr ? std::string() : std::string(value);
}
#endif

#ifdef _WIN32
std::wstring env_wide(const wchar_t* name) {
  std::wstring buffer(MAX_PATH, L'\0');
  for (;;) {
    const DWORD length =
        GetEnvironmentVariableW(name, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0) return {};
    if (length < buffer.size()) {
      buffer.resize(length);
      return buffer;
    }
    buffer.resize(static_cast<size_t>(length) + 1);
  }
}
#endif

// %APPDATA%\.nebula, exactly the folder the Go launcher used: the player's
// worlds, screenshots and the client record live there, so it is never the
// install folder, which the installer owns and replaces.
std::string default_game_dir() {
#ifdef _WIN32
  const std::wstring roaming = env_wide(L"APPDATA");
  if (!roaming.empty()) return nebula::path_join(nebula::utf8_path(roaming), ".nebula");
  return nebula::path_join(nebula::utf8_path(env_wide(L"USERPROFILE")), ".nebula");
#else
  const std::string config = env_or_empty("XDG_CONFIG_HOME");
  if (!config.empty()) return nebula::path_join(config, ".nebula");
  return nebula::path_join(env_or_empty("HOME"), ".nebula");
#endif
}

Roots roots_of(const nebula::Host& host) {
  Roots roots;
  roots.install = host.path("install");
  roots.data = host.path("data");
  roots.config = host.path("config");
  roots.cache = host.path("cache");
  roots.logs = host.path("logs");
  return roots;
}

// True when `path` is inside one of the folders this launcher owns. Everything
// below refuses a path that is not: an archive entry, a settings document and a
// record all come from outside, and none of them may name a folder of its own.
bool inside(const Roots& roots, const std::string& path) {
  if (path.empty()) return false;
  return nebula::path_is_inside(roots.install, path) ||
         nebula::path_is_inside(roots.data, path) ||
         nebula::path_is_inside(roots.config, path) ||
         nebula::path_is_inside(roots.cache, path) ||
         nebula::path_is_inside(roots.logs, path) ||
         nebula::path_is_inside(roots.game, path);
}

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------
bool read_text(const std::string& path, std::string& out, std::string& error) {
  std::error_code filesystem_error;
  const auto size = std::filesystem::file_size(nebula::fs_path(path), filesystem_error);
  if (filesystem_error) {
    error = "the file does not exist: " + path;
    return false;
  }
  if (size > kMaxDocumentBytes) {
    error = "the file is larger than " + std::to_string(kMaxDocumentBytes) + " bytes";
    return false;
  }
  std::ifstream stream(nebula::fs_path(path), std::ios::binary);
  if (!stream) {
    error = "the file cannot be opened: " + path;
    return false;
  }
  out.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
  if (stream.bad()) {
    error = "the file cannot be read: " + path;
    return false;
  }
  return true;
}

// Writes `data` to `path` through a temporary file in the same folder, so a
// power loss leaves either the old document or the new one and never half of
// either. On Windows the rename is MoveFileExW: std::filesystem::rename refuses
// to replace a file that already exists there.
bool write_atomic(const std::string& path, std::string_view data, std::string& error) {
  const std::string folder = nebula::parent_path(path);
  if (folder.empty()) {
    error = "the file needs a folder: " + path;
    return false;
  }
  std::error_code filesystem_error;
  std::filesystem::create_directories(nebula::fs_path(folder), filesystem_error);
  if (filesystem_error) {
    error = "the folder cannot be created: " + filesystem_error.message();
    return false;
  }
  const std::string temporary = path + ".tmp";
  {
    std::ofstream stream(nebula::fs_path(temporary), std::ios::binary | std::ios::trunc);
    if (!stream) {
      error = "the file cannot be written: " + path;
      return false;
    }
    if (!data.empty()) stream.write(data.data(), static_cast<std::streamsize>(data.size()));
    stream.flush();
    if (!stream) {
      error = "the file was not written: " + path;
      return false;
    }
  }
#ifdef _WIN32
  const std::filesystem::path from = nebula::fs_path(temporary);
  const std::filesystem::path to = nebula::fs_path(path);
  if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    std::filesystem::remove(nebula::fs_path(temporary), filesystem_error);
    error = "the file could not be put in place: " + path;
    return false;
  }
#else
  std::filesystem::rename(nebula::fs_path(temporary), nebula::fs_path(path), filesystem_error);
  if (filesystem_error) {
    std::filesystem::remove(nebula::fs_path(temporary), filesystem_error);
    error = "the file could not be put in place: " + path;
    return false;
  }
#endif
  return true;
}

// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------
// A compact writer, used only for the settings document this module merges. The
// documents every other module owns are written and read as text.
std::string json_text(const JsonValue& value) {
  switch (value.kind) {
    case JsonValue::Kind::Null:
      return "null";
    case JsonValue::Kind::Bool:
      return value.boolean ? "true" : "false";
    case JsonValue::Kind::Number: {
      char buffer[40];
      std::snprintf(buffer, sizeof(buffer), "%.17g", value.number);
      return buffer;
    }
    case JsonValue::Kind::String:
      return nebula::json_quote(value.text);
    case JsonValue::Kind::Array: {
      std::string out = "[";
      for (size_t i = 0; i < value.array.size(); ++i) {
        if (i != 0) out += ",";
        out += json_text(value.array[i]);
      }
      out += "]";
      return out;
    }
    case JsonValue::Kind::Object: {
      std::string out = "{";
      for (size_t i = 0; i < value.object.size(); ++i) {
        if (i != 0) out += ",";
        out += nebula::json_quote(value.object[i].first);
        out += ":";
        out += json_text(value.object[i].second);
      }
      out += "}";
      return out;
    }
  }
  return "null";
}

void merge_objects(JsonValue& base, const JsonValue& patch) {
  for (const auto& field : patch.object) {
    bool replaced = false;
    for (auto& existing : base.object) {
      if (existing.first != field.first) continue;
      existing.second = field.second;
      replaced = true;
      break;
    }
    if (!replaced) base.object.push_back(field);
  }
}

bool parse_object(const std::string& text, JsonValue& out, std::string& error) {
  std::string parse_error;
  const auto document = nebula::parse_json(text, &parse_error);
  if (!document || !document->is_object()) {
    error = "the document is not a JSON object: " + parse_error;
    return false;
  }
  out = *document;
  return true;
}

std::string settings_path(const Roots& roots) {
  return nebula::path_join(roots.data, "launcher.json");
}

std::string servers_path(const Roots& roots) {
  return nebula::path_join(roots.data, "servers.json");
}

// <gamedir>/.nebula/client.json and <install>/.nebula/install.json: the two
// records another module owns and this one only stores.
std::string record_path(const Roots& roots, const std::string& name) {
  if (name == "client") {
    return nebula::path_join(nebula::path_join(roots.game, ".nebula"), "client.json");
  }
  if (name == "install") {
    return nebula::path_join(nebula::path_join(roots.install, ".nebula"), "install.json");
  }
  return {};
}

// The game folder is the one root that is named by a settings document, so it is
// resolved after the others, from launcher.json, exactly as the Go launcher did.
std::string game_dir(const Roots& roots) {
  const std::string path = settings_path(roots);
  std::string text;
  std::string error;
  if (!read_text(path, text, error)) return default_game_dir();
  JsonValue document;
  if (!parse_object(text, document, error)) return default_game_dir();
  const std::string chosen = document.string_or("gameDir");
  if (chosen.empty()) return default_game_dir();
  return chosen;
}

class Storage final : public nebula::Module {
 public:
  using Module::Module;

  static const NebulaModuleInfo& info() {
    static const NebulaModuleInfo value = {
        sizeof(NebulaModuleInfo), NEBULA_ABI_VERSION, NEBULA_LIT("Nebula.Storage"),
        NEBULA_LIT("1.0.0"), NEBULA_LIT("1.0.0"), 0, nullptr, 0, NEBULA_LIT("Nebula.Storage")};
    return value;
  }

  int32_t handle(const std::string& command, const std::string& args, std::string& out,
                 std::string& error) override {
    if (command == "selftest") return selftest(all_roots(), out, error);
    // The vault belongs to Nebula.Security: DPAPI is a Windows facility and the
    // key that opens an entry must never exist in two modules.
    if (command == "vault.save" || command == "vault.load" || command == "vault.remove") {
      return forward(command, args, out, error);
    }
    std::string parse_error;
    const auto document = nebula::parse_json(args, &parse_error);
    if (!document || !document->is_object()) {
      error = "the arguments are not a JSON object: " + parse_error;
      return NEBULA_E_ARGUMENT;
    }
    const Roots roots = all_roots();
    if (roots.data.empty()) {
      error = "the host did not name the data folder";
      return NEBULA_E_STATE;
    }
    if (command == "info") return describe(roots, out);
    if (command == "path") return resolve_path(roots, *document, out, error);
    if (command == "read") return read_command(roots, *document, out, error);
    if (command == "write") return write_command(roots, *document, out, error);
    if (command == "remove") return remove_command(roots, *document, out, error);
    if (command == "exists") return exists_command(roots, *document, out, error);
    if (command == "stat") return stat_command(roots, *document, out, error);
    if (command == "list") return list_command(roots, *document, out, error);
    if (command == "mkdir") return mkdir_command(roots, *document, out, error);
    if (command == "move") return move_command(roots, *document, out, error);
    if (command == "settings.load") return settings_load(roots, out, error);
    if (command == "settings.patch") return settings_patch(roots, *document, out, error);
    if (command == "settings.get") return settings_get(roots, *document, out, error);
    if (command == "servers.load") return servers_load(roots, out, error);
    if (command == "servers.save") return servers_save(roots, *document, out, error);
    if (command == "record.load") return record_load(roots, *document, out, error);
    if (command == "record.save") return record_save(roots, *document, out, error);
    if (command == "record.remove") return record_remove(roots, *document, out, error);
    if (command == "cache.clear") return cache_clear(roots, out, error);
    error = "unknown command " + command;
    return NEBULA_E_NOT_FOUND;
  }

 private:
  Roots all_roots() const {
    Roots roots = roots_of(host());
    roots.game = game_dir(roots);
    return roots;
  }

  static int32_t describe(const Roots& roots, std::string& out) {
    out = "{\"install\":" + nebula::json_quote(roots.install) +
          ",\"data\":" + nebula::json_quote(roots.data) +
          ",\"config\":" + nebula::json_quote(roots.config) +
          ",\"cache\":" + nebula::json_quote(roots.cache) +
          ",\"logs\":" + nebula::json_quote(roots.logs) +
          ",\"game\":" + nebula::json_quote(roots.game) +
          ",\"settings\":" + nebula::json_quote(settings_path(roots)) +
          ",\"servers\":" + nebula::json_quote(servers_path(roots)) + "}";
    return NEBULA_OK;
  }

  static int32_t resolve_path(const Roots& roots, const JsonValue& args, std::string& out,
                              std::string& error) {
    const std::string which = nebula::lower(args.string_or("which"));
    std::string path;
    if (which == "install") path = roots.install;
    else if (which == "data") path = roots.data;
    else if (which == "config") path = roots.config;
    else if (which == "cache") path = roots.cache;
    else if (which == "logs") path = roots.logs;
    else if (which == "game") path = roots.game;
    else if (which == "settings") path = settings_path(roots);
    else if (which == "servers") path = servers_path(roots);
    else {
      error = "unknown folder " + which;
      return NEBULA_E_ARGUMENT;
    }
    if (path.empty()) {
      error = "the host did not name the " + which + " folder";
      return NEBULA_E_STATE;
    }
    out = "{\"path\":" + nebula::json_quote(path) + "}";
    return NEBULA_OK;
  }

  static int32_t read_command(const Roots& roots, const JsonValue& args, std::string& out,
                              std::string& error) {
    const std::string path = args.string_or("path");
    if (!inside(roots, path)) {
      error = "the path is outside every folder this launcher owns: " + path;
      return NEBULA_E_ARGUMENT;
    }
    std::string text;
    if (!read_text(path, text, error)) return NEBULA_E_IO;
    out = "{\"path\":" + nebula::json_quote(path) +
          ",\"bytes\":" + std::to_string(text.size()) + ",\"data\":" + nebula::json_quote(text) +
          "}";
    return NEBULA_OK;
  }

  static int32_t write_command(const Roots& roots, const JsonValue& args, std::string& out,
                               std::string& error) {
    const std::string path = args.string_or("path");
    if (!inside(roots, path)) {
      error = "the path is outside every folder this launcher owns: " + path;
      return NEBULA_E_ARGUMENT;
    }
    const std::string data = args.string_or("data");
    if (!write_atomic(path, data, error)) return NEBULA_E_IO;
    out = "{\"path\":" + nebula::json_quote(path) + ",\"bytes\":" + std::to_string(data.size()) +
          "}";
    return NEBULA_OK;
  }

  static int32_t remove_command(const Roots& roots, const JsonValue& args, std::string& out,
                                std::string& error) {
    const std::string path = args.string_or("path");
    if (!inside(roots, path)) {
      error = "the path is outside every folder this launcher owns: " + path;
      return NEBULA_E_ARGUMENT;
    }
    std::error_code filesystem_error;
    const bool removed = std::filesystem::remove(nebula::fs_path(path), filesystem_error);
    if (filesystem_error) {
      error = "the file cannot be removed: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
    out = std::string("{\"removed\":") + (removed ? "true" : "false") + "}";
    return NEBULA_OK;
  }

  static int32_t exists_command(const Roots& roots, const JsonValue& args, std::string& out,
                                std::string& error) {
    const std::string path = args.string_or("path");
    if (!inside(roots, path)) {
      error = "the path is outside every folder this launcher owns: " + path;
      return NEBULA_E_ARGUMENT;
    }
    std::error_code filesystem_error;
    const bool exists = std::filesystem::exists(nebula::fs_path(path), filesystem_error);
    const bool directory = std::filesystem::is_directory(nebula::fs_path(path), filesystem_error);
    out = std::string("{\"exists\":") + (exists ? "true" : "false") +
          ",\"dir\":" + (directory ? "true" : "false") + "}";
    return NEBULA_OK;
  }

  static int32_t stat_command(const Roots& roots, const JsonValue& args, std::string& out,
                              std::string& error) {
    const std::string path = args.string_or("path");
    if (!inside(roots, path)) {
      error = "the path is outside every folder this launcher owns: " + path;
      return NEBULA_E_ARGUMENT;
    }
    std::error_code filesystem_error;
    if (!std::filesystem::exists(nebula::fs_path(path), filesystem_error)) {
      out = "{\"exists\":false,\"bytes\":0,\"dir\":false}";
      return NEBULA_OK;
    }
    const bool directory = std::filesystem::is_directory(nebula::fs_path(path), filesystem_error);
    const auto bytes = directory ? 0 : std::filesystem::file_size(nebula::fs_path(path),
                                                                 filesystem_error);
    out = std::string("{\"exists\":true,\"bytes\":") +
          std::to_string(filesystem_error ? 0 : bytes) +
          ",\"dir\":" + (directory ? "true" : "false") + "}";
    return NEBULA_OK;
  }

  static int32_t list_command(const Roots& roots, const JsonValue& args, std::string& out,
                              std::string& error) {
    const std::string dir = args.string_or("dir");
    if (!inside(roots, dir)) {
      error = "the folder is outside every folder this launcher owns: " + dir;
      return NEBULA_E_ARGUMENT;
    }
    std::error_code filesystem_error;
    if (!std::filesystem::is_directory(nebula::fs_path(dir), filesystem_error)) {
      error = "the folder does not exist: " + dir;
      return NEBULA_E_NOT_FOUND;
    }
    std::string entries;
    size_t count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(nebula::fs_path(dir),
                                                                filesystem_error)) {
      if (filesystem_error) {
        error = "the folder cannot be read: " + filesystem_error.message();
        return NEBULA_E_IO;
      }
      if (count >= kMaxListEntries) break;
      std::error_code entry_error;
      const bool directory = entry.is_directory(entry_error);
      entry_error.clear();
      const auto bytes = directory ? 0 : entry.file_size(entry_error);
      if (!entries.empty()) entries += ",";
      entries += "{\"name\":" + nebula::json_quote(nebula::utf8_path(entry.path().filename())) +
                 ",\"dir\":" + (directory ? "true" : "false") +
                 ",\"bytes\":" + std::to_string(entry_error ? 0 : bytes) + "}";
      filesystem_error.clear();
      ++count;
    }
    if (filesystem_error) {
      error = "the folder cannot be read: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
    out = "{\"dir\":" + nebula::json_quote(dir) + ",\"entries\":[" + entries + "]}";
    return NEBULA_OK;
  }

  static int32_t mkdir_command(const Roots& roots, const JsonValue& args, std::string& out,
                               std::string& error) {
    const std::string path = args.string_or("path");
    if (!inside(roots, path)) {
      error = "the path is outside every folder this launcher owns: " + path;
      return NEBULA_E_ARGUMENT;
    }
    std::error_code filesystem_error;
    std::filesystem::create_directories(nebula::fs_path(path), filesystem_error);
    if (filesystem_error) {
      error = "the folder cannot be created: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
    out = "{\"path\":" + nebula::json_quote(path) + "}";
    return NEBULA_OK;
  }

  static int32_t move_command(const Roots& roots, const JsonValue& args, std::string& out,
                              std::string& error) {
    const std::string from = args.string_or("from");
    const std::string to = args.string_or("to");
    if (!inside(roots, from) || !inside(roots, to)) {
      error = "both paths must be inside a folder this launcher owns";
      return NEBULA_E_ARGUMENT;
    }
    std::error_code filesystem_error;
    std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(to)), filesystem_error);
    if (filesystem_error) {
      error = "the folder cannot be created: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
#ifdef _WIN32
    const std::filesystem::path source = nebula::fs_path(from);
    const std::filesystem::path target = nebula::fs_path(to);
    if (!MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
      error = "the file cannot be moved to " + to;
      return NEBULA_E_IO;
    }
#else
    std::filesystem::rename(nebula::fs_path(from), nebula::fs_path(to), filesystem_error);
    if (filesystem_error) {
      error = "the file cannot be moved: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
#endif
    out = "{\"path\":" + nebula::json_quote(to) + "}";
    return NEBULA_OK;
  }

  // --- settings ------------------------------------------------------------
  static int32_t settings_load(const Roots& roots, std::string& out, std::string& error) {
    const std::string path = settings_path(roots);
    std::string text;
    std::string read_error;
    if (!read_text(path, text, read_error)) {
      // A launcher that has never been started has no settings document; that is
      // the shipped state, not a failure.
      out = "{\"present\":false,\"data\":\"{}\",\"path\":" + nebula::json_quote(path) + "}";
      return NEBULA_OK;
    }
    out = "{\"present\":true,\"path\":" + nebula::json_quote(path) +
          ",\"data\":" + nebula::json_quote(text) + "}";
    return NEBULA_OK;
  }

  int32_t settings_patch(const Roots& roots, const JsonValue& args, std::string& out,
                         std::string& error) const {
    const JsonValue* patch = args.get("json");
    JsonValue incoming;
    if (patch != nullptr) {
      if (!patch->is_object()) {
        error = "settings.patch needs `json` as an object";
        return NEBULA_E_ARGUMENT;
      }
      incoming = *patch;
    } else {
      if (!parse_object(args.string_or("json"), incoming, error)) return NEBULA_E_ARGUMENT;
    }
    JsonValue document;
    document.kind = JsonValue::Kind::Object;
    const std::string path = settings_path(roots);
    std::string text;
    std::string read_error;
    if (read_text(path, text, read_error)) {
      // A damaged settings document is replaced rather than appended to: merging
      // into something unreadable would keep the damage forever.
      JsonValue existing;
      std::string parse_error;
      if (parse_object(text, existing, parse_error)) {
        document = existing;
      } else {
        host().warn("launcher.json is not readable; it is rewritten from the patch");
      }
    }
    merge_objects(document, incoming);
    const std::string merged = json_text(document);
    if (!write_atomic(path, merged, error)) return NEBULA_E_IO;
    out = "{\"path\":" + nebula::json_quote(path) +
          ",\"bytes\":" + std::to_string(merged.size()) + ",\"data\":" +
          nebula::json_quote(merged) + "}";
    return NEBULA_OK;
  }

  static int32_t settings_get(const Roots& roots, const JsonValue& args, std::string& out,
                              std::string& error) {
    const std::string key = args.string_or("key");
    if (key.empty()) {
      error = "settings.get needs a key";
      return NEBULA_E_ARGUMENT;
    }
    const std::string path = settings_path(roots);
    std::string text;
    std::string read_error;
    if (!read_text(path, text, read_error)) {
      out = "{\"found\":false}";
      return NEBULA_OK;
    }
    JsonValue document;
    if (!parse_object(text, document, error)) return NEBULA_E_INTEGRITY;
    const JsonValue* value = document.get(key);
    if (value == nullptr) {
      out = "{\"found\":false}";
      return NEBULA_OK;
    }
    out = "{\"found\":true,\"value\":" + json_text(*value) + "}";
    return NEBULA_OK;
  }

  // --- servers -------------------------------------------------------------
  static int32_t servers_load(const Roots& roots, std::string& out, std::string& error) {
    const std::string path = servers_path(roots);
    std::string text;
    std::string read_error;
    if (!read_text(path, text, read_error)) {
      out = "{\"present\":false,\"data\":\"\",\"path\":" + nebula::json_quote(path) + "}";
      return NEBULA_OK;
    }
    out = "{\"present\":true,\"path\":" + nebula::json_quote(path) +
          ",\"data\":" + nebula::json_quote(text) + "}";
    return NEBULA_OK;
  }

  static int32_t servers_save(const Roots& roots, const JsonValue& args, std::string& out,
                              std::string& error) {
    JsonValue document;
    const JsonValue* inline_document = args.get("json");
    if (inline_document != nullptr) {
      if (!inline_document->is_object()) {
        error = "servers.save needs `json` as an object";
        return NEBULA_E_ARGUMENT;
      }
      document = *inline_document;
    } else if (!parse_object(args.string_or("json"), document, error)) {
      return NEBULA_E_ARGUMENT;
    }
    const std::string path = servers_path(roots);
    const std::string text = json_text(document);
    if (!write_atomic(path, text, error)) return NEBULA_E_IO;
    out = "{\"path\":" + nebula::json_quote(path) + ",\"bytes\":" + std::to_string(text.size()) +
          "}";
    return NEBULA_OK;
  }

  // --- records -------------------------------------------------------------
  static int32_t record_load(const Roots& roots, const JsonValue& args, std::string& out,
                             std::string& error) {
    const std::string name = args.string_or("name");
    const std::string path = record_path(roots, name);
    if (path.empty()) {
      error = "the record is `client` or `install`, not " + name;
      return NEBULA_E_ARGUMENT;
    }
    std::string text;
    std::string read_error;
    if (!read_text(path, text, read_error)) {
      // "not installed" is an answer, not an error: the folder simply has no
      // record yet, which is what the launcher shows on a fresh machine.
      out = "{\"present\":false,\"path\":" + nebula::json_quote(path) + "}";
      return NEBULA_OK;
    }
    out = "{\"present\":true,\"path\":" + nebula::json_quote(path) +
          ",\"data\":" + nebula::json_quote(text) + "}";
    return NEBULA_OK;
  }

  static int32_t record_save(const Roots& roots, const JsonValue& args, std::string& out,
                             std::string& error) {
    const std::string name = args.string_or("name");
    const std::string path = record_path(roots, name);
    if (path.empty()) {
      error = "the record is `client` or `install`, not " + name;
      return NEBULA_E_ARGUMENT;
    }
    JsonValue document;
    const JsonValue* inline_document = args.get("json");
    if (inline_document != nullptr) {
      if (!inline_document->is_object()) {
        error = "a record is a JSON object";
        return NEBULA_E_ARGUMENT;
      }
      document = *inline_document;
    } else if (!parse_object(args.string_or("json"), document, error)) {
      return NEBULA_E_ARGUMENT;
    }
    // A record without a version is corrupt by definition: the installer's own
    // reader refuses it, and so does this one, before it is written.
    if (nebula::trim(document.string_or("version")).empty()) {
      error = "a record needs a version";
      return NEBULA_E_ARGUMENT;
    }
    const std::string text = json_text(document);
    if (!write_atomic(path, text, error)) return NEBULA_E_IO;
    out = "{\"path\":" + nebula::json_quote(path) + ",\"bytes\":" + std::to_string(text.size()) +
          "}";
    return NEBULA_OK;
  }

  static int32_t record_remove(const Roots& roots, const JsonValue& args, std::string& out,
                               std::string& error) {
    const std::string name = args.string_or("name");
    const std::string path = record_path(roots, name);
    if (path.empty()) {
      error = "the record is `client` or `install`, not " + name;
      return NEBULA_E_ARGUMENT;
    }
    std::error_code filesystem_error;
    const bool removed = std::filesystem::remove(nebula::fs_path(path), filesystem_error);
    if (filesystem_error) {
      error = "the record cannot be removed: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
    out = std::string("{\"removed\":") + (removed ? "true" : "false") + "}";
    return NEBULA_OK;
  }

  static int32_t cache_clear(const Roots& roots, std::string& out, std::string& error) {
    if (roots.cache.empty()) {
      error = "the host did not name the cache folder";
      return NEBULA_E_STATE;
    }
    std::error_code filesystem_error;
    std::filesystem::remove_all(nebula::fs_path(roots.cache), filesystem_error);
    if (filesystem_error) {
      error = "the cache cannot be cleared: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
    std::filesystem::create_directories(nebula::fs_path(roots.cache), filesystem_error);
    if (filesystem_error) {
      error = "the cache folder cannot be recreated: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
    out = "{\"cache\":" + nebula::json_quote(roots.cache) + "}";
    return NEBULA_OK;
  }

  // --- the vault, which is Nebula.Security's job ---------------------------
  int32_t forward(const std::string& command, const std::string& args, std::string& out,
                  std::string& error) const {
    if (!host().available("Nebula.Security")) {
      error = "the vault needs Nebula.Security, which is not loaded";
      return NEBULA_E_STATE;
    }
    std::string answer;
    const int32_t status = host().call("Nebula.Security", command, args, answer);
    if (status != NEBULA_OK) {
      error = "the vault refused the entry: " + answer;
      return status;
    }
    out = answer;
    return NEBULA_OK;
  }

  // --- selftest ------------------------------------------------------------
  static int32_t selftest(const Roots& roots, std::string& out, std::string& error) {
    if (roots.cache.empty()) {
      error = "the host did not name the cache folder";
      return NEBULA_E_STATE;
    }
    const std::string path = nebula::path_join(roots.cache, "storage-selftest.json");
    // A folder that names itself is refused by safe_join, and a path that has
    // climbed out of the cache with ".." is not inside it: both checks are on
    // the same rule the commands above use, so a regression there is caught by
    // the module's own selftest.
    const bool confined =
        inside(roots, path) && !nebula::safe_join(roots.cache, "../escape.txt").has_value() &&
        !nebula::path_is_inside(roots.cache, nebula::path_join(roots.cache, ".."));
    const std::string first = "{\"module\":\"Nebula.Storage\",\"round\":1}";
    const std::string second = "{\"module\":\"Nebula.Storage\",\"round\":2}";
    bool written = write_atomic(path, first, error);
    std::string text;
    bool round_trip = written && read_text(path, text, error) && text == first;
    // The second write replaces a file that already exists; that is the case a
    // rename has to get right, and the one a half-written settings document
    // would come from.
    bool replaced = round_trip && write_atomic(path, second, error);
    bool replaced_round_trip = replaced && read_text(path, text, error) && text == second;
    JsonValue merged;
    merged.kind = JsonValue::Kind::Object;
    JsonValue patch;
    patch.kind = JsonValue::Kind::Object;
    JsonValue memory;
    memory.kind = JsonValue::Kind::Number;
    memory.number = 4096;
    patch.object.emplace_back("memoryMB", std::move(memory));
    merge_objects(merged, patch);
    const bool json = json_text(merged) == "{\"memoryMB\":4096}";
    std::error_code filesystem_error;
    std::filesystem::remove(nebula::fs_path(path), filesystem_error);
    const std::string client = record_path(roots, "client");
    const std::string install = record_path(roots, "install");
    const bool records = nebula::ends_with(client, "client.json") &&
                         nebula::ends_with(install, "install.json") &&
                         !settings_path(roots).empty();
    if (!confined || !replaced_round_trip || !json || !records) {
      error = "the module failed its own vectors";
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"module\":\"Nebula.Storage\",\"abi\":" + std::to_string(NEBULA_ABI_VERSION) +
          ",\"paths\":true,\"atomic\":true,\"records\":true,\"settings\":true,\"cache\":" +
          nebula::json_quote(roots.cache) + "}";
    return NEBULA_OK;
  }
};

}  // namespace

NEBULA_EXPORTS(Storage)
