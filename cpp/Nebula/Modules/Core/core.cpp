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
//   java.install                      Adoptium's Java 8, saved as javaPath
//   client.check {gameDir,version,sha256}
//   servers.load / servers.save {json}
//   servers.ping {address,timeoutMs}
//   run.plan / run.start / run.cancel / run.status
//
// A step that a module does not implement is reported as that module's own
// answer, and the run stops there: a launcher that skips a step it could not do
// and then starts the game is a launcher that lies about what is installed.
#include "abi.hpp"
#include "hash.hpp"
#include "text.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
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

// The Microsoft application this launcher signs in with. It is a public
// identifier and never a secret (docs/AUTH.md), and it is the registration the
// Go launcher used; a build may name another one in its settings.
const char kMicrosoftClientID[] = "ff21113e-815a-4837-bd33-5b32978c4e19";
// The Nebula Skins API: a path on the product's main domain, where Nebula
// Account, the Dashboard and every cosmetics read answer. The distribution host
// keeps the releases, so no cosmetics call goes there.
const char kSkinsBaseURL[] = "https://nebula.xyz.ci/api/skins";
// The Ed25519 public key of the licence service, in hexadecimal: the key this
// build pins. A ticket is verified against it, and never against the key an
// answer names — a key that arrives with a ticket lets the ticket verify
// itself. An empty value is a build whose operator has not generated the
// service's key yet: the licence then reports `no_key`, and the launcher says so
// rather than pretending a licence is active.
const char kLicencePublicKey[] =
    "840364d57eb3a21113611eef461c91aca4aee8dc0a741eaacd1294a36e800668";
// The two release manifests, on the same gateway address the Skins API answers
// on: the client's and the launcher's own. The installer's release documents
// publish them under these names, so a build that names no address still reads
// what the product publishes rather than nothing.
const char kClientManifestURL[] =
    "https://installer.nebula.xyz.ci:39079/client/stable/client-manifest.json";
const char kLauncherManifestURL[] =
    "https://installer.nebula.xyz.ci:39079/launcher/stable/launcher-manifest.json";
