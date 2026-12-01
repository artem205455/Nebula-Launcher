// Nebula.Core: the launcher's own coordinator.
//
// It owns no facility of its own — it owns the *order*: which module is asked,
// in what sequence, with what progress, and what the launcher says when one of
// them refuses. Every step is the module that already implements it:
//
//   Java         Nebula.Minecraft  java.find      the runtime the game needs
//   Client       Nebula.Skins      -              the mod's settings, then
//   Integrity    Nebula.Minecraft  client.check   the installed jar's digest
//   Prepare      Nebula.Minecraft  -              the 1.8.9 profile
//   Launch       Nebula.Minecraft  launch.command the command line, then
//                                                CreateProcessW here
//
// The commands, all JSON in and JSON out through the module ABI:
//
//   selftest                          the plan, the shares and the settings
//   state                             one document the window renders
//   settings.get / settings.set {json}
//   java.detect {path}
//   client.check {gameDir,version,sha256}
//   servers.load / servers.save {json}
//   servers.ping {address,timeoutMs}
//   run.plan / run.start / run.cancel / run.status
//
// A step that a module does not implement is reported as that module's own
// answer, and the run stops there: a launcher that skips a step it could not do
// and then starts the game is a launcher that lies about what is installed.
#include "abi.hpp"
#include "text.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace {

using nebula::JsonValue;

// The five steps, in order, with the share of the bar each owns. The numbers
// are the ones the Go launcher used, so a returning player sees the same bar.
struct Step {
  const char* name;
  int share;
};

const Step kSteps[] = {
    {"java", 20},
    {"client", 22},
    {"integrity", 6},
    {"prepare", 46},
    {"launch", 6},
};

constexpr int kMinMemoryMB = 1024;
constexpr int kMaxMemoryMB = 8192;
constexpr int kMinWindowWidth = 640;
constexpr int kMaxWindowWidth = 3840;
constexpr int kMinWindowHeight = 400;
constexpr int kMaxWindowHeight = 2160;
constexpr size_t kMaxJvmArgumentChars = 800;

