// Nebula.Minecraft: everything that knows what Minecraft, Stein Loader and Java
// are.
//
// It is a real DLL with a real job, and every answer here comes from something
// that was computed: a Maven coordinate turned into a path, an argument template
// that is actually expanded, a Java runtime that was actually started, and a
// version profile that Stein's official installer actually wrote.
//
// The commands, all JSON in and JSON out through the module ABI:
//
//   selftest                          the paths, the templates, the profile
//   java.find   {path}                the executable, its version and major, Java 25
//                                     (a runtime folder is searched down for bin/java.exe)
//   java.install {dir}                Stein's Windows x64 Java 25 runtime
//   library.path{name}                group:artifact:version -> libraries/...
//   arguments.expand {template,values} the game's own argument list
//   client.check {gameDir,version,sha256} the installed mod, hashed by Security
//   client.install {gameDir,url,sha256,version} the published .steinmod
//   mc.prepare  {gameDir}             the whole 1.8.9-SteinLoader installation
//   mc.cancel                         stop a preparation between two files
//   launch.command {...}              the command line the game is started with
//
// The preparation uses Stein's official installer (SteinLoader-Installer.jar)
// and the Java 25 runtime that release publishes. Nothing from Mojang is
// redistributed: the player's own 1.8.9.jar is patched on their machine.
//
// Nothing here starts the game: the command line is Core's to run, and the
// access token in it is never written to a log by this module.
#include "abi.hpp"
#include "hash.hpp"
#include "text.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace {

using nebula::JsonValue;

// The two values the launcher states in its settings, and the runtime Stein needs.
constexpr int kMinMemoryMB = 1024;
constexpr int kMaxMemoryMB = 8192;
constexpr int kMinWidth = 640;
constexpr int kMaxWidth = 3840;
constexpr int kMinHeight = 400;
constexpr int kMaxHeight = 2160;
constexpr size_t kMaxArguments = 400;
constexpr size_t kMaxJvmArgumentChars = 800;

const char kLaunchMainClass[] = "dev.xavier.stein.bridge.launch.Main";
// Stein GFX draws the Nebula interface over OpenGL, the primary graphics API.
// The launch carries the choice explicitly, so a saved Vulkan preference in
// the Stein video options cannot switch the game away from OpenGL.
const char kSteinGfxOpenGL[] = "-Dsteinbridge.gfx.api=opengl";

// Everything the install talks to. All of it is official, public and HTTPS.
const char kVersionManifestURL[] =
    "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json";
const char kLibrariesBase[] = "https://libraries.minecraft.net/";
const char kResourcesBase[] = "https://resources.download.minecraft.net/";
// Stein: the official installer and the Java 25 runtime its release publishes,
// pinned by the SHA-256 that release states (0.1.60, Bridge 0.1.40, Loader 0.2.6).
const char kSteinInstallerVersion[] = "0.1.60";
const char kSteinBridgeVersion[] = "0.1.40";
const char kSteinLoaderVersion[] = "0.2.6";
const char kSteinInstallerSha256[] =
    "f522e6c55351f557f3785611c6e5f36fa15b31cb0d6fb5edbd3c492de3f6e902";
const char kSteinRuntimeSha256[] =
    "c12c762a7f96ee35300f1b48187cc73ce4197e5c4ffa7b6c9d84f8dfed095f74";
const char kSteinInstallerURL[] =
    "https://github.com/stein-project/installer/releases/download/v0.1.60/"
    "SteinLoader-Installer.jar";
const char kSteinRuntimeURL[] =
    "https://github.com/stein-project/installer/releases/download/v0.1.60/"
    "runtime-windows.zip";
const char kGameVersion[] = "1.8.9";
const char kSteinProfile[] = "1.8.9-SteinLoader";
const char kSteinProfileName[] = "Stein Loader 1.8.9";
const char kSteinInstallManifest[] = "stein-loader-install.json";
const char kSteinRuntimeMark[] = "stein-runtime.txt";
const char kClientModFile[] = "NebulaClient.steinmod";
const char kClientRuntimeFile[] = "NebulaClient.jar";
// Nebula Client is a built-in component of the Stein runtime, not a file in
// the game's mods folder. The launcher installs the published .steinmod
// inside the runtime version folder as NebulaClient.jar, extracts its Stein
// Loader Boot class into a directory ahead of steinloader.jar, and that Boot
// adds the embedded client to the Loader's built-in mods. mods/ belongs to
// the player.
const char kClientDir[] = "nebula";
const char kClientBootDir[] = "boot";
const char kClientBootExtract[] = "boot-extract";
const char kClientBootMarker[] = "nebula-boot.txt";
const char kClientBootPackage[] = "dev/xavier/stein/loader";
const char kClientBootClass[] = "dev/xavier/stein/loader/Boot.class";
const char kClientBootResult[] = "dev/xavier/stein/loader/Boot$Result.class";

std::string client_embedded_relative() {
  return nebula::path_join(
      nebula::path_join(nebula::path_join("versions", kSteinProfile), kClientDir),
      kClientRuntimeFile);
}