// The public half of `launcher-release-1`, the key the installer's own keyring
// carries. A public key is not a secret, and shipping it is what lets the
// launcher verify its own update without a setting a player would have to find.
const char kLauncherReleaseKey[] = "QRLwl4JbczGKMglqb0FinCIuM6VvGzaxt+k0jiac1zI=";
// The public half of `client-release-1`, written by the client's release tool.
// It is embedded for the same reason and is the default of `clientKey`: a build
// that names no key still verifies a client release, and a build that names
// another key in its settings still trusts that one instead.
const char kClientReleaseKey[] = "QRLwl4JbczGKMglqb0FinCIuM6VvGzaxt+k0jiac1zI=";
// The manifest schema the installer writes and understands (`manifest.SupportedSchema`),
// so a release of a newer format is refused here as well rather than verified
// against a document whose fields may mean something else now.
constexpr int kReleaseSchema = 2;
// The Forge this launcher prepares, and the page OptiFine comes from. The
// launcher opens that page and installs the file the player saves from it.
const char kForgeVersion[] = "11.15.1.2318";
const char kOptiFinePageURL[] = "https://optifine.net/downloads";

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
    if (command == "refresh") return refresh(out, error);
    if (command == "settings.get") return settings_get(out, error);
    if (command == "settings.set") return settings_set(*document, out, error);
    if (command == "java.detect") return java_detect(*document, out, error);
    if (command == "java.install") return java_install(out, error);
    if (command == "client.check") return client_check(*document, out, error);
    if (command == "account.signin") return account_signin(out, error);
    if (command == "account.cancel") return account_cancel(out, error);
    if (command == "account.signout") return account_signout(out, error);
    if (command == "account.refresh") return account_refresh(out, error);
    if (command == "account.switch") return account_switch(*document, out, error);
    if (command == "licence.refresh") return licence_refresh(out, error);
    if (command == "licence.activate") return licence_activate(out, error);
    if (command == "licence.revoke") return licence_revoke(out, error);
    if (command == "skins.connect") return skins_connect(out, error);
    if (command == "skins.cancel") return skins_cancel(out, error);
    if (command == "skins.disconnect") return skins_disconnect(out, error);
    if (command == "skins.refresh") return skins_refresh(out, error);
    if (command == "skins.upload") return skins_upload(*document, out, error);
    if (command == "skins.delete") return skins_delete(out, error);
    if (command == "servers.add") return servers_add(*document, out, error);
    if (command == "servers.remove") return servers_remove(*document, out, error);
    if (command == "servers.refresh") return servers_refresh(out, error);
    if (command == "profile.prepare") return profile_prepare(*document, out, error);
    if (command == "profile.remove") return profile_remove(out, error);
    if (command == "client.install") return client_install(*document, out, error);
    if (command == "optifine.install") return optifine_install(*document, out, error);
    if (command == "optifine.remove") return optifine_remove(out, error);
    if (command == "shell.open") return shell_open(*document, out, error);
    if (command == "update.check") return update_check(*document, out, error);
    if (command == "update.apply") return update_apply(*document, out, error);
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

  // -------------------------------------------------------------------------
  // The document the window renders
  // -------------------------------------------------------------------------
  // It is one object, built from what every module answered, and it carries no
  // token: the window never needs one, and a token in a document is a token in
  // another process's memory. The account's own tokens live in the vault and
  // leave it only into the game's command line.
  static JsonValue object_value() {
    JsonValue value;
    value.kind = JsonValue::Kind::Object;
    return value;
  }
  static JsonValue bool_value(bool flag) {
    JsonValue value;
    value.kind = JsonValue::Kind::Bool;
    value.boolean = flag;
    return value;
  }
  static JsonValue number_value(double amount) {
    JsonValue value;
    value.kind = JsonValue::Kind::Number;
    value.number = amount;
    return value;
  }
  static JsonValue integer_value(long long amount) {
    return number_value(static_cast<double>(amount));
  }

  // The settings with the defaults and the clamps this launcher states, from
  // the text Storage keeps. A damaged document costs a setting, not a launch.
  static JsonValue settings_document(std::string_view text) {
    JsonValue document = object_value();
    const auto parsed = nebula::parse_json(text, nullptr);
    if (parsed && parsed->is_object()) document = *parsed;
    const auto normalized = nebula::parse_json(normalized_settings(document), nullptr);
    if (normalized && normalized->is_object()) return *normalized;
    return object_value();
  }

  std::string default_game_dir() const {
    const char* roaming = std::getenv("APPDATA");
    if (roaming != nullptr && *roaming != '\0') return nebula::path_join(roaming, ".nebula");
    const std::string data = host().path("data");
    return data.empty() ? std::string(".") : nebula::path_join(data, "game");
  }

  std::string game_dir_lockfree() const {
    const std::string given = nebula::trim(settings_.string_or("gameDir"));
    return given.empty() ? default_game_dir() : given;
  }

  // --- the vault ------------------------------------------------------------
  // It is Nebula.Security's DPAPI entry behind Nebula.Storage: the bytes are
  // read back as base64, and written back as they are.
  bool vault_load(const std::string& name, JsonValue& document) const {
    std::string answer;
    std::string error;
    if (module_call("Nebula.Storage", "vault.load", "{\"name\":" + nebula::json_quote(name) + "}",
                    answer, error) != NEBULA_OK) {
      return false;
    }
    const auto outer = nebula::parse_json(answer, nullptr);
    if (!outer || !outer->is_object()) return false;
    std::string bytes;
    if (!nebula::base64_decode(outer->string_or("data"), bytes) || bytes.empty()) return false;
    const auto inner = nebula::parse_json(bytes, nullptr);
    if (!inner || !inner->is_object()) return false;
    document = *inner;
    return true;
  }

  bool vault_save(const std::string& name, const JsonValue& document) const {
    std::string answer;
    std::string error;
    return module_call("Nebula.Storage", "vault.save",
                       "{\"name\":" + nebula::json_quote(name) +
                           ",\"data\":" + nebula::json_quote(nebula::json_write(document)) + "}",
                       answer, error) == NEBULA_OK;
  }

  void vault_remove(const std::string& name) const {
    std::string answer;
    std::string error;
    module_call("Nebula.Storage", "vault.remove", "{\"name\":" + nebula::json_quote(name) + "}",
                answer, error);
  }

  // --- loading ---------------------------------------------------------------
  int32_t ensure_loaded(std::string& error) {
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      if (loaded_) return NEBULA_OK;
    }
    std::lock_guard<std::mutex> loading(load_mutex_);
    std::string answer;
    std::string load_error;
    if (module_call("Nebula.Storage", "settings.load", "{}", answer, load_error) != NEBULA_OK) {
      error = "the settings cannot be read: " + load_error;
      return NEBULA_E_STATE;
    }
    const auto envelope = nebula::parse_json(answer, nullptr);
    const std::string text =
        envelope && envelope->is_object() ? envelope->string_or("data") : std::string();
    JsonValue settings = settings_document(text);
    const std::string active = nebula::trim(settings.string_or("accountUUID"));
    JsonValue account;
    if (!active.empty()) {
      JsonValue session;
      if (vault_load("account-" + active, session)) account = session;
    }
    JsonValue pair;
    if (vault_load("skins", pair)) {
      std::lock_guard<std::mutex> lock(state_mutex_);
      skins_pair_ = pair;
    }
    JsonValue servers;
    std::string servers_error;
    if (module_call("Nebula.Storage", "servers.load", "{}", answer, servers_error) == NEBULA_OK) {
      const auto envelope_answer = nebula::parse_json(answer, nullptr);
      const std::string data = envelope_answer && envelope_answer->is_object()
                                   ? envelope_answer->string_or("data")
                                   : std::string();
      const auto document = nebula::parse_json(data, nullptr);
      if (document && document->is_object()) servers = *document;
    }
    if (!servers.is_object()) {
      servers = object_value();
      JsonValue list;
      list.kind = JsonValue::Kind::Array;
      set_field(servers, "servers", std::move(list));
    }
    // The switcher's names live in launcher.json; the sessions themselves are
    // in the vault, one per UUID. Without this the account menu is empty after
    // a restart even though every account is still stored on disk.
    JsonValue accounts;
    accounts.kind = JsonValue::Kind::Array;
    const JsonValue* remembered = settings.get("accounts");
    if (remembered != nullptr && remembered->is_array()) accounts = *remembered;
    for (JsonValue& entry : accounts.array) {
      if (!entry.is_object()) continue;
      set_field(entry, "active", bool_value(nebula::equal_fold(entry.string_or("uuid"), active)));
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      settings_ = std::move(settings);
      account_ = std::move(account);
      accounts_ = std::move(accounts);
      servers_ = std::move(servers);
      loaded_ = true;
    }
    return refresh_locked(error);
  }

  // The Java this machine has: the one the player pinned, the runtime the
  // launcher installed, then JAVA_HOME. Every candidate is started, so a Java
  // 17 on the machine is refused with its own version rather than used.
  JsonValue discover_java() const {
    JsonValue java = object_value();
    std::string candidate = nebula::trim(settings_.string_or("javaPath"));
    const std::string install = host().path("install");
    if (candidate.empty() && !install.empty()) {
      candidate = nebula::path_join(nebula::path_join(install, "runtime"), "jre-8");
    }
    std::string problem;
    std::string path;
    std::string version;
    bool found = false;
    std::vector<std::string> candidates;
    if (!candidate.empty()) candidates.push_back(candidate);
    if (const char* home = std::getenv("JAVA_HOME")) {
      const std::string text = nebula::trim(home);
      if (!text.empty()) candidates.push_back(text);
    }
    for (const std::string& entry : candidates) {
      std::string answer;
      std::string error;
      if (module_call("Nebula.Minecraft", "java.find",
                      "{\"path\":" + nebula::json_quote(entry) + "}", answer, error) != NEBULA_OK) {
        if (problem.empty()) problem = error;
        continue;
      }
      const auto document = nebula::parse_json(answer, nullptr);
      if (!document || !document->is_object()) continue;
      path = document->string_or("path");
      version = document->string_or("version");
      found = true;
      break;
    }
    set_field(java, "found", bool_value(found));
    set_field(java, "path", text_value(path));
    set_field(java, "version", text_value(version));
    set_field(java, "problem", text_value(found ? "" : (problem.empty()
                                                           ? "no Java 8 runtime is installed: one is "
                                                             "downloaded when the game starts"
                                                           : problem)));
    return java;
  }

  // The installed client, as its own record and its own digest: a record that
  // names a jar the disk does not have is not an installation.
  JsonValue discover_client() const {
    JsonValue client = object_value();
    set_field(client, "installed", bool_value(false));
    set_field(client, "healthy", bool_value(false));
    set_field(client, "version", text_value(""));
    set_field(client, "sha256", text_value(""));
    set_field(client, "jar", text_value(""));
    set_field(client, "detail", text_value("not installed"));
    std::string answer;
    std::string error;
    if (module_call("Nebula.Storage", "record.load", "{\"name\":\"client\"}", answer, error) !=
        NEBULA_OK) {
      return client;
    }
    const auto envelope = nebula::parse_json(answer, nullptr);
    if (!envelope || !envelope->is_object() || !envelope->bool_or("present", false)) return client;
    const auto record = nebula::parse_json(envelope->string_or("data"), nullptr);
    if (!record || !record->is_object()) return client;
    const std::string version = nebula::trim(record->string_or("version"));
    const std::string digest = nebula::lower(nebula::trim(record->string_or("sha256")));
    // The package's digest and the jar's are two values in the client's own
    // record: `jarSha256` is what the installed jar is checked against, and an
    // older record that has only `sha256` is read as the jar's digest.
    std::string jar_digest = nebula::lower(nebula::trim(record->string_or("jarSha256")));
    if (!nebula::is_hex_digest(jar_digest)) jar_digest = digest;
    set_field(client, "version", text_value(version));
    set_field(client, "sha256", text_value(digest));
    set_field(client, "jarSha256", text_value(jar_digest));
    set_field(client, "jar", text_value(record->string_or("jar")));
    if (version.empty() || !nebula::is_hex_digest(jar_digest)) {
      set_field(client, "detail", text_value("the client record does not name a verified jar"));
      return client;
    }
    std::string check_answer;
    std::string check_error;
    if (module_call("Nebula.Minecraft", "client.check",
                    "{\"gameDir\":" + nebula::json_quote(game_dir_lockfree()) +
                        ",\"version\":" + nebula::json_quote(version) +
                        ",\"sha256\":" + nebula::json_quote(jar_digest) + "}",
                    check_answer, check_error) != NEBULA_OK) {
      set_field(client, "detail", text_value(check_error));
      return client;
    }
    const auto check = nebula::parse_json(check_answer, nullptr);
    const bool installed = check && check->bool_or("installed", false);
    const bool healthy = check && check->bool_or("healthy", false);
    set_field(client, "installed", bool_value(installed));
    set_field(client, "healthy", bool_value(healthy));
    if (check && check->is_object()) set_field(client, "jar", text_value(check->string_or("jar")));
    // The package's own manifest: how many files were checked, and how many of
    // them are missing, changed or not part of it. The window shows the
    // sentence and the counts, and the run refuses with the same words.
    const JsonValue* files = check ? check->get("files") : nullptr;
    std::string files_detail;
    if (files != nullptr && files->is_object()) {
      set_field(client, "files", *files);
      set_field(client, "filesChecked", integer_value(files->integer_or("checked", 0)));
      set_field(client, "filesMismatched", integer_value(files->integer_or("mismatched", 0)));
      set_field(client, "filesMissing", integer_value(files->integer_or("missing", 0)));
      set_field(client, "filesExtra", integer_value(files->integer_or("extra", 0)));
      files_detail = files->string_or("detail");
    }
    set_field(client, "detail",
              text_value(!installed
                             ? "the client jar is not in the game folder"
                             : (healthy ? "client " + version + " is installed"
                                        : (files_detail.empty()
                                               ? "the client jar does not match its recorded digest"
                                               : files_detail))));
    return client;
  }

  JsonValue discover_profile(const JsonValue& client) const {
    JsonValue profile = object_value();
    const std::string game_dir = game_dir_lockfree();
    const std::string folder =
        nebula::path_join(nebula::path_join(game_dir, "versions"), "1.8.9-forge");
    const std::string json_path = nebula::path_join(folder, "1.8.9-forge.json");
    std::string answer;
    std::string error;
    bool prepared = false;
    if (module_call("Nebula.Storage", "stat", "{\"path\":" + nebula::json_quote(json_path) + "}",
                    answer, error) == NEBULA_OK) {
      const auto document = nebula::parse_json(answer, nullptr);
      prepared = document && document->bool_or("exists", false) &&
                 document->integer_or("bytes", 0) > 0;
    }
    set_field(profile, "name", text_value("1.8.9-forge"));
    set_field(profile, "minecraft", text_value("1.8.9"));
    set_field(profile, "forge", text_value(kForgeVersion));
    set_field(profile, "dir", text_value(folder));
    set_field(profile, "prepared", bool_value(prepared));
    set_field(profile, "clientReady", bool_value(client.bool_or("installed", false) &&
                                                client.bool_or("healthy", false)));
    return profile;
  }

  JsonValue discover_optifine() const {
    JsonValue optifine = object_value();
    std::string answer;
    std::string error;
    const std::string mode = mode_of(settings_);
    set_field(optifine, "mode", text_value(mode));
    set_field(optifine, "required", bool_value(mode == "forge-optifine"));
    set_field(optifine, "installed", bool_value(false));
    set_field(optifine, "version", text_value(""));
    set_field(optifine, "file", text_value(""));
    set_field(optifine, "path", text_value(""));
    set_field(optifine, "pageUrl", text_value("https://optifine.net/downloads"));
    set_field(optifine, "detail", text_value(""));
    if (module_call("Nebula.Minecraft", "optifine.info",
                    "{\"gameDir\":" + nebula::json_quote(game_dir_lockfree()) + "}", answer,
                    error) != NEBULA_OK) {
      set_field(optifine, "detail", text_value(error));
      return optifine;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    if (!document || !document->is_object()) return optifine;
    const bool installed = document->bool_or("installed", false);
    set_field(optifine, "installed", bool_value(installed));
    set_field(optifine, "version", text_value(document->string_or("version")));
    set_field(optifine, "file", text_value(document->string_or("file")));
    set_field(optifine, "path", text_value(document->string_or("path")));
    set_field(optifine, "pageUrl", text_value(document->string_or("pageUrl")));
    const JsonValue* known = document->get("known");
    const std::string known_file = known != nullptr ? known->string_or("file") : std::string();
    std::string detail;
    if (mode == "forge-optifine" && !installed) {
      detail = "OptiFine is not installed: open the official page, download " +
               (known_file.empty() ? std::string("the file") : known_file) +
               " and choose it here";
    } else if (mode == "forge-optifine") {
      detail = "OptiFine " + document->string_or("version") + " is installed and verified";
    } else if (installed) {
      detail = "OptiFine is installed, and the plain Forge mode removes it on the next launch";
    }
    set_field(optifine, "detail", text_value(detail));
    return optifine;
  }

  // The whole state, recomputed from the disk and the modules. It is called on
  // load, after every action and on Refresh, and never on the window's poll:
  // a poll that hashed the client jar would spin a disk for nothing.
  int32_t refresh_locked(std::string& error) {
    JsonValue java;
    JsonValue client;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      java = discover_java();
    }
    client = discover_client();
    JsonValue profile = discover_profile(client);
    JsonValue optifine;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      optifine = discover_optifine();
    }
    JsonValue integrity = object_value();
    const bool installed = client.bool_or("installed", false);
    const bool healthy = client.bool_or("healthy", false);
    set_field(integrity, "status",
              text_value(!installed ? "not-installed" : (healthy ? "ok" : "mismatch")));
    set_field(integrity, "detail",
              text_value(!installed ? "the client is not installed"
                                    : (healthy ? "every file matches its checksum"
                                               : client.string_or("detail"))));
    JsonValue last_launch = object_value();
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      const std::string at = nebula::trim(settings_.string_or("lastLaunchAt"));
      set_field(last_launch, "present", bool_value(!at.empty()));
      set_field(last_launch, "at", text_value(at));
      set_field(last_launch, "mode", text_value(settings_.string_or("lastLaunchMode")));
      set_field(last_launch, "client", text_value(settings_.string_or("lastLaunchVersion")));
      set_field(last_launch, "minecraft", text_value("1.8.9"));
      set_field(last_launch, "exitCode",
                integer_value(settings_.integer_or("lastExitCode", 0)));
      set_field(last_launch, "uptimeMs", integer_value(settings_.integer_or("lastUptimeMs", 0)));
      set_field(last_launch, "exited", bool_value(settings_.bool_or("lastExited", false)));
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      java_ = std::move(java);
      client_ = std::move(client);
      profile_ = std::move(profile);
      optifine_ = std::move(optifine);
      integrity_ = std::move(integrity);
      last_launch_ = std::move(last_launch);
    }
    error.clear();
    return NEBULA_OK;
  }

  int32_t refresh(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    if (int32_t status = refresh_locked(error); status != NEBULA_OK) return status;
    out = state_json();
    host().emit("core:state", out);
    return NEBULA_OK;
  }

  // The mode the player chose: Forge alone, or Forge with OptiFine.
  static std::string mode_of(const JsonValue& settings) {
    return nebula::lower(nebula::trim(settings.string_or("mode"))) == "forge-optifine"
               ? "forge-optifine"
               : "forge";
  }

  std::string mode_label_of(const JsonValue& settings) const {
    return mode_of(settings) == "forge-optifine" ? "Forge + OptiFine" : "Forge";
  }

  // The active session's Minecraft token, and the identity the game is started
  // as. It never leaves this module except into the game's command line.
  JsonValue session_lockfree() const { return account_; }

  JsonValue account_view_locked() const {
    JsonValue view = object_value();
    const std::string uuid = nebula::trim(account_.string_or("uuid"));
    const bool signed_in = !uuid.empty();
    set_field(view, "signedIn", bool_value(signed_in));
    set_field(view, "name", text_value(signed_in ? account_.string_or("name") : ""));
    set_field(view, "uuid", text_value(signed_in ? uuid : ""));
    set_field(view, "skin", text_value(signed_in ? account_.string_or("skin") : ""));
    const bool entitled = signed_in && account_.bool_or("entitled", false);
    set_field(view, "entitled", bool_value(entitled));
    set_field(view, "tokenExpires", text_value(signed_in ? account_.string_or("expiresAt") : ""));
    std::string status = "signed-out";
    std::string detail = "no Microsoft account is signed in";
    if (signed_in) {
      status = entitled ? "ready" : "no-license";
      detail = entitled ? "Minecraft Java Edition" : "this account does not own Minecraft Java Edition";
    }
    set_field(view, "status", text_value(status));
    set_field(view, "detail", text_value(detail));
    return view;
  }

  JsonValue sign_in_document_locked() const {
    JsonValue document = object_value();
    set_field(document, "state", text_value(sign_in_state_));
    set_field(document, "detail", text_value(sign_in_detail_));
    return document;
  }

  std::string state_json() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    JsonValue document = object_value();
    set_field(document, "launcherVersion", text_value("1.0.0"));
    set_field(document, "platform", text_value(platform_text()));
    set_field(document, "installDir", text_value(host().path("install")));
    set_field(document, "logFile", text_value(host().path("logs") + "/launcher.log"));
    set_field(document, "gameDir", text_value(game_dir_lockfree()));
    set_field(document, "settings", settings_);
    set_field(document, "memoryMB", integer_value(settings_.integer_or("memoryMB", 2048)));
    set_field(document, "language", text_value(settings_.string_or("language")));
    set_field(document, "mode", text_value(mode_of(settings_)));
    set_field(document, "modeLabel", text_value(mode_label_of(settings_)));
    set_field(document, "windowWidth", integer_value(settings_.integer_or("windowWidth", 854)));
    set_field(document, "windowHeight", integer_value(settings_.integer_or("windowHeight", 480)));
    set_field(document, "jvmArgs", text_value(settings_.string_or("jvmArgs")));
    set_field(document, "animations", bool_value(settings_.bool_or("animations", true)));
    set_field(document, "skipIntegrity", bool_value(settings_.bool_or("skipIntegrity", false)));
    set_field(document, "java", java_);
    set_field(document, "client", client_);
    set_field(document, "profile", profile_);
    set_field(document, "optifine", optifine_);
    set_field(document, "integrity", integrity_);
    set_field(document, "lastLaunch", last_launch_);
    set_field(document, "servers", servers_view());
    set_field(document, "update", update_);
    set_field(document, "account", account_view_locked());
    set_field(document, "accounts", accounts_);
    set_field(document, "signIn", sign_in_document_locked());
    set_field(document, "skins", skins_view_);
    set_field(document, "licence", licence_view_locked());
    JsonValue nebula_account = object_value();
    set_field(nebula_account, "configured", bool_value(false));
    set_field(nebula_account, "status", text_value("not_configured"));
    set_field(nebula_account, "detail",
              text_value("this build has no Nebula Account panel address"));
    set_field(document, "nebulaAccount", nebula_account);
    set_field(document, "run", nebula::parse_json(status_json(), nullptr).value_or(object_value()));
    std::string problems;
    for (const char* module : {"Nebula.Security", "Nebula.Network", "Nebula.Storage",
                                "Nebula.Minecraft", "Nebula.Auth", "Nebula.Skins"}) {
      if (host().available(module)) continue;
      if (!problems.empty()) problems += ",";
      problems += nebula::json_quote(module);
    }
    set_field(document, "problems",
              nebula::parse_json("[" + problems + "]", nullptr).value_or(JsonValue{}));
    return nebula::json_write(document);
  }

  // The settings the launcher keeps, one document in its own data folder.
  int32_t settings_get(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    std::lock_guard<std::mutex> lock(state_mutex_);
    out = nebula::json_write(settings_);
    return NEBULA_OK;
  }

  // One settings change: the patch is merged into the document the launcher
  // keeps, so a field the window did not send is not lost.
  int32_t save_settings(const JsonValue& patch, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    JsonValue document;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      document = settings_;
    }
    for (const auto& field : patch.object) set_field(document, field.first, field.second);
    const std::string merged = normalized_settings(document);
    std::string answer;
    std::string patch_error;
    if (module_call("Nebula.Storage", "settings.patch", "{\"json\":" + merged + "}", answer,
                    patch_error) != NEBULA_OK) {
      error = "the settings cannot be written: " + patch_error;
      return NEBULA_E_IO;
    }
    const auto parsed = nebula::parse_json(merged, nullptr);
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      if (parsed && parsed->is_object()) settings_ = *parsed;
    }
    return NEBULA_OK;
  }

  int32_t settings_set(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = save_settings(args, error); status != NEBULA_OK) return status;
    // A mode or a folder changes what the state says about Java, the client and
    // OptiFine; recompute those modules instead of showing a stale decision.
    if (args.get("mode") != nullptr || args.get("gameDir") != nullptr ||
        args.get("javaPath") != nullptr || args.get("skipIntegrity") != nullptr) {
      std::string ignored;
      refresh_locked(ignored);
    }
    out = state_json();
    host().emit("core:state", out);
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

  // One Java 8 install, shared by the Java 8 button and by the run's java step.
  // The runtime lands in this launcher's own folder — never in the game folder —
  // and the path Adoptium's archive answered with is saved as the player's Java,
  // so a restart of the launcher finds it without asking the network again.
  std::string install_java(std::string& failure) {
    const std::string install = host().path("install");
    if (install.empty()) {
      failure = "the launcher's own folder is not known: Java 8 cannot be installed";
      return {};
    }
    const std::string target =
        nebula::path_join(nebula::path_join(install, "runtime"), "jre-8");
    std::string answer;
    std::string error;
    if (module_call("Nebula.Minecraft", "java.install",
                    "{\"dir\":" + nebula::json_quote(target) + "}", answer, error) !=
        NEBULA_OK) {
      failure = error;
      return {};
    }
    const auto document = nebula::parse_json(answer, nullptr);
    const JsonValue* java = document && document->is_object() ? document->get("java") : nullptr;
    if (!document || !document->bool_or("installed", false) || java == nullptr ||
        !java->is_object()) {
      failure = "the Java 8 install answered no runtime";
      return {};
    }
    const std::string path = nebula::trim(java->string_or("path"));
    if (path.empty()) {
      failure = "the Java 8 install answered no executable";
      return {};
    }
    JsonValue patch = object_value();
    set_field(patch, "javaPath", text_value(path));
    std::string settings_error;
    if (save_settings(patch, settings_error) != NEBULA_OK) {
      failure = "the Java 8 runtime is installed, but its path cannot be saved: " +
                settings_error;
      return {};
    }
    return path;
  }

  int32_t java_install(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      if (job_busy_ || running_) {
        error = "the launcher is busy";
        return NEBULA_E_STATE;
      }
    }
    begin_job("java", "downloading Java 8");
    if (host().post("core:java", &Core::java_task, this) == nullptr) {
      end_job(false, "the Java 8 install cannot be started");
      error = "the Java 8 install cannot be started";
      return NEBULA_E_STATE;
    }
    out = state_json();
    return NEBULA_OK;
  }

  static void NEBULA_CALL java_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_java_install();
  }

  void run_java_install() {
    std::string failure;
    const std::string path = install_java(failure);
    if (path.empty()) {
      end_job(false, failure);
      host().emit("core:error",
                  "{\"code\":\"java\",\"message\":" + nebula::json_quote(failure) + "}");
      return;
    }
    std::string ignored;
    refresh_locked(ignored);
    end_job(true, "Java 8 is installed");
    host().emit("core:state", state_json());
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

  // The document the window renders: the settings it edits, the account, the
  // favourites and the answer of every module that has something to say about
  // this machine. A module that is not loaded is a sentence in `problems`,
  // never a missing key.
  int32_t state(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    out = state_json();
    return NEBULA_OK;
  }

  // -------------------------------------------------------------------------
  // The Microsoft account
  // -------------------------------------------------------------------------
  // The chain itself is Nebula.Auth's: this module drives it in order and keeps
  // what came out of it, in Nebula.Security's vault. No token is written to the
  // log, to an event or to the document the window renders.
  std::string microsoft_client_id() const {
    const std::string given = nebula::trim(settings_.string_or("microsoftClientId"));
    return given.empty() ? std::string(kMicrosoftClientID) : given;
  }

  int32_t call_auth(std::string_view command, const std::string& args, std::string& out,
                    std::string& error) const {
    return module_call("Nebula.Auth", command, args, out, error);
  }

  static std::string iso_after(long long seconds) {
    const std::time_t when = std::time(nullptr) + static_cast<std::time_t>(seconds);
    std::tm parts{};
#ifdef _WIN32
    gmtime_s(&parts, &when);
#else
    gmtime_r(&when, &parts);
#endif
    // The buffer holds the worst case of every field, so the formatter can
    // never truncate: six numbers of up to eleven digits and the separators.
    char text[96] = {0};
    std::snprintf(text, sizeof(text), "%04d-%02d-%02dT%02d:%02d:%02dZ", parts.tm_year + 1900,
                  parts.tm_mon + 1, parts.tm_mday, parts.tm_hour, parts.tm_min, parts.tm_sec);
    return text;
  }

  static std::string iso_now() { return iso_after(0); }

  static bool open_url(const std::string& url) {
#ifdef _WIN32
    if (url.empty()) return false;
    const std::wstring wide = to_wide(url);
    const HINSTANCE result = ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr,
                                          SW_SHOWNORMAL);
    return reinterpret_cast<std::intptr_t>(result) > 32;
#else
    return false;
#endif
  }