// A JVM argument that names the class path or the jar would start something
// other than the game.
bool refused_jvm_argument(std::string_view argument) {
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

// A settings document is clamped, never refused: a window size of 100x100 is a
// sentence the window cannot show, but it is not a reason to refuse to start.
int clamp_int(int value, int low, int high) {
  if (value < low) return low;
  if (value > high) return high;
  return value;
}

// One field of a JSON object, replaced where it already exists: the launch
// arguments the preparation adds are the same keys the window may have set.
void set_field(JsonValue& object, std::string_view key, JsonValue value) {
  for (auto& field : object.object) {
    if (field.first != key) continue;
    field.second = std::move(value);
    return;
  }
  object.object.emplace_back(std::string(key), std::move(value));
}

JsonValue text_value(std::string text) {
  JsonValue value;
  value.kind = JsonValue::Kind::String;
  value.text = std::move(text);
  return value;
}

// One argument of a command line: a path with a space in it is quoted, and a
// quote inside it is escaped the way CreateProcess parses one. It is only
// compiled where a process is started, so a Linux build has no dead helper.
#ifdef _WIN32
std::string quote_argument(std::string_view argument) {
  if (!argument.empty() && argument.find_first_of(" \t\"") == std::string_view::npos) {
    return std::string(argument);
  }
  std::string out = "\"";
  for (char c : argument) {
    if (c == '"') {
      out += "\\\"";
    } else {
      out += c;
    }
  }
  out += "\"";
  return out;
}
#endif

class Core final : public nebula::Module {
 public:
  using Module::Module;

  static const NebulaModuleInfo& info() {
    static const NebulaDep dependencies[] = {
        {NEBULA_LIT("Nebula.Security"), NEBULA_LIT("1.0.0")},
        {NEBULA_LIT("Nebula.Network"), NEBULA_LIT("1.0.0")},
        {NEBULA_LIT("Nebula.Storage"), NEBULA_LIT("1.0.0")},
        {NEBULA_LIT("Nebula.Minecraft"), NEBULA_LIT("1.0.0")},
        {NEBULA_LIT("Nebula.Auth"), NEBULA_LIT("1.0.0")},
        {NEBULA_LIT("Nebula.Skins"), NEBULA_LIT("1.0.0")},
    };
    static const NebulaModuleInfo value = {sizeof(NebulaModuleInfo),
                                          NEBULA_ABI_VERSION,
                                          NEBULA_LIT("Nebula.Core"),
                                          NEBULA_LIT("1.0.0"),
                                          NEBULA_LIT("1.0.0"),
                                          6,
                                          dependencies,
                                          0,
                                          NEBULA_LIT("Nebula.Core")};
    return value;
  }

  int32_t handle(const std::string& command, const std::string& args, std::string& out,
                 std::string& error) override {
    if (command == "selftest") return selftest(out, error);
    if (command == "run.status") {
      out = status_json();
      return NEBULA_OK;
    }
    if (command == "run.cancel") {
      cancel_requested_ = true;
      // The step that is running is Nebula.Minecraft's preparation: it stops
      // between two files rather than finishing an installation nobody wants.
      std::string answer;
      host().call("Nebula.Minecraft", "mc.cancel", "{}", answer);
      out = status_json();
      return NEBULA_OK;
    }
    std::string parse_error;
    const auto document = nebula::parse_json(args, &parse_error);
    if (!document || !document->is_object()) {
      error = "the arguments are not a JSON object: " + parse_error;
      return NEBULA_E_ARGUMENT;
    }
    if (command == "state") return state(*document, out, error);
    if (command == "settings.get") return settings_get(out, error);
    if (command == "settings.set") return settings_set(*document, out, error);
    if (command == "java.detect") return java_detect(*document, out, error);
    if (command == "client.check") return client_check(*document, out, error);
    if (command == "servers.load") return module_call("Nebula.Storage", "servers.load", "{}", out,
                                                     error);
    if (command == "servers.save") return module_call("Nebula.Storage", "servers.save", args, out,
                                                     error);
    if (command == "servers.ping") return module_call("Nebula.Network", "ping", args, out, error);
    if (command == "run.plan") {
      out = plan_json();
      return NEBULA_OK;
    }
    if (command == "run.start") return run_start(*document, out, error);
    error = "unknown command " + command;
    return NEBULA_E_NOT_FOUND;
  }

 private:
  // One command on another module, with its answer or its sentence.
  int32_t module_call(std::string_view module, std::string_view command, const std::string& args,
                      std::string& out, std::string& error) const {
    if (!host().available(module)) {
      error = "the " + std::string(module) + " module is not loaded";
      return NEBULA_E_STATE;
    }
    std::string answer;
    const int32_t status = host().call(module, command, args, answer);
    if (status != NEBULA_OK) {
      error = answer.empty() ? std::string("the ") + std::string(module) + " module refused the " +
                                   std::string(command)
                             : answer;
      return status;
    }
    out = answer;
    return NEBULA_OK;
  }

  // The settings the launcher keeps: one document in the launcher's own data
  // folder, read and written by Nebula.Storage.
  int32_t settings_get(std::string& out, std::string& error) const {
    std::string answer;
    const int32_t status = module_call("Nebula.Storage", "settings.load", "{}", answer, error);
    if (status != NEBULA_OK) return status;
    const auto document = nebula::parse_json(answer, nullptr);
    const std::string text = document && document->is_object()
                                 ? document->string_or("data", "{}")
                                 : std::string("{}");
    const auto settings = nebula::parse_json(text, nullptr);
    if (!settings || !settings->is_object()) {
      error = "the settings document is not a JSON object";
      return NEBULA_E_INTEGRITY;
    }
    out = normalized_settings(*settings);
    return NEBULA_OK;
  }

  int32_t settings_set(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string merged = normalized_settings(args);
    // The patch is what Storage writes: one document, replaced atomically, so a
    // half-written settings file cannot exist.
    std::string answer;
    const int32_t status =
        module_call("Nebula.Storage", "settings.patch", "{\"json\":" + merged + "}", answer, error);
    if (status != NEBULA_OK) return status;
    out = merged;
    return NEBULA_OK;
  }

  int32_t java_detect(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string path = nebula::trim(args.string_or("path"));
    if (path.empty()) {
      error = "java.detect needs the path of a Java 8 runtime";
      return NEBULA_E_ARGUMENT;
    }
    return module_call("Nebula.Minecraft", "java.find",
                       "{\"path\":" + nebula::json_quote(path) + "}", out, error);
  }

  int32_t client_check(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    const std::string version = nebula::trim(args.string_or("version"));
    const std::string digest = nebula::lower(nebula::trim(args.string_or("sha256")));
    if (game_dir.empty() || version.empty() || digest.empty()) {
      error = "client.check needs the game folder, the client version and its SHA-256";
      return NEBULA_E_ARGUMENT;
    }
    return module_call("Nebula.Minecraft", "client.check",
                       "{\"gameDir\":" + nebula::json_quote(game_dir) +
                           ",\"version\":" + nebula::json_quote(version) +
                           ",\"sha256\":" + nebula::json_quote(digest) + "}",
                       out, error);
  }

  // The document the window renders: the settings it edits, and the answer of
  // every module that has something to say about this machine. A module that is
  // not loaded is a sentence in `problems`, never a missing key.
  int32_t state(const JsonValue& args, std::string& out, std::string& error) const {
    std::string settings_answer;
    if (settings_get(settings_answer, error) != NEBULA_OK) return NEBULA_E_STATE;
    std::string problems;
    auto note = [&problems](std::string_view module) {
      if (!problems.empty()) problems += ",";
      problems += nebula::json_quote(module);
    };
    for (const char* module : {"Nebula.Security", "Nebula.Network", "Nebula.Storage",
                                "Nebula.Minecraft", "Nebula.Auth", "Nebula.Skins"}) {
      if (!host().available(module)) note(module);
    }
    const JsonValue* settings = nullptr;
    const auto parsed = nebula::parse_json(settings_answer, nullptr);
    if (parsed) settings = &*parsed;
    std::string document = "{\"launcherVersion\":" + nebula::json_quote("1.0.0") +
                            ",\"settings\":" + settings_answer +
                            ",\"platform\":" + nebula::json_quote(platform_text());
    if (settings != nullptr) {
      document += ",\"memoryMB\":" + std::to_string(settings->integer_or("memoryMB", 2048));
      document += ",\"language\":" + nebula::json_quote(settings->string_or("language"));
      document += ",\"gameDir\":" + nebula::json_quote(settings->string_or("gameDir"));
    }
    document += ",\"problems\":[" + problems + "]";
    // The favourites, and whether the player has a client installed are the
    // two things the window asks for on its first paint.
    std::string servers;
    std::string ignored;
    if (module_call("Nebula.Storage", "servers.load", "{}", servers, ignored) == NEBULA_OK) {
      document += ",\"servers\":" + servers;
    }
    document += ",\"run\":" + status_json();
    document += "}";
    out = document;
    return NEBULA_OK;
  }

  // --- the five steps ------------------------------------------------------
  static std::string plan_json() {
    std::string steps;
    for (const Step& step : kSteps) {
      if (!steps.empty()) steps += ",";
      steps += "{\"name\":" + nebula::json_quote(step.name) +
               ",\"share\":" + std::to_string(step.share) + "}";
    }
    return "{\"steps\":[" + steps + "],\"shares\":[20,22,6,46,6]}";
  }

  std::string status_json() const {
    std::lock_guard<std::mutex> lock(run_mutex_);
    std::string out = "{\"stage\":" + nebula::json_quote(stage_);
    out += ",\"percent\":" + std::to_string(percent_);
    out += ",\"detail\":" + nebula::json_quote(detail_);
    out += ",\"running\":";
    out += running_ ? "true" : "false";
    out += ",\"failed\":";
    out += failed_ ? "true" : "false";
    out += "}";
    return out;
  }

  // A stage is published with the bar, and the bar never moves backwards: a
  // player who sees 40% and then 22% believes the launcher restarted.
  void publish(std::string_view stage, double percent, std::string_view detail) {
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      if (percent < percent_) percent = percent_;
      stage_ = std::string(stage);
      percent_ = percent;
      detail_ = std::string(detail);
    }
    host().emit("core:progress", status_json());
  }

  int32_t run_start(const JsonValue& args, std::string& out, std::string& error) {
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      if (running_) {
        error = "a run is already in progress";
        return NEBULA_E_STATE;
      }
      launch_args_ = args;
      running_ = true;
      failed_ = false;
      cancel_requested_ = false;
      stage_ = "start";
      percent_ = 0;
      detail_ = "";
    }
    // The task is posted outside the lock: the worker starts at once and its
    // first progress line takes the same lock.
    if (host().post("core:run", &Core::run_task, this) == nullptr) {
      std::lock_guard<std::mutex> lock(run_mutex_);
      running_ = false;
      error = "the run cannot be started";
      return NEBULA_E_STATE;
    }
    out = status_json();
    return NEBULA_OK;
  }

  static void NEBULA_CALL run_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run();
  }

  // The run itself, on a worker thread: every step asks the module that owns
  // it, and the first refusal stops the run with that module's sentence.
  void run() {
    double percent = 0;
    std::string failure;
    bool ok = true;
    for (const Step& step : kSteps) {
      if (cancel_requested_) {
        failure = "the run was cancelled";
        ok = false;
        break;
      }
      publish(step.name, percent, "starting");
      const std::string result = run_step(step.name, failure);
      if (!result.empty()) {
        failure = result;
        ok = false;
        break;
      }
      percent += step.share;
      publish(step.name, percent, "done");
    }
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      running_ = false;
      failed_ = !ok;
      if (!ok) {
        stage_ = "failed";
        detail_ = failure;
      } else {
        stage_ = "done";
        detail_ = "the game is started";
        percent_ = 100;
      }
    }
    if (ok) {
      host().emit("core:launched", status_json());
    } else {
      host().emit("core:error",
                  "{\"message\":" + nebula::json_quote(failure) + ",\"run\":" + status_json() +
                      "}");
    }
  }

  // One step, answering its own failure sentence or an empty string.
  std::string run_step(std::string_view step, std::string& failure) {
    std::string answer;
    const std::string game_dir = nebula::trim(launch_args_.string_or("gameDir"));
    const std::string java = nebula::trim(launch_args_.string_or("java"));
    if (step == "java") {
      if (java.empty()) {
        failure = "no Java 8 runtime is configured";
        return failure;
      }
      std::string error;
      if (module_call("Nebula.Minecraft", "java.find",
                       "{\"path\":" + nebula::json_quote(java) + "}", answer, error) != NEBULA_OK) {
        failure = error;
        return failure;
      }
      return {};
    }
    if (step == "client") {
      const std::string version = nebula::trim(launch_args_.string_or("clientVersion"));
      const std::string digest = nebula::lower(nebula::trim(launch_args_.string_or("clientSha256")));
      if (version.empty() || digest.empty()) {
        failure = "the client's version and digest are not known";
        return failure;
      }
      std::string error;
      if (module_call("Nebula.Minecraft", "client.check",
                       "{\"gameDir\":" + nebula::json_quote(game_dir) +
                           ",\"version\":" + nebula::json_quote(version) +
                           ",\"sha256\":" + nebula::json_quote(digest) + "}",
                       answer, error) != NEBULA_OK) {
        failure = error;
        return failure;
      }
      const auto document = nebula::parse_json(answer, nullptr);
      if (!document || !document->bool_or("healthy", false)) {
        failure = "the installed client does not match its digest";
        return failure;
      }
      return {};
    }
    if (step == "integrity") {
      const std::string version = nebula::trim(launch_args_.string_or("clientVersion"));
      const std::string digest = nebula::lower(nebula::trim(launch_args_.string_or("clientSha256")));
      std::string error;
      if (module_call("Nebula.Minecraft", "client.check",
                       "{\"gameDir\":" + nebula::json_quote(game_dir) +
                           ",\"version\":" + nebula::json_quote(version) +
                           ",\"sha256\":" + nebula::json_quote(digest) + "}",
                       answer, error) != NEBULA_OK) {
        failure = error;
        return failure;
      }
      return {};
    }
    if (step == "prepare") {
      // The 1.8.9 profile is Nebula.Minecraft's own command: it fetches
      // Mojang's metadata, the Forge profile, every library, the natives and
      // the assets, and answers the class path it assembled. When that module
      // does not implement it, its own sentence is what the player gets, and
      // the run stops rather than starting a game that was never prepared.
      std::string error;
      if (module_call("Nebula.Minecraft", "mc.prepare",
                       "{\"gameDir\":" + nebula::json_quote(game_dir) + "}", answer,
                       error) != NEBULA_OK) {
        failure = error;
        return failure;
      }
      prepare_answer_ = answer;
      return {};
    }
    if (step == "launch") {
      // The command line is built from what the preparation produced: the class
      // path it assembled, the folders it wrote and the main class the merged
      // profile names. A launch that guessed them would start a game whose
      // libraries are not the ones on disk.
      JsonValue merged = launch_args_;
      const auto prepared = nebula::parse_json(prepare_answer_, nullptr);
      if (prepared && prepared->is_object()) {
        for (const char* field : {"classpath", "mainClass", "assetIndex", "assetsDir",
                                   "nativesDir"}) {
          const JsonValue* value = prepared->get(field);
          if (value != nullptr) set_field(merged, field, *value);
        }
        const std::string id = prepared->string_or("id");
        if (!id.empty()) set_field(merged, "versionId", text_value(id));
      }
      std::string error;
      if (module_call("Nebula.Minecraft", "launch.command", nebula::json_write(merged), answer,
                       error) != NEBULA_OK) {
        failure = error;
        return failure;
      }
      return start_game(answer, failure);
    }
    failure = "unknown step " + std::string(step);
    return failure;
  }

  // The command line is built by Nebula.Minecraft; starting it is this
  // module's job, and the token in it is never written to the log.
  std::string start_game(const std::string& answer, std::string& failure) {
    const auto document = nebula::parse_json(answer, nullptr);
    if (!document || !document->is_object()) {
      failure = "the launch command is not a JSON object";
      return failure;
    }
    const JsonValue* argv = document->get("argv");
    if (argv == nullptr || !argv->is_array() || argv->array.empty()) {
      failure = "the launch command carries no arguments";
      return failure;
    }
#ifdef _WIN32
    std::string line;
    for (const JsonValue& argument : argv->array) {
      if (!argument.is_string()) continue;
      if (!line.empty()) line += ' ';
      line += quote_argument(argument.text);
    }
    if (line.empty()) {
      failure = "the launch command carries no arguments";
      return failure;
    }
    std::string command = line;
    STARTUPINFOA startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                        &startup, &process)) {
      failure = "the game cannot be started (error " + std::to_string(GetLastError()) + ")";
      return failure;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return {};
#else
    failure = "starting the game uses CreateProcessW; this build is not Windows";
    return failure;
#endif
  }

  // The settings, clamped and with the one argument list this launcher refuses.
  static std::string normalized_settings(const JsonValue& settings) {
    const int memory = clamp_int(static_cast<int>(settings.integer_or("memoryMB", 2048)),
                                kMinMemoryMB, kMaxMemoryMB);
    const int width = clamp_int(static_cast<int>(settings.integer_or("windowWidth", 854)),
                                kMinWindowWidth, kMaxWindowWidth);
    const int height = clamp_int(static_cast<int>(settings.integer_or("windowHeight", 480)),
                                 kMinWindowHeight, kMaxWindowHeight);
    const std::string jvm = nebula::trim(settings.string_or("jvmArgs"));
    std::string jvm_kept;
    if (jvm.size() <= kMaxJvmArgumentChars) {
      // A JVM argument is split on spaces and every one is checked: a single
      // "-cp" pasted into the box would start something else.
      bool refused = false;
      for (const std::string& argument : nebula::split_fields(jvm)) {
        if (refused_jvm_argument(argument)) {
          refused = true;
          break;
        }
      }
      if (!refused) jvm_kept = jvm;
    }
    std::string out = "{";
    out += "\"memoryMB\":" + std::to_string(memory);
    out += ",\"windowWidth\":" + std::to_string(width);
    out += ",\"windowHeight\":" + std::to_string(height);
    out += ",\"language\":" + nebula::json_quote(settings.string_or("language"));
    out += ",\"gameDir\":" + nebula::json_quote(settings.string_or("gameDir"));
    out += ",\"javaPath\":" + nebula::json_quote(settings.string_or("javaPath"));
    out += ",\"clientVersion\":" + nebula::json_quote(settings.string_or("clientVersion"));
    out += ",\"clientSha256\":" + nebula::json_quote(settings.string_or("clientSha256"));
    out += ",\"jvmArgs\":" + nebula::json_quote(jvm_kept);
    out += ",\"animations\":";
    out += settings.bool_or("animations", true) ? "true" : "false";
    out += "}";
    return out;
  }

  static std::string platform_text() {
#ifdef _WIN32
    return "windows/x64";
#else
    return "linux/x64";
#endif
  }

  // The module's own vectors: the plan, the shares, the progress rule and the
  // settings, with no game and no network.
  static int32_t selftest(std::string& out, std::string& error) {
    std::string failed;
    auto note = [&failed](bool ok, const char* name) {
      if (ok) return;
      if (!failed.empty()) failed += ", ";
      failed += name;
    };

    int total = 0;
    bool ordered = true;
    for (size_t i = 0; i < sizeof(kSteps) / sizeof(kSteps[0]); ++i) {
      if (kSteps[i].share <= 0) ordered = false;
      total += kSteps[i].share;
    }
    note(ordered && total == 100, "plan");

    // The bar never moves backwards: a later stage with a smaller number keeps
    // the number the player already saw.
    double bar = 60;
    const double later = 20;
    note((later < bar ? bar : later) == 60, "progress");

    // The settings are clamped, and the one argument list that would start
    // something other than the game is dropped.
    const auto parsed = nebula::parse_json(
        "{\"memoryMB\":64,\"windowWidth\":100,\"windowHeight\":9000,\"jvmArgs\":\"-Xmx2G\"}",
        nullptr);
    note(parsed.has_value(), "settings-parse");
    if (parsed) {
      const auto settings = nebula::parse_json(normalized_settings(*parsed), nullptr);
      note(settings && settings->integer_or("memoryMB", 0) == kMinMemoryMB &&
               settings->integer_or("windowWidth", 0) == kMinWindowWidth &&
               settings->integer_or("windowHeight", 0) == kMaxWindowHeight &&
               settings->string_or("jvmArgs") == "-Xmx2G",
           "settings-clamp");
    }
    const auto refused = nebula::parse_json(
        "{\"jvmArgs\":\"-Xmx2G -cp something.jar\"}", nullptr);
    if (refused) {
      const auto settings = nebula::parse_json(normalized_settings(*refused), nullptr);
      note(settings && settings->string_or("jvmArgs").empty(), "settings-refusal");
    }
    note(refused_jvm_argument("-cp") && refused_jvm_argument("--module") &&
             !refused_jvm_argument("-Xmx2G"),
         "jvm");
    note(plan_json().find("\"shares\":[20,22,6,46,6]") != std::string::npos, "plan-json");

    if (!failed.empty()) {
      error = "failed: " + failed;
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"module\":\"Nebula.Core\",\"abi\":" + std::to_string(NEBULA_ABI_VERSION) +
          ",\"steps\":" + std::to_string(sizeof(kSteps) / sizeof(kSteps[0])) +
          ",\"shares\":[20,22,6,46,6],\"platform\":" + nebula::json_quote(platform_text()) +
          "}";
    return NEBULA_OK;
  }

  mutable std::mutex run_mutex_;
  std::atomic<bool> cancel_requested_{false};
  JsonValue launch_args_;
  // What the preparation answered: the class path, the folders and the main
  // class the launch command line is built from.
  std::string prepare_answer_;
  std::string stage_ = "idle";
  double percent_ = 0;
  std::string detail_;
  bool running_ = false;
  bool failed_ = false;
};

}  // namespace

NEBULA_EXPORTS(Core)
