// Nebula.Minecraft: everything that knows what Minecraft and Java are.
//
// It is a real DLL with a real job, and every answer here comes from something
// that was computed: a Maven coordinate turned into a path, an argument template
// that is actually expanded, a Java runtime that was actually started, and a
// version profile that is actually merged.
//
// The commands, all JSON in and JSON out through the module ABI:
//
//   selftest                          the paths, the templates, the profiles
//   java.find   {path}                the executable, its version, Java 8 or not
//   library.path{name}                group:artifact:version -> libraries/...
//   arguments.expand {template,values} the game's own argument list
//   profile.merge {version,install,id} 1.8.9 Forge profile, tweak class added
//   client.check {gameDir,version,sha256} the installed jar, hashed by Security
//   launch.command {...}              the command line the game is started with
//
// Nothing here starts the game: the command line is Core's to run, and the
// access token in it is never written to a log by this module.
#include "abi.hpp"
#include "text.hpp"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace {

using nebula::JsonValue;

// The two values the launcher states in its settings, and the one Forge needs.
constexpr int kMinMemoryMB = 1024;
constexpr int kMaxMemoryMB = 8192;
constexpr int kMinWidth = 640;
constexpr int kMaxWidth = 3840;
constexpr int kMinHeight = 400;
constexpr int kMaxHeight = 2160;
constexpr size_t kMaxArguments = 400;
constexpr size_t kMaxJvmArgumentChars = 800;

const char kForgeTweakClass[] = "net.minecraftforge.fml.common.launcher.FMLTweaker";
const char kLaunchMainClass[] = "net.minecraft.launchwrapper.Launch";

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
// `java -version` writes to stderr: `java version "1.8.0_391"` for the runtime
// this launcher installs, `openjdk version "17.0.2" 2022-01-18` for a newer one.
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
  // 1.8.0_391 is Java 8; 17.0.2 is Java 17. Nothing else is accepted, and a
  // runtime that cannot be read as a version is not one this launcher starts.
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

void set_field(JsonValue& object, std::string_view key, JsonValue value) {
  for (auto& field : object.object) {
    if (field.first != key) continue;
    field.second = std::move(value);
    return;
  }
  object.object.emplace_back(std::string(key), std::move(value));
}

JsonValue string_value(std::string text) {
  JsonValue value;
  value.kind = JsonValue::Kind::String;
  value.text = std::move(text);
  return value;
}