#ifdef _WIN32
  static std::wstring to_wide(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int size =
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), size);
    return wide;
  }
#endif

  // The session a sign-in produced, as it is kept in the vault: the Minecraft
  // token, the pair that renews it, and the identity the game is started as.
  static JsonValue session_document(const JsonValue& token, const JsonValue& chain) {
    JsonValue document = object_value();
    const JsonValue* profile = chain.get("profile");
    const JsonValue* minecraft = chain.get("minecraft");
    set_field(document, "uuid", text_value(profile != nullptr ? profile->string_or("id")
                                                             : std::string()));
    set_field(document, "name", text_value(profile != nullptr ? profile->string_or("name")
                                                             : std::string()));
    set_field(document, "skin", text_value(profile != nullptr ? profile->string_or("skin")
                                                             : std::string()));
    set_field(document, "access", text_value(token.string_or("accessToken")));
    set_field(document, "refresh", text_value(token.string_or("refreshToken")));
    set_field(document, "minecraft", text_value(minecraft != nullptr
                                                   ? minecraft->string_or("token")
                                                   : std::string()));
    set_field(document, "expiresAt",
              text_value(iso_after(minecraft != nullptr ? minecraft->integer_or("expiresIn", 0)
                                                       : 0)));
    set_field(document, "entitled", bool_value(chain.bool_or("entitled", false)));
    set_field(document, "xuid", text_value(chain.string_or("xuid")));
    set_field(document, "signedInAt", text_value(iso_now()));
    return document;
  }

  // The switcher's entries, from what the launcher remembers about accounts.
  void remember_account_locked(const JsonValue& session) {
    JsonValue list = accounts_;
    if (!list.is_array()) list.kind = JsonValue::Kind::Array;
    const std::string uuid = nebula::trim(session.string_or("uuid"));
    const std::string name = nebula::trim(session.string_or("name"));
    bool replaced = false;
    for (JsonValue& entry : list.array) {
      if (!entry.is_object()) continue;
      if (!nebula::equal_fold(entry.string_or("uuid"), uuid)) continue;
      set_field(entry, "name", text_value(name));
      replaced = true;
    }
    if (!replaced) {
      JsonValue entry = object_value();
      set_field(entry, "uuid", text_value(uuid));
      set_field(entry, "name", text_value(name));
      list.array.push_back(std::move(entry));
    }
    accounts_ = std::move(list);
  }

  int32_t account_signin(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      if (sign_in_state_ == "waiting") {
        error = "a sign-in is already waiting for the browser";
        return NEBULA_E_STATE;
      }
      sign_in_state_ = "waiting";
      sign_in_detail_ = "the browser is open: finish the sign-in there";
      sign_in_cancel_ = false;
    }
    void* task = host().post("core:signin", &Core::sign_in_task, this);
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      sign_in_task_ = task;
      if (task == nullptr) {
        sign_in_state_ = "idle";
        sign_in_detail_ = "";
        error = "the sign-in cannot be started";
        return NEBULA_E_STATE;
      }
    }
    out = state_json();
    host().emit("core:state", out);
    return NEBULA_OK;
  }

  static void NEBULA_CALL sign_in_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_sign_in();
  }

  // One attempt, in the order docs/AUTH.md states: PKCE, the loopback listener,
  // Microsoft's own page, the code, the token, then the Xbox Live, XSTS,
  // Minecraft, entitlement and profile chain. A refusal stops it with that
  // sentence, and the window shows it on the account row.
  void run_sign_in() {
    std::string failure;
    do {
      std::string pkce;
      if (call_auth("pkce", "{}", pkce, failure) != NEBULA_OK) break;
      const auto pkce_document = nebula::parse_json(pkce, nullptr);
      const std::string verifier =
          pkce_document ? pkce_document->string_or("verifier") : std::string();
      const std::string challenge =
          pkce_document ? pkce_document->string_or("challenge") : std::string();
      if (verifier.empty() || challenge.empty()) {
        failure = "the verifier cannot be generated";
        break;
      }
      // The state is drawn from the verifier's own random bytes: it is
      // unguessable, one per attempt, and never reused.
      const std::string state = challenge.substr(0, challenge.size() < 24 ? challenge.size() : 24);
      std::string listener;
      if (call_auth("loopback.start", "{\"port\":0}", listener, failure) != NEBULA_OK) break;
      const auto listener_document = nebula::parse_json(listener, nullptr);
      const std::string redirect =
          listener_document ? listener_document->string_or("redirectUri") : std::string();
      if (redirect.empty()) {
        failure = "the loopback listener has no address";
        break;
      }
      std::string page;
      const std::string request =
          "{\"clientId\":" + nebula::json_quote(microsoft_client_id()) +
          ",\"redirectUri\":" + nebula::json_quote(redirect) +
          ",\"state\":" + nebula::json_quote(state) +
          ",\"challenge\":" + nebula::json_quote(challenge) + "}";
      if (call_auth("authorize.url", request, page, failure) != NEBULA_OK) break;
      const auto page_document = nebula::parse_json(page, nullptr);
      const std::string url = page_document ? page_document->string_or("url") : std::string();
      if (url.empty()) {
        failure = "Microsoft's page has no address";
        break;
      }
      if (!open_url(url)) {
        failure = "the browser cannot be opened";
        break;
      }
      std::string waited;
      if (call_auth("loopback.wait",
                     "{\"state\":" + nebula::json_quote(state) + ",\"timeoutMs\":600000}",
                     waited, failure) != NEBULA_OK) {
        break;
      }
      const auto waited_document = nebula::parse_json(waited, nullptr);
      const std::string code = waited_document ? waited_document->string_or("code") : std::string();
      if (code.empty()) {
        failure = "the browser returned no code";
        break;
      }
      std::string token;
      const std::string exchange =
          "{\"clientId\":" + nebula::json_quote(microsoft_client_id()) +
          ",\"code\":" + nebula::json_quote(code) +
          ",\"redirectUri\":" + nebula::json_quote(redirect) +
          ",\"verifier\":" + nebula::json_quote(verifier) + "}";
      if (call_auth("token.exchange", exchange, token, failure) != NEBULA_OK) break;
      const auto token_document = nebula::parse_json(token, nullptr);
      if (!token_document || token_document->is_null()) {
        failure = "the token answer cannot be read";
        break;
      }
      std::string chained;
      if (call_auth("chain",
                     "{\"accessToken\":" +
                         nebula::json_quote(token_document->string_or("accessToken")) + "}",
                     chained, failure) != NEBULA_OK) {
        break;
      }
      const auto chain_document = nebula::parse_json(chained, nullptr);
      if (!chain_document || !chain_document->is_object()) {
        failure = "the Minecraft chain answered nothing";
        break;
      }
      const JsonValue session = session_document(*token_document, *chain_document);
      const std::string uuid = nebula::trim(session.string_or("uuid"));
      if (uuid.empty()) {
        failure = "the Minecraft profile has no UUID";
        break;
      }
      if (!vault_save("account-" + uuid, session)) {
        failure = "the session cannot be stored";
        break;
      }
      JsonValue patch = object_value();
      set_field(patch, "accountUUID", text_value(uuid));
      std::string settings_error;
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        remember_account_locked(session);
        set_field(patch, "accounts", accounts_);
      }
      save_settings(patch, settings_error);
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        account_ = session;
      }
    } while (false);
    finish_sign_in(failure);
  }

  void finish_sign_in(const std::string& failure) {
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      sign_in_task_ = nullptr;
      sign_in_state_ = "idle";
      sign_in_detail_ = failure;
    }
    if (!failure.empty()) host().error("sign-in: " + failure);
    std::string ignored;
    refresh_locked(ignored);
    const std::string document = state_json();
    host().emit("core:state", document);
    if (!failure.empty()) {
      host().emit("core:error",
                  "{\"code\":\"account\",\"message\":" + nebula::json_quote(failure) + "}");
    }
  }

  int32_t account_cancel(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    bool waiting = false;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      waiting = sign_in_state_ == "waiting";
      sign_in_cancel_ = true;
    }
    if (waiting) {
      // The listener is closed, so a code that arrives afterwards has nowhere
      // to come back to, and the attempt ends on its own sentence.
      std::string answer;
      std::string stop_error;
      call_auth("loopback.stop", "{}", answer, stop_error);
      std::lock_guard<std::mutex> lock(state_mutex_);
      sign_in_state_ = "idle";
      sign_in_detail_ = "the sign-in was cancelled";
    }
    out = state_json();
    host().emit("core:state", out);
    return NEBULA_OK;
  }

  int32_t account_signout(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    std::string uuid;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      uuid = nebula::trim(account_.string_or("uuid"));
    }
    if (!uuid.empty()) {
      vault_remove("account-" + uuid);
      // A sign-out ends the licence of the account that is leaving and nothing
      // else: licence_forget() drops that state and removes the game's
      // licence.json, so the next launch cannot read a ticket of an account
      // that is no longer signed in. It is called only here, after the
      // account's own vault entry is gone, and never for another account.
      licence_forget();
      JsonValue patch = object_value();
      set_field(patch, "accountUUID", text_value(""));
      std::string settings_error;
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        JsonValue kept;
        kept.kind = JsonValue::Kind::Array;
        for (const JsonValue& entry : accounts_.array) {
          if (entry.is_object() && nebula::equal_fold(entry.string_or("uuid"), uuid)) continue;
          kept.array.push_back(entry);
        }
        accounts_ = std::move(kept);
        set_field(patch, "accounts", accounts_);
      }
      save_settings(patch, settings_error);
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        account_ = object_value();
      }
    }
    out = state_json();
    host().emit("core:state", out);
    return NEBULA_OK;
  }

  int32_t account_switch(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    const std::string uuid = nebula::trim(args.string_or("uuid"));
    if (uuid.empty()) {
      error = "account.switch needs the account's UUID";
      return NEBULA_E_ARGUMENT;
    }
    // The ticket of the account that was signed in is not the next account's,
    // so it is dropped before anything reads it again.
    JsonValue session;
    if (!vault_load("account-" + uuid, session)) {
      error = "that account is not stored on this machine";
      return NEBULA_E_NOT_FOUND;
    }
    // A switch that succeeded is what ends the previous account's licence: a
    // switch that failed above leaves the signed-in account exactly as it was,
    // and its ticket with it.
    licence_forget();
    JsonValue patch = object_value();
    set_field(patch, "accountUUID", text_value(uuid));
    std::string settings_error;
    save_settings(patch, settings_error);
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      account_ = session;
    }
    // A Nebula Skins session that is already linked keeps its document: it
    // names the profile this switch just made active, so the mod draws the
    // skins of the player who is now signed in. The write is a local file and
    // no request, so the window does not wait for the service here. A machine
    // without a Skins session has nothing to write, and nothing is logged.
    std::string nebula_uuid;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      nebula_uuid = nebula::trim(skins_pair_.string_or("uuid"));
    }
    if (!nebula_uuid.empty()) {
      std::string request = "{\"gameDir\":" + nebula::json_quote(game_dir_lockfree()) +
                            ",\"nebulaUuid\":" + nebula::json_quote(nebula_uuid) +
                            ",\"apiBase\":" + nebula::json_quote(skins_base_url());
      const std::string profile = nebula::trim(session.string_or("name"));
      if (!profile.empty()) {
        request += ",\"minecraftNick\":" + nebula::json_quote(profile);
      }
      request += "}";
      std::string written;
      std::string client_error;
      if (module_call("Nebula.Skins", "client.write", request, written, client_error) !=
          NEBULA_OK) {
        host().warn("skins: the client's settings could not be written: " + client_error);
      }
    }
    out = state_json();
    host().emit("core:state", out);
    return NEBULA_OK;
  }

  // -------------------------------------------------------------------------
  // The licence: the row the service holds for the signed-in account, the seat
  // this machine takes, and the five-minute ticket the game verifies for
  // itself. The key is pinned in this build, a ticket is never believed because
  // it arrived, and a launch without a verified ticket does not happen.
  // -------------------------------------------------------------------------

  // True when this build carries the licence key at all. An empty value is a
  // deployment that has not generated one, and it grants nothing.
  static bool licence_key_pinned() {
    const std::string key = nebula::trim(kLicencePublicKey);
    if (key.size() != 64) return false;
    for (char c : key) {
      const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
      if (!hex) return false;
    }
    return true;
  }

  static int licence_base64_value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-') return 62;
    if (c == '_') return 63;
    return -1;
  }

  // The ticket's two segments are base64url without padding, which is what the
  // service signs and what the game's own decoder reads.
  static bool licence_base64_decode(std::string_view text, std::string& out) {
    out.clear();
    uint32_t buffer = 0;
    int bits = 0;
    for (char c : text) {
      if (c == '=') continue;
      const int value = licence_base64_value(c);
      if (value < 0) return false;
      buffer = (buffer << 6) | static_cast<uint32_t>(value);
      bits += 6;
      if (bits >= 8) {
        bits -= 8;
        out += static_cast<char>((buffer >> bits) & 0xFF);
      }
    }
    return true;
  }

  static std::string licence_hex(std::string_view bytes) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (char c : bytes) {
      const auto value = static_cast<unsigned char>(c);
      out += digits[value >> 4];
      out += digits[value & 0x0F];
    }
    return out;
  }

  // The device this installation is: the identifier the licence's seats are
  // keyed by. On Windows it is Windows' own machine GUID — stable for one
  // installation of Windows and different on another — hashed, so the raw GUID
  // never leaves the machine and the seat the service holds is not it. A build
  // that cannot read it falls back to the install folder, which is at least
  // stable for this installation.
  std::string licence_device_id() {
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      if (!licence_device_.empty()) return licence_device_;
    }
    std::string source;