// The names mods/ may not hold any more: a separate Nebula Client (its old
// .steinmod or the earlier .jar) or a separate Stein Loader, Bridge or GFX jar.
// The runtime already provides all of them, and Stein Loader would load a
// second copy of the client from mods/.
std::string folded_mod_name(std::string_view name) {
  std::string out;
  for (const char c : name) {
    if (c == '-' || c == '_' || c == ' ') continue;
    out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

bool mod_name_has_suffix(std::string_view name, std::string_view suffix) {
  return name.size() >= suffix.size() &&
         name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool is_separate_client_mod(std::string_view name) {
  const std::string lower = nebula::lower(name);
  if (!mod_name_has_suffix(lower, ".jar") && !mod_name_has_suffix(lower, ".steinmod")) {
    return false;
  }
  return nebula::starts_with(folded_mod_name(name), "nebulaclient");
}

bool is_separate_stein_mod(std::string_view name) {
  if (!mod_name_has_suffix(nebula::lower(name), ".jar")) return false;
  const std::string folded = folded_mod_name(name);
  return nebula::starts_with(folded, "steinloader") ||
         nebula::starts_with(folded, "steinbridge") ||
         nebula::starts_with(folded, "steingfx");
}

std::vector<std::string> separate_mod_files(const std::string& game_dir) {
  std::vector<std::string> names;
  const std::string mods = nebula::path_join(game_dir, "mods");
  std::error_code filesystem_error;
  if (!std::filesystem::is_directory(nebula::fs_path(mods), filesystem_error)) return names;
  for (const auto& entry :
       std::filesystem::directory_iterator(nebula::fs_path(mods), filesystem_error)) {
    if (filesystem_error) break;
    std::error_code entry_error;
    if (!entry.is_regular_file(entry_error)) continue;
    const std::string name = nebula::utf8_path(entry.path().filename());
    if (!is_separate_client_mod(name) && !is_separate_stein_mod(name)) continue;
    names.push_back(name);
  }
  std::sort(names.begin(), names.end());
  return names;
}

// The files an earlier launcher put into mods/ are the launcher's own, and
// they are removed now that the client and Stein live in the runtime. Every
// other mod in mods/ belongs to the player and is never touched.
void remove_separate_mods(const std::string& game_dir) {
  const std::string mods = nebula::path_join(game_dir, "mods");
  std::error_code filesystem_error;
  if (!std::filesystem::is_directory(nebula::fs_path(mods), filesystem_error)) return;
  for (const auto& entry :
       std::filesystem::directory_iterator(nebula::fs_path(mods), filesystem_error)) {
    if (filesystem_error) break;
    std::error_code entry_error;
    if (!entry.is_regular_file(entry_error)) continue;
    const std::string name = nebula::utf8_path(entry.path().filename());
    if (!is_separate_client_mod(name) && !is_separate_stein_mod(name)) continue;
    std::filesystem::remove(entry.path(), entry_error);
  }
}

constexpr int64_t kMaxMetadataBytes = 8ll << 20;
constexpr int64_t kMaxIndexBytes = 64ll << 20;

// The stages of one preparation, in order, with the share of the bar each owns.
struct Stage {
  const char* name;
  double weight;
};

const Stage kStages[] = {
    {"version", 2},
    {"stein", 3},
    {"libraries", 40},
    {"natives", 5},
    {"assets", 50},
};

// ---------------------------------------------------------------------------
// Maven: group:artifact:version[:classifier][@extension]
// ---------------------------------------------------------------------------
bool maven_relative_path(std::string_view coordinate, std::string& out, std::string& error) {
  std::string text(coordinate);
  std::string extension = "jar";
  const size_t at = text.find('@');
  if (at != std::string::npos) {
    extension = text.substr(at + 1);
    text = text.substr(0, at);
  }
  std::vector<std::string> fields;
  std::string field;
  for (char c : text) {
    if (c == ':') {
      fields.push_back(field);
      field.clear();
    } else {
      field += c;
    }
  }
  fields.push_back(field);
  if (fields.size() < 3 || fields.size() > 4) {
    error = "a library is group:artifact:version, with an optional classifier: " +
            std::string(coordinate);
    return false;
  }
  const std::string& group = fields[0];
  const std::string& artifact = fields[1];
  const std::string& version = fields[2];
  const std::string classifier = fields.size() == 4 ? fields[3] : std::string();
  // The classifier is the one part that may be empty: a library without one is
  // the ordinary case, and refusing an empty classifier refused every plain
  // library — which is what the module's own `maven` vector caught.
  for (const std::string* part : {&group, &artifact, &version}) {
    if (part->empty() || part->find("..") != std::string::npos ||
        part->find('/') != std::string::npos || part->find('\\') != std::string::npos) {
      error = "a library name cannot name a folder: " + std::string(coordinate);
      return false;
    }
  }
  if (!classifier.empty() && (classifier.find("..") != std::string::npos ||
                              classifier.find('/') != std::string::npos ||
                              classifier.find('\\') != std::string::npos)) {
    error = "a library classifier cannot name a folder: " + std::string(coordinate);
    return false;
  }
  std::string folder;
  std::string segment;
  for (char c : group) {
    if (c == '.') {
      folder += segment + "/";
      segment.clear();
    } else {
      segment += c;
    }
  }
  folder += segment;
  out = folder + "/" + artifact + "/" + version + "/" + artifact + "-" + version;
  if (!classifier.empty()) out += "-" + classifier;
  out += "." + extension;
  return true;
}

// ---------------------------------------------------------------------------
// Java
// ---------------------------------------------------------------------------
// `java -version` writes to stderr: `java version "1.8.0_391"` for an older
// runtime, `openjdk version "25.0.1" 2025-10-21` for the Java 25 Stein uses.
bool parse_java_version(std::string_view text, std::string& version, int& major) {
  size_t start = 0;
  size_t end = 0;
  const size_t marker = text.find("version \"");
  if (marker != std::string_view::npos) {
    start = marker + 9;
    end = text.find('"', start);
    if (end == std::string_view::npos) return false;
  } else {
    while (start < text.size() &&
           !std::isdigit(static_cast<unsigned char>(text[start]))) {
      ++start;
    }
    end = start;
    while (end < text.size()) {
      const unsigned char c = static_cast<unsigned char>(text[end]);
      if (!std::isdigit(c) && c != '.' && c != '_' && c != '+' && c != '-') break;
      ++end;
    }
    if (start >= text.size() || end == start) return false;
  }
  version = std::string(text.substr(start, end - start));
  major = 0;
  std::vector<int> numbers;
  int value = 0;
  bool digits = false;
  for (char c : version) {
    if (std::isdigit(static_cast<unsigned char>(c))) {
      value = value * 10 + (c - '0');
      digits = true;
      continue;
    }
    if (digits) numbers.push_back(value);
    value = 0;
    digits = false;
    if (c != '.' && c != '_' && c != '+' && c != '-') break;
  }
  if (digits) numbers.push_back(value);
  if (numbers.empty()) return false;
  // 1.8.0_391 is Java 8; 25.0.1 is Java 25. A runtime that cannot be read
  // as a version is not one this launcher starts.
  major = numbers[0] == 1 && numbers.size() > 1 ? numbers[1] : numbers[0];
  return major > 0;
}

#ifdef _WIN32
std::wstring to_wide(std::string_view utf8) {
  if (utf8.empty()) return {};
  const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                                      nullptr, 0);
  if (size <= 0) return {};
  std::wstring wide(static_cast<size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), size);
  return wide;
}

// One argument, quoted the way CreateProcessW parses a command line. A trailing
// backslash is doubled, because inside quotes it would escape the closing quote.
std::string quote_argument(std::string_view argument) {
  if (!argument.empty() && argument.find_first_of(" \t\"") == std::string_view::npos &&
      argument.back() != '\\') {
    return std::string(argument);
  }
  std::string out = "\"";
  for (char c : argument) {
    if (c == '"') out += "\\\"";
    else out += c;
  }
  if (!argument.empty() && argument.back() == '\\') out += '\\';
  out += "\"";
  return out;
}

bool run_capture(const std::string& program, const std::vector<std::string>& arguments,
                 std::string& output, uint32_t& exit_code, std::string& error) {
  SECURITY_ATTRIBUTES attributes{};
  attributes.nLength = sizeof(attributes);
  attributes.bInheritHandle = TRUE;
  HANDLE read_end = nullptr;
  HANDLE write_end = nullptr;
  if (!CreatePipe(&read_end, &write_end, &attributes, 0)) {
    error = "a pipe cannot be created";
    return false;
  }
  SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  startup.wShowWindow = SW_HIDE;
  startup.hStdOutput = write_end;
  startup.hStdError = write_end;
  startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  PROCESS_INFORMATION process{};
  std::wstring command = to_wide(quote_argument(program));
  for (const std::string& argument : arguments) {
    command += L" ";
    command += to_wide(quote_argument(argument));
  }
  const BOOL started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
                                     CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
  CloseHandle(write_end);
  if (!started) {
    CloseHandle(read_end);
    error = "the Java executable could not be started: " + program;
    return false;
  }
  output.clear();
  char buffer[4096];
  DWORD read = 0;
  while (ReadFile(read_end, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
    output.append(buffer, read);
    // java -version writes three lines; a runtime that writes more than this is
    // not answering the question that was asked.
    if (output.size() > 256 * 1024) break;
  }
  CloseHandle(read_end);
  WaitForSingleObject(process.hProcess, 30000);
  DWORD code = 0;
  GetExitCodeProcess(process.hProcess, &code);
  exit_code = code;
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return true;
}
#endif

// ---------------------------------------------------------------------------
// Arguments
// ---------------------------------------------------------------------------
bool expand_template(const JsonValue& template_value, const JsonValue& values, std::string& error,
                     std::vector<std::string>& out) {
  if (!template_value.is_array()) {
    error = "the argument template is not an array";
    return false;
  }
  if (template_value.array.size() > kMaxArguments) {
    error = "the argument template is longer than " + std::to_string(kMaxArguments);
    return false;
  }
  for (const JsonValue& entry : template_value.array) {
    if (!entry.is_string()) {
      error = "an argument template entry is not a string";
      return false;
    }
    std::string argument;
    for (size_t i = 0; i < entry.text.size(); ++i) {
      if (entry.text[i] != '$' || i + 1 >= entry.text.size() || entry.text[i + 1] != '{') {
        argument += entry.text[i];
        continue;
      }
      const size_t close = entry.text.find('}', i + 2);
      if (close == std::string::npos) {
        error = "an argument has an unfinished placeholder: " + entry.text;
        return false;
      }
      const std::string name = entry.text.substr(i + 2, close - i - 2);
      const JsonValue* value = values.get(name);
      if (value == nullptr || !value->is_string()) {
        error = "the argument template needs " + name + ", which was not given";
        return false;
      }
      argument += value->text;
      i = close;
    }
    out.push_back(std::move(argument));
  }
  return true;
}

bool refused_jvm_argument(std::string_view argument) {
  // A JVM argument that names the class path or the jar would start something
  // other than the game, so it is refused before the command line is built.
  static const char* kRefused[] = {"-cp", "-classpath", "--class-path", "-jar", "-m", "--module"};
  for (const char* refused : kRefused) {
    const size_t length = std::strlen(refused);
    if (argument.size() < length) continue;
    if (nebula::lower(argument.substr(0, length)) != refused) continue;
    if (argument.size() == length) return true;
    const char next = argument[length];
    if (next == ' ' || next == '=') return true;
  }
  return false;
}

JsonValue string_value(std::string text) {
  JsonValue value;
  value.kind = JsonValue::Kind::String;
  value.text = std::move(text);
  return value;
}

class Minecraft final : public nebula::Module {
 public:
  using Module::Module;

  static const NebulaModuleInfo& info() {
    static const NebulaDep dependencies[] = {
        {NEBULA_LIT("Nebula.Security"), NEBULA_LIT("1.0.0")},
    };
    static const NebulaModuleInfo value = {sizeof(NebulaModuleInfo),
                                          NEBULA_ABI_VERSION,
                                          NEBULA_LIT("Nebula.Minecraft"),
                                          NEBULA_LIT("1.0.0"),
                                          NEBULA_LIT("1.0.0"),
                                          1,
                                          dependencies,
                                          0,
                                          NEBULA_LIT("Nebula.Minecraft")};
    return value;
  }

  int32_t handle(const std::string& command, const std::string& args, std::string& out,
                 std::string& error) override {
    if (command == "selftest") return selftest(out, error);
    if (command == "mc.cancel") return mc_cancel(out);
    std::string parse_error;
    const auto document = nebula::parse_json(args, &parse_error);
    if (!document || !document->is_object()) {
      error = "the arguments are not a JSON object: " + parse_error;
      return NEBULA_E_ARGUMENT;
    }
    if (command == "java.find") return java_find(*document, out, error);
    if (command == "library.path") return library_path(*document, out, error);
    if (command == "arguments.expand") return arguments_expand(*document, out, error);
    if (command == "client.check") return client_check(*document, out, error);
    if (command == "launch.command") return launch_command(*document, out, error);
    if (command == "mc.prepare") return mc_prepare(*document, out, error);
    if (command == "java.install") return java_install(*document, out, error);
    if (command == "client.install") return client_install(*document, out, error);
    if (command == "profile.remove") return profile_remove(*document, out, error);
    error = "unknown command " + command;
    return NEBULA_E_NOT_FOUND;
  }

 private:
  static int32_t java_find(const JsonValue& args, std::string& out, std::string& error) {
    const std::string path = args.string_or("path");
    if (path.empty()) {
      error = "java.find needs the path of a Java 25 runtime";
      return NEBULA_E_ARGUMENT;
    }
#ifdef _WIN32
    std::string executable = path;
    std::error_code filesystem_error;
    if (std::filesystem::is_directory(nebula::fs_path(path), filesystem_error)) {
      executable = nebula::path_join(nebula::path_join(path, "bin"), "java.exe");
      if (!std::filesystem::is_regular_file(nebula::fs_path(executable), filesystem_error)) {
        // A runtime archive can carry an additional top-level folder. Search
        // the extracted tree instead of assuming one fixed ZIP layout; do not
        // follow directory symlinks or leave the managed folder.
        std::error_code listing_error;
        std::filesystem::recursive_directory_iterator it(
            nebula::fs_path(path), std::filesystem::directory_options::skip_permission_denied,
            listing_error);
        const std::filesystem::recursive_directory_iterator end;
        for (; it != end; it.increment(listing_error)) {
          if (listing_error) {
            listing_error.clear();
            continue;
          }
          if (it.depth() > 6) {
            if (it->is_directory(listing_error)) it.disable_recursion_pending();
            continue;
          }
          if (!it->is_regular_file(listing_error)) continue;
          if (nebula::lower(it->path().filename().string()) != "java.exe") continue;
          const auto parent = it->path().parent_path();
          if (nebula::lower(parent.filename().string()) != "bin") continue;
          executable = it->path().string();
          break;
        }
      }
    }
    if (!std::filesystem::exists(nebula::fs_path(executable), filesystem_error)) {
      error = "there is no Java executable at " + executable;
      return NEBULA_E_NOT_FOUND;
    }
    std::string output;
    uint32_t exit_code = 0;
    if (!run_capture(executable, {"-version"}, output, exit_code, error)) return NEBULA_E_IO;
    std::string version;
    int major = 0;
    if (!parse_java_version(output, version, major)) {
      error = "the Java version cannot be read from: " + nebula::trim(output);
      return NEBULA_E_STATE;
    }
    if (major < 25) {
      // Stein Loader runs Minecraft 1.8.9 on Java 25 (the runtime its official
      // installer publishes); the version that was found is the useful answer.
      error = "Stein Loader runs Minecraft 1.8.9 on Java 25, this is Java " +
              std::to_string(major) + " (" + version + ")";
      return NEBULA_E_ARGUMENT;
    }
    out = "{\"path\":" + nebula::json_quote(executable) + ",\"version\":" +
          nebula::json_quote(version) + ",\"major\":" + std::to_string(major) + "}";
    return NEBULA_OK;
#else
    error = "discovering a Java runtime uses CreateProcessW; this build is not Windows";
    return NEBULA_E_UNSUPPORTED;
#endif
  }

  static int32_t library_path(const JsonValue& args, std::string& out, std::string& error) {
    const std::string name = args.string_or("name");
    std::string relative;
    if (!maven_relative_path(name, relative, error)) return NEBULA_E_ARGUMENT;
    out = "{\"name\":" + nebula::json_quote(name) + ",\"path\":" + nebula::json_quote(relative) +
          "}";
    return NEBULA_OK;
  }

  static int32_t arguments_expand(const JsonValue& args, std::string& out, std::string& error) {
    const JsonValue* template_value = args.get("template");
    if (template_value == nullptr) {
      error = "arguments.expand needs `template`";
      return NEBULA_E_ARGUMENT;
    }
    JsonValue values;
    const JsonValue* given = args.get("values");
    if (given != nullptr) {
      if (!given->is_object()) {
        error = "arguments.expand needs `values` as an object";
        return NEBULA_E_ARGUMENT;
      }
      values = *given;
    } else {
      values.kind = JsonValue::Kind::Object;
    }
    std::vector<std::string> expanded;
    if (!expand_template(*template_value, values, error, expanded)) return NEBULA_E_ARGUMENT;
    std::string list;
    for (const std::string& argument : expanded) {
      if (!list.empty()) list += ",";
      list += nebula::json_quote(argument);
    }
    out = "{\"arguments\":[" + list + "]}";
    return NEBULA_OK;
  }

  // The version profile Stein's official installer writes: the id, the main
  // class and the libraries the game starts from.
  static bool stein_profile_ok(const JsonValue& document) {
    if (!document.is_object()) return false;
    if (document.string_or("id") != kSteinProfile) return false;
    if (document.string_or("mainClass") != kLaunchMainClass) return false;
    const JsonValue* libraries = document.get("libraries");
    return libraries != nullptr && libraries->is_array() && !libraries->array.empty();
  }

  // The installed embedded client, hashed by Nebula.Security: this module never
  // keeps a second digest implementation, and never trusts a record without
  // checking the file it names. The published client is one .steinmod file,
  // installed inside the Stein runtime; its SHA-256 is the digest the signed
  // manifest states.
  int32_t client_check(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string game_dir = args.string_or("gameDir");
    const std::string expected = nebula::lower(args.string_or("sha256"));
    if (game_dir.empty()) {
      error = "client.check needs the game folder";
      return NEBULA_E_ARGUMENT;
    }
    if (!nebula::is_hex_digest(expected)) {
      // A check without the digest the manifest states would be a check that
      // always answers "healthy", which is worse than no check at all.
      error = "client.check needs the SHA-256 the client manifest states";
      return NEBULA_E_ARGUMENT;
    }
    const std::string relative = client_embedded_relative();
    const std::string jar = nebula::path_join(game_dir, relative);
    const std::vector<std::string> separate = separate_mod_files(game_dir);
    std::string problems;
    for (const std::string& name : separate) {
      if (!problems.empty()) problems += ",";
      problems += nebula::json_quote("mods/" + name + " is a separate Nebula/Stein file in mods/");
    }
    std::error_code filesystem_error;
    if (!std::filesystem::is_regular_file(nebula::fs_path(jar), filesystem_error)) {
      out = std::string("{\"installed\":false,\"healthy\":false,\"jarHealthy\":false") +
            ",\"jar\":" + nebula::json_quote(jar) +
            ",\"files\":{\"status\":\"unchecked\",\"detail\":\"the embedded client is not "
            "installed\",\"checked\":0,\"mismatched\":0,\"missing\":0,\"extra\":" +
            std::to_string(separate.size()) + ",\"problems\":[" + problems + "]}}";
      return NEBULA_OK;
    }
    std::string answer;
    const int32_t status = host().call(
        "Nebula.Security", "digest",
        "{\"algorithm\":\"sha256\",\"path\":" + nebula::json_quote(jar) + "}", answer);
    if (status != NEBULA_OK) {
      error = "the embedded client cannot be hashed: " + answer;
      return status;
    }
    const auto digest = nebula::parse_json(answer, nullptr);
    const std::string hex = digest && digest->is_object()
                                ? nebula::lower(digest->string_or("hex"))
                                : std::string();
    if (!nebula::is_hex_digest(hex)) {
      error = "Nebula.Security answered without a digest for " + jar;
      return NEBULA_E_INTEGRITY;
    }
    const bool jar_healthy = nebula::constant_time_equal(expected, hex);
    std::string detail;
    if (!jar_healthy) {
      detail = "the embedded Nebula Client does not match its recorded SHA-256";
    } else if (!separate.empty()) {
      detail = "mods/" + separate.front() + " is a separate Nebula/Stein file in mods/";
      if (separate.size() > 1) {
        detail += " (and " + std::to_string(separate.size() - 1) + " more)";
      }
    } else {
      detail = "the embedded Nebula Client matches its recorded SHA-256";
    }
    const bool healthy = jar_healthy && separate.empty();
    out = std::string("{\"installed\":true,\"healthy\":") + (healthy ? "true" : "false") +
          ",\"jarHealthy\":" + (jar_healthy ? "true" : "false") +
          ",\"jar\":" + nebula::json_quote(jar) +
          ",\"sha256\":" + nebula::json_quote(hex) +
          ",\"files\":{\"status\":" + nebula::json_quote(healthy ? "ok" : "mismatch") +
          ",\"detail\":" + nebula::json_quote(detail) +
          ",\"checked\":1,\"mismatched\":" + (jar_healthy ? "0" : "1") +
          ",\"missing\":0,\"extra\":" + std::to_string(separate.size()) +
          ",\"problems\":[" + problems + "]}}";
    return NEBULA_OK;
  }

  static int32_t launch_command(const JsonValue& args, std::string& out, std::string& error) {
    const std::string java = args.string_or("java");
    if (java.empty()) {
      error = "launch.command needs the Java executable";
      return NEBULA_E_ARGUMENT;
    }
    const int memory = static_cast<int>(args.integer_or("memoryMB", 2048));
    if (memory < kMinMemoryMB || memory > kMaxMemoryMB) {
      error = "the memory must be between " + std::to_string(kMinMemoryMB) + " and " +
              std::to_string(kMaxMemoryMB) + " MB";
      return NEBULA_E_ARGUMENT;
    }
    const int width = static_cast<int>(args.integer_or("width", 854));
    const int height = static_cast<int>(args.integer_or("height", 480));
    if (width < kMinWidth || width > kMaxWidth || height < kMinHeight || height > kMaxHeight) {
      error = "the window size is outside what the launcher allows";
      return NEBULA_E_ARGUMENT;
    }
    const std::string game_dir = args.string_or("gameDir");
    const std::string assets_dir = args.string_or("assetsDir");
    const std::string version_id = args.string_or("versionId", kSteinProfile);
    const std::string assets_index = args.string_or("assetsIndex", "1.8");
    const std::string username = args.string_or("username");
    const std::string access_token = args.string_or("accessToken");
    const std::string uuid = args.string_or("uuid");
    const std::string user_type = args.string_or("userType", "mojang");
    const std::string player_name = username.empty() ? "Player" : username;
    if (game_dir.empty() || assets_dir.empty()) {
      error = "launch.command needs the game folder and the assets folder";
      return NEBULA_E_ARGUMENT;
    }
    const JsonValue* classpath_value = args.get("classpath");
    if (classpath_value == nullptr || !classpath_value->is_array() ||
        classpath_value->array.empty()) {
      error = "launch.command needs the class path the profile lists";
      return NEBULA_E_ARGUMENT;
    }
    std::string classpath;
    for (const JsonValue& entry : classpath_value->array) {
      if (!entry.is_string() || entry.text.empty()) {
        error = "a class path entry is not a string";
        return NEBULA_E_ARGUMENT;
      }
      if (!classpath.empty()) classpath += nebula::path_separator() == '\\' ? ";" : ":";
      classpath += entry.text;
    }
    // The runtime's boot directory carries the Stein Loader Boot that adds the
    // embedded Nebula Client; it has to be read before steinloader.jar, whose
    // own Boot it replaces on the class path. A preparation already puts it
    // first, so it is added only when the caller did not.
    const std::string boot = nebula::path_join(
        nebula::path_join(nebula::path_join(nebula::path_join(game_dir, "versions"), version_id),
                          kClientDir),
        kClientBootDir);
    std::error_code boot_error;
    if (std::filesystem::is_regular_file(
            nebula::fs_path(nebula::path_join(boot, kClientBootClass)), boot_error) &&
        classpath.rfind(boot, 0) != 0) {
      const std::string separator = nebula::path_separator() == '\\' ? ";" : ":";
      classpath = boot + separator + classpath;
    }

    std::vector<std::string> jvm_arguments;
    const JsonValue* jvm_value = args.get("jvmArgs");
    if (jvm_value != nullptr && jvm_value->is_array()) {
      size_t total = 0;
      for (const JsonValue& entry : jvm_value->array) {
        if (!entry.is_string()) {
          error = "a JVM argument is not a string";
          return NEBULA_E_ARGUMENT;
        }
        total += entry.text.size();
        if (total > kMaxJvmArgumentChars) {
          error = "the JVM arguments are longer than " + std::to_string(kMaxJvmArgumentChars);
          return NEBULA_E_ARGUMENT;
        }
        if (refused_jvm_argument(entry.text)) {
          error = "a JVM argument may not name the class path or the jar: " + entry.text;
          return NEBULA_E_ARGUMENT;
        }
        // The launcher decides the graphics API: a player argument cannot
        // switch Stein GFX away from OpenGL.
        if (entry.text.rfind("-Dsteinbridge.gfx.api=", 0) == 0) continue;
        jvm_arguments.push_back(entry.text);
      }
    }

    auto has_jvm = [&jvm_arguments](std::string_view prefix) {
      for (const std::string& argument : jvm_arguments) {
        if (argument.size() >= prefix.size() &&
            argument.compare(0, prefix.size(), prefix) == 0) {
          return true;
        }
      }
      return false;
    };

    std::vector<std::string> command;
    command.push_back(java);
    command.push_back("-Xmx" + std::to_string(memory) + "M");
    // Stein's own heap policy and ZGC settings, from the launcher profile its
    // official installer writes; a JVM argument the player set stays last.
    if (!has_jvm("-Xms")) command.push_back("-Xms256M");
    if (!has_jvm("-XX:SoftMaxHeapSize=")) command.push_back("-XX:SoftMaxHeapSize=1024M");
    if (!has_jvm("-XX:+UseZGC")) command.push_back("-XX:+UseZGC");
    if (!has_jvm("-XX:-ZProactive")) command.push_back("-XX:-ZProactive");
    if (!has_jvm("--enable-native-access=")) {
      command.push_back("--enable-native-access=ALL-UNNAMED");
    }
    const std::string natives = args.string_or("nativesDir");
    if (!natives.empty()) command.push_back("-Djava.library.path=" + natives);
    for (const std::string& argument : jvm_arguments) command.push_back(argument);
    // OpenGL is the product's graphics API: every launch names it after the
    // player's own JVM arguments, so neither a saved Vulkan preference in the
    // Stein video options nor a stale argument can switch the game away.
    command.push_back(kSteinGfxOpenGL);
    command.push_back("-cp");
    command.push_back(classpath);
    command.push_back(args.string_or("mainClass", kLaunchMainClass));
    command.push_back("--username");
    command.push_back(player_name);
    command.push_back("--version");
    command.push_back(version_id);
    command.push_back("--gameDir");
    command.push_back(game_dir);
    command.push_back("--assetsDir");
    command.push_back(assets_dir);
    command.push_back("--assetIndex");
    command.push_back(assets_index);
    command.push_back("--uuid");
    command.push_back(uuid);
    command.push_back("--accessToken");
    command.push_back(access_token);
    command.push_back("--userType");
    command.push_back(user_type);
    command.push_back("--width");
    command.push_back(std::to_string(width));
    command.push_back("--height");
    command.push_back(std::to_string(height));

    // Two forms: the command line that is started, and the one that may be
    // written to the log. The session token is in the first and never in the
    // second, which is the whole reason there are two.
    std::string started;
    std::string logged;
    for (const std::string& argument : command) {
      if (!started.empty()) started += ",";
      started += nebula::json_quote(argument);
      if (!logged.empty()) logged += ",";
      if (argument == access_token && !access_token.empty()) logged += "\"<redacted>\"";
      else logged += nebula::json_quote(argument);
    }
    out = "{\"argv\":[" + started + "],\"log\":[" + logged + "],\"mainClass\":" +
          nebula::json_quote(args.string_or("mainClass", kLaunchMainClass)) + "}";
    return NEBULA_OK;
  }

  // -------------------------------------------------------------------------
  // The install: Mojang's own metadata, the client jar, the libraries, the
  // natives, the assets and Stein Loader's official installation.
  //
  // Every file is checked against the digest its source publishes — SHA-1 for
  // Mojang's metadata, libraries, natives and assets, SHA-256 for the Stein
  // installer, its Java 25 runtime and the client package — and a file that
  // does not match is deleted and fetched again once, then refused. Nothing
  // here trusts a name.
  // -------------------------------------------------------------------------

  // One command on another module, with its answer or its sentence.
  int32_t bridge(std::string_view module, std::string_view command, const std::string& args,
                 std::string& out, std::string& error) const {
    std::string answer;
    const int32_t status = host().call(module, command, args, answer);
    if (status != NEBULA_OK) {
      error = answer.empty() ? "the " + std::string(module) + " module refused the " +
                                   std::string(command)
                             : answer;
      return status;
    }
    out = answer;
    return NEBULA_OK;
  }

  int32_t http_text(const std::string& url, int64_t max_bytes, std::string& body,
                    std::string& error) const {
    std::string answer;
    if (bridge("Nebula.Network", "http.fetch",
               "{\"url\":" + nebula::json_quote(url) +
                   ",\"maxBytes\":" + std::to_string(max_bytes) + "}",
               answer, error) != NEBULA_OK) {
      return NEBULA_E_NETWORK;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    body = document && document->is_object() ? document->string_or("body") : std::string();
    if (body.empty()) {
      error = "the host answered nothing";
      return NEBULA_E_NETWORK;
    }
    return NEBULA_OK;
  }

  int32_t digest_file(const std::string& path, const char* algorithm, std::string& hex,
                      std::string& error) const {
    std::string answer;
    if (bridge("Nebula.Security", "digest",
               "{\"algorithm\":" + nebula::json_quote(algorithm) +
                   ",\"path\":" + nebula::json_quote(path) + "}",
               answer, error) != NEBULA_OK) {
      return NEBULA_E_INTEGRITY;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    hex = nebula::lower(document && document->is_object() ? document->string_or("hex")
                                                         : std::string());
    const size_t digest_bytes = std::string_view(algorithm) == "sha1" ? 20 : 32;
    if (!nebula::is_hex_digest(hex, digest_bytes)) {
      error = "Nebula.Security answered without a digest for " + path;
      return NEBULA_E_INTEGRITY;
    }
    return NEBULA_OK;
  }

  bool stat_file(const std::string& path, uint64_t& bytes, bool& directory) const {
    std::string answer;
    std::string error;
    if (bridge("Nebula.Storage", "stat", "{\"path\":" + nebula::json_quote(path) + "}", answer,
               error) != NEBULA_OK) {
      return false;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    if (!document || !document->is_object() || !document->bool_or("exists", false)) return false;
    bytes = static_cast<uint64_t>(document->integer_or("bytes", 0));
    directory = document->bool_or("dir", false);
    return true;
  }

  bool read_text(const std::string& path, std::string& text) const {
    std::string answer;
    std::string error;
    if (bridge("Nebula.Storage", "read", "{\"path\":" + nebula::json_quote(path) + "}", answer,
               error) != NEBULA_OK) {
      return false;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    if (!document || !document->is_object()) return false;
    text = document->string_or("data");
    return !text.empty();
  }

  int32_t write_text(const std::string& path, const std::string& text, std::string& error) const {
    std::string answer;
    if (bridge("Nebula.Storage", "write",
               "{\"path\":" + nebula::json_quote(path) + ",\"data\":" + nebula::json_quote(text) +
                   "}",
               answer, error) != NEBULA_OK) {
      return NEBULA_E_IO;
    }
    return NEBULA_OK;
  }

  int32_t make_dir(const std::string& path, std::string& error) const {
    std::string answer;
    if (bridge("Nebula.Storage", "mkdir", "{\"path\":" + nebula::json_quote(path) + "}", answer,
               error) != NEBULA_OK) {
      return NEBULA_E_IO;
    }
    return NEBULA_OK;
  }

  void remove_file(const std::string& path) const {
    std::string answer;
    std::string error;
    bridge("Nebula.Storage", "remove", "{\"path\":" + nebula::json_quote(path) + "}", answer, error);
  }

  // One file, downloaded and checked against the digest its source publishes.
  // `fetched` says whether it had to be downloaded, so the answer can count
  // what this run actually took from the network.
  int32_t fetch_verified(const std::string& url, const std::string& destination,
                         const std::string& digest, int64_t size, bool& fetched,
                         std::string& error) const {
    fetched = false;
    uint64_t bytes = 0;
    bool directory = false;
    if (stat_file(destination, bytes, directory) && !directory && bytes > 0) {
      const bool size_matches = size <= 0 || bytes == static_cast<uint64_t>(size);
      if (size_matches && digest.empty()) return NEBULA_OK;
      if (size_matches && !digest.empty()) {
        std::string hex;
        std::string digest_error;
        if (digest_file(destination, "sha1", hex, digest_error) == NEBULA_OK &&
            nebula::constant_time_equal(hex, nebula::lower(digest))) {
          return NEBULA_OK;
        }
      }
    }
    std::string folder_error;
    make_dir(nebula::parent_path(destination), folder_error);
    std::string answer;
    std::string download_args = "{\"url\":" + nebula::json_quote(url) +
                                ",\"dest\":" + nebula::json_quote(destination);
    if (size > 0) download_args += ",\"size\":" + std::to_string(size);
    download_args += "}";
    if (bridge("Nebula.Network", "download", download_args, answer, error) != NEBULA_OK) {
      return NEBULA_E_NETWORK;
    }
    fetched = true;
    if (digest.empty()) return NEBULA_OK;
    std::string hex;
    if (digest_file(destination, "sha1", hex, error) != NEBULA_OK) return NEBULA_E_INTEGRITY;
    if (nebula::constant_time_equal(hex, nebula::lower(digest))) return NEBULA_OK;
    // A file that does not match is not kept: the next attempt downloads it
    // again rather than believing what is on disk.
    remove_file(destination);
    error = "a file does not match the checksum its source published: " + destination;
    return NEBULA_E_INTEGRITY;
  }

  bool file_exists(const std::string& path) const {
    uint64_t bytes = 0;
    bool directory = false;
    return stat_file(path, bytes, directory) && !directory;
  }

  static std::string tail_text(const std::string& text, size_t limit) {
    if (text.size() <= limit) return nebula::trim(text);
    return "..." + nebula::trim(text.substr(text.size() - limit));
  }

  // One pinned file (the official Stein installer or its Java 25 runtime):
  // fetched over HTTPS and checked against the SHA-256 the release publishes.
  int32_t fetch_sha256(const std::string& url, const std::string& destination,
                       const std::string& digest, int64_t size, bool& fetched,
                       std::string& error) const {
    fetched = false;
    uint64_t bytes = 0;
    bool directory = false;
    if (stat_file(destination, bytes, directory) && !directory && bytes > 0 &&
        (size <= 0 || bytes == static_cast<uint64_t>(size))) {
      std::string hex;
      std::string digest_error;
      if (digest_file(destination, "sha256", hex, digest_error) == NEBULA_OK &&
          nebula::constant_time_equal(hex, nebula::lower(digest))) {
        return NEBULA_OK;
      }
    }
    std::string folder_error;
    make_dir(nebula::parent_path(destination), folder_error);
    std::string answer;
    std::string download_args = "{\"url\":" + nebula::json_quote(url) +
                                 ",\"dest\":" + nebula::json_quote(destination) +
                                 ",\"sha256\":" + nebula::json_quote(nebula::lower(digest));
    if (size > 0) download_args += ",\"size\":" + std::to_string(size);
    download_args += "}";
    if (bridge("Nebula.Network", "download", download_args, answer, error) != NEBULA_OK) {
      return NEBULA_E_NETWORK;
    }
    fetched = true;
    std::string hex;
    if (digest_file(destination, "sha256", hex, error) != NEBULA_OK) {
      return NEBULA_E_INTEGRITY;
    }
    if (nebula::constant_time_equal(hex, nebula::lower(digest))) return NEBULA_OK;
    remove_file(destination);
    error = "a file does not match the SHA-256 its release published: " + destination;
    return NEBULA_E_INTEGRITY;
  }

  // A Java 25 runtime unpacked from the official runtime zip into folder. The
  // marker is the one the official installer writes too: it tells the installer
  // that this runtime is already the one its release carries.
  bool runtime_prepared(const std::string& folder) const {
    std::string mark;
    return read_text(nebula::path_join(folder, kSteinRuntimeMark), mark) &&
           nebula::trim(mark) == kSteinRuntimeSha256 &&
           file_exists(nebula::path_join(nebula::path_join(folder, "bin"), "javaw.exe"));
  }

  int32_t ensure_runtime(const std::string& folder, const std::string& archive,
                         std::string& error) const {
    if (runtime_prepared(folder)) return NEBULA_OK;

    std::error_code filesystem_error;
    std::filesystem::remove_all(nebula::fs_path(folder), filesystem_error);
    if (make_dir(folder, error) != NEBULA_OK) return NEBULA_E_IO;
    std::string answer;
    std::string extract_error;
    if (bridge("Nebula.Network", "zip.extract",
               "{\"archive\":" + nebula::json_quote(archive) +
                   ",\"dest\":" + nebula::json_quote(folder) + "}",
               answer, extract_error) != NEBULA_OK) {
      error = "the Stein Java 25 runtime cannot be unpacked: " + extract_error;
      return NEBULA_E_IO;
    }
    if (write_text(nebula::path_join(folder, kSteinRuntimeMark),
                   std::string(kSteinRuntimeSha256) + "\n", error) != NEBULA_OK) {
      return NEBULA_E_IO;
    }
    return NEBULA_OK;
  }

  // One file copied byte for byte through a temporary in the same folder: a
  // reader never sees half a client mod, and a crash leaves the old one.
  static bool copy_file_atomic(const std::string& source, const std::string& target,
                               std::string& error) {
    std::error_code filesystem_error;
    const std::string temporary = target + ".tmp";
    std::filesystem::remove(nebula::fs_path(temporary), filesystem_error);
    filesystem_error.clear();
    std::filesystem::copy_file(nebula::fs_path(source), nebula::fs_path(temporary),
                               std::filesystem::copy_options::overwrite_existing,
                               filesystem_error);
    if (filesystem_error) {
      error = "the client mod cannot be copied: " + filesystem_error.message();
      return false;
    }
    std::filesystem::remove(nebula::fs_path(target), filesystem_error);
    filesystem_error.clear();
    std::filesystem::rename(nebula::fs_path(temporary), nebula::fs_path(target),
                            filesystem_error);
    if (filesystem_error) {
      std::error_code ignored;
      std::filesystem::remove(nebula::fs_path(temporary), ignored);
      error = "the client mod cannot be put in place: " + filesystem_error.message();
      return false;
    }
    return true;
  }

  int32_t zip_read(const std::string& archive, const std::string& name, std::string& text,
                   std::string& error) const {
    std::string answer;
    if (bridge("Nebula.Network", "zip.read",
               "{\"archive\":" + nebula::json_quote(archive) +
                   ",\"name\":" + nebula::json_quote(name) + "}",
               answer, error) != NEBULA_OK) {
      return status_of(error);
    }
    const auto document = nebula::parse_json(answer, nullptr);
    text = document && document->is_object() ? document->string_or("data") : std::string();
    if (text.empty()) {
      error = "the archive carries no " + name;
      return NEBULA_E_INTEGRITY;
    }
    return NEBULA_OK;
  }

  // A refusal keeps its kind: `not found` is how a library that lives in
  // another repository says so.
  static int32_t status_of(const std::string& error) {
    return error.find("answered 404") != std::string::npos ? NEBULA_E_NOT_FOUND
                                                          : NEBULA_E_NETWORK;
  }

  // The progress of one preparation: the stage that is running, and the one bar
  // that never moves backwards. The shares are the Go launcher's, so a returning
  // player sees the same bar.
  void stage(std::string_view name) {
    double base = 0;
    for (const Stage& entry : kStages) {
      if (name == entry.name) {
        base_ = base;
        own_ = entry.weight;
        return;
      }
      base += entry.weight;
    }
    base_ = 0;
    own_ = 0;
  }

  void report(std::string_view stage_name, std::string_view detail, double done, double total) {
    double fraction = 0;
    if (total > 0) {
      fraction = done / total;
      if (fraction > 1) fraction = 1;
      if (fraction < 0) fraction = 0;
    }
    double percent = base_ + own_ * fraction;
    if (percent < last_) percent = last_;
    if (percent > 100) percent = 100;
    last_ = percent;
    const auto now = std::chrono::steady_clock::now();
    const bool whole = percent >= last_emitted_ + 1;
    if (!whole && now - last_emit_ < std::chrono::milliseconds(150)) return;
    last_emit_ = now;
    last_emitted_ = percent;
    host().emit("mc:progress", "{\"stage\":" + nebula::json_quote(stage_name) +
                                  ",\"percent\":" + number(percent) +
                                  ",\"detail\":" + nebula::json_quote(detail) + "}");
  }

  // A percentage without a trailing zero storm: two decimals at most.
  static std::string number(double value) {
    if (value < 0) value = 0;
    if (value > 100) value = 100;
    const long long hundredths = static_cast<long long>(value * 100 + 0.5);
    const long long whole = hundredths / 100;
    const long long rest = hundredths % 100;
    return std::to_string(whole) + "." + (rest < 10 ? "0" : "") + std::to_string(rest);
  }

  // A library is installed when its rules allow this machine: no rules at all,
  // or the last matching allow/disallow rule an allow.
  static bool allowed_on_windows(const JsonValue& library) {
    const JsonValue* rules = library.get("rules");
    if (rules == nullptr || !rules->is_array()) return true;
    bool allowed = false;
    for (const JsonValue& rule : rules->array) {
      const std::string action = nebula::lower(nebula::trim(rule.string_or("action")));
      bool matches = true;
      const JsonValue* os = rule.get("os");
      if (os != nullptr && os->is_object()) {
        const std::string name = nebula::lower(nebula::trim(os->string_or("name")));
        const std::string arch = nebula::lower(nebula::trim(os->string_or("arch")));
        if (!name.empty() && name != "windows") matches = false;
        if (!arch.empty() && arch != "x86_64" && arch != "x64" && arch != "amd64") matches = false;
      }
      if (!matches) continue;
      if (action == "allow") {
        allowed = true;
      } else if (action == "disallow") {
        allowed = false;
      }
    }
    return allowed;
  }

  int32_t ensure_client_jar(const JsonValue& version, const std::string& jar_path,
                            std::string& error) const {
    const JsonValue* downloads = version.get("downloads");
    const JsonValue* client = downloads != nullptr ? downloads->get("client") : nullptr;
    if (client == nullptr || !client->is_object()) {
      error = "the Minecraft metadata names no client jar";
      return NEBULA_E_STATE;
    }
    const std::string url = nebula::trim(client->string_or("url"));
    if (url.empty()) {
      error = "the Minecraft client jar has no download URL";
      return NEBULA_E_STATE;
    }
    bool fetched = false;
    const int32_t status = fetch_verified(url, jar_path, client->string_or("sha1"),
                                          client->integer_or("size", 0), fetched, error);
    if (status != NEBULA_OK) error = "the Minecraft client jar: " + error;
    return status;
  }

  int32_t ensure_vanilla(const std::string& game_dir, JsonValue& version,
                         std::string& error) const {
    const std::string folder =
        nebula::path_join(nebula::path_join(game_dir, "versions"), kGameVersion);
    const std::string json_path =
        nebula::path_join(folder, std::string(kGameVersion) + ".json");
    const std::string jar_path = nebula::path_join(folder, std::string(kGameVersion) + ".jar");
    // A local copy that parses is used as it is: Mojang's list is the source of
    // truth, not something to fetch on every press of Play.
    uint64_t bytes = 0;
    bool directory = false;
    if (stat_file(json_path, bytes, directory) && !directory && bytes > 0) {
      std::string text;
      if (read_text(json_path, text)) {
        const auto document = nebula::parse_json(text, nullptr);
        if (document && document->is_object()) {
          version = *document;
          return ensure_client_jar(version, jar_path, error);
        }
      }
    }

    std::string body;
    if (http_text(kVersionManifestURL, kMaxMetadataBytes, body, error) != NEBULA_OK) {
      error = "the Minecraft version list cannot be read: " + error;
      return NEBULA_E_NETWORK;
    }
    const auto list = nebula::parse_json(body, nullptr);
    const JsonValue* versions = list && list->is_object() ? list->get("versions") : nullptr;
    if (versions == nullptr || !versions->is_array()) {
      error = "the Minecraft version list is not valid JSON";
      return NEBULA_E_INTEGRITY;
    }
    std::string url;
    std::string digest;
    for (const JsonValue& entry : versions->array) {
      if (entry.string_or("id") != kGameVersion) continue;
      url = nebula::trim(entry.string_or("url"));
      digest = nebula::lower(nebula::trim(entry.string_or("sha1")));
      break;
    }
    if (url.empty()) {
      error = "Mojang does not list Minecraft 1.8.9";
      return NEBULA_E_STATE;
    }
    std::string document_text;
    if (http_text(url, kMaxMetadataBytes, document_text, error) != NEBULA_OK) {
      error = "the Minecraft 1.8.9 metadata cannot be read: " + error;
      return NEBULA_E_NETWORK;
    }
    if (make_dir(folder, error) != NEBULA_OK) return NEBULA_E_IO;
    if (write_text(json_path, document_text, error) != NEBULA_OK) return NEBULA_E_IO;
    // The digest is checked against the file that was written, so a document
    // that arrives damaged is not believed even once.
    if (!digest.empty()) {
      std::string hex;
      if (digest_file(json_path, "sha1", hex, error) != NEBULA_OK) return NEBULA_E_INTEGRITY;
      if (!nebula::constant_time_equal(hex, digest)) {
        remove_file(json_path);
        error = "the Minecraft 1.8.9 metadata does not match its published checksum";
        return NEBULA_E_INTEGRITY;
      }
    }
    const auto document = nebula::parse_json(document_text, nullptr);
    if (!document || !document->is_object()) {
      error = "the Minecraft 1.8.9 metadata is not a JSON object";
      return NEBULA_E_INTEGRITY;
    }
    version = *document;
    return ensure_client_jar(version, jar_path, error);
  }

  // Stein Loader's official installation. The release publishes one installer
  // jar (Bridge, Loader, LWJGL 3 and the Patcher inside) and one Java 25
  // runtime zip per system; both are fetched by SHA-256. The installer is run
  // from its own command line (`--cli`) on a bootstrap copy of that runtime
  // kept outside the version folder: its own process in the version's runtime
  // folder would look like a running game to its own check.
  int32_t ensure_stein(const std::string& game_dir, JsonValue& profile, std::string& error) {
    const std::string folder =
        nebula::path_join(nebula::path_join(game_dir, "versions"), kSteinProfile);
    const std::string json_path =
        nebula::path_join(folder, std::string(kSteinProfile) + ".json");
    bool installed = false;
    if (file_exists(json_path) &&
        file_exists(nebula::path_join(folder,
                                      std::string(kSteinProfile) + ".jar"))) {
      std::string manifest_text;
      if (read_text(nebula::path_join(folder, kSteinInstallManifest), manifest_text)) {
        const auto manifest = nebula::parse_json(manifest_text, nullptr);
        installed = manifest && manifest->is_object() &&
                    nebula::trim(manifest->string_or("version")) == kSteinInstallerVersion;
      }
    }
    // A Java 25 that runs is proved by starting it, not by its folder.
    auto verify_java = [this](const std::string& runtime, std::string& error) -> int32_t {
      JsonValue find_args;
      find_args.kind = JsonValue::Kind::Object;
      find_args.object.emplace_back("path", string_value(runtime));
      std::string found;
      return java_find(find_args, found, error);
    };
    const std::string runtime = nebula::path_join(folder, "runtime");
    const auto read_profile = [&]() {
      std::string text;
      if (!read_text(json_path, text)) return false;
      const auto document = nebula::parse_json(text, nullptr);
      if (!document || !stein_profile_ok(*document)) return false;
      profile = *document;
      return true;
    };
    // A healthy installation only needs the game runtime. Bootstrap archives
    // and the installer are repair inputs, so Play has no reason to read them.
    if (installed && read_profile()) {
      std::string ignored;
      if (runtime_prepared(runtime) && verify_java(runtime, ignored) == NEBULA_OK) return NEBULA_OK;
    } else {
      installed = false;
    }

    const std::string cache = host().path("cache");
    if (cache.empty()) {
      error = "the host named no cache folder";
      return NEBULA_E_STATE;
    }
    if (make_dir(cache, error) != NEBULA_OK) return NEBULA_E_IO;

    const std::string runtime_name =
        std::string("runtime-windows-") + kSteinInstallerVersion + ".zip";
    const std::string runtime_archive = nebula::path_join(cache, runtime_name);
    bool fetched = false;
    int32_t status = fetch_sha256(kSteinRuntimeURL, runtime_archive, kSteinRuntimeSha256, 0,
                                  fetched, error);
    if (status != NEBULA_OK) {
      error = "the Stein Java 25 runtime: " + error;
      return NEBULA_E_NETWORK;
    }
    status = ensure_runtime(runtime, runtime_archive, error);
    if (status != NEBULA_OK) return status;
    status = verify_java(runtime, error);
    if (status != NEBULA_OK) {
      error = "the game's Java 25 runtime: " + error;
      return status;
    }

    if (!installed) {
      const std::string bootstrap =
          nebula::path_join(cache, std::string("stein-bootstrap-") + kSteinInstallerVersion);
      status = ensure_runtime(bootstrap, runtime_archive, error);
      if (status != NEBULA_OK) return status;
      status = verify_java(bootstrap, error);
      if (status != NEBULA_OK) {
        error = "the bootstrap Java 25 runtime: " + error;
        return status;
      }

      const std::string installer_name =
          std::string("SteinLoader-Installer-") + kSteinInstallerVersion + ".jar";
      const std::string installer = nebula::path_join(cache, installer_name);
      status = fetch_sha256(kSteinInstallerURL, installer, kSteinInstallerSha256, 0, fetched,
                            error);
      if (status != NEBULA_OK) {
        error = "the Stein Loader installer: " + error;
        return NEBULA_E_NETWORK;
      }


#ifdef _WIN32
      const std::string java =
          nebula::path_join(nebula::path_join(bootstrap, "bin"), "java.exe");
      if (!file_exists(java)) {
        error = "the bootstrap Java 25 has no java.exe: " + java;
        return NEBULA_E_STATE;
      }
      std::string output;
      uint32_t exit_code = 0;
      std::string run_error;
      if (!run_capture(java,
                       {"-jar", installer, "--cli", "--mc", game_dir, "--ram", "3",
                        "--mods", "keep", "--lang", "en"},
                       output, exit_code, run_error)) {
        error = "the Stein Loader installer cannot be started: " + run_error;
        return NEBULA_E_IO;
      }
      if (exit_code != 0) {
        error = "the Stein Loader installer failed (exit code " +
                std::to_string(exit_code) + "): " + tail_text(output, 1200);
        return NEBULA_E_STATE;
      }
#else
      error = "preparing Stein Loader uses CreateProcessW; this build is not Windows";
      return NEBULA_E_UNSUPPORTED;
#endif
    }

    std::string text;
    if (!read_text(json_path, text)) {
      error = "the Stein Loader profile was not written: " + json_path;
      return NEBULA_E_INTEGRITY;
    }
    const auto document = nebula::parse_json(text, nullptr);
    if (!document || !stein_profile_ok(*document)) {
      error = "the 1.8.9-SteinLoader profile is not the one Stein Loader publishes";
      return NEBULA_E_INTEGRITY;
    }
    profile = *document;
    return NEBULA_OK;
  }

  // One library: the artifact its profile names, from the repository it names.
  int32_t fetch_library(const std::string& url, const std::string& relative,
                        const std::string& destination, const std::string& digest, int64_t size,
                        bool& fetched, std::string& error) const {
    const int32_t status = fetch_verified(url, destination, digest, size, fetched, error);
    if (status != NEBULA_OK) error = "library " + relative + ": " + error;
    return status;
  }

  int32_t ensure_libraries(const std::string& libraries_root, const JsonValue& version,
                           std::vector<std::string>& classpath, int& count, int& fetched_count,
                           std::string& error) {
    const JsonValue* libraries = version.get("libraries");
    if (libraries == nullptr || !libraries->is_array()) {
      error = "the 1.8.9-SteinLoader profile carries no libraries";
      return NEBULA_E_STATE;
    }
    double total = 0;
    for (const JsonValue& library : libraries->array) {
      if (allowed_on_windows(library)) total += 1;
    }
    double done = 0;
    for (const JsonValue& library : libraries->array) {
      if (cancel_) {
        error = "the installation was cancelled";
        return NEBULA_E_CANCELLED;
      }
      if (!allowed_on_windows(library)) continue;
      const std::string name = nebula::trim(library.string_or("name"));
      if (name.empty()) continue;
      const JsonValue* downloads = library.get("downloads");
      const JsonValue* artifact = downloads != nullptr ? downloads->get("artifact") : nullptr;
      const JsonValue* classifiers = downloads != nullptr ? downloads->get("classifiers") : nullptr;
      const JsonValue* natives = library.get("natives");
      if (artifact == nullptr && classifiers != nullptr && classifiers->is_object() &&
          natives != nullptr && natives->is_object()) {
        // Mojang declares some libraries only as native classifiers.
        // ensure_natives handles them without adding a Java classpath entry.
        ++done;
        report("libraries", name, done, total);
        continue;
      }
      std::string relative;
      std::string url;
      std::string digest;
      int64_t size = 0;
      if (artifact != nullptr && artifact->is_object()) {
        relative = nebula::trim(artifact->string_or("path"));
        url = nebula::trim(artifact->string_or("url"));
        digest = artifact->string_or("sha1");
        size = artifact->integer_or("size", 0);
      }
      if (relative.empty()) {
        std::string path_error;
        if (!maven_relative_path(name, relative, path_error)) {
          // A library whose name is not a coordinate is one the game cannot
          // load from a path, and the profile is what named it.
          ++done;
          report("libraries", name, done, total);
          continue;
        }
      }
      const auto destination = nebula::safe_join(libraries_root, relative);
      if (!destination) {
        error = "a library names a path outside libraries/: " + name;
        return NEBULA_E_INTEGRITY;
      }
      if (url.empty()) {
        // Stein's own libraries (Bridge, Loader, the patched paulscode) live in
        // libraries/ by name only: there is nowhere to download them from, and
        // the official installer has just put them there. They are verified in
        // place instead of being fetched again.
        uint64_t bytes = 0;
        bool directory = false;
        if (!stat_file(*destination, bytes, directory) || directory || bytes == 0) {
          error = "a local library is missing from libraries/: " + name;
          return NEBULA_E_INTEGRITY;
        }
        if (!digest.empty()) {
          std::string hex;
          std::string digest_error;
          if (digest_file(*destination, "sha1", hex, digest_error) != NEBULA_OK ||
              !nebula::constant_time_equal(hex, nebula::lower(digest))) {
            error = "a local library does not match its checksum: " + name;
            return NEBULA_E_INTEGRITY;
          }
        }
        classpath.push_back(*destination);
        ++count;
        ++done;
        report("libraries", name, done, total);
        continue;
      }
      bool fetched = false;
      const int32_t status =
          fetch_library(url, relative, *destination, digest, size, fetched, error);
      if (status != NEBULA_OK) return status;
      if (fetched) ++fetched_count;
      classpath.push_back(*destination);
      ++count;
      ++done;
      report("libraries", name, done, total);
    }
    return NEBULA_OK;
  }

  // The native jars a legacy version loads from disk: unpacked into the
  // version's own folder, with META-INF/ and the library's exclude list left
  // out, because a signature is not a native file.
  int32_t ensure_natives(const std::string& natives_dir, const JsonValue& version,
                         std::string& error) {
    const JsonValue* libraries = version.get("libraries");
    if (libraries == nullptr || !libraries->is_array()) return NEBULA_OK;
    if (make_dir(natives_dir, error) != NEBULA_OK) return NEBULA_E_IO;
    const std::string cache = host().path("cache");
    double total = 0;
    for (const JsonValue& library : libraries->array) {
      const JsonValue* natives = library.get("natives");
      if (natives == nullptr || !natives->is_object()) continue;
      if (!allowed_on_windows(library)) continue;
      total += 1;
    }
    double done = 0;
    for (const JsonValue& library : libraries->array) {
      if (cancel_) {
        error = "the installation was cancelled";
        return NEBULA_E_CANCELLED;
      }
      const std::string name = nebula::trim(library.string_or("name"));
      const JsonValue* natives = library.get("natives");
      if (natives == nullptr || !natives->is_object()) continue;
      if (!allowed_on_windows(library)) continue;
      std::string classifier = nebula::trim(natives->string_or("windows"));
      if (classifier.empty()) continue;
      const size_t arch = classifier.find("${arch}");
      if (arch != std::string::npos) classifier.replace(arch, 7, "64");
      const JsonValue* downloads = library.get("downloads");
      const JsonValue* classifiers = downloads != nullptr ? downloads->get("classifiers") : nullptr;
      const JsonValue* artifact =
          classifiers != nullptr ? classifiers->get(classifier) : nullptr;
      if (artifact == nullptr || !artifact->is_object()) continue;
      std::string relative = nebula::trim(artifact->string_or("path"));
      if (relative.empty()) {
        std::string path_error;
        maven_relative_path(name + ":" + classifier, relative, path_error);
      }
      if (relative.empty()) continue;
      std::string url = nebula::trim(artifact->string_or("url"));
      if (url.empty()) url = std::string(kLibrariesBase) + relative;
      const std::string jar = nebula::path_join(cache, nebula::base_name(relative));
      bool fetched = false;
      const int32_t status = fetch_library(url, relative, jar, artifact->string_or("sha1"),
                                          artifact->integer_or("size", 0), fetched, error);
      if (status != NEBULA_OK) {
        error = "the natives of " + name + ": " + error;
        return status;
      }
      std::vector<std::string> skip{"META-INF/"};
      const JsonValue* extract = library.get("extract");
      const JsonValue* exclude = extract != nullptr ? extract->get("exclude") : nullptr;
      if (exclude != nullptr && exclude->is_array()) {
        for (const JsonValue& prefix : exclude->array) {
          if (!prefix.is_string() || prefix.text.empty()) continue;
          skip.push_back(prefix.text);
        }
      }
      std::string skip_json;
      for (const std::string& prefix : skip) {
        if (!skip_json.empty()) skip_json += ",";
        skip_json += nebula::json_quote(prefix);
      }
      std::string answer;
      std::string extract_error;
      if (bridge("Nebula.Network", "zip.extract",
                 "{\"archive\":" + nebula::json_quote(jar) +
                     ",\"dest\":" + nebula::json_quote(natives_dir) +
                     ",\"skip\":[" + skip_json + "]}",
                 answer, extract_error) != NEBULA_OK) {
        error = "the natives of " + name + " cannot be unpacked: " + extract_error;
        return NEBULA_E_IO;
      }
      ++done;
      report("natives", name, done, total);
    }
    return NEBULA_OK;
  }

  // The asset index and every object it lists. The file name of an object is
  // its own SHA-1, so a size match is enough before fetching it, and anything
  // that had to be downloaded is then hashed.
  int32_t ensure_assets(const std::string& assets_root, const JsonValue& version,
                        std::string& index_id, int& count, int& fetched_count,
                        std::string& error) {
    index_id = nebula::trim(version.string_or("assets"));
    const JsonValue* index = version.get("assetIndex");
    if (index != nullptr && index->is_object()) {
      const std::string given = nebula::trim(index->string_or("id"));
      if (!given.empty()) index_id = given;
    }
    if (index_id.empty()) index_id = kGameVersion;
    const std::string indexes = nebula::path_join(assets_root, "indexes");
    const std::string objects = nebula::path_join(assets_root, "objects");
    const std::string index_path = nebula::path_join(indexes, index_id + ".json");

    std::string text;
    uint64_t bytes = 0;
    bool directory = false;
    bool have_index = stat_file(index_path, bytes, directory) && !directory && bytes > 0 &&
                      read_text(index_path, text) && nebula::parse_json(text, nullptr);
    if (!have_index) {
      if (index == nullptr || !index->is_object()) {
        error = "the Minecraft metadata names no asset index";
        return NEBULA_E_STATE;
      }
      const std::string url = nebula::trim(index->string_or("url"));
      if (url.empty()) {
        error = "the asset index has no download URL";
        return NEBULA_E_STATE;
      }
      if (http_text(url, kMaxIndexBytes, text, error) != NEBULA_OK) {
        error = "the asset index cannot be read: " + error;
        return NEBULA_E_NETWORK;
      }
      if (make_dir(indexes, error) != NEBULA_OK) return NEBULA_E_IO;
      if (write_text(index_path, text, error) != NEBULA_OK) return NEBULA_E_IO;
      const std::string expected = nebula::lower(nebula::trim(index->string_or("sha1")));
      if (!expected.empty()) {
        std::string hex;
        if (digest_file(index_path, "sha1", hex, error) != NEBULA_OK) return NEBULA_E_INTEGRITY;
        if (!nebula::constant_time_equal(hex, expected)) {
          remove_file(index_path);
          error = "the asset index does not match its published checksum";
          return NEBULA_E_INTEGRITY;
        }
      }
    }
    const auto document = nebula::parse_json(text, nullptr);
    const JsonValue* map = document ? document->get("objects") : nullptr;
    if (map == nullptr || !map->is_object()) {
      // An index without objects is a version that needs none.
      return NEBULA_OK;
    }
    const double total = static_cast<double>(map->object.size());
    double done = 0;
    for (const auto& field : map->object) {
      if (cancel_) {
        error = "the installation was cancelled";
        return NEBULA_E_CANCELLED;
      }
      const std::string hash = nebula::lower(nebula::trim(field.second.string_or("hash")));
      const int64_t size = field.second.integer_or("size", 0);
      ++done;
      report("assets", field.first, done, total);
      if (hash.size() < 4) continue;
      const std::string relative = hash.substr(0, 2) + "/" + hash;
      const auto destination = nebula::safe_join(objects, relative);
      if (!destination) continue;
      bool fetched = false;
      const std::string url = std::string(kResourcesBase) + relative;
      const int32_t status = fetch_verified(url, *destination, hash, size, fetched, error);
      if (status != NEBULA_OK) {
        error = "asset " + field.first + ": " + error;
        return status;
      }
      if (fetched) ++fetched_count;
      ++count;
    }
    return NEBULA_OK;
  }

  // The embedded Nebula Client: its .steinmod stays inside the runtime, but
  // its Stein Loader Boot class has to be on the game's class path before
  // steinloader.jar. It is extracted into versions/<profile>/nebula/boot and
  // returned; an old copy in mods/ is removed (the launcher used to own it).
  // Returns true when there is no embedded client (boot left empty) or when the
  // boot directory is ready; false with error when the client exists but its
  // boot classes cannot be prepared.
  bool ensure_embedded_boot(const std::string& game_dir, const std::string& version_dir,
                            std::string& boot, std::string& error) const {
    boot.clear();
    const std::string nebula_dir = nebula::path_join(version_dir, kClientDir);
    const std::string client = nebula::path_join(nebula_dir, kClientRuntimeFile);
    if (!file_exists(client)) {
      return true;
    }
    remove_separate_mods(game_dir);
    boot = nebula::path_join(nebula_dir, kClientBootDir);
    const std::string mark = nebula::path_join(boot, kClientBootMarker);
    const std::string digest = nebula::file_digest(client, nebula::DigestKind::Sha256);
    if (!nebula::is_hex_digest(digest)) {
      error = "the embedded client cannot be hashed: " + client;
      return false;
    }
    std::string stamped;
    if (read_text(mark, stamped) && nebula::trim(stamped) == digest &&
        file_exists(nebula::path_join(boot, kClientBootClass)) &&
        file_exists(nebula::path_join(boot, kClientBootResult))) {
      return true;
    }
    std::error_code filesystem_error;
    std::filesystem::remove_all(nebula::fs_path(boot), filesystem_error);
    const std::string scratch = nebula::path_join(nebula_dir, kClientBootExtract);
    filesystem_error.clear();
    std::filesystem::remove_all(nebula::fs_path(scratch), filesystem_error);
    if (make_dir(scratch, error) != NEBULA_OK) return false;
    std::string answer;
    std::string extract_error;
    if (bridge("Nebula.Network", "zip.extract",
               "{\"archive\":" + nebula::json_quote(client) +
                   ",\"dest\":" + nebula::json_quote(scratch) + "}",
               answer, extract_error) != NEBULA_OK) {
      error = "the embedded client's Stein Loader boot cannot be extracted: " + extract_error;
      return false;
    }
    const std::string from = nebula::path_join(scratch, kClientBootPackage);
    const std::string to = nebula::path_join(boot, kClientBootPackage);
    filesystem_error.clear();
    if (!std::filesystem::is_directory(nebula::fs_path(from), filesystem_error)) {
      std::filesystem::remove_all(nebula::fs_path(scratch), filesystem_error);
      error = "the embedded client carries no " + std::string(kClientBootPackage);
      return false;
    }
    std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(to)),
                                        filesystem_error);
    if (filesystem_error) {
      error = "the embedded client's boot folder cannot be created: " + filesystem_error.message();
      return false;
    }
    std::filesystem::copy(nebula::fs_path(from), nebula::fs_path(to),
                          std::filesystem::copy_options::recursive |
                              std::filesystem::copy_options::overwrite_existing,
                          filesystem_error);
    if (filesystem_error) {
      error = "the embedded client's boot classes cannot be copied: " + filesystem_error.message();
      return false;
    }
    filesystem_error.clear();
    std::filesystem::remove_all(nebula::fs_path(scratch), filesystem_error);
    if (!file_exists(nebula::path_join(boot, kClientBootClass)) ||
        !file_exists(nebula::path_join(boot, kClientBootResult))) {
      error = "the embedded client's boot classes are incomplete";
      return false;
    }
    if (write_text(mark, digest + "\n", error) != NEBULA_OK) return false;
    return true;
  }

  // mc.prepare: the whole Minecraft 1.8.9 on Stein Loader installation, in
  // five stages — Mojang's own 1.8.9, Stein Loader's official installer
  // (Bridge, Loader, LWJGL 3, the Patcher and Java 25), the profile's
  // libraries, its natives and the game's assets.
  int32_t mc_prepare(const JsonValue& args, std::string& out, std::string& error) {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    if (game_dir.empty()) {
      error = "mc.prepare needs the game folder";
      return NEBULA_E_ARGUMENT;
    }
    cancel_ = false;
    base_ = 0;
    own_ = 0;
    last_ = 0;
    last_emitted_ = -1;
    // An older launcher wrote the client or a Stein jar into mods/: the
    // embedded runtime does not load it from there, so preparation removes
    // those launcher-owned files before anything is started.
    remove_separate_mods(game_dir);

    const std::string versions = nebula::path_join(game_dir, "versions");
    const std::string libraries_root = nebula::path_join(game_dir, "libraries");
    const std::string assets_root = nebula::path_join(game_dir, "assets");
    const std::string version_dir = nebula::path_join(versions, kSteinProfile);
    const std::string natives_dir = nebula::path_join(version_dir, "natives");
    if (make_dir(versions, error) != NEBULA_OK) return NEBULA_E_IO;
    if (make_dir(natives_dir, error) != NEBULA_OK) return NEBULA_E_IO;

    stage("version");
    report("version", std::string("Minecraft ") + kGameVersion, 0, 0);
    JsonValue vanilla;
    if (int32_t status = ensure_vanilla(game_dir, vanilla, error); status != NEBULA_OK) {
      return status;
    }
    // The vanilla libraries are fetched before the official installer runs: it
    // proves the paulscode library it patches is there before touching anything.
    {
      std::vector<std::string> vanilla_classpath;
      int vanilla_libraries = 0;
      int vanilla_fetched = 0;
      if (int32_t status = ensure_libraries(libraries_root, vanilla, vanilla_classpath,
                                            vanilla_libraries, vanilla_fetched, error);
          status != NEBULA_OK) {
        return status;
      }
    }

    stage("stein");
    report("stein", std::string("Stein Loader ") + kSteinInstallerVersion, 0, 0);
    JsonValue profile;
    if (int32_t status = ensure_stein(game_dir, profile, error); status != NEBULA_OK) {
      return status;
    }
    // Stein's official installer is given `--mods keep`, and its Loader,
    // Bridge and GFX belong in libraries/ and the runtime: anything it (or an
    // older launcher) put in mods/ under those names is removed again before
    // the class path is built, while the player's own mods stay as they are.
    remove_separate_mods(game_dir);

    stage("libraries");
    std::vector<std::string> classpath;
    int libraries = 0;
    int fetched_libraries = 0;
    if (int32_t status = ensure_libraries(libraries_root, profile, classpath, libraries,
                                          fetched_libraries, error);
        status != NEBULA_OK) {
      return status;
    }

    std::string boot;
    if (!ensure_embedded_boot(game_dir, version_dir, boot, error)) return NEBULA_E_IO;

    stage("natives");
    if (int32_t status = ensure_natives(natives_dir, profile, error); status != NEBULA_OK) {
      return status;
    }

    stage("assets");
    std::string index_id;
    int assets = 0;
    int fetched_assets = 0;
    if (int32_t status =
            ensure_assets(assets_root, profile, index_id, assets, fetched_assets, error);
        status != NEBULA_OK) {
      return status;
    }

    const std::string jar_id =
        nebula::trim(profile.string_or("jar")).empty()
            ? std::string(kSteinProfile)
            : nebula::trim(profile.string_or("jar"));
    const std::string client_jar =
        nebula::path_join(nebula::path_join(versions, jar_id), jar_id + ".jar");
    if (!file_exists(client_jar)) {
      error = "the patched 1.8.9 jar is missing: " + client_jar;
      return NEBULA_E_INTEGRITY;
    }
    classpath.push_back(client_jar);
    if (!boot.empty()) classpath.insert(classpath.begin(), boot);

    std::string list;
    for (const std::string& entry : classpath) {
      if (!list.empty()) list += ",";
      list += nebula::json_quote(entry);
    }
    report("assets", "ready", 1, 1);
    out = "{\"prepared\":true,\"id\":" + nebula::json_quote(kSteinProfile) +
          ",\"minecraft\":" + nebula::json_quote(kGameVersion) +
          ",\"stein\":" + nebula::json_quote(kSteinInstallerVersion) +
          ",\"bridge\":" + nebula::json_quote(kSteinBridgeVersion) +
          ",\"loader\":" + nebula::json_quote(kSteinLoaderVersion) +
          ",\"assetIndex\":" + nebula::json_quote(index_id) +
          ",\"assetsDir\":" + nebula::json_quote(assets_root) +
          ",\"nativesDir\":" + nebula::json_quote(natives_dir) +
          ",\"clientJar\":" + nebula::json_quote(client_jar) +
          ",\"mainClass\":" +
          nebula::json_quote(profile.string_or("mainClass", kLaunchMainClass)) +
          ",\"libraries\":" + std::to_string(libraries) +
          ",\"assets\":" + std::to_string(assets) +
          ",\"downloaded\":" + std::to_string(fetched_libraries + fetched_assets) +
          ",\"classpath\":[" + list + "]}";
    return NEBULA_OK;
  }

  int32_t mc_cancel(std::string& out) {
    cancel_ = true;
    out = "{\"cancelled\":true}";
    return NEBULA_OK;
  }

  // java.install: Stein's Windows x64 Java 25 runtime from its official
  // installer release, checked against the SHA-256 that release publishes,
  // unpacked into the target and started once to prove it is Java 25.
  int32_t java_install(const JsonValue& args, std::string& out, std::string& error) {
    std::string target = nebula::trim(args.string_or("dir"));
    if (target.empty()) {
      const std::string install = host().path("install");
      if (install.empty()) {
        error = "the host named no installation folder";
        return NEBULA_E_STATE;
      }
      target = nebula::path_join(nebula::path_join(install, "runtime"), "stein-25");
    }
    const std::string cache = host().path("cache");
    if (cache.empty()) {
      error = "the host named no cache folder";
      return NEBULA_E_STATE;
    }
    if (make_dir(cache, error) != NEBULA_OK) return NEBULA_E_IO;
    const std::string name =
        std::string("runtime-windows-") + kSteinInstallerVersion + ".zip";
    const std::string archive = nebula::path_join(cache, name);
    bool fetched = false;
    int32_t status =
        fetch_sha256(kSteinRuntimeURL, archive, kSteinRuntimeSha256, 0, fetched, error);
    if (status != NEBULA_OK) {
      error = "the Stein Java 25 runtime cannot be downloaded: " + error;
      return NEBULA_E_NETWORK;
    }
    status = ensure_runtime(target, archive, error);
    if (status != NEBULA_OK) return status;
    JsonValue find_args;
    find_args.kind = JsonValue::Kind::Object;
    find_args.object.emplace_back("path", string_value(target));
    std::string found;
    if (int32_t first = java_find(find_args, found, error); first != NEBULA_OK) {
      error = "the downloaded Java 25 runtime cannot be used: " + error;
      return first;
    }
    out = "{\"installed\":true,\"archive\":" + nebula::json_quote(name) +
          ",\"java\":" + found + "}";
    return NEBULA_OK;
  }

  // client.install: the published Nebula Client .steinmod, whose SHA-256 comes
  // from the release database Core has read. It is installed inside the Stein
  // runtime (versions/1.8.9-SteinLoader/nebula/), never in mods/: its own
  // steinmod.json and its embedded Stein Loader Boot are checked before a byte
  // is copied. The record the launcher and the client share is written from the
  // file that is now on disk, never from the package's name.
  int32_t client_install(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    const std::string url = nebula::trim(args.string_or("url"));
    const std::string digest = nebula::lower(nebula::trim(args.string_or("sha256")));
    const std::string version = nebula::trim(args.string_or("version"));
    if (game_dir.empty() || url.empty()) {
      error = "client.install needs the game folder and the package address";
      return NEBULA_E_ARGUMENT;
    }
    if (!nebula::is_hex_digest(digest)) {
      error = "client.install needs the SHA-256 the release database states";
      return NEBULA_E_ARGUMENT;
    }
    const std::string cache = host().path("cache");
    if (cache.empty()) {
      error = "the host named no cache folder";
      return NEBULA_E_STATE;
    }
    if (make_dir(cache, error) != NEBULA_OK) return NEBULA_E_IO;
    // A caller that names a version pins the package it asked for; a caller
    // that names none takes the version the package carries in its own
    // steinmod.json, and the cached copy is then named by its digest.
    const std::string pinned = nebula::starts_with(version, "v") ? version.substr(1) : version;
    const std::string cached_name =
        pinned.empty() ? "NebulaClient-" + digest.substr(0, 12) + ".steinmod"
                       : "NebulaClient-" + pinned + ".steinmod";
    std::string archive = nebula::path_join(cache, cached_name);
    const int64_t size = args.integer_or("size", 0);
    const auto download = [&](std::string_view source) {
      std::string request = "{\"url\":" + nebula::json_quote(source) +
                            ",\"dest\":" + nebula::json_quote(archive) +
                            ",\"sha256\":" + nebula::json_quote(digest);
      if (size > 0) request += ",\"size\":" + std::to_string(size);
      std::string answer;
      return bridge("Nebula.Network", "download", request + "}", answer, error);
    };
    int32_t status = download(url);
    if (status != NEBULA_OK) {
      // The rolling GitHub release carries the same package. Check it against
      // the same digest, including when the release is changing.
      const std::string mirror =
          "https://github.com/artem205455/Nebula-Client/releases/download/"
          "client-stable/NebulaClient.steinmod";
      const std::string mirror_name =
          pinned.empty() ? "NebulaClient-" + digest.substr(0, 12) + "-github.steinmod"
                         : "NebulaClient-" + pinned + "-github.steinmod";
      archive = nebula::path_join(cache, mirror_name);
      status = download(mirror);
    }
    if (status != NEBULA_OK) {
      error = "the client package cannot be downloaded: " + error;
      return status;
    }
    // The manifest inside the mod is read before anything is written to mods/:
    // a jar that is not the Nebula Stein mod is refused, not installed.
    std::string manifest_text;
    if (zip_read(archive, "steinmod.json", manifest_text, error) != NEBULA_OK) {
      error = "the client package carries no steinmod.json: " + error;
      return NEBULA_E_INTEGRITY;
    }
    const auto steinmod = nebula::parse_json(manifest_text, nullptr);
    if (!steinmod || !steinmod->is_object() ||
        steinmod->string_or("id") != "nebula" ||
        steinmod->string_or("entry") != "com.nebula.client.Nebula") {
      error = "the client package is not the Nebula Stein mod";
      return NEBULA_E_INTEGRITY;
    }
    const std::string mod_version = nebula::trim(steinmod->string_or("version"));
    const std::string name = pinned.empty() ? mod_version : pinned;
    if (name.empty()) {
      error = "the client package names no version";
      return NEBULA_E_INTEGRITY;
    }
    if (!mod_version.empty() && mod_version != name) {
      error = "the client package is version " + mod_version + ", not " + name;
      return NEBULA_E_INTEGRITY;
    }
    JsonValue entries;
    if (zip_entries(archive, entries, error) != NEBULA_OK) return NEBULA_E_INTEGRITY;
    bool entry = false;
    bool bundles_game = false;
    bool boot_class = false;
    bool boot_result = false;
    for (const JsonValue& item : entries.array) {
      const std::string file_name = item.string_or("name");
      if (file_name == "com/nebula/client/Nebula.class") entry = true;
      if (file_name == kClientBootClass) boot_class = true;
      if (file_name == kClientBootResult) boot_result = true;
      if (nebula::starts_with(file_name, "net/minecraft/") ||
          nebula::starts_with(file_name, "net/minecraftforge/")) {
        bundles_game = true;
      }
    }
    if (!entry) {
      error = "the client package carries no com/nebula/client/Nebula.class";
      return NEBULA_E_INTEGRITY;
    }
    if (!boot_class || !boot_result) {
      error = "the client package carries no Stein Loader Boot for the embedded runtime";
      return NEBULA_E_INTEGRITY;
    }
    if (bundles_game) {
      error = "the client package bundles game classes; it must be the mod alone";
      return NEBULA_E_INTEGRITY;
    }
    const std::string relative = client_embedded_relative();
    const std::string jar = nebula::path_join(game_dir, relative);
    if (make_dir(nebula::parent_path(jar), error) != NEBULA_OK) {
      return NEBULA_E_IO;
    }
    if (!copy_file_atomic(archive, jar, error)) return NEBULA_E_IO;
    uint64_t bytes = 0;
    bool directory = false;
    if (!stat_file(jar, bytes, directory) || directory || bytes == 0) {
      error = "the embedded client is not on disk after the copy: " + jar;
      return NEBULA_E_INTEGRITY;
    }
    std::string jar_digest;
    if (digest_file(jar, "sha256", jar_digest, error) != NEBULA_OK) {
      return NEBULA_E_INTEGRITY;
    }
    // The client used to live in mods/NebulaClient.steinmod. That file is the
    // launcher's, and it is removed now that the client lives in the runtime.
    remove_separate_mods(game_dir);
    // The record the client reads (integrity/InstallRecord.java): `jar` is the
    // .steinmod path relative to the game folder, `sha256` is the package's
    // digest and `jarSha256` is the installed file's, which is what the client
    // hashes its own file against.
    const std::string record =
        "{\"product\":\"Nebula Client\",\"version\":" + nebula::json_quote(name) +
        ",\"channel\":\"stable\",\"format\":\"jar\",\"jar\":" + nebula::json_quote(relative) +
        ",\"sha256\":" + nebula::json_quote(digest) +
        ",\"jarSize\":" + std::to_string(bytes) +
        ",\"jarSha256\":" + nebula::json_quote(jar_digest) + "}";
    std::string record_answer;
    std::string record_error;
    if (bridge("Nebula.Storage", "record.save",
               "{\"name\":\"client\",\"json\":" + record + "}", record_answer,
               record_error) != NEBULA_OK) {
      error = "the client record cannot be written: " + record_error;
      return NEBULA_E_IO;
    }
    out = "{\"version\":" + nebula::json_quote(name) + ",\"jar\":" + nebula::json_quote(jar) +
          ",\"sha256\":" + nebula::json_quote(jar_digest) + ",\"record\":" + record + "}";
    return NEBULA_OK;
  }

  // -------------------------------------------------------------------------
  // The one folder a removal is allowed to touch
  // -------------------------------------------------------------------------

  int32_t zip_entries(const std::string& archive, JsonValue& entries, std::string& error) const {
    std::string answer;
    if (bridge("Nebula.Network", "zip.entries",
               "{\"archive\":" + nebula::json_quote(archive) + "}", answer, error) != NEBULA_OK) {
      return NEBULA_E_ARGUMENT;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    const JsonValue* list = document && document->is_object() ? document->get("entries") : nullptr;
    if (list == nullptr || !list->is_array()) {
      error = "the archive's entries cannot be read";
      return NEBULA_E_ARGUMENT;
    }
    entries = *list;
    return NEBULA_OK;
  }

  // The version the launcher prepared is the one folder a removal deletes, with
  // the Stein libraries the official installer put beside it and the profile
  // entry it wrote. Worlds, mods, resource packs, screenshots and the client's
  // own settings live beside it and are never a target.
  int32_t profile_remove(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    if (game_dir.empty()) {
      error = "profile.remove needs the game folder";
      return NEBULA_E_ARGUMENT;
    }
    const std::string versions = nebula::path_join(game_dir, "versions");
    const std::string folder = nebula::path_join(versions, kSteinProfile);
    if (!nebula::path_is_inside(versions, folder)) {
      error = "the profile folder is not inside versions/";
      return NEBULA_E_STATE;
    }
    std::error_code filesystem_error;
    const bool existed = std::filesystem::is_directory(nebula::fs_path(folder), filesystem_error);
    filesystem_error.clear();
    std::filesystem::remove_all(nebula::fs_path(folder), filesystem_error);
    if (filesystem_error) {
      error = "the profile folder cannot be removed: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
    remove_separate_mods(game_dir);
    const std::string libraries =
        nebula::path_join(nebula::path_join(nebula::path_join(game_dir, "libraries"),
                                            "dev"), "xavier");
    const std::string stein_libraries = nebula::path_join(libraries, "stein");
    if (nebula::path_is_inside(nebula::path_join(game_dir, "libraries"), stein_libraries)) {
      filesystem_error.clear();
      std::filesystem::remove_all(nebula::fs_path(stein_libraries), filesystem_error);
    }
    for (const char* profile_file :
         {"launcher_profiles.json", "launcher_profiles_microsoft_store.json"}) {
      const std::string path = nebula::path_join(game_dir, profile_file);
      std::string text;
      if (!read_text(path, text)) continue;
      const auto document = nebula::parse_json(text, nullptr);
      if (!document || !document->is_object()) continue;
      JsonValue root = *document;
      JsonValue* profiles = nullptr;
      for (auto& field : root.object) {
        if (field.first == "profiles") {
          profiles = &field.second;
          break;
        }
      }
      if (profiles == nullptr || !profiles->is_object()) continue;
      bool removed = false;
      std::vector<std::pair<std::string, JsonValue>> kept;
      for (auto& field : profiles->object) {
        if (field.first == kSteinProfileName) {
          removed = true;
          continue;
        }
        kept.push_back(std::move(field));
      }
      if (!removed) continue;
      profiles->object = std::move(kept);
      std::string write_error;
      write_text(path, nebula::json_write(root), write_error);
    }
    out = std::string("{\"removed\":") + (existed ? "true" : "false") +
          ",\"path\":" + nebula::json_quote(folder) + "}";
    return NEBULA_OK;
  }

  // -------------------------------------------------------------------------
  // The client package's own checksum manifest
  // -------------------------------------------------------------------------
  // The package ships `nebula-files.json`: every file it installs, with the
  // size and the SHA-256 of each. It is kept beside the client's record as
  // `.nebula/client-files.json`, and it is what an integrity pass reads. The
  // checks here do not go through the host, so the module's own vectors can
  // exercise them on any machine.
  struct FilesReport {
    std::string status = "unchecked";
    std::string detail;
    int checked = 0;
    int mismatched = 0;
    int missing = 0;
    int extra = 0;
    std::vector<std::string> problems;
  };

  static std::string files_manifest_path(const std::string& game_dir) {
    return nebula::path_join(nebula::path_join(game_dir, ".nebula"), "client-files.json");
  }

  static void note_problem(FilesReport& report, const std::string& problem) {
    for (const std::string& known : report.problems) {
      if (known == problem) return;
    }
    // A manifest that named a thousand files must not become a thousand lines
    // in the window: the count stays exact and the list is bounded.
    if (report.problems.size() < 24) report.problems.push_back(problem);
  }

  static int32_t read_files_manifest(const std::string& game_dir, JsonValue& manifest,
                                     std::string& error) {
    std::string text;
    {
      std::ifstream input(nebula::fs_path(files_manifest_path(game_dir)), std::ios::binary);
      if (!input) {
        error = "the client package's checksum manifest is not installed";
        return NEBULA_E_NOT_FOUND;
      }
      text.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    if (text.empty()) {
      error = "the client package's checksum manifest is empty";
      return NEBULA_E_INTEGRITY;
    }
    const auto document = nebula::parse_json(text, nullptr);
    if (!document || !document->is_object()) {
      error = "the client package's checksum manifest is not a JSON object";
      return NEBULA_E_INTEGRITY;
    }
    const JsonValue* files = document->get("files");
    if (files == nullptr || !files->is_array()) {
      error = "the client package's checksum manifest names no file";
      return NEBULA_E_INTEGRITY;
    }
    manifest = *document;
    return NEBULA_OK;
  }

  // Every file the manifest names, hashed on disk, and every Nebula jar in
  // `mods/` the manifest does not: a file that is missing, one that changed,
  // and one that this launcher did not install are three different sentences.
  static int32_t check_files(const std::string& game_dir, FilesReport& report,
                             std::string& error) {
    report = FilesReport{};
    JsonValue manifest;
    const int32_t status = read_files_manifest(game_dir, manifest, error);
    if (status != NEBULA_OK) {
      // An installation with no manifest is not an installation that passed:
      // the jar can still be checked, and this is what the window says.
      report.status = status == NEBULA_E_NOT_FOUND ? "unchecked" : "mismatch";
      report.detail = error;
      if (status != NEBULA_E_NOT_FOUND) note_problem(report, error);
      error.clear();
      return NEBULA_OK;
    }
    std::vector<std::string> named;
    const JsonValue* files = manifest.get("files");
    for (const JsonValue& entry : files->array) {
      if (!entry.is_object()) {
        report.mismatched += 1;
        note_problem(report, "the checksum manifest has an entry that is not an object");
        continue;
      }
      const std::string relative = nebula::trim(entry.string_or("path"));
      const std::string digest = nebula::lower(nebula::trim(entry.string_or("sha256")));
      const int64_t size = entry.integer_or("size", 0);
      if (relative.empty() || !nebula::is_hex_digest(digest)) {
        report.mismatched += 1;
        note_problem(report, "the checksum manifest has an entry without a path and a SHA-256");
        continue;
      }
      // A manifest may not reach outside the game folder, and one that tries is
      // a refusal rather than a file that is read.
      const auto target = nebula::safe_join(game_dir, relative);
      if (!target) {
        report.mismatched += 1;
        note_problem(report, "the checksum manifest names a path outside the game folder: " +
                                 relative);
        continue;
      }
      named.push_back(*target);
      std::error_code filesystem_error;
      if (!std::filesystem::is_regular_file(nebula::fs_path(*target), filesystem_error)) {
        report.missing += 1;
        note_problem(report, relative + " is missing");
        continue;
      }
      const auto present = std::filesystem::file_size(nebula::fs_path(*target), filesystem_error);
      if (filesystem_error || (size > 0 && present != static_cast<uint64_t>(size))) {
        report.mismatched += 1;
        note_problem(report, relative + " is not the size the manifest states");
        continue;
      }
      const std::string actual = nebula::file_digest(*target, nebula::DigestKind::Sha256);
      if (!nebula::constant_time_equal(actual, digest)) {
        report.mismatched += 1;
        note_problem(report, relative + " does not match its SHA-256");
        continue;
      }
      report.checked += 1;
    }

    // The launcher owns the Nebula jars in mods/: one there that the manifest
    // does not name is a file of an older client, and it is reported rather
    // than deleted here.
    const std::string mods = nebula::path_join(game_dir, "mods");
    std::error_code filesystem_error;
    if (std::filesystem::is_directory(nebula::fs_path(mods), filesystem_error)) {
      for (const auto& entry : std::filesystem::directory_iterator(nebula::fs_path(mods),
                                                                   filesystem_error)) {
        if (filesystem_error) break;
        std::error_code entry_error;
        if (!entry.is_regular_file(entry_error)) continue;
        const std::string name = nebula::utf8_path(entry.path().filename());
        if (!nebula::starts_with(name, "NebulaClient")) continue;
        const std::string path = nebula::utf8_path(entry.path());
        bool known = false;
        for (const std::string& candidate : named) {
          if (nebula::equal_fold(candidate, path)) {
            known = true;
            break;
          }
        }
        if (known) continue;
        report.extra += 1;
        note_problem(report, "mods/" + name + " is not part of this client package");
      }
    }

    const bool clean = report.mismatched == 0 && report.missing == 0 && report.extra == 0;
    report.status = clean ? "ok" : "mismatch";
    if (clean) {
      report.detail = "every file of the client package matches its manifest (" +
                      std::to_string(report.checked) + " checked)";
    } else {
      std::string detail = std::to_string(report.mismatched) + " file(s) do not match";
      if (report.missing > 0) detail += ", " + std::to_string(report.missing) + " are missing";
      if (report.extra > 0) detail += ", " + std::to_string(report.extra) + " are not part of it";
      report.detail = detail;
    }
    error.clear();
    return NEBULA_OK;
  }

  static std::string report_json(const FilesReport& report) {
    std::string problems;
    for (const std::string& problem : report.problems) {
      if (!problems.empty()) problems += ",";
      problems += nebula::json_quote(problem);
    }
    return "{\"status\":" + nebula::json_quote(report.status) +
           ",\"detail\":" + nebula::json_quote(report.detail) +
           ",\"checked\":" + std::to_string(report.checked) +
           ",\"mismatched\":" + std::to_string(report.mismatched) +
           ",\"missing\":" + std::to_string(report.missing) +
           ",\"extra\":" + std::to_string(report.extra) +
           ",\"problems\":[" + problems + "]}";
  }

  int32_t selftest(std::string& out, std::string& error) {
    std::string path;
    const bool maven = maven_relative_path("dev.xavier.stein:steinloader:0.2.6", path, error) &&
                       path == "dev/xavier/stein/steinloader/0.2.6/steinloader-0.2.6.jar";
    std::string classifier;
    const bool natives =
        maven_relative_path("dev.xavier.stein.lwjgl:lwjgl-natives-windows:3.4.3", classifier,
                            error) &&
        classifier == "dev/xavier/stein/lwjgl/lwjgl-natives-windows/3.4.3/"
                      "lwjgl-natives-windows-3.4.3.jar";
    std::string refused_path;
    const bool refusal = !maven_relative_path("a:b:1:../escape", refused_path, error);

    std::string version;
    int major = 0;
    const bool twentyfive = parse_java_version("openjdk version \"25.0.1\" 2025-10-21\n", version,
                                                major) &&
                            version == "25.0.1" && major == 25;
    const bool eight = parse_java_version("java version \"1.8.0_391\"\n", version, major) &&
                       major == 8;
    std::string nothing;
    const bool unreadable = !parse_java_version("java version \"\"\n", nothing, major);

    JsonValue template_value;
    template_value.kind = JsonValue::Kind::Array;
    template_value.array.push_back(string_value("--username"));
    template_value.array.push_back(string_value("${name}"));
    JsonValue values;
    values.kind = JsonValue::Kind::Object;
    values.object.emplace_back("name", string_value("Steve"));
    std::vector<std::string> expanded;
    const bool arguments = expand_template(template_value, values, error, expanded) &&
                           expanded.size() == 2 && expanded[1] == "Steve" &&
                           !expand_template(template_value, JsonValue{}, error, expanded);

    const bool jvm =
        refused_jvm_argument("-cp") && refused_jvm_argument("-classpath=x.jar") &&
        refused_jvm_argument("--module") &&
        !refused_jvm_argument("-Dsteinbridge.gfx.api=opengl");

    // The profile Stein's official installer writes: the id, the main class and
    // the libraries are what this launcher starts. An old Forge profile is not
    // accepted as a Stein one.
    const auto published = nebula::parse_json(
        "{\"id\":\"1.8.9-SteinLoader\","
        "\"mainClass\":\"dev.xavier.stein.bridge.launch.Main\","
        "\"libraries\":[{\"name\":\"dev.xavier.stein:steinloader:0.2.6\"}]}", nullptr);
    const auto legacy = nebula::parse_json(
        "{\"id\":\"1.8.9-forge\","
        "\"mainClass\":\"net.minecraft.launchwrapper.Launch\","
        "\"libraries\":[{\"name\":\"net.minecraftforge:forge:1.8.9-11.15.1.2318\"}]}", nullptr);
    const bool profile =
        published && stein_profile_ok(*published) && legacy && !stein_profile_ok(*legacy);
    const bool pinned = nebula::is_hex_digest(kSteinInstallerSha256) &&
                        nebula::is_hex_digest(kSteinRuntimeSha256) &&
                        std::string(kSteinProfile) == "1.8.9-SteinLoader" &&
                        std::string(kLaunchMainClass) ==
                            "dev.xavier.stein.bridge.launch.Main" &&
                        std::string(kClientModFile) == "NebulaClient.steinmod";
    const bool embedded = std::string(kClientDir) == "nebula" &&
                          std::string(kClientBootDir) == "boot" &&
                          std::string(kClientRuntimeFile) == "NebulaClient.jar" &&
                          std::string(kClientBootClass) ==
                              "dev/xavier/stein/loader/Boot.class" &&
                          std::string(kClientBootResult) ==
                              "dev/xavier/stein/loader/Boot$Result.class";

    // The embedded runtime: the client lives in the Stein version folder, and
    // mods/ holds neither a separate client nor a separate Stein jar. A launch
    // puts the extracted Stein Loader boot first on the class path and always
    // asks Stein GFX for OpenGL.
    const std::string expected_relative = nebula::path_join(
        nebula::path_join(nebula::path_join("versions", kSteinProfile), kClientDir),
        kClientRuntimeFile);
    const std::string scratch = nebula::path_join(
        nebula::utf8_path(std::filesystem::temp_directory_path()), "nebula-minecraft-selftest");
    std::error_code fixture_error;
    std::filesystem::remove_all(nebula::fs_path(scratch), fixture_error);
    auto write_fixture = [](const std::string& path, const std::string& text) {
      std::error_code ignored;
      std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(path)), ignored);
      std::ofstream output(nebula::fs_path(path), std::ios::binary | std::ios::trunc);
      if (!output) return false;
      output << text;
      return static_cast<bool>(output);
    };
    auto exists = [](const std::string& path) {
      std::error_code ignored;
      return std::filesystem::is_regular_file(nebula::fs_path(path), ignored);
    };
    const std::string mods = nebula::path_join(scratch, "mods");
    const std::string old_steinmod = nebula::path_join(mods, "NebulaClient.steinmod");
    const std::string old_jar = nebula::path_join(mods, "NebulaClient-1.0.0.jar");
    const std::string old_bridge = nebula::path_join(mods, "SteinBridge-0.1.40.jar");
    const std::string player_mod = nebula::path_join(mods, "othermod-1.0.jar");
    const bool fixture = write_fixture(old_steinmod, "legacy") &&
                         write_fixture(old_jar, "legacy") &&
                         write_fixture(old_bridge, "legacy") &&
                         write_fixture(player_mod, "player");
    const std::vector<std::string> before_cleanup = separate_mod_files(scratch);
    remove_separate_mods(scratch);
    const std::vector<std::string> after_cleanup = separate_mod_files(scratch);
    const bool mods_clean = fixture && before_cleanup.size() == 3 && after_cleanup.empty() &&
                            !exists(old_steinmod) && !exists(old_jar) && !exists(old_bridge) &&
                            exists(player_mod);

    // The client check hashes the embedded jar and also reports a separate
    // Nebula or Stein file in mods/, so a stray file cannot pass as healthy.
    const std::string embedded_jar =
        nebula::path_join(nebula::path_join(nebula::path_join(nebula::path_join(scratch, "versions"),
                                                             kSteinProfile),
                                           kClientDir),
                          kClientRuntimeFile);
    std::string jar_digest;
    std::string digest_error;
    const bool hashed = write_fixture(embedded_jar, "embedded client") &&
                        digest_file(embedded_jar, "sha256", jar_digest, digest_error) == NEBULA_OK;
    std::string sha1_digest;
    const bool sha1_ok = hashed &&
                         digest_file(embedded_jar, "sha1", sha1_digest, digest_error) == NEBULA_OK &&
                         sha1_digest == "29247193ae1416fbb71a854ff748b3e0067cd277";
    auto run_client_check = [this, &scratch](const std::string& digest) {
      const std::string check_args = "{\"gameDir\":" + nebula::json_quote(scratch) +
                                     ",\"version\":\"1.0.0\",\"sha256\":" +
                                     nebula::json_quote(digest) + "}";
      const auto parsed_args = nebula::parse_json(check_args, nullptr);
      std::string check_text;
      std::string check_error;
      if (!parsed_args || client_check(*parsed_args, check_text, check_error) != NEBULA_OK) {
        return JsonValue{};
      }
      return nebula::parse_json(check_text, nullptr).value_or(JsonValue{});
    };
    const JsonValue clean_check = hashed ? run_client_check(jar_digest) : JsonValue{};
    const JsonValue* clean_files = clean_check.get("files");
    const bool client_clean = clean_check.is_object() &&
                              clean_check.bool_or("installed", false) &&
                              clean_check.bool_or("healthy", false) &&
                              clean_files != nullptr &&
                              clean_files->integer_or("extra", -1) == 0;
    const bool stray_written = write_fixture(old_steinmod, "legacy");
    const JsonValue stray_check =
        hashed && stray_written ? run_client_check(jar_digest) : JsonValue{};
    const JsonValue* stray_files = stray_check.get("files");
    const bool stray_detected =
        stray_check.is_object() && stray_check.bool_or("installed", false) &&
        !stray_check.bool_or("healthy", true) && stray_files != nullptr &&
        stray_files->integer_or("extra", 0) == 1 &&
        stray_files->string_or("detail") ==
            "mods/NebulaClient.steinmod is a separate Nebula/Stein file in mods/";
    remove_separate_mods(scratch);
    const JsonValue repaired_check = hashed ? run_client_check(jar_digest) : JsonValue{};
    const bool client_repaired =
        repaired_check.is_object() && repaired_check.bool_or("healthy", false);
    const bool client_check_ok =
        hashed && client_clean && stray_detected && client_repaired;

    const std::string boot = nebula::path_join(
        nebula::path_join(nebula::path_join(nebula::path_join(scratch, "versions"), kSteinProfile),
                          kClientDir),
        kClientBootDir);
    const std::string stein_loader =
        nebula::path_join(nebula::path_join(nebula::path_join(scratch, "libraries"),
                                            "dev/xavier/stein/steinloader/0.2.6"),
                          "steinloader-0.2.6.jar");
    const std::string game_jar =
        nebula::path_join(nebula::path_join(nebula::path_join(scratch, "versions"), kSteinProfile),
                          std::string(kSteinProfile) + ".jar");
    const bool boot_fixture =
        write_fixture(nebula::path_join(boot, kClientBootClass), "boot") &&
        write_fixture(nebula::path_join(boot, kClientBootResult), "boot");
    const std::string launch_args =
        std::string("{\"java\":\"/java/bin/java\",\"memoryMB\":2048,\"width\":854,") +
        "\"height\":480,\"gameDir\":" + nebula::json_quote(scratch) +
        ",\"assetsDir\":" + nebula::json_quote(nebula::path_join(scratch, "assets")) +
        ",\"username\":\"Steve\",\"accessToken\":\"selftest-token\",\"uuid\":\"uuid\"" +
        ",\"classpath\":[" + nebula::json_quote(stein_loader) + "," +
        nebula::json_quote(game_jar) + "]" +
        ",\"jvmArgs\":[\"-Dsteinbridge.gfx.api=vulkan\",\"-XX:+UseG1GC\"]}";
    const auto launch_input = nebula::parse_json(launch_args, nullptr);
    std::string launch_text;
    std::string launch_error;
    const bool launch_built =
        boot_fixture && launch_input &&
        launch_command(*launch_input, launch_text, launch_error) == NEBULA_OK;
    const auto launched = launch_built ? nebula::parse_json(launch_text, nullptr) : std::nullopt;
    bool boot_first = false;
    bool opengl_only = false;
    bool player_flag = false;
    bool classpath_clean = true;
    if (launched && launched->is_object()) {
      const JsonValue* argv = launched->get("argv");
      if (argv != nullptr && argv->is_array()) {
        const std::string separator = nebula::path_separator() == '\\' ? ";" : ":";
        for (size_t index = 0; index < argv->array.size(); ++index) {
          const JsonValue& entry = argv->array[index];
          if (!entry.is_string()) continue;
          if (entry.text == kSteinGfxOpenGL) opengl_only = true;
          if (entry.text.rfind("-Dsteinbridge.gfx.api=", 0) == 0 &&
              entry.text != kSteinGfxOpenGL) {
            opengl_only = false;
          }
          if (entry.text == "-XX:+UseG1GC") player_flag = true;
          if (entry.text == "-cp" && index + 1 < argv->array.size()) {
            const std::string classpath = argv->array[index + 1].text;
            const size_t boot_at = classpath.find(boot);
            const size_t loader_at = classpath.find("steinloader");
            boot_first = nebula::starts_with(classpath, boot + separator) &&
                         boot_at != std::string::npos &&
                         (loader_at == std::string::npos || boot_at < loader_at);
            if (classpath.find(nebula::path_join(scratch, "mods")) != std::string::npos) {
              classpath_clean = false;
            }
          }
        }
      }
    }
    const bool embedded_launch =
        launch_built && boot_first && opengl_only && player_flag && classpath_clean;
    std::filesystem::remove_all(nebula::fs_path(scratch), fixture_error);

    // A failure names the vector that failed: "the module failed its own
    // vectors" is a sentence that costs another CI round to understand.
    std::string failed;
    auto note = [&failed](bool ok, const char* name) {
      if (ok) return;
      if (!failed.empty()) failed += ", ";
      failed += name;
    };
    note(maven, "maven");
    note(natives, "natives");
    note(refusal, "refusal");
    note(twentyfive, "java25");
    note(eight, "java8-parse");
    note(unreadable, "java-unreadable");
    note(arguments, "arguments");
    note(jvm, "jvm");
    note(profile, "profile");
    note(pinned, "pinned");
    note(embedded, "embedded");
    note(client_embedded_relative() == expected_relative, "embedded-path");
    note(mods_clean, "mods-clean");
    note(sha1_ok, "minecraft-sha1");
    note(client_check_ok, "client-check");
    note(embedded_launch, "embedded-launch");

    // The install's own vectors: the shares add up to the whole bar, a library
    // rule is read the way Mojang means it, and a percentage never carries a
    // storm of decimals.
    double shares = 0;
    for (const Stage& entry : kStages) shares += entry.weight;
    note(shares == 100, "stages");
    const auto windows_rule = nebula::parse_json(
        "{\"rules\":[{\"action\":\"allow\",\"os\":{\"name\":\"windows\"}}]}", nullptr);
    const auto mac_rule = nebula::parse_json(
        "{\"rules\":[{\"action\":\"allow\",\"os\":{\"name\":\"osx\"}}]}", nullptr);
    note(windows_rule && allowed_on_windows(*windows_rule) && mac_rule &&
             !allowed_on_windows(*mac_rule),
         "library-rules");
    const auto plain_library = nebula::parse_json("{\"name\":\"a:b:1\"}", nullptr);
    note(plain_library && allowed_on_windows(*plain_library), "library-rules-plain");
    note(number(41.256) == "41.26" && number(-3) == "0.00" && number(100) == "100.00" &&
             number(0) == "0.00",
         "percent");
    note(status_of("the host answered 404: no") == NEBULA_E_NOT_FOUND &&
             status_of("the host answered 500: no") == NEBULA_E_NETWORK,
         "status");
    if (!failed.empty()) {
      error = "failed: " + failed;
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"module\":\"Nebula.Minecraft\",\"abi\":" + std::to_string(NEBULA_ABI_VERSION) +
          ",\"maven\":true,\"java\":true,\"arguments\":true,\"jvm\":true,\"stein\":true"
          ",\"install\":true,\"stages\":5}";
    return NEBULA_OK;
  }

  // The cancellation of a preparation. It is one atomic flag read between two
  // files, so `mc.cancel` can arrive on another thread without a lock, and a
  // cancelled run stops rather than finishing an installation nobody wants.
  std::atomic<bool> cancel_{false};
  // The bar: the stage that is running, its share, and the last percentage the
  // window was told about.
  double base_ = 0;
  double own_ = 0;
  double last_ = 0;
  double last_emitted_ = -1;
  std::chrono::steady_clock::time_point last_emit_{};
};

}  // namespace

NEBULA_EXPORTS(Minecraft)