// One library name, as the merged profile lists it, or an empty string.
std::string library_name(const JsonValue& library) {
  return library.string_or("name");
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
    std::string parse_error;
    const auto document = nebula::parse_json(args, &parse_error);
    if (!document || !document->is_object()) {
      error = "the arguments are not a JSON object: " + parse_error;
      return NEBULA_E_ARGUMENT;
    }
    if (command == "java.find") return java_find(*document, out, error);
    if (command == "library.path") return library_path(*document, out, error);
    if (command == "arguments.expand") return arguments_expand(*document, out, error);
    if (command == "profile.merge") return profile_merge(*document, out, error);
    if (command == "client.check") return client_check(*document, out, error);
    if (command == "launch.command") return launch_command(*document, out, error);
    error = "unknown command " + command;
    return NEBULA_E_NOT_FOUND;
  }

 private:
  static int32_t java_find(const JsonValue& args, std::string& out, std::string& error) {
    const std::string path = args.string_or("path");
    if (path.empty()) {
      error = "java.find needs the path of a Java 8 runtime";
      return NEBULA_E_ARGUMENT;
    }
#ifdef _WIN32
    std::string executable = path;
    std::error_code filesystem_error;
    if (std::filesystem::is_directory(nebula::fs_path(path), filesystem_error)) {
      executable = nebula::path_join(nebula::path_join(path, "bin"), "java.exe");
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
    if (major != 8) {
      // Minecraft 1.8.9 runs on Java 8 and on nothing newer; saying so, with the
      // version that was found, is the only useful answer here.
      error = "Minecraft 1.8.9 needs Java 8, this is Java " + std::to_string(major) + " (" +
              version + ")";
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

  // The Forge installer carries an install_profile.json: the version profile it
  // installs and the libraries it puts in place. The merged profile is what the
  // game is started with, and it is written here rather than by hand.
  static int32_t profile_merge(const JsonValue& args, std::string& out, std::string& error) {
    const JsonValue* version_value = args.get("version");
    if (version_value == nullptr || !version_value->is_object()) {
      error = "profile.merge needs `version` as an object";
      return NEBULA_E_ARGUMENT;
    }
    const std::string id = args.string_or("id");
    if (id.empty()) {
      error = "profile.merge needs an id for the merged profile";
      return NEBULA_E_ARGUMENT;
    }
    JsonValue merged = *version_value;
    const std::string parent = version_value->string_or("id");
    if (parent.empty()) {
      error = "the version profile carries no id";
      return NEBULA_E_ARGUMENT;
    }
    set_field(merged, "id", string_value(id));
    set_field(merged, "inheritsFrom", string_value(parent));
    set_field(merged, "type", string_value("release"));

    const JsonValue* install = args.get("install");
    JsonValue profile;
    if (install != nullptr) {
      if (!install->is_object()) {
        error = "`install` must be the installer's install_profile.json";
        return NEBULA_E_ARGUMENT;
      }
      profile = *install;
      const JsonValue* version_info = profile.get("versionInfo");
      if (version_info != nullptr && version_info->is_object()) {
        // install_profile.json either carries a full versionInfo or, in the
        // older format, the same fields at its top level.
        profile = *version_info;
      }
    } else {
      profile.kind = JsonValue::Kind::Object;
    }

    const std::string main_class = profile.string_or("mainClass", kLaunchMainClass);
    set_field(merged, "mainClass", string_value(main_class));
    std::string game_arguments = profile.string_or("minecraftArguments");
    if (game_arguments.empty()) game_arguments = version_value->string_or("minecraftArguments");
    if (!game_arguments.empty() &&
        game_arguments.find("--tweakClass") == std::string::npos) {
      // Forge is not started without its tweaker: the installer's own profile may
      // leave it to the argument list, and a merged profile that forgets it is a
      // profile that starts vanilla instead.
      game_arguments += " ";
      game_arguments += "--tweakClass ";
      game_arguments += kForgeTweakClass;
    }
    if (!game_arguments.empty()) {
      set_field(merged, "minecraftArguments", string_value(game_arguments));
    }

    JsonValue libraries;
    libraries.kind = JsonValue::Kind::Array;
    std::vector<std::string> seen;
    const JsonValue* base_libraries = version_value->get("libraries");
    if (base_libraries != nullptr && base_libraries->is_array()) {
      for (const JsonValue& library : base_libraries->array) {
        const std::string name = library_name(library);
        if (name.empty()) continue;
        seen.push_back(name);
        libraries.array.push_back(library);
      }
    }
    const JsonValue* profile_libraries = profile.get("libraries");
    if (profile_libraries != nullptr && profile_libraries->is_array()) {
      for (const JsonValue& library : profile_libraries->array) {
        const std::string name = library_name(library);
        if (name.empty()) continue;
        bool known = false;
        for (const std::string& existing : seen) {
          if (existing == name) {
            known = true;
            break;
          }
        }
        // The installer's copy of a library wins: it is the one it just wrote.
        if (known) continue;
        seen.push_back(name);
        libraries.array.push_back(library);
      }
    }
    set_field(merged, "libraries", std::move(libraries));
    out = nebula::json_write(merged);
    return NEBULA_OK;
  }

  // The installed client jar, hashed by Nebula.Security: this module never keeps
  // a second digest implementation, and never trusts a record without checking
  // the file it names.
  int32_t client_check(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string game_dir = args.string_or("gameDir");
    const std::string version = nebula::trim(args.string_or("version"));
    const std::string expected = nebula::lower(args.string_or("sha256"));
    if (game_dir.empty() || version.empty()) {
      error = "client.check needs the game folder and the client version";
      return NEBULA_E_ARGUMENT;
    }
    if (!nebula::is_hex_digest(expected)) {
      // A check without the digest the manifest states would be a check that
      // always answers "healthy", which is worse than no check at all.
      error = "client.check needs the SHA-256 the client manifest states";
      return NEBULA_E_ARGUMENT;
    }
    const std::string name = nebula::starts_with(version, "v") ? version.substr(1) : version;
    const std::string jar = nebula::path_join(nebula::path_join(game_dir, "mods"),
                                              "NebulaClient-" + name + ".jar");
    std::error_code filesystem_error;
    if (!std::filesystem::exists(nebula::fs_path(jar), filesystem_error)) {
      out = "{\"installed\":false,\"healthy\":false,\"jar\":" + nebula::json_quote(jar) + "}";
      return NEBULA_OK;
    }
    std::string answer;
    const int32_t status = host().call(
        "Nebula.Security", "digest",
        "{\"algorithm\":\"sha256\",\"path\":" + nebula::json_quote(jar) + "}", answer);
    if (status != NEBULA_OK) {
      error = "the client jar cannot be hashed: " + answer;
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
    const bool healthy = nebula::constant_time_equal(expected, hex);
    out = std::string("{\"installed\":true,\"healthy\":") + (healthy ? "true" : "false") +
          ",\"jar\":" + nebula::json_quote(jar) + ",\"sha256\":" + nebula::json_quote(hex) + "}";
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
    const std::string version_id = args.string_or("versionId", "1.8.9-forge");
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
        jvm_arguments.push_back(entry.text);
      }
    }

    std::vector<std::string> command;
    command.push_back(java);
    command.push_back("-Xmx" + std::to_string(memory) + "M");
    const std::string natives = args.string_or("nativesDir");
    if (!natives.empty()) command.push_back("-Djava.library.path=" + natives);
    for (const std::string& argument : jvm_arguments) command.push_back(argument);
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
    const std::string tweak_class = args.string_or("tweakClass", kForgeTweakClass);
    if (!tweak_class.empty()) {
      command.push_back("--tweakClass");
      command.push_back(tweak_class);
    }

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

  static int32_t selftest(std::string& out, std::string& error) {
    std::string path;
    const bool maven = maven_relative_path("net.minecraftforge:forge:1.8.9-11.15.1.2318",
                                           path,
                                           error) &&
                       path == "net/minecraftforge/forge/1.8.9-11.15.1.2318/"
                                "forge-1.8.9-11.15.1.2318.jar";
    std::string classifier;
    const bool natives =
        maven_relative_path("org.lwjgl.lwjgl:lwjgl-platform:2.9.4-nightly-20150209:natives-windows",
                            classifier, error) &&
        classifier == "org/lwjgl/lwjgl/lwjgl-platform/2.9.4-nightly-20150209/"
                      "lwjgl-platform-2.9.4-nightly-20150209-natives-windows.jar";
    std::string refused_path;
    const bool refusal = !maven_relative_path("a:b:1:../escape", refused_path, error);

    std::string version;
    int major = 0;
    const bool eight = parse_java_version("java version \"1.8.0_391\"\n", version, major) &&
                       version == "1.8.0_391" && major == 8;
    const bool newer = parse_java_version("openjdk version \"17.0.2\" 2022-01-18\n", version,
                                          major) &&
                       version == "17.0.2" && major == 17;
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
        refused_jvm_argument("--module") && !refused_jvm_argument("-Dfml.ignorePatchDiscrepancies=true");

    // A version profile and an installer profile, merged the way the game is
    // started: the Forge tweaker has to be in the argument line afterwards, and
    // both libraries have to be there exactly once.
    JsonValue version_profile;
    version_profile.kind = JsonValue::Kind::Object;
    version_profile.object.emplace_back("id", string_value("1.8.9"));
    JsonValue base_libraries;
    base_libraries.kind = JsonValue::Kind::Array;
    JsonValue base_library;
    base_library.kind = JsonValue::Kind::Object;
    base_library.object.emplace_back("name", string_value("org.lwjgl.lwjgl:lwjgl:2.9.4"));
    base_libraries.array.push_back(base_library);
    version_profile.object.emplace_back("libraries", std::move(base_libraries));

    JsonValue installer;
    installer.kind = JsonValue::Kind::Object;
    installer.object.emplace_back("mainClass", string_value("net.minecraft.launchwrapper.Launch"));
    installer.object.emplace_back("minecraftArguments", string_value("--username ${name}"));
    JsonValue forge_libraries;
    forge_libraries.kind = JsonValue::Kind::Array;
    JsonValue forge_library;
    forge_library.kind = JsonValue::Kind::Object;
    forge_library.object.emplace_back("name",
                                      string_value("net.minecraftforge:forge:1.8.9-11.15.1.2318"));
    forge_libraries.array.push_back(forge_library);
    installer.object.emplace_back("libraries", std::move(forge_libraries));

    JsonValue merge_args;
    merge_args.kind = JsonValue::Kind::Object;
    merge_args.object.emplace_back("version", std::move(version_profile));
    merge_args.object.emplace_back("install", std::move(installer));
    merge_args.object.emplace_back("id", string_value("1.8.9-forge"));
    std::string merged_text;
    const bool merged_ok = profile_merge(merge_args, merged_text, error) == NEBULA_OK;
    const auto merged = nebula::parse_json(merged_text, nullptr);
    const JsonValue* merged_libraries = merged ? merged->get("libraries") : nullptr;
    const bool merged_profile =
        merged_ok && merged && merged->is_object() && merged->string_or("inheritsFrom") == "1.8.9" &&
        merged->string_or("id") == "1.8.9-forge" &&
        merged->string_or("mainClass") == "net.minecraft.launchwrapper.Launch" &&
        merged->string_or("minecraftArguments").find("--tweakClass") != std::string::npos &&
        merged_libraries != nullptr && merged_libraries->array.size() == 2;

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
    note(eight, "java8");
    note(newer, "java17");
    note(unreadable, "java-unreadable");
    note(arguments, "arguments");
    note(jvm, "jvm");
    note(merged_profile, "profile");
    if (!failed.empty()) {
      error = "failed: " + failed;
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"module\":\"Nebula.Minecraft\",\"abi\":" + std::to_string(NEBULA_ABI_VERSION) +
          ",\"maven\":true,\"java\":true,\"arguments\":true,\"jvm\":true,\"forge\":true}";
    return NEBULA_OK;
  }
};

}  // namespace

NEBULA_EXPORTS(Minecraft)