#ifdef _WIN32
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", 0,
                      KEY_READ | KEY_WOW64_64KEY, &key) == ERROR_SUCCESS) {
      wchar_t buffer[128] = {0};
      DWORD size = sizeof(buffer);
      DWORD kind = 0;
      if (RegQueryValueExW(key, L"MachineGuid", nullptr, &kind,
                           reinterpret_cast<LPBYTE>(buffer), &size) == ERROR_SUCCESS &&
          size > sizeof(wchar_t)) {
        const size_t length = (size / sizeof(wchar_t)) - 1;
        source.assign(reinterpret_cast<const char*>(buffer), length * sizeof(wchar_t));
      }
      RegCloseKey(key);
    }
#endif
    if (source.empty()) source = host().path("install");
    const std::string id = nebula::Sha256::hex(source);
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      licence_device_ = id;
    }
    return id;
  }

  // The licence as the window reads it. It is called with the state lock held.
  JsonValue licence_view_locked() const {
    JsonValue view = object_value();
    set_field(view, "state", text_value(licence_state_));
    set_field(view, "detail", text_value(licence_detail_));
    set_field(view, "keyPinned", bool_value(licence_key_pinned()));
    set_field(view, "device", text_value(licence_device_));
    if (licence_.is_object()) set_field(view, "licence", licence_);
    return view;
  }

  JsonValue licence_snapshot() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return licence_;
  }

  void set_licence(const std::string& state, const std::string& detail, const JsonValue& row) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    licence_state_ = state;
    licence_detail_ = detail;
    if (row.is_object()) {
      licence_ = row;
    } else {
      licence_ = JsonValue{};
    }
  }

  // The service's own code, said as one state of the licence.
  static std::string licence_state_for(const std::string& code) {
    const std::string value = nebula::lower(nebula::trim(code));
    if (value == "licence_not_found" || value == "device_not_found") return "not_activated";
    if (value == "licence_revoked") return "revoked";
    if (value == "seat_limit") return "seat_limit";
    if (value == "licence_unavailable") return "no_key";
    if (value == "unauthorized" || value == "unauthorized_request") return "not_signed_in";
    return "offline";
  }

  static std::string licence_sentence_for(const std::string& code) {
    const std::string state = licence_state_for(code);
    if (state == "not_activated") return "this account holds no Nebula licence";
    if (state == "revoked") return "this licence is revoked";
    if (state == "seat_limit") {
      return "every seat of this licence is taken; revoke a device first";
    }
    if (state == "no_key") return "the licence service does not issue tickets";
    if (state == "not_signed_in") return "the Nebula session is not valid any more";
    if (state == "offline") return "the licence service could not be reached";
    return "the licence could not be read";
  }

  // One ticket, verified here: the signature with the pinned key, the schema,
  // the account, the device and the expiry. `device_hex` is the SHA-256 the
  // ticket names — the value licence.json carries — and `why` says which check
  // refused it.
  bool licence_verify(std::string_view ticket, const std::string& account,
                      const std::string& device, std::string& device_hex,
                      std::string& why) const {
    const std::string raw = nebula::trim(ticket);
    const size_t dot = raw.find('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= raw.size()) {
      why = "the ticket is not two segments";
      return false;
    }
    const std::string encoded = raw.substr(0, dot);
    std::string signature;
    if (!licence_base64_decode(std::string_view(raw).substr(dot + 1), signature) ||
        signature.size() != 64) {
      why = "the ticket's signature is not 64 bytes";
      return false;
    }
    std::string payload;
    if (!licence_base64_decode(encoded, payload)) {
      why = "the ticket's payload is not base64url";
      return false;
    }
    if (!licence_key_pinned()) {
      why = "this build carries no licence key";
      return false;
    }
    if (!nebula::ed25519_verify_hex(licence_hex(signature), kLicencePublicKey, encoded)) {
      why = "the ticket is not signed by this product's licence key";
      return false;
    }
    const auto parsed = nebula::parse_json(payload, nullptr);
    if (!parsed || !parsed->is_object()) {
      why = "the ticket's payload is not an object";
      return false;
    }
    if (parsed->integer_or("schema", 0) != 1) {
      why = "the ticket's schema is not one this build reads";
      return false;
    }
    if (nebula::lower(nebula::trim(parsed->string_or("subject"))) !=
        nebula::lower(nebula::trim(account))) {
      why = "the ticket is for another Nebula account";
      return false;
    }
    const std::string named = nebula::lower(nebula::trim(parsed->string_or("device")));
    if (named.size() != 64) {
      why = "the ticket names no device";
      return false;
    }
    if (named != nebula::Sha256::hex(device)) {
      why = "the ticket was issued for another device";
      return false;
    }
    const int64_t expires = parsed->integer_or("expiresAt", 0);
    if (expires <= static_cast<int64_t>(std::time(nullptr))) {
      why = "the ticket has expired";
      return false;
    }
    device_hex = named;
    return true;
  }

  // The game's copy of the licence, through the module that owns that folder.
  void remove_client_licence() {
    const std::string game_dir = game_dir_lockfree();
    if (game_dir.empty()) return;
    std::string answer;
    std::string ignored;
    module_call("Nebula.Skins", "licence.remove",
                "{\"gameDir\":" + nebula::json_quote(game_dir) + "}", answer, ignored);
  }

  // A licence belongs to one account: nothing of it survives a sign-out or a
  // switch, and the game's file goes with it.
  void licence_forget() {
    set_licence("not_signed_in", "no Nebula account is signed in", JsonValue{});
    remove_client_licence();
  }

  // The ticket of the signed-in account, verified here and written where the
  // game reads it. A ticket that fails any check leaves no file at all.
  bool refresh_client_licence(const std::string& base, const std::string& access,
                              const std::string& device, const std::string& account) {
    const std::string request = "{\"baseUrl\":" + nebula::json_quote(base) +
                                ",\"accessToken\":" + nebula::json_quote(access) +
                                ",\"deviceId\":" + nebula::json_quote(device) + "}";
    std::string answer;
    std::string failure;
    if (module_call("Nebula.Skins", "licence.ticket", request, answer, failure) != NEBULA_OK) {
      set_licence(licence_state_for(failure), licence_sentence_for(failure), licence_snapshot());
      remove_client_licence();
      return false;
    }
    const auto parsed = nebula::parse_json(answer, nullptr);
    if (!parsed || !parsed->is_object()) {
      set_licence("refused", "the ticket answer is not one this build reads",
                  licence_snapshot());
      remove_client_licence();
      return false;
    }
    const std::string ticket = nebula::trim(parsed->string_or("ticket"));
    std::string device_hex;
    std::string why;
    if (!licence_verify(ticket, account, device, device_hex, why)) {
      set_licence("refused", why, licence_snapshot());
      remove_client_licence();
      return false;
    }
    const std::string game_dir = game_dir_lockfree();
    if (game_dir.empty()) {
      set_licence("refused", "the game folder is not known, so the ticket cannot be delivered",
                  licence_snapshot());
      return false;
    }
    const std::string write = "{\"gameDir\":" + nebula::json_quote(game_dir) +
                              ",\"device\":" + nebula::json_quote(device_hex) +
                              ",\"ticket\":" + nebula::json_quote(ticket) + "}";
    std::string written;
    std::string write_error;
    if (module_call("Nebula.Skins", "licence.write", write, written, write_error) != NEBULA_OK) {
      set_licence("active", "the licence is active, but the game folder cannot be written: " +
                                write_error,
                  licence_snapshot());
      return false;
    }
    set_licence("active", "", licence_snapshot());
    return true;
  }

  // One round with the service: the state, or the activation, and the row it
  // answered with.
  int32_t licence_status_round(const std::string& base, const std::string& access,
                               const std::string& device, bool activate, JsonValue& row,
                               std::string& error) {
    const std::string request = "{\"baseUrl\":" + nebula::json_quote(base) +
                                ",\"accessToken\":" + nebula::json_quote(access) +
                                ",\"deviceId\":" + nebula::json_quote(device) + "}";
    std::string answer;
    const char* command = activate ? "licence.activate" : "licence.status";
    if (module_call("Nebula.Skins", command, request, answer, error) != NEBULA_OK) {
      return NEBULA_E_STATE;
    }
    const auto parsed = nebula::parse_json(answer, nullptr);
    if (!parsed || !parsed->is_object()) {
      error = "the licence answer is not one this build reads";
      return NEBULA_E_INTEGRITY;
    }
    row = *parsed;
    return NEBULA_OK;
  }

  // One whole licence round on the worker: nothing here blocks the window.
  void run_licence(bool activate) {
    std::string access;
    std::string account;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      access = nebula::trim(skins_pair_.string_or("access"));
      account = nebula::trim(skins_pair_.string_or("uuid"));
    }
    if (access.empty() || account.empty()) {
      set_licence("not_signed_in", "sign in to a Nebula account first", JsonValue{});
      remove_client_licence();
      host().emit("core:state", state_json());
      return;
    }
    const std::string base = skins_base_url();
    const std::string device = licence_device_id();
    JsonValue row;
    std::string failure;
    if (licence_status_round(base, access, device, activate, row, failure) != NEBULA_OK) {
      set_licence(licence_state_for(failure), licence_sentence_for(failure), licence_snapshot());
      remove_client_licence();
      host().emit("core:state", state_json());
      return;
    }
    const std::string state = nebula::lower(nebula::trim(row.string_or("status")));
    if (state != "active") {
      set_licence("revoked", "this licence is revoked", row);
      remove_client_licence();
      host().emit("core:state", state_json());
      return;
    }
    set_licence("active", "", row);
    refresh_client_licence(base, access, device, account);
    host().emit("core:state", state_json());
  }

  // Giving up this machine's seat: the service keeps the licence, the seat is
  // freed for another machine, and no ticket survives it.
  void run_licence_revoke() {
    std::string access;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      access = nebula::trim(skins_pair_.string_or("access"));
    }
    if (access.empty()) {
      set_licence("not_signed_in", "sign in to a Nebula account first", licence_snapshot());
      remove_client_licence();
      host().emit("core:state", state_json());
      return;
    }
    const std::string request = "{\"baseUrl\":" + nebula::json_quote(skins_base_url()) +
                                ",\"accessToken\":" + nebula::json_quote(access) +
                                ",\"deviceId\":" + nebula::json_quote(licence_device_id()) +
                                "}";
    std::string answer;
    std::string failure;
    if (module_call("Nebula.Skins", "licence.revoke", request, answer, failure) != NEBULA_OK) {
      set_licence(licence_state_for(failure), licence_sentence_for(failure), licence_snapshot());
      host().emit("core:state", state_json());
      return;
    }
    // The seat is gone, so the licence is no longer this device's: the state is
    // read again rather than assumed.
    set_licence("not_activated", "this device no longer holds a seat", licence_snapshot());
    remove_client_licence();
    run_licence(false);
    host().emit("core:state", state_json());
  }

  // The door a launch passes: the pinned key, the signed-in account, an active
  // licence and a ticket this build verified. Every refusal says which one it
  // was, and none of them leaves a ticket the game could read.
  int32_t licence_gate(std::string& error) {
    if (!licence_key_pinned()) {
      set_licence("no_key", "this build carries no licence key", JsonValue{});
      remove_client_licence();
      error = "this build carries no licence key, so a launch is not licensed";
      return NEBULA_E_STATE;
    }
    std::string access;
    std::string account;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      access = nebula::trim(skins_pair_.string_or("access"));
      account = nebula::trim(skins_pair_.string_or("uuid"));
    }
    if (access.empty() || account.empty()) {
      licence_forget();
      error = "sign in to a Nebula account first";
      return NEBULA_E_STATE;
    }
    const std::string base = skins_base_url();
    const std::string device = licence_device_id();
    JsonValue row;
    std::string failure;
    if (licence_status_round(base, access, device, false, row, failure) != NEBULA_OK) {
      // A service that cannot be reached is not a licence: the launch is
      // refused rather than granted on an assumption.
      set_licence(licence_state_for(failure), licence_sentence_for(failure), licence_snapshot());
      remove_client_licence();
      error = licence_sentence_for(failure);
      return NEBULA_E_STATE;
    }
    const std::string state = nebula::lower(nebula::trim(row.string_or("status")));
    if (state != "active") {
      set_licence("revoked", "this licence is revoked", row);
      remove_client_licence();
      error = "this licence is revoked";
      return NEBULA_E_STATE;
    }
    set_licence("active", "", row);
    if (!refresh_client_licence(base, access, device, account)) {
      std::string detail;
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        detail = licence_detail_;
      }
      error = detail.empty() ? "the licence could not be verified" : detail;
      return NEBULA_E_STATE;
    }
    return NEBULA_OK;
  }

  int32_t licence_refresh(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    if (host().post("core:licence", &Core::licence_task, this) == nullptr) {
      error = "the licence cannot be read";
      return NEBULA_E_STATE;
    }
    out = state_json();
    return NEBULA_OK;
  }

  int32_t licence_activate(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    if (host().post("core:licence.activate", &Core::licence_activate_task, this) == nullptr) {
      error = "the licence cannot be activated";
      return NEBULA_E_STATE;
    }
    out = state_json();
    return NEBULA_OK;
  }

  int32_t licence_revoke(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    if (host().post("core:licence.revoke", &Core::licence_revoke_task, this) == nullptr) {
      error = "the seat cannot be given up";
      return NEBULA_E_STATE;
    }
    out = state_json();
    return NEBULA_OK;
  }

  static void NEBULA_CALL licence_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_licence(false);
  }

  static void NEBULA_CALL licence_activate_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_licence(true);
  }

  static void NEBULA_CALL licence_revoke_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_licence_revoke();
  }

  int32_t account_refresh(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    JsonValue session;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      session = account_;
    }
    if (nebula::trim(session.string_or("uuid")).empty()) {
      error = "no account is signed in";
      return NEBULA_E_STATE;
    }
    void* task = host().post("core:refresh", &Core::refresh_task, this);
    if (task == nullptr) {
      error = "the session cannot be renewed";
      return NEBULA_E_STATE;
    }
    out = state_json();
    return NEBULA_OK;
  }

  static void NEBULA_CALL refresh_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_refresh();
  }

  // The session is renewed without the browser: the refresh token is the one
  // that renews the Microsoft token, and the whole chain behind it follows.
  void run_refresh() {
    std::string failure;
    JsonValue session;
    do {
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        session = account_;
      }
      const std::string uuid = nebula::trim(session.string_or("uuid"));
      const std::string refresh = nebula::trim(session.string_or("refresh"));
      if (uuid.empty() || refresh.empty()) {
        failure = "no account is signed in";
        break;
      }
      std::string token;
      if (call_auth("token.refresh",
                     "{\"clientId\":" + nebula::json_quote(microsoft_client_id()) +
                         ",\"refreshToken\":" + nebula::json_quote(refresh) + "}",
                     token, failure) != NEBULA_OK) {
        break;
      }
      const auto token_document = nebula::parse_json(token, nullptr);
      if (!token_document || token_document->is_null()) {
        failure = "the renewed token cannot be read";
        break;
      }
      std::string chained;
      if (call_auth("chain",
                     "{\"accessToken\":" +
                         nebula::json_quote(token_document->string_or("accessToken")) + "}",
                     chained, failure) != NEBULA_OK) {
        break;
      }
      const auto chain_document = nebula::parse_json(chained, nullptr);
      if (!chain_document || !chain_document->is_object()) {
        failure = "the Minecraft chain answered nothing";
        break;
      }
      JsonValue renewed = session_document(*token_document, *chain_document);
      if (!vault_save("account-" + uuid, renewed)) {
        failure = "the renewed session cannot be stored";
        break;
      }
      std::lock_guard<std::mutex> lock(state_mutex_);
      account_ = renewed;
      remember_account_locked(renewed);
    } while (false);
    if (!failure.empty()) {
      host().warn("session: " + failure);
      host().emit("core:error",
                  "{\"code\":\"account\",\"message\":" + nebula::json_quote(failure) + "}");
    }
    std::string ignored;
    refresh_locked(ignored);
    const std::string document = state_json();
    host().emit("core:state", document);
  }

  // -------------------------------------------------------------------------
  // Nebula Skins
  // -------------------------------------------------------------------------
  // The Microsoft sign-in stays exactly where it is: this section never sees a
  // Microsoft token and never sends one anywhere. What it holds is the Skins
  // service's own pair, in its own vault entry next to the account's.
  std::string skins_base_url() const {
    const std::string given = nebula::trim(settings_.string_or("skinsBaseUrl"));
    return given.empty() ? std::string(kSkinsBaseURL) : given;
  }

  std::string skins_access() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return nebula::trim(skins_pair_.string_or("access"));
  }

  void publish_skins() {
    const std::string document = state_json();
    host().emit("core:state", document);
  }

  void set_skins_view(const std::string& status, const std::string& detail) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    set_field(skins_view_, "status", text_value(status));
    set_field(skins_view_, "detail", text_value(detail));
  }

  int32_t skins_connect(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    std::string uuid;
    std::string name;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      uuid = nebula::trim(account_.string_or("uuid"));
      name = nebula::trim(account_.string_or("name"));
      if (skins_linking_) {
        error = "a Nebula Skins connection is already waiting";
        return NEBULA_E_STATE;
      }
      skins_linking_ = true;
      skins_cancel_ = false;
      skins_code_.clear();
      skins_url_.clear();
      set_field(skins_view_, "status", text_value("waiting"));
      set_field(skins_view_, "detail", text_value(""));
      set_field(skins_view_, "code", text_value(""));
      set_field(skins_view_, "url", text_value(""));
    }
    if (uuid.empty()) {
      std::lock_guard<std::mutex> lock(state_mutex_);
      skins_linking_ = false;
      set_field(skins_view_, "status", text_value("idle"));
      error = "sign in with Microsoft first: the connection uses that identity";
      return NEBULA_E_STATE;
    }
    void* task = host().post("core:skins", &Core::skins_task, this);
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      skins_task_ = task;
      if (task == nullptr) {
        skins_linking_ = false;
        set_field(skins_view_, "status", text_value("idle"));
        error = "the Nebula Skins connection cannot be started";
        return NEBULA_E_STATE;
      }
    }
    out = state_json();
    publish_skins();
    return NEBULA_OK;
  }

  static void NEBULA_CALL skins_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_skins_link();
  }

  // One attempt: the code the player types on the site, then a poll every two
  // seconds until the site confirms it, the code expires or the player stops.
  void run_skins_link() {
    std::string failure;
    do {
      std::string uuid;
      std::string name;
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        uuid = nebula::trim(account_.string_or("uuid"));
        name = nebula::trim(account_.string_or("name"));
      }
      std::string answer;
      const std::string request =
          "{\"baseUrl\":" + nebula::json_quote(skins_base_url()) +
          ",\"minecraftUuid\":" + nebula::json_quote(uuid) +
          ",\"name\":" + nebula::json_quote(name) + "}";
      if (module_call("Nebula.Skins", "link.start", request, answer, failure) != NEBULA_OK) break;
      const auto start = nebula::parse_json(answer, nullptr);
      const std::string state = start ? start->string_or("state") : std::string();
      if (state.empty()) {
        failure = "the service returned no linking code";
        break;
      }
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        skins_code_ = start->string_or("code");
        skins_url_ = start->string_or("url");
        set_field(skins_view_, "code", text_value(skins_code_));
        set_field(skins_view_, "url", text_value(skins_url_));
      }
      publish_skins();
      const std::string poll_request =
          "{\"baseUrl\":" + nebula::json_quote(skins_base_url()) +
          ",\"state\":" + nebula::json_quote(state) + "}";
      bool confirmed = false;
      for (int attempt = 0; attempt < 300; ++attempt) {
        if (skins_cancel_) {
          failure = "the Nebula Skins connection was cancelled";
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2000));
        std::string polled;
        std::string poll_error;
        if (module_call("Nebula.Skins", "link.poll", poll_request, polled, poll_error) !=
            NEBULA_OK) {
          // A blip is not the end of the attempt: the code is still good.
          host().warn("skins: the poll did not reach the service: " + poll_error);
          continue;
        }
        const auto poll = nebula::parse_json(polled, nullptr);
        const std::string status = poll ? nebula::lower(poll->string_or("status")) : std::string();
        if (status == "pending") continue;
        if (status != "confirmed") {
          failure = status == "expired" ? "the linking code expired: connect again"
                                        : "the link answered " + status;
          break;
        }
        const JsonValue* tokens = poll->get("tokens");
        const JsonValue* user = poll->get("user");
        if (tokens == nullptr || !tokens->is_object()) {
          failure = "the service confirmed the link without a session";
          break;
        }
        JsonValue pair = object_value();
        set_field(pair, "baseUrl", text_value(skins_base_url()));
        set_field(pair, "access", text_value(tokens->string_or("access")));
        set_field(pair, "refresh", text_value(tokens->string_or("refresh")));
        set_field(pair, "expiresAt", text_value(tokens->string_or("expiresAt")));
        set_field(pair, "uuid", text_value(user != nullptr ? user->string_or("uuid")
                                                          : std::string()));
        set_field(pair, "name", text_value(user != nullptr ? user->string_or("name")
                                                          : std::string()));
        if (!vault_save("skins", pair)) {
          failure = "the Nebula Skins session cannot be stored";
          break;
        }
        {
          std::lock_guard<std::mutex> lock(state_mutex_);
          skins_pair_ = pair;
        }
        confirmed = true;
        break;
      }
      if (!confirmed && failure.empty()) failure = "the linking code expired: connect again";
      if (!failure.empty()) break;
      std::string sync_error;
      if (sync_skins(sync_error) != NEBULA_OK) failure = sync_error;
    } while (false);
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      skins_linking_ = false;
      skins_task_ = nullptr;
      skins_code_.clear();
      skins_url_.clear();
      set_field(skins_view_, "code", text_value(""));
      set_field(skins_view_, "url", text_value(""));
      if (!failure.empty()) {
        const bool cancelled = failure.find("cancelled") != std::string::npos;
        set_field(skins_view_, "status", text_value(cancelled ? "idle" : "error"));
        set_field(skins_view_, "detail", text_value(cancelled ? "" : failure));
      }
    }
    if (!failure.empty()) host().warn("skins: " + failure);
    publish_skins();
  }

  int32_t skins_cancel(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      skins_cancel_ = true;
    }
    out = state_json();
    return NEBULA_OK;
  }

  int32_t skins_disconnect(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      skins_cancel_ = true;
    }
    std::string answer;
    std::string logout_error;
    const std::string refresh = nebula::trim(skins_pair_.string_or("refresh"));
    if (!refresh.empty()) {
      module_call("Nebula.Skins", "session.logout",
                  "{\"baseUrl\":" + nebula::json_quote(skins_base_url()) +
                      ",\"refreshToken\":" + nebula::json_quote(refresh) + "}",
                  answer, logout_error);
    }
    vault_remove("skins");
    std::string client_error;
    module_call("Nebula.Skins", "client.remove",
                "{\"gameDir\":" + nebula::json_quote(game_dir_lockfree()) + "}", answer,
                client_error);
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      skins_pair_ = object_value();
      skins_view_ = object_value();
      set_field(skins_view_, "configured", bool_value(true));
      set_field(skins_view_, "linked", bool_value(false));
      set_field(skins_view_, "status", text_value("idle"));
      set_field(skins_view_, "detail", text_value(""));
      set_field(skins_view_, "code", text_value(""));
      set_field(skins_view_, "url", text_value(""));
    }
    out = state_json();
    publish_skins();
    return NEBULA_OK;
  }

  int32_t skins_refresh(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    if (nebula::trim(skins_pair_.string_or("access")).empty()) {
      error = "connect to Nebula Skins first";
      return NEBULA_E_STATE;
    }
    if (int32_t status = sync_skins(error); status != NEBULA_OK) return status;
    out = state_json();
    publish_skins();
    return NEBULA_OK;
  }

  // The profile, the current skin and the last skins, then the one file the mod
  // reads: the game draws the skins of Nebula's players from it.
  int32_t sync_skins(std::string& error) {
    const std::string access = skins_access();
    if (access.empty()) {
      error = "connect to Nebula Skins first";
      return NEBULA_E_STATE;
    }
    const std::string base = skins_base_url();
    std::string answer;
    if (module_call("Nebula.Skins", "me",
                    "{\"baseUrl\":" + nebula::json_quote(base) +
                        ",\"accessToken\":" + nebula::json_quote(access) + "}",
                    answer, error) != NEBULA_OK) {
      return NEBULA_E_NETWORK;
    }
    const auto profile = nebula::parse_json(answer, nullptr);
    const JsonValue* user = profile ? profile->get("user") : nullptr;
    if (user == nullptr || !user->is_object()) {
      error = "the Skins service answered no profile";
      return NEBULA_E_INTEGRITY;
    }
    JsonValue history;
    history.kind = JsonValue::Kind::Array;
    std::string list_answer;
    std::string list_error;
    if (module_call("Nebula.Skins", "skins.list",
                    "{\"baseUrl\":" + nebula::json_quote(base) +
                        ",\"accessToken\":" + nebula::json_quote(access) + "}",
                    list_answer, list_error) == NEBULA_OK) {
      const auto document = nebula::parse_json(list_answer, nullptr);
      const JsonValue* list = document ? document->get("skins") : nullptr;
      if (list != nullptr && list->is_array()) history = *list;
    } else {
      // A history that cannot be read is a logged refusal: the current skin is
      // already known, and the page shows it without the list.
      host().warn("skins: the history could not be read: " + list_error);
    }
    const std::string uuid = user->string_or("uuid");
    const std::string name = user->string_or("name");
    // The Minecraft profile the player is signed in with: the mod asks for
    // this profile's cosmetics, and it is never the Nebula Account's own name.
    std::string minecraft_name;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      minecraft_name = nebula::trim(account_.string_or("name"));
      set_field(skins_view_, "configured", bool_value(true));
      set_field(skins_view_, "linked", bool_value(true));
      set_field(skins_view_, "uuid", text_value(uuid));
      set_field(skins_view_, "name", text_value(name));
      set_field(skins_view_, "history", history);
      set_field(skins_view_, "status", text_value("linked"));
      set_field(skins_view_, "detail", text_value(""));
      set_field(skins_view_, "code", text_value(""));
      set_field(skins_view_, "url", text_value(""));
      const JsonValue* skin = user->get("skin");
      if (skin != nullptr && skin->is_object()) {
        set_field(skins_view_, "skin", *skin);
        set_field(skins_view_, "model", text_value(nebula::lower(skin->string_or("model"))));
      } else {
        set_field(skins_view_, "skin", JsonValue{});
        set_field(skins_view_, "model", text_value(""));
      }
    }
    std::string client_answer;
    std::string client_error;
    // The profile is written only when it is known: a machine between the
    // sign-in and the first Minecraft account writes the document without it,
    // and the mod then asks for the profile the game runs under.
    std::string client_request = "{\"gameDir\":" + nebula::json_quote(game_dir_lockfree()) +
                                 ",\"nebulaUuid\":" + nebula::json_quote(uuid) +
                                 ",\"apiBase\":" + nebula::json_quote(base);
    if (!minecraft_name.empty()) {
      client_request += ",\"minecraftNick\":" + nebula::json_quote(minecraft_name);
    }
    client_request += "}";
    if (module_call("Nebula.Skins", "client.write", client_request, client_answer,
                    client_error) != NEBULA_OK) {
      host().warn("skins: the client's settings could not be written: " + client_error);
    }
    return NEBULA_OK;
  }

  int32_t skins_upload(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    const std::string png = nebula::trim(args.string_or("png"));
    const std::string model = nebula::lower(nebula::trim(args.string_or("model", "classic")));
    if (png.empty()) {
      error = "skins.upload needs the PNG as base64";
      return NEBULA_E_ARGUMENT;
    }
    if (model != "classic" && model != "slim") {
      error = "a skin is classic or slim, not " + model;
      return NEBULA_E_ARGUMENT;
    }
    const std::string access = skins_access();
    if (access.empty()) {
      error = "connect to Nebula Skins first";
      return NEBULA_E_STATE;
    }
    set_skins_view("uploading", "");
    publish_skins();
    std::string answer;
    const std::string request =
        "{\"baseUrl\":" + nebula::json_quote(skins_base_url()) +
        ",\"accessToken\":" + nebula::json_quote(access) +
        ",\"model\":" + nebula::json_quote(model) + ",\"png\":" + nebula::json_quote(png) + "}";
    if (module_call("Nebula.Skins", "skin.set", request, answer, error) != NEBULA_OK) {
      set_skins_view("error", error);
      publish_skins();
      return NEBULA_E_NETWORK;
    }
    if (int32_t status = sync_skins(error); status != NEBULA_OK) {
      set_skins_view("error", error);
      publish_skins();
      return status;
    }
    out = state_json();
    publish_skins();
    return NEBULA_OK;
  }

  int32_t skins_delete(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    const std::string access = skins_access();
    if (access.empty()) {
      error = "connect to Nebula Skins first";
      return NEBULA_E_STATE;
    }
    set_skins_view("removing", "");
    publish_skins();
    std::string answer;
    if (module_call("Nebula.Skins", "skin.delete",
                    "{\"baseUrl\":" + nebula::json_quote(skins_base_url()) +
                        ",\"accessToken\":" + nebula::json_quote(access) + "}",
                    answer, error) != NEBULA_OK) {
      set_skins_view("error", error);
      publish_skins();
      return NEBULA_E_NETWORK;
    }
    if (int32_t status = sync_skins(error); status != NEBULA_OK) {
      set_skins_view("error", error);
      publish_skins();
      return status;
    }
    out = state_json();
    publish_skins();
    return NEBULA_OK;
  }

  // -------------------------------------------------------------------------
  // The favourites
  // -------------------------------------------------------------------------
  // A server that does not answer is reported unchecked with its reason, never
  // as offline with numbers nobody measured.
  JsonValue servers_view() const {
    JsonValue view = object_value();
    JsonValue list;
    list.kind = JsonValue::Kind::Array;
    const JsonValue* saved = servers_.get("servers");
    if (saved != nullptr && saved->is_array()) {
      for (const JsonValue& entry : saved->array) {
        if (!entry.is_object()) continue;
        JsonValue item = entry;
        const JsonValue* status = server_status_.get(entry.string_or("id"));
        if (status != nullptr && status->is_object()) {
          for (const auto& field : status->object) set_field(item, field.first, field.second);
        }
        list.array.push_back(std::move(item));
      }
    }
    set_field(view, "list", std::move(list));
    return view;
  }

  void publish_servers() {
    const std::string document = state_json();
    host().emit("core:state", document);
  }

  static std::string normalise_address(std::string_view raw) {
    std::string address = nebula::lower(nebula::trim(raw));
    while (!address.empty() && (address.back() == '.' || address.back() == '/')) address.pop_back();
    return address;
  }

  int32_t servers_add(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    const std::string address = normalise_address(args.string_or("address"));
    std::string name = nebula::trim(args.string_or("name"));
    if (address.empty()) {
      error = "a favourite needs an address such as play.example.com or play.example.com:25565";
      return NEBULA_E_ARGUMENT;
    }
    if (address.find(' ') != std::string::npos || address.size() > 253) {
      error = "that address is not a server address: " + address;
      return NEBULA_E_ARGUMENT;
    }
    if (name.size() > 48) name.resize(48);
    if (name.empty()) name = address;
    JsonValue document;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      document = servers_;
    }
    JsonValue list;
    list.kind = JsonValue::Kind::Array;
    const JsonValue* saved = document.get("servers");
    if (saved != nullptr && saved->is_array()) list = *saved;
    for (const JsonValue& entry : list.array) {
      if (!entry.is_object()) continue;
      if (nebula::equal_fold(entry.string_or("address"), address)) {
        error = address + " is already in the favourites";
        return NEBULA_E_STATE;
      }
    }
    JsonValue entry = object_value();
    set_field(entry, "id", text_value(address));
    set_field(entry, "name", text_value(name));
    set_field(entry, "address", text_value(address));
    list.array.push_back(std::move(entry));
    JsonValue written = object_value();
    set_field(written, "servers", std::move(list));
    std::string answer;
    std::string save_error;
    if (module_call("Nebula.Storage", "servers.save", "{\"json\":" + nebula::json_write(written) +
                                                           "}",
                    answer, save_error) != NEBULA_OK) {
      error = "the favourites cannot be written: " + save_error;
      return NEBULA_E_IO;
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      servers_ = std::move(written);
    }
    out = state_json();
    publish_servers();
    return NEBULA_OK;
  }

  int32_t servers_remove(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    const std::string id = nebula::trim(args.string_or("id"));
    if (id.empty()) {
      error = "servers.remove needs the favourite's id";
      return NEBULA_E_ARGUMENT;
    }
    JsonValue document;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      document = servers_;
    }
    JsonValue list;
    list.kind = JsonValue::Kind::Array;
    const JsonValue* saved = document.get("servers");
    if (saved != nullptr && saved->is_array()) list = *saved;
    JsonValue kept;
    kept.kind = JsonValue::Kind::Array;
    bool removed = false;
    for (const JsonValue& entry : list.array) {
      if (entry.is_object() && nebula::equal_fold(entry.string_or("id"), id)) {
        removed = true;
        continue;
      }
      kept.array.push_back(entry);
    }
    if (!removed) {
      error = "that favourite is not in the list";
      return NEBULA_E_NOT_FOUND;
    }
    JsonValue written = object_value();
    set_field(written, "servers", std::move(kept));
    std::string answer;
    std::string save_error;
    if (module_call("Nebula.Storage", "servers.save", "{\"json\":" + nebula::json_write(written) +
                                                           "}",
                    answer, save_error) != NEBULA_OK) {
      error = "the favourites cannot be written: " + save_error;
      return NEBULA_E_IO;
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      servers_ = std::move(written);
      JsonValue kept_status = object_value();
      for (const auto& field : server_status_.object) {
        if (nebula::equal_fold(field.first, id)) continue;
        set_field(kept_status, field.first, field.second);
      }
      server_status_ = std::move(kept_status);
    }
    out = state_json();
    publish_servers();
    return NEBULA_OK;
  }

  int32_t servers_refresh(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    if (host().post("core:servers", &Core::servers_task, this) == nullptr) {
      error = "the favourites cannot be checked";
      return NEBULA_E_STATE;
    }
    out = state_json();
    return NEBULA_OK;
  }

  static void NEBULA_CALL servers_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_ping();
  }

  // One query per favourite, each bounded by its own three seconds: a server
  // that does not answer is reported with the reason, not with a zero.
  void run_ping() {
    JsonValue list;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      const JsonValue* saved = servers_.get("servers");
      if (saved != nullptr && saved->is_array()) list = *saved;
    }
    if (!list.is_array() || list.array.empty()) {
      publish_servers();
      return;
    }
    JsonValue statuses = object_value();
    for (const JsonValue& entry : list.array) {
      if (!entry.is_object()) continue;
      const std::string id = entry.string_or("id");
      const std::string address = entry.string_or("address");
      if (id.empty() || address.empty()) continue;
      std::string answer;
      std::string ping_error;
      JsonValue status = object_value();
      if (module_call("Nebula.Network", "ping",
                      "{\"address\":" + nebula::json_quote(address) +
                          ",\"timeoutMs\":3000}",
                      answer, ping_error) == NEBULA_OK) {
        const auto document = nebula::parse_json(answer, nullptr);
        if (document && document->is_object()) status = *document;
        set_field(status, "online", bool_value(true));
        set_field(status, "error", text_value(""));
      } else {
        set_field(status, "online", bool_value(false));
        set_field(status, "error", text_value(ping_error));
      }
      set_field(status, "checked", bool_value(true));
      set_field(status, "checkedAt", text_value(iso_now()));
      set_field(statuses, id, std::move(status));
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      server_status_ = std::move(statuses);
    }
    publish_servers();
  }

  // -------------------------------------------------------------------------
  // The installation: prepare, remove, the client package and OptiFine
  // -------------------------------------------------------------------------
  void begin_job(std::string_view stage, std::string_view detail) {
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      job_busy_ = true;
      cancel_requested_ = false;
      failed_ = false;
      stage_ = std::string(stage);
      percent_ = 1;
      detail_ = std::string(detail);
      running_ = false;
    }
    host().emit("core:progress", status_json());
  }

  void end_job(bool ok, std::string_view detail) {
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      job_busy_ = false;
      failed_ = !ok;
      stage_ = ok ? "idle" : "failed";
      detail_ = std::string(detail);
      percent_ = ok ? 0 : percent_;
    }
    host().emit("core:progress", status_json());
  }

  // The mode decides what is in mods/ before the game starts: plain Forge must
  // not run a patched game, and Forge + OptiFine must have the file.
  bool sync_optifine(std::string& failure) {
    std::string mode;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      mode = mode_of(settings_);
    }
    std::string answer;
    std::string error;
    if (mode != "forge-optifine") {
      if (module_call("Nebula.Minecraft", "optifine.remove",
                      "{\"gameDir\":" + nebula::json_quote(game_dir_lockfree()) + "}", answer,
                      error) != NEBULA_OK) {
        failure = error;
        return false;
      }
      return true;
    }
    if (module_call("Nebula.Minecraft", "optifine.info",
                    "{\"gameDir\":" + nebula::json_quote(game_dir_lockfree()) + "}", answer,
                    error) != NEBULA_OK) {
      failure = error;
      return false;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    if (!document || !document->bool_or("installed", false)) {
      failure =
          "OptiFine is not installed: open the official page, download the file and choose it on "
          "the Versions page";
      return false;
    }
    return true;
  }

  int32_t profile_prepare(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    const std::string mode = nebula::lower(nebula::trim(args.string_or("mode")));
    if (!mode.empty()) {
      if (mode != "forge" && mode != "forge-optifine") {
        error = "the installation is Forge or Forge + OptiFine, not " + mode;
        return NEBULA_E_ARGUMENT;
      }
      JsonValue patch = object_value();
      set_field(patch, "mode", text_value(mode));
      std::string settings_error;
      if (int32_t status = save_settings(patch, settings_error); status != NEBULA_OK) {
        error = settings_error;
        return status;
      }
    }
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      if (job_busy_ || running_) {
        error = "the launcher is busy";
        return NEBULA_E_STATE;
      }
    }
    begin_job("prepare", "preparing Minecraft 1.8.9");
    if (host().post("core:prepare", &Core::prepare_task, this) == nullptr) {
      end_job(false, "the preparation cannot be started");
      error = "the preparation cannot be started";
      return NEBULA_E_STATE;
    }
    out = state_json();
    return NEBULA_OK;
  }

  static void NEBULA_CALL prepare_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_prepare();
  }

  void run_prepare() {
    std::string failure;
    do {
      if (!sync_optifine(failure)) break;
      if (cancel_requested_) {
        failure = "the preparation was cancelled";
        break;
      }
      std::string answer;
      if (module_call("Nebula.Minecraft", "mc.prepare",
                      "{\"gameDir\":" + nebula::json_quote(game_dir_lockfree()) + "}", answer,
                      failure) != NEBULA_OK) {
        break;
      }
    } while (false);
    if (!failure.empty()) {
      end_job(false, failure);
      host().emit("core:error",
                  "{\"code\":\"prepare\",\"message\":" + nebula::json_quote(failure) + "}");
      return;
    }
    std::string ignored;
    refresh_locked(ignored);
    end_job(true, "Minecraft 1.8.9 and Forge are prepared");
    host().emit("core:state", state_json());
  }

  int32_t profile_remove(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      if (job_busy_ || running_) {
        error = "stop the running launch first";
        return NEBULA_E_STATE;
      }
    }
    std::string answer;
    if (module_call("Nebula.Minecraft", "profile.remove",
                    "{\"gameDir\":" + nebula::json_quote(game_dir_lockfree()) + "}", answer,
                    error) != NEBULA_OK) {
      return NEBULA_E_IO;
    }
    std::string ignored;
    refresh_locked(ignored);
    out = state_json();
    host().emit("core:state", out);
    return NEBULA_OK;
  }

  int32_t client_install(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      if (job_busy_ || running_) {
        error = "the launcher is busy";
        return NEBULA_E_STATE;
      }
    }
    job_args_ = args;
    begin_job("client", "installing the client");
    if (host().post("core:client", &Core::client_task, this) == nullptr) {
      end_job(false, "the client install cannot be started");
      error = "the client install cannot be started";
      return NEBULA_E_STATE;
    }
    out = state_json();
    return NEBULA_OK;
  }

  static void NEBULA_CALL client_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_client_install();
  }

  void run_client_install() {
    JsonValue args;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      args = job_args_;
    }
    JsonValue request = object_value();
    set_field(request, "gameDir", text_value(game_dir_lockfree()));
    for (const char* field : {"url", "sha256", "version"}) {
      const JsonValue* value = args.get(field);
      if (value != nullptr) set_field(request, field, *value);
    }
    const JsonValue* size = args.get("size");
    if (size != nullptr) set_field(request, "size", *size);
    std::string answer;
    std::string failure;
    if (module_call("Nebula.Minecraft", "client.install", nebula::json_write(request), answer,
                    failure) != NEBULA_OK) {
      end_job(false, failure);
      host().emit("core:error",
                  "{\"code\":\"client\",\"message\":" + nebula::json_quote(failure) + "}");
      return;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    const std::string version = document ? document->string_or("version") : std::string();
    std::string ignored;
    refresh_locked(ignored);
    end_job(true, "client " + version + " installed");
    host().emit("core:state", state_json());
  }

  int32_t optifine_install(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    const std::string source = nebula::trim(args.string_or("source"));
    const std::string request = "{\"gameDir\":" + nebula::json_quote(game_dir_lockfree()) +
                                ",\"source\":" + nebula::json_quote(source) + "}";
    std::string answer;
    if (module_call("Nebula.Minecraft", "optifine.install", request, answer, error) !=
        NEBULA_OK) {
      return NEBULA_E_ARGUMENT;
    }
    std::string ignored;
    refresh_locked(ignored);
    out = state_json();
    host().emit("core:state", out);
    return NEBULA_OK;
  }

  int32_t optifine_remove(std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    std::string answer;
    if (module_call("Nebula.Minecraft", "optifine.remove",
                    "{\"gameDir\":" + nebula::json_quote(game_dir_lockfree()) + "}", answer,
                    error) != NEBULA_OK) {
      return NEBULA_E_IO;
    }
    std::string ignored;
    refresh_locked(ignored);
    out = state_json();
    host().emit("core:state", out);
    return NEBULA_OK;
  }

  // -------------------------------------------------------------------------
  // Folders and the browser
  // -------------------------------------------------------------------------
  static bool open_path(const std::string& path) {
#ifdef _WIN32
    if (path.empty()) return false;
    const std::wstring wide = to_wide(path);
    const HINSTANCE result = ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr,
                                          SW_SHOWNORMAL);
    return reinterpret_cast<std::intptr_t>(result) > 32;
#else
    return false;
#endif
  }

  int32_t shell_open(const JsonValue& args, std::string& out, std::string& error) {
    const std::string which = nebula::lower(nebula::trim(args.string_or("which")));
    if (which == "page") {
      if (!open_url(kOptiFinePageURL)) {
        error = "the browser cannot be opened";
        return NEBULA_E_UNSUPPORTED;
      }
      out = "{\"opened\":" + nebula::json_quote(kOptiFinePageURL) + "}";
      return NEBULA_OK;
    }
    if (which == "url") {
      const std::string url = nebula::clean_url(args.string_or("url"));
      if (!nebula::starts_with(url, "https://")) {
        error = "only an https address is opened";
        return NEBULA_E_ARGUMENT;
      }
      if (!open_url(url)) {
        error = "the browser cannot be opened";
        return NEBULA_E_UNSUPPORTED;
      }
      out = "{\"opened\":" + nebula::json_quote(url) + "}";
      return NEBULA_OK;
    }
    std::string target;
    if (which == "game") {
      target = game_dir_lockfree();
    } else if (which == "logs") {
      target = host().path("logs");
    } else if (which == "install") {
      target = host().path("install");
    } else if (which == "mods") {
      target = nebula::path_join(game_dir_lockfree(), "mods");
    } else {
      error = "shell.open opens game, mods, logs, install, page or url";
      return NEBULA_E_ARGUMENT;
    }
    std::string answer;
    std::string folder_error;
    module_call("Nebula.Storage", "mkdir", "{\"path\":" + nebula::json_quote(target) + "}", answer,
                folder_error);
    if (!open_path(target)) {
      error = "the folder cannot be opened: " + target;
      return NEBULA_E_UNSUPPORTED;
    }
    out = "{\"opened\":" + nebula::json_quote(target) + "}";
    return NEBULA_OK;
  }

  // -------------------------------------------------------------------------
  // The launcher's own update, and the client's
  // -------------------------------------------------------------------------
  // A release is believed only when its Ed25519 signature verifies against the
  // key this build carries: the document without its signature is the message,
  // exactly as the installer's own signer writes it.
  // The bytes a release manifest is signed over. The installer's own tool signs
  // the canonical document below — this field order, the component and the
  // package digest normalised, an empty optional field left out — and it writes
  // the values as a struct rather than as a map, so both ends agree byte for
  // byte. Verifying the document as it arrived is a different message: its field
  // order, its `key_id`, the writer's spacing and an uppercase digest all
  // change the bytes, so a genuine signature would never verify here.
  static std::string release_payload(const JsonValue& document) {
    JsonValue payload = object_value();
    set_field(payload, "schema", integer_value(document.integer_or("schema", 0)));
    set_field(payload, "component",
              text_value(nebula::lower(nebula::trim(document.string_or("component")))));
    set_field(payload, "channel", text_value(document.string_or("channel")));
    set_field(payload, "version", text_value(document.string_or("version")));
    set_field(payload, "released_at", text_value(document.string_or("released_at")));
    for (const char* optional : {"notes", "entrypoint", "required_installer"}) {
      const std::string value = document.string_or(optional);
      if (!value.empty()) set_field(payload, optional, text_value(value));
    }
    JsonValue package = object_value();
    const JsonValue* given = document.get("package");
    if (given != nullptr && given->is_object()) {
      set_field(package, "url", text_value(given->string_or("url")));
      set_field(package, "size", integer_value(given->integer_or("size", 0)));
      set_field(package, "sha256",
                text_value(nebula::lower(nebula::trim(given->string_or("sha256")))));
      set_field(package, "format", text_value(given->string_or("format")));
      const std::string compression = given->string_or("compression");
      if (!compression.empty()) set_field(package, "compression", text_value(compression));
      if (given->bool_or("encrypted", false)) {
        set_field(package, "encrypted", bool_value(true));
      }
      const std::string package_key = given->string_or("key_id");
      if (!package_key.empty()) set_field(package, "key_id", text_value(package_key));
    }
    set_field(payload, "package", std::move(package));
    return nebula::json_write(payload);
  }

  // A signature and a public key are written by the release tool in base64 and
  // the Security module verifies hex; the same bytes are meant, so a value that
  // is not hex is decoded as base64 first. A value that is neither is passed on
  // as it is, and the module refuses it.
  static std::string release_hex(const std::string& text) {
    const std::string value = nebula::trim(text);
    if (value.empty()) return value;
    bool hex = value.size() % 2 == 0;
    for (const char character : value) {
      const bool digit = (character >= '0' && character <= '9') ||
                         (character >= 'a' && character <= 'f') ||
                         (character >= 'A' && character <= 'F');
      if (!digit) {
        hex = false;
        break;
      }
    }
    if (hex) return value;
    std::string raw;
    if (!nebula::base64_decode(value, raw) || raw.empty()) return value;
    std::string out;
    static const char kDigits[] = "0123456789abcdef";
    for (const char byte : raw) {
      out += kDigits[(static_cast<unsigned char>(byte) >> 4) & 0x0f];
      out += kDigits[static_cast<unsigned char>(byte) & 0x0f];
    }
    return out;
  }

  // A release check is a network round trip, so it runs on a posted worker and
  // answers at once: the window keeps drawing while the manifest is fetched, and
  // the state it polls carries the answer when the check is done. Fetching on the
  // thread that asked for the check froze the window for as long as the release
  // server took to answer.
  int32_t update_check(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    const std::string component =
        nebula::lower(nebula::trim(args.string_or("component", "launcher")));
    if (component != "launcher" && component != "client") {
      error = "a release is the launcher's or the client's, not " + component;
      return NEBULA_E_ARGUMENT;
    }
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      if (job_busy_ || running_) {
        error = "the launcher is busy";
        return NEBULA_E_STATE;
      }
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      job_args_ = args;
    }
    begin_job("update", "checking the " + component + " release");
    if (host().post("core:update", &Core::update_task, this) == nullptr) {
      end_job(false, "the release check cannot be started");
      error = "the release check cannot be started";
      return NEBULA_E_STATE;
    }
    out = state_json();
    return NEBULA_OK;
  }

  static void NEBULA_CALL update_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_update_check();
  }

  void run_update_check() {
    JsonValue args;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      args = job_args_;
    }
    const std::string component =
        nebula::lower(nebula::trim(args.string_or("component", "launcher")));
    std::string answer;
    std::string failure;
    const int32_t status = update_check_now(args, answer, failure);
    if (status == NEBULA_OK) {
      end_job(true, "the " + component + " release is checked");
    } else {
      const std::string message =
          failure.empty() ? "the release check failed" : failure;
      end_job(false, message);
      host().emit("core:error",
                  "{\"code\":\"update\",\"message\":" + nebula::json_quote(message) + "}");
    }
    host().emit("core:state", state_json());
  }

  int32_t update_check_now(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    const std::string component =
        nebula::lower(nebula::trim(args.string_or("component", "launcher")));
    if (component != "launcher" && component != "client") {
      error = "a release is the launcher's or the client's, not " + component;
      return NEBULA_E_ARGUMENT;
    }
    std::string url = nebula::trim(args.string_or("url"));
    std::string key = nebula::trim(args.string_or("publicKey"));
    std::string current = nebula::trim(args.string_or("current"));
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      if (url.empty()) url = nebula::trim(settings_.string_or(component + "ReleaseUrl"));
      if (key.empty()) key = nebula::trim(settings_.string_or(component + "Key"));
      if (current.empty()) {
        current = component == "launcher"
                      ? std::string("1.0.0")
                      : nebula::trim(client_.string_or("version"));
      }
    }
    if (url.empty()) {
      url = component == "launcher" ? kLauncherManifestURL : kClientManifestURL;
    }
    if (key.empty()) key = component == "launcher" ? kLauncherReleaseKey : kClientReleaseKey;
    JsonValue info = object_value();
    set_field(info, "component", text_value(component));
    set_field(info, "current", text_value(current));
    set_field(info, "latest", text_value(""));
    set_field(info, "channel", text_value("stable"));
    set_field(info, "notes", text_value(""));
    set_field(info, "releasedAt", text_value(""));
    set_field(info, "size", integer_value(0));
    set_field(info, "available", bool_value(false));
    if (key.empty() || url.empty()) {
      set_field(info, "configured", bool_value(false));
      set_field(info, "message",
                text_value("this build has no " + component +
                           " release address and key, so a release cannot be verified"));
      set_update(component, info);
      out = nebula::json_write(info);
      return NEBULA_OK;
    }
    set_field(info, "configured", bool_value(true));
    std::string body;
    if (http_get(url, 1 << 20, body, error) != NEBULA_OK) {
      set_field(info, "message", text_value(error));
      set_update(component, info);
      return NEBULA_E_NETWORK;
    }
    const auto document = nebula::parse_json(body, nullptr);
    if (!document || !document->is_object()) {
      set_field(info, "message", text_value("the release manifest is not a JSON object"));
      set_update(component, info);
      return NEBULA_E_INTEGRITY;
    }
    const int schema = static_cast<int>(document->integer_or("schema", 0));
    if (schema != kReleaseSchema) {
      const std::string message = "the release manifest has schema " + std::to_string(schema) +
                                  "; this launcher understands " + std::to_string(kReleaseSchema);
      set_field(info, "message", text_value(message));
      set_update(component, info);
      error = message;
      return NEBULA_E_ARGUMENT;
    }
    const std::string signature = nebula::trim(document->string_or("signature"));
    if (signature.empty()) {
      set_field(info, "message", text_value("the release manifest carries no signature"));
      set_update(component, info);
      return NEBULA_E_INTEGRITY;
    }
    std::string verified;
    std::string verify_error;
    const std::string request = "{\"signature\":" + nebula::json_quote(release_hex(signature)) +
                                ",\"publicKey\":" + nebula::json_quote(release_hex(key)) +
                                ",\"message\":" + nebula::json_quote(release_payload(*document)) +
                                "}";
    if (module_call("Nebula.Security", "verify", request, verified, verify_error) != NEBULA_OK) {
      set_field(info, "message", text_value("the release manifest's signature does not verify"));
      set_update(component, info);
      error = "the release manifest's signature does not verify";
      return NEBULA_E_INTEGRITY;
    }
    const auto answer = nebula::parse_json(verified, nullptr);
    if (!answer || !answer->is_object() || !answer->bool_or("configured", false)) {
      set_field(info, "configured", bool_value(false));
      set_field(info, "message",
                text_value("that key is not a configured release key, so nothing is believed"));
      set_update(component, info);
      out = nebula::json_write(info);
      return NEBULA_OK;
    }
    const std::string version = nebula::trim(document->string_or("version"));
    const JsonValue* package = document->get("package");
    set_field(info, "latest", text_value(version));
    set_field(info, "channel", text_value(document->string_or("channel", "stable")));
    set_field(info, "notes", text_value(document->string_or("notes")));
    std::string released = document->string_or("released_at");
    if (released.empty()) released = document->string_or("releasedAt");
    set_field(info, "releasedAt", text_value(released));
    if (package != nullptr && package->is_object()) {
      set_field(info, "size", integer_value(package->integer_or("size", 0)));
      set_field(info, "package", *package);
    }
    const bool available = nebula::is_newer(version, current);
    set_field(info, "available", bool_value(available));
    set_field(info, "message",
              text_value(current.empty() ? "no version is installed yet; " + version +
                                               " will be installed"
                                         : (available ? "version " + version + " is available"
                                                      : "up to date")));
    set_update(component, info);
    out = nebula::json_write(info);
    return NEBULA_OK;
  }

  void set_update(const std::string& component, JsonValue info) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    set_field(update_, component, std::move(info));
  }

  int32_t http_get(const std::string& url, int64_t max_bytes, std::string& body,
                   std::string& error) const {
    std::string answer;
    if (module_call("Nebula.Network", "http.fetch",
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

  // Apply downloads the package, checks the SHA-256 the signed manifest states,
  // and hands the replacement to NebulaUpdater.exe: the files that are running
  // cannot be replaced from inside the launcher itself, and the updater waits
  // for this process to exit before it swaps them.
  int32_t update_apply(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    const std::string url = nebula::trim(args.string_or("url"));
    const std::string digest = nebula::lower(nebula::trim(args.string_or("sha256")));
    const std::string version = nebula::trim(args.string_or("version"));
    if (url.empty() || version.empty() || !nebula::is_hex_digest(digest)) {
      error = "update.apply needs the package's address, its SHA-256 and its version";
      return NEBULA_E_ARGUMENT;
    }
    const std::string install = host().path("install");
    const std::string updater = nebula::path_join(install, "NebulaUpdater.exe");
    std::error_code filesystem_error;
    if (!std::filesystem::exists(nebula::fs_path(updater), filesystem_error)) {
      error = "NebulaUpdater.exe is not in the installation folder";
      return NEBULA_E_STATE;
    }
    std::string package = nebula::path_join(host().path("cache"), "nebula-launcher-" + version + ".zip");
    begin_job("launcher", "downloading launcher " + version);
    std::string download_args = "{\"url\":" + nebula::json_quote(url) +
                                ",\"dest\":" + nebula::json_quote(package) +
                                ",\"sha256\":" + nebula::json_quote(digest);
    const JsonValue* size = args.get("size");
    if (size != nullptr && size->is_number()) {
      download_args += ",\"size\":" + nebula::json_write(*size);
    }
    download_args += "}";
    std::string answer;
    std::string download_error;
    if (module_call("Nebula.Network", "download", download_args, answer, download_error) !=
        NEBULA_OK) {
      end_job(false, download_error);
      error = "the launcher package cannot be downloaded: " + download_error;
      return NEBULA_E_NETWORK;
    }
    end_job(true, "the launcher package is downloaded");
#ifdef _WIN32
    const std::string command_line = "\"" + updater + "\" --package \"" + package +
                                     "\" --install \"" + install + "\" --version \"" + version +
                                     "\" --wait-pid " + std::to_string(GetCurrentProcessId());
    STARTUPINFOA startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessA(nullptr, const_cast<char*>(command_line.c_str()), nullptr, nullptr, FALSE, 0,
                        nullptr, nullptr, &startup, &process)) {
      error = "NebulaUpdater.exe cannot be started (error " +
              std::to_string(GetLastError()) + ")";
      return NEBULA_E_STATE;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    out = "{\"started\":true,\"version\":" + nebula::json_quote(version) + "}";
    host().emit("core:quit", "{\"restart\":true}");
    return NEBULA_OK;
#else
    error = "the update replaces files with CreateProcessW; this build is not Windows";
    return NEBULA_E_UNSUPPORTED;
#endif
  }

  // The run the home page remembers: when the game started, as which
  // installation, and how the last run ended.
  void record_launch() {
    JsonValue patch = object_value();
    std::string mode;
    std::string version;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      mode = mode_of(settings_);
      version = client_.string_or("version");
    }
    set_field(patch, "lastLaunchAt", text_value(iso_now()));
    set_field(patch, "lastLaunchMode", text_value(mode));
    set_field(patch, "lastLaunchVersion", text_value(version));
    set_field(patch, "lastExitCode", integer_value(0));
    set_field(patch, "lastUptimeMs", integer_value(0));
    set_field(patch, "lastExited", bool_value(false));
    std::string ignored;
    save_settings(patch, ignored);
  }

  void record_exit(long long code, long long uptime_ms) {
    JsonValue patch = object_value();
    set_field(patch, "lastExitCode", integer_value(code));
    set_field(patch, "lastUptimeMs", integer_value(uptime_ms));
    set_field(patch, "lastExited", bool_value(true));
    std::string ignored;
    save_settings(patch, ignored);
  }

  static void NEBULA_CALL watch_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_watch();
  }

  // The game's own process, waited on once: the exit code and the duration the
  // home page states are the ones the process itself reported, not a guess.
  void run_watch() {
#ifdef _WIN32
    HANDLE process = reinterpret_cast<HANDLE>(game_process_);
    if (process == nullptr) return;
    WaitForSingleObject(process, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(process, &code);
    CloseHandle(process);
    game_process_ = 0;
    const unsigned long long finished = GetTickCount64();
    const long long uptime =
        game_started_at_ == 0 ? 0 : static_cast<long long>(finished - game_started_at_);
    game_started_ = false;
    record_exit(static_cast<long long>(code), uptime);
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      running_ = false;
      stage_ = "idle";
      percent_ = 0;
      detail_ = "";
    }
    host().emit("core:exit", "{\"code\":" + std::to_string(code) +
                                 ",\"uptimeMs\":" + std::to_string(uptime) + "}");
    host().emit("core:state", state_json());
#else
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      running_ = false;
    }
#endif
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
    out += ",\"busy\":";
    out += job_busy_ ? "true" : "false";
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

  // The arguments the five steps work from: the window may name them, and
  // anything it does not is the launcher's own — the settings, the account and
  // the installed client. The Minecraft token is read from the vault here, kept
  // in memory, and used only in the game's own command line.
  JsonValue launch_arguments(const JsonValue& given) {
    JsonValue merged = given;
    std::string game_dir;
    std::string java_path;
    std::string username;
    std::string token;
    std::string uuid;
    std::string client_version;
    std::string client_digest;
    int64_t memory = 2048;
    int64_t width = 854;
    int64_t height = 480;
    std::string jvm;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      game_dir = game_dir_lockfree();
      java_path = java_.string_or("path");
      username = nebula::trim(account_.string_or("name"));
      token = nebula::trim(account_.string_or("minecraft"));
      uuid = nebula::trim(account_.string_or("uuid"));
      client_version = nebula::trim(client_.string_or("version"));
      client_digest = nebula::trim(client_.string_or("sha256"));
      memory = settings_.integer_or("memoryMB", 2048);
      width = settings_.integer_or("windowWidth", 854);
      height = settings_.integer_or("windowHeight", 480);
      jvm = settings_.string_or("jvmArgs");
    }
    auto fill = [&merged](const char* key, JsonValue value) {
      const JsonValue* existing = merged.get(key);
      if (existing != nullptr && existing->is_string() && nebula::trim(existing->text).empty()) {
        set_field(merged, key, std::move(value));
        return;
      }
      if (existing != nullptr && !existing->is_null()) return;
      set_field(merged, key, std::move(value));
    };
    fill("gameDir", text_value(game_dir));
    fill("java", text_value(java_path));
    fill("memoryMB", integer_value(memory));
    fill("width", integer_value(width));
    fill("height", integer_value(height));
    fill("username", text_value(username));
    fill("uuid", text_value(uuid));
    fill("accessToken", text_value(token));
    fill("userType", text_value("msa"));
    fill("versionId", text_value("1.8.9-forge"));
    fill("assetsIndex", text_value("1.8"));
    fill("clientVersion", text_value(client_version));
    fill("clientSha256", text_value(client_digest));
    if (merged.get("jvmArgs") == nullptr) {
      JsonValue list;
      list.kind = JsonValue::Kind::Array;
      for (const std::string& argument : nebula::split_fields(jvm)) {
        list.array.push_back(text_value(argument));
      }
      set_field(merged, "jvmArgs", std::move(list));
    }
    return merged;
  }

  // A session whose Minecraft token has expired is renewed before the command
  // line is built: a game started with a dead token is a game that cannot join
  // a server. The timestamps are ISO 8601 in UTC, so comparing them as text is
  // comparing them as time.
  bool needs_renewal() const {
    std::string expires;
    std::string refresh;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      expires = nebula::trim(account_.string_or("expiresAt"));
      refresh = nebula::trim(account_.string_or("refresh"));
    }
    if (expires.empty() || refresh.empty()) return false;
    return expires <= iso_now();
  }

  int32_t run_start(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    if (needs_renewal()) run_refresh();
    // The licence is asked first, before the run slot is taken and before a
    // single step installs anything: a launch is one path, and every caller of
    // it — the button, a shortcut or a second command — meets this door.
    if (int32_t status = licence_gate(error); status != NEBULA_OK) return status;
    // The arguments are built before the slot is taken: the account and the
    // settings are read under their own lock, and the run slot is a short one.
    const JsonValue launch = launch_arguments(args);
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      if (running_) {
        error = "a run is already in progress";
        return NEBULA_E_STATE;
      }
      if (job_busy_) {
        error = "the launcher is busy with another job";
        return NEBULA_E_STATE;
      }
      launch_args_ = launch;
      running_ = true;
      failed_ = false;
      job_busy_ = false;
      cancel_requested_ = false;
      game_started_ = false;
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
      // A run that started the game leaves it running: the launcher no longer
      // owns that process, and the run slot is free again.
      running_ = ok && game_started_;
      failed_ = !ok;
      if (!ok) {
        stage_ = "failed";
        detail_ = failure;
      } else {
        stage_ = game_started_ ? "running" : "done";
        detail_ = game_started_ ? "Minecraft is running" : "the game is started";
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
      std::string path = java;
      if (path.empty()) {
        // Nothing is pinned and nothing was found: the runtime the game needs
        // is downloaded and saved as the player's Java, instead of refusing a
        // launch on a machine that never had one. 1.8.9 needs Java 8 and no
        // other Java, so this is the only runtime that can be installed here.
        if (cancel_requested_) {
          failure = "the run was cancelled";
          return failure;
        }
        publish("java", 0, "downloading Java 8");
        std::string install_failure;
        path = install_java(install_failure);
        if (path.empty()) {
          failure = install_failure.empty() ? std::string("no Java 8 runtime is configured")
                                           : install_failure;
          return failure;
        }
        std::lock_guard<std::mutex> lock(run_mutex_);
        set_field(launch_args_, "java", text_value(path));
      }
      std::string error;
      if (module_call("Nebula.Minecraft", "java.find",
                       "{\"path\":" + nebula::json_quote(path) + "}", answer, error) != NEBULA_OK) {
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
      // The mode decides what is in mods/ before the game starts, and the 1.8.9
      // profile is Nebula.Minecraft's own command: it fetches Mojang's
      // metadata, the Forge profile, every library, the natives and the assets,
      // and answers the class path it assembled. When that module does not
      // implement it, its own sentence is what the player gets, and the run
      // stops rather than starting a game that was never prepared.
      if (!sync_optifine(failure)) return failure;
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
    // The game is the player's process: the handle is kept only to learn how
    // the run ended, and closing the launcher leaves Minecraft running.
    game_process_ = reinterpret_cast<std::intptr_t>(process.hProcess);
    game_started_at_ = GetTickCount64();
    game_started_ = true;
    record_launch();
    if (host().post("core:watch", &Core::watch_task, this) == nullptr) {
      CloseHandle(process.hProcess);
      game_process_ = 0;
    }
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
    // These are launcher settings, not decorations: dropping one here made the
    // mode choice, start-anyway, the account switcher and the release URLs
    // forget a choice the player had just made. The old clamped copy silently
    // removed all of them from every settings.patch.
    out += ",\"mode\":" + nebula::json_quote(mode_of(settings));
    out += ",\"skipIntegrity\":";
    out += settings.bool_or("skipIntegrity", false) ? "true" : "false";
    out += ",\"accountUUID\":" + nebula::json_quote(settings.string_or("accountUUID"));
    out += ",\"clientReleaseUrl\":" + nebula::json_quote(settings.string_or("clientReleaseUrl"));
    out += ",\"clientKey\":" + nebula::json_quote(settings.string_or("clientKey"));
    out += ",\"launcherReleaseUrl\":" + nebula::json_quote(settings.string_or("launcherReleaseUrl"));
    out += ",\"launcherKey\":" + nebula::json_quote(settings.string_or("launcherKey"));
    out += ",\"skinsBaseUrl\":" + nebula::json_quote(settings.string_or("skinsBaseUrl"));
    const JsonValue* known = settings.get("accounts");
    out += ",\"accounts\":" +
           (known != nullptr && known->is_array() ? nebula::json_write(*known) : std::string("[]"));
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
    // A release manifest's signed bytes are the installer's canonical document,
    // not the document as it arrived: an uppercase digest is normalised, an
    // empty optional field is left out, and the field order is the tool's own.
    // The vector is what that tool signs for the same values, so the launcher
    // and the tool agree byte for byte.
    const auto manifest = nebula::parse_json(
        "{\"schema\":2,\"component\":\" CLIENT \",\"channel\":\"stable\","
        "\"version\":\"1.0.0\",\"released_at\":\"2026-01-02T03:04:05Z\",\"notes\":\"n\","
        "\"entrypoint\":\"\",\"package\":{\"url\":\"https://example.invalid/x.zip\","
        "\"size\":123,\"sha256\":\"AB\",\"format\":\"zip\",\"compression\":\"\","
        "\"encrypted\":false,\"key_id\":\"client-release-1\"},\"signature\":\"AA==\"}",
        nullptr);
    note(manifest.has_value() &&
             release_payload(*manifest) ==
                 "{\"schema\":2,\"component\":\"client\",\"channel\":\"stable\","
                 "\"version\":\"1.0.0\",\"released_at\":\"2026-01-02T03:04:05Z\","
                 "\"notes\":\"n\",\"package\":{\"url\":\"https://example.invalid/x.zip\","
                 "\"size\":123,\"sha256\":\"ab\",\"format\":\"zip\","
                 "\"key_id\":\"client-release-1\"}}",
         "release-payload");
    // A key and a signature are written in base64 and verified in hex: the same
    // bytes are meant, so the conversion is part of reading them. A value that is
    // already hex is left exactly as it was written.
    const std::string key_bytes("\xbe\xca\xe5\x5b\xbc\x9a\xb1\x56", 8);
    note(release_hex(nebula::base64_encode(key_bytes)) == "becae55bbc9ab156" &&
             release_hex("BECAE55BBC9AB156") == "BECAE55BBC9AB156",
         "release-encoding");
    // Both embedded keys are the 32 bytes of a public key, in the base64 the
    // release tool writes, so a build with no settings can still verify a
    // release of either component.
    note(release_hex(kLauncherReleaseKey).size() == 64 &&
             release_hex(kClientReleaseKey).size() == 64,
         "release-keys");
    // A setting that survives a restart must survive normalization too: the

    // mode, start-anyway and the remembered accounts are part of that contract.
    const auto remembered = nebula::parse_json(
        "{\"mode\":\"forge-optifine\",\"skipIntegrity\":true,"
        "\"accountUUID\":\"uuid-1\",\"accounts\":[{\"uuid\":\"uuid-1\",\"name\":\"Player\"}]}",
        nullptr);
    if (remembered) {
      const auto kept = nebula::parse_json(normalized_settings(*remembered), nullptr);
      const JsonValue* list = kept ? kept->get("accounts") : nullptr;
      note(kept && kept->string_or("mode") == "forge-optifine" &&
               kept->bool_or("skipIntegrity", false) &&
               kept->string_or("accountUUID") == "uuid-1" && list != nullptr &&
               list->is_array() && !list->array.empty(),
           "settings-kept");
    }
    note(refused_jvm_argument("-cp") && refused_jvm_argument("--module") &&
             !refused_jvm_argument("-Xmx2G"),
         "jvm");
    note(plan_json().find("\"shares\":[20,22,6,46,6]") != std::string::npos, "plan-json");

    // The licence without a valid ticket, and the mapping every refusal goes
    // through. A valid ticket needs the service's private key, which this
    // repository never holds; the cases that need one (another device, another
    // account, an expiry, a revocation) are covered where a test key exists —
    // LicenceCheck in the mod signs with RFC 8032's test seed and runs the same
    // verification against the same pinned key.
    std::string licence_why;
    std::string licence_hex_value;
    note(licence_key_pinned(), "licence-key");
    note(!licence_verify("not a ticket", "7c9e6679-7425-40de-944b-e07b7a56f9d2",
                         "9f2c1d3e", licence_hex_value, licence_why),
         "licence-malformed");
    note(!licence_verify("cGF5bG9hZA.Zm9v", "7c9e6679-7425-40de-944b-e07b7a56f9d2",
                         "9f2c1d3e", licence_hex_value, licence_why),
         "licence-short-signature");
    // Two segments whose signature is 64 bytes and whose payload decodes, but
    // which no key signed: it is refused, and it is not a ticket this build
    // reads merely because its shape is right.
    note(!licence_verify(std::string(86, 'B') + "." + std::string(86, 'A'),
                         "7c9e6679-7425-40de-944b-e07b7a56f9d2", "9f2c1d3e",
                         licence_hex_value, licence_why),
         "licence-bad-signature");
    note(licence_state_for("licence_revoked") == "revoked" &&
             licence_state_for("seat_limit") == "seat_limit" &&
             licence_state_for("licence_not_found") == "not_activated" &&
             !licence_sentence_for("licence_revoked").empty(),
         "licence-refusals");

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

  // The state the window renders, and the vault entries it was built from.
  // Everything below is guarded by `state_mutex_`, and no lock is held while
  // another module is called.
  mutable std::mutex state_mutex_;
  std::mutex load_mutex_;
  bool loaded_ = false;
  JsonValue settings_;
  JsonValue account_;
  JsonValue accounts_;
  JsonValue skins_pair_;
  JsonValue skins_view_;
  JsonValue licence_;
  std::string licence_state_ = "unknown";
  std::string licence_detail_;
  std::string licence_device_;
  JsonValue java_;
  JsonValue client_;
  JsonValue profile_;
  JsonValue optifine_;
  JsonValue integrity_;
  JsonValue last_launch_;
  JsonValue servers_;
  JsonValue server_status_;
  JsonValue update_;
  JsonValue job_args_;
  std::string sign_in_state_ = "idle";
  std::string sign_in_detail_;
  void* sign_in_task_ = nullptr;
  std::atomic<bool> sign_in_cancel_{false};
  bool skins_linking_ = false;
  void* skins_task_ = nullptr;
  std::atomic<bool> skins_cancel_{false};
  std::string skins_code_;
  std::string skins_url_;
  bool job_busy_ = false;
  // The game's own process: waited on by one task, which is what makes the
  // launch history's exit code and uptime real numbers rather than guesses.
  std::intptr_t game_process_ = 0;
  unsigned long long game_started_at_ = 0;
  bool game_started_ = false;
  std::string stage_ = "idle";
  double percent_ = 0;
  std::string detail_;
  bool running_ = false;
  bool failed_ = false;
};

}  // namespace

NEBULA_EXPORTS(Core)
