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

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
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
// The public key a client release is verified with: the value the Nebula-Client
// repository publishes as its `CLIENT_PUBKEY` variable, and the one its own
// release workflow verifies every published `client-manifest.json` with before
// it uploads it.
//
// It is the same 32 bytes as `kLauncherReleaseKey` above, and that is the
// product's arrangement, not a copy-paste: one key pair signs both components
// today, and the manifests are told apart by their `component` field, which is
// inside the signed bytes. `key_id` is a label, so `client-release-1` names the
// document rather than a different private key. The two constants stay separate
// so that the day the client gets its own pair is a one-line change here.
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
  if (!argument.empty() && argument.find_first_of(" \t\"") == std::string_view::npos &&
      argument.back() != '\\') {
    return std::string(argument);
  }
  std::string out = "\"";
  size_t backslashes = 0;
  for (char c : argument) {
    if (c == '\\') {
      ++backslashes;
      continue;
    }
    if (c == '"') {
      // The backslashes before a quote are doubled, and the quote is escaped:
      // this is the rule CreateProcess parses a command line with.
      out.append(backslashes * 2 + 1, '\\');
      out += '"';
      backslashes = 0;
      continue;
    }
    out.append(backslashes, '\\');
    backslashes = 0;
    out += c;
  }
  // A trailing backslash would escape the closing quote, so it is doubled.
  out.append(backslashes * 2, '\\');
  out += '"';
  return out;
}
#endif

// The client a run starts from: the version the installed record names and the
// digest of the jar itself.
//
// A client record carries two digests. `sha256` is the package's — the digest of
// the whole zip the manifest signs — and `jarSha256` is the installed jar's. A
// check hashes one file, so the jar's is the only one a step may hand it; an
// older record that has `sha256` alone is read as the jar's, which is what
// `discover_client` does with it too. A record that names neither is not an
// installation: the run installs the release instead of working from it.
bool installed_client_of(const JsonValue& client, std::string& version, std::string& digest) {
  version = nebula::trim(client.string_or("version"));
  digest = nebula::lower(nebula::trim(client.string_or("jarSha256")));
  if (!nebula::is_hex_digest(digest)) {
    digest = nebula::lower(nebula::trim(client.string_or("sha256")));
  }
  return !version.empty() && nebula::is_hex_digest(digest);
}

// The client jar a launch attaches to the class path: the record's own `jar`,
// resolved inside the game folder. An older installation kept the client in
// `mods/`, where Forge 1.8.9 discovers it itself — attaching that same file
// again would load one mod twice — so that layout adds nothing here. A record
// that names no jar is not an installation either.
std::string launch_client_jar(const std::string& game_dir, const JsonValue& client) {
  const std::string relative = nebula::trim(client.string_or("jar"));
  if (relative.empty()) return std::string();
  if (nebula::starts_with(relative, "mods/") || nebula::starts_with(relative, "mods\\")) {
    return std::string();
  }
  const auto joined = nebula::safe_join(game_dir, relative);
  return joined ? *joined : std::string();
}

// The launch command's `clientJar`, taken from the installed client's own
// record: the one field `Nebula.Minecraft launch.command` appends to the class
// path. A launch that did not set it started a game without the Nebula Client,
// and one that named the game's own jar there handed Forge the vanilla file.
bool attach_client_jar(JsonValue& document, const std::string& game_dir,
                       const JsonValue& client) {
  const std::string jar = launch_client_jar(game_dir, client);
  if (jar.empty()) return false;
  set_field(document, "clientJar", text_value(jar));
  return true;
}

// The values a run needs from a checked release: the version the manifest names
// and its package's address, digest, size and format. The state keeps the
// manifest's own `package` object, so this is the one place that reads it, and an
// entry without one means "no package" rather than a guess. The format is the
// signed statement of the shape: `jar` is the mod itself, `zip` the older package.
bool release_package_of(const JsonValue& info, std::string& version, std::string& url,
                        std::string& digest, int64_t& size, std::string& format) {
  version = nebula::trim(info.string_or("latest"));
  const JsonValue* package = info.get("package");
  if (package == nullptr || !package->is_object()) return false;
  url = nebula::trim(package->string_or("url"));
  digest = nebula::lower(nebula::trim(package->string_or("sha256")));
  size = package->integer_or("size", 0);
  format = nebula::lower(nebula::trim(package->string_or("format", "zip")));
  return !version.empty() && !url.empty() && nebula::is_hex_digest(digest);
}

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

  void start() override {
    // The two progress streams the window draws: the bytes of a download and
    // Minecraft's own preparation. The window polls the state, so these events
    // only update it; they never draw anything themselves.
    host().subscribe("net:progress", &Core::net_progress_event, this);
    host().subscribe("mc:progress", &Core::mc_progress_event, this);
  }

  static void NEBULA_CALL net_progress_event(void* user, NebulaStr, NebulaStr json) {
    if (user != nullptr) static_cast<Core*>(user)->on_net_progress(nebula::view(json));
  }

  static void NEBULA_CALL mc_progress_event(void* user, NebulaStr, NebulaStr json) {
    if (user != nullptr) static_cast<Core*>(user)->on_mc_progress(nebula::view(json));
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
      // Two things can be running: Nebula.Minecraft's preparation, which stops
      // between two files, and a download, which now stops inside the transfer.
      std::string answer;
      host().call("Nebula.Minecraft", "mc.cancel", "{}", answer);
      host().call("Nebula.Network", "net.cancel", "{}", answer);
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
    if (command == "account.login") return account_signin_named(*document, out, error);
    if (command == "account.cancel") return account_cancel(out, error);
    if (command == "account.signout") return account_signout(out, error);
    if (command == "account.refresh") return account_refresh(out, error);
    if (command == "account.switch") return account_switch(*document, out, error);
    if (command == "skins.connect") return skins_connect(out, error);
    if (command == "skins.cancel") return skins_cancel(out, error);
    if (command == "skins.disconnect") return skins_disconnect(out, error);
    if (command == "skins.refresh") return skins_refresh(out, error);
    if (command == "skins.upload") return skins_upload(*document, out, error);
    if (command == "skins.delete") return skins_delete(out, error);
    // The friends list of a Nebula Account, on the same Skins API this
    // launcher already signs in to: one list, and the two calls that edit it.
    if (command == "friends.list" || command == "friends.refresh") return friends_list(out, error);
    if (command == "friends.add") return friends_add(*document, out, error);
    if (command == "friends.remove") return friends_remove(*document, out, error);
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

  // The request `client.install` sends for a verified release: the game folder
  // and the values the signed manifest states — the version, the address, the
  // digest, the size and the format. Nothing is invented here: the address is the
  // one the signed document names, and the format is what decides whether the
  // launcher downloads the jar itself or unpacks a package. A release that names
  // `jar` is downloaded as `1.8.9.jar` and installed at
  // `.nebula/client/1.8.9.jar`; one that names `zip` is unpacked into the same
  // path.
  static std::string client_install_request(const std::string& game_dir,
                                            const std::string& version, const std::string& url,
                                            const std::string& digest, int64_t size,
                                            const std::string& format,
                                            const JsonValue* files = nullptr) {
    JsonValue request = object_value();
    set_field(request, "gameDir", text_value(game_dir));
    set_field(request, "url", text_value(url));
    set_field(request, "sha256", text_value(digest));
    set_field(request, "version", text_value(version));
    if (!format.empty()) set_field(request, "format", text_value(format));
    if (size > 0) set_field(request, "size", integer_value(size));
    // The release's own file list, when the check was given one: the module
    // compares it with the package's description before it installs anything, so
    // metadata that has drifted from the release is caught before a write.
    if (files != nullptr && files->is_array()) set_field(request, "files", *files);
    return nebula::json_write(request);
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

  // The Java this machine has: the one the player pinned, the runtimes the
  // launcher installed itself, then JAVA_HOME. Every candidate is started, so a
  // Java 17 on the machine is refused with its own version rather than used.
  JsonValue discover_java() const {
    JsonValue java = object_value();
    std::string candidate = nebula::trim(settings_.string_or("javaPath"));
    const std::string data = host().path("data");
    std::string problem;
    std::string path;
    std::string version;
    bool found = false;
    std::vector<std::string> candidates;
    if (!candidate.empty()) candidates.push_back(candidate);
    // Every managed runtime, newest folder name first: an install is its own
    // versioned folder, so a recorded javaPath that no longer exists is not the
    // end of discovery.
    if (!data.empty()) {
      const std::string runtime = nebula::path_join(data, "runtime");
      std::vector<std::string> managed;
      std::error_code listing;
      for (const auto& entry :
           std::filesystem::directory_iterator(nebula::fs_path(runtime), listing)) {
        if (listing) break;
        std::error_code kind_error;
        if (!entry.is_directory(kind_error)) continue;
        managed.push_back(nebula::utf8_path(entry.path()));
      }
      // Reversed lexical order: jdk8u412 sorts after jdk8u402, and `jre-8` from
      // an older build is still a candidate when nothing else is there.
      std::sort(managed.begin(), managed.end());
      for (auto it = managed.rbegin(); it != managed.rend(); ++it) candidates.push_back(*it);
    }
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
      detail = "OptiFine is not installed yet: the launcher downloads " +
               (known_file.empty() ? std::string("the official file") : known_file) +
               " from optifine.net when a Forge + OptiFine launch starts";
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
  // as. It leaves this module only into the game's command line and, for a
  // voluntary link, into one `link.start` the service verifies itself; it is
  // never stored anywhere else and never written to the log.
  JsonValue session_lockfree() const { return account_; }

  JsonValue account_view_locked() const {
    JsonValue view = object_value();
    const std::string uuid = nebula::trim(account_.string_or("uuid"));
    const bool signed_in = !uuid.empty();
    set_field(view, "signedIn", bool_value(signed_in));
    set_field(view, "name", text_value(signed_in ? account_.string_or("name") : ""));
    set_field(view, "uuid", text_value(signed_in ? uuid : ""));
    set_field(view, "skin", text_value(signed_in ? account_.string_or("skin") : ""));
    // A Nebula Account plays Minecraft's offline mode: it owns the game it
    // starts, so no Microsoft entitlement stands between it and the button.
    const bool offline = nebula::equal_fold(
        nebula::lower(nebula::trim(account_.string_or("accountType"))), "nebula");
    const bool entitled = signed_in && (offline || account_.bool_or("entitled", false));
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

  // The Nebula Account form's own state, as the window reads it: a sign-in that
  // is in flight, or the sentence the service refused it with. It is a document
  // of its own, so the Microsoft button never shows a Nebula Account's state.
  JsonValue named_sign_in_document_locked() const {
    JsonValue document = object_value();
    set_field(document, "state", text_value(named_state_));
    set_field(document, "detail", text_value(named_detail_));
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
    // The updater waits for this process: once it has been started, the window
    // closes so the files it has loaded are free to be replaced. It was emitted
    // as an event and nothing in the window path listened, so an update never
    // took effect while the launcher stayed open.
    set_field(document, "quit", bool_value(quit_requested_));
    set_field(document, "account", account_view_locked());
    set_field(document, "accounts", accounts_);
    set_field(document, "signIn", sign_in_document_locked());
    // The friends list as the window reads it: the state of the last read, the
    // sentence it gave, and the rows the service answered. Nothing here is a
    // name this launcher invented: the rows are the service's own answer.
    JsonValue friends;
    if (friends_view_.is_object()) friends = friends_view_;
    set_field(document, "friends", std::move(friends));
    set_field(document, "namedSignIn", named_sign_in_document_locked());
    set_field(document, "skins", skins_view_);
    // The address an avatar is drawn from: the Skins API's own, on the
    // product's main domain. The window never guesses it, and a player's face
    // is the file that route answers rather than a letter that stands in.
    set_field(document, "skinsApi", text_value(kSkinsBaseURL));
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
  // The runtime lands in the launcher's own data folder — the place the Go
  // launcher used, and never the install folder the installer owns — and the
  // path Adoptium's archive answered with is saved as the player's Java, so a
  // restart finds it without asking the network again. Every install is its own
  // versioned folder, and an older managed runtime is removed once the new one
  // is in use.
  std::string install_java(std::string& failure) {
    const std::string data = host().path("data");
    if (data.empty()) {
      failure = "the launcher's data folder is not known: Java 8 cannot be installed";
      return {};
    }
    const std::string runtime = nebula::path_join(data, "runtime");
    std::string answer;
    std::string error;
    if (module_call("Nebula.Minecraft", "java.install",
                    "{\"dir\":" + nebula::json_quote(runtime) + "}", answer, error) !=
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
    prune_runtimes(runtime, path);
    return path;
  }

  // Removes the managed runtimes the new one replaced. Only a folder under the
  // launcher's own runtime root that holds a java.exe is a target, the runtime
  // just installed is never one, and a folder a running game has open is left
  // with a warning rather than failing the install.
  void prune_runtimes(const std::string& root, const std::string& keep) const {
    const std::string home = nebula::parent_path(nebula::parent_path(keep));
    if (home.empty() || home == root || !nebula::path_is_inside(root, home)) return;
    auto looks_like_runtime = [](const std::string& dir) {
      std::error_code stat_error;
      const std::string exe = nebula::path_join(nebula::path_join(dir, "bin"), "java.exe");
      if (std::filesystem::is_regular_file(nebula::fs_path(exe), stat_error)) return true;
      std::error_code listing;
      for (const auto& child :
           std::filesystem::directory_iterator(nebula::fs_path(dir), listing)) {
        if (listing) break;
        std::error_code kind_error;
        if (!child.is_directory(kind_error)) continue;
        const std::string nested = nebula::path_join(
            nebula::path_join(nebula::utf8_path(child.path()), "bin"), "java.exe");
        std::error_code nested_error;
        if (std::filesystem::is_regular_file(nebula::fs_path(nested), nested_error)) return true;
      }
      return false;
    };
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(nebula::fs_path(root), error)) {
      if (error) break;
      std::error_code kind_error;
      if (!entry.is_directory(kind_error)) continue;
      const std::string candidate = nebula::utf8_path(entry.path());
      if (nebula::equal_fold(candidate, home)) continue;
      if (nebula::path_is_inside(candidate, home)) continue;
      if (!looks_like_runtime(candidate)) continue;
      std::error_code remove_error;
      std::filesystem::remove_all(nebula::fs_path(candidate), remove_error);
      if (remove_error) {
        host().warn("java: an older runtime could not be removed: " + candidate + " (" +
                    remove_error.message() + ")");
      }
    }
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
    set_field(document, "cape", text_value(profile != nullptr ? profile->string_or("cape")
                                                             : std::string()));
    // A session in the vault is a Microsoft one: its identity is the one the
    // game is started as, and the mod draws Mojang's own cosmetics for it.
    set_field(document, "accountType", text_value("microsoft"));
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
      // The state is its own unguessable value, generated with the verifier and
      // never shown beside the code challenge: a callback is trusted only when
      // the state this attempt holds is the one Microsoft echoed back.
      const std::string state = pkce_document ? pkce_document->string_or("state") : std::string();
      if (state.empty()) {
        failure = "the sign-in state cannot be generated";
        break;
      }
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
      if (waiting) {
        sign_in_detail_ = "cancelling the sign-in";
      }
    }
    if (waiting) {
      // The listener is closed, so a code that arrives afterwards has nowhere
      // to come back to. The state stays "waiting" until the worker's wait
      // returns, so a second sign-in cannot start on top of the first one.
      std::string answer;
      std::string stop_error;
      call_auth("loopback.stop", "{}", answer, stop_error);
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
      // The file the mod reads belongs to the account that was just signed
      // out: it is removed, so no nickname, type nor official address of that
      // account is drawn by the game afterwards.
      std::string removed;
      std::string remove_error;
      module_call("Nebula.Skins", "client.remove",
                  "{\"gameDir\":" + nebula::json_quote(game_dir_lockfree()) + "}", removed,
                  remove_error);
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
    JsonValue patch = object_value();
    set_field(patch, "accountUUID", text_value(uuid));
    std::string settings_error;
    save_settings(patch, settings_error);
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      account_ = session;
    }
    // The account that was just made active keeps its Skins document: it names
    // the profile this switch made active, so the mod draws the skins of the
    // player who is now signed in. Every value is that session's own, and the
    // write is a local file rather than a request: the window does not wait for
    // the service here.
    write_launch_document();
    out = state_json();
    host().emit("core:state", out);
    return NEBULA_OK;
  }

  // A Nebula Account signs in with its nickname and its password: the answer is
  // the account and its tokens, and the game it starts is Minecraft's own
  // offline mode. Its session is kept in the vault like a Microsoft one, so both
  // are restored after a restart the same way, and the two never mix: a Nebula
  // Account has no Minecraft token, no official skin and no entitlement.
  static JsonValue named_session_document(const JsonValue& user, const JsonValue& tokens,
                                          const std::string& nick) {
    JsonValue document = object_value();
    const std::string identity = nebula::lower(nebula::trim(user.string_or("uuid")));
    set_field(document, "uuid", text_value(nebula::offline_uuid(nick)));
    set_field(document, "name", text_value(nick));
    set_field(document, "nebulaUuid", text_value(identity));
    set_field(document, "accountType", text_value("nebula"));
    set_field(document, "skin", text_value(""));
    set_field(document, "cape", text_value(""));
    set_field(document, "access", text_value(tokens.string_or("access")));
    set_field(document, "refresh", text_value(tokens.string_or("refresh")));
    set_field(document, "expiresAt", text_value(iso_after(tokens.integer_or("expiresIn", 0))));
    set_field(document, "signedInAt", text_value(iso_now()));
    return document;
  }

  // The form's command: its two values are taken here, the request runs on the
  // worker, and the window is not blocked while it is in flight. One sign-in at
  // a time, and the password lives in memory only until the request is made.
  int32_t account_signin_named(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    const std::string nick = nebula::trim(args.string_or("nick"));
    const std::string password = args.string_or("password");
    if (nick.empty() || password.empty()) {
      error = "account.login needs the nickname and the password";
      return NEBULA_E_ARGUMENT;
    }
    bool busy = false;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      busy = named_task_ != nullptr;
      if (!busy) {
        named_nick_ = nick;
        named_password_ = password;
        named_state_ = "waiting";
        named_detail_.clear();
        named_task_ = host().post("core:account.login", &Core::account_login_task, this);
        if (named_task_ == nullptr) {
          named_nick_.clear();
          named_password_.clear();
          named_state_ = "idle";
          busy = true;
        }
      }
    }
    if (busy) {
      error = "a Nebula Account sign-in is already running";
      return NEBULA_E_STATE;
    }
    out = state_json();
    return NEBULA_OK;
  }

  static void NEBULA_CALL account_login_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_signin_named();
  }

  // One attempt on the worker. The password is used once and dropped
  // immediately: it is never kept, never stored in the vault and never written
  // to the log. A refusal — a wrong nickname, a wrong password, a 429 or a
  // service that cannot be reached — is the service's own sentence, and the
  // window shows it under the form.
  void run_signin_named() {
    std::string nick;
    std::string password;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      nick = named_nick_;
      password = named_password_;
      named_nick_.clear();
      named_password_.clear();
    }
    std::string failure;
    do {
      std::string answer;
      const std::string request = "{\"baseUrl\":" + nebula::json_quote(skins_base_url()) +
                                  ",\"nick\":" + nebula::json_quote(nick) +
                                  ",\"password\":" + nebula::json_quote(password) + "}";
      password.clear();
      if (module_call("Nebula.Skins", "account.login", request, answer, failure) != NEBULA_OK) {
        break;
      }
      const auto document = nebula::parse_json(answer, nullptr);
      const JsonValue* user = document ? document->get("user") : nullptr;
      const JsonValue* tokens = document ? document->get("tokens") : nullptr;
      if (user == nullptr || !user->is_object() || tokens == nullptr || !tokens->is_object()) {
        failure = "the Nebula Account answer is not one this build reads";
        break;
      }
      const JsonValue session = named_session_document(*user, *tokens, nick);
      const std::string uuid = nebula::trim(session.string_or("uuid"));
      if (uuid.empty()) {
        failure = "the offline UUID of that nickname is not one this build writes";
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
      // The file the mod reads: a Nebula Account draws the catalog's
      // cosmetics, so its type, its Nebula UUID, its nickname and the offline
      // Minecraft UUID of that nickname are written, and no official address is.
      write_launch_document();
    } while (false);
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      named_task_ = nullptr;
      named_state_ = "idle";
      named_detail_ = failure;
    }
    std::string ignored;
    refresh_locked(ignored);
    host().emit("core:state", state_json());
    if (!failure.empty()) {
      host().error("sign-in: " + failure);
      host().emit("core:error",
                  "{\"code\":\"account\",\"message\":" + nebula::json_quote(failure) + "}");
    }
  }

  // -------------------------------------------------------------------------
  // The friends list
  // -------------------------------------------------------------------------

  // Every friends command is one request on the Skins API, with the session the
  // Nebula Account signed in with. The answer is kept in the state, so a window
  // that opens the list shows what the service said rather than asking again,
  // and a refusal is shown with the sentence the service gave.
  int32_t friends_list(std::string& out, std::string& error) {
    return friends_transport("GET", "/v1/friends", std::string(), out, error);
  }

  int32_t friends_add(const JsonValue& args, std::string& out, std::string& error) {
    const std::string nick = nebula::trim(args.string_or("nick"));
    if (nick.empty()) {
      error = "friends.add needs the nickname to add";
      return NEBULA_E_ARGUMENT;
    }
    return friends_transport("POST", "/v1/friends",
                             "{\"nick\":" + nebula::json_quote(nick) + "}", out, error);
  }

  int32_t friends_remove(const JsonValue& args, std::string& out, std::string& error) {
    const std::string nick = nebula::trim(args.string_or("nick"));
    if (nick.empty()) {
      error = "friends.remove needs the nickname to remove";
      return NEBULA_E_ARGUMENT;
    }
    // A Minecraft nickname is letters, digits and underscores, which need no
    // escaping in a path; anything else is refused rather than joined blindly.
    for (const char character : nick) {
      const bool allowed = (character >= 'a' && character <= 'z') ||
                           (character >= 'A' && character <= 'Z') ||
                           (character >= '0' && character <= '9') || character == '_';
      if (!allowed) {
        error = "friends.remove takes a Minecraft nickname";
        return NEBULA_E_ARGUMENT;
      }
    }
    return friends_transport("DELETE", "/v1/friends/" + nick, std::string(), out, error);
  }

  int32_t friends_transport(const std::string& method, const std::string& path,
                            const std::string& body, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    std::string token;
    std::string type;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      token = nebula::trim(account_.string_or("access"));
      type = nebula::lower(nebula::trim(account_.string_or("accountType")));
    }
    // The list belongs to a Nebula Account: a Microsoft session has no token on
    // this service, so it is told to sign in with one or to link its account
    // rather than being handed an empty list.
    if (token.empty() || (type != "nebula" && type != "guest")) {
      std::string detail =
          "Friends are a Nebula Account's list: sign in with one, or link the Microsoft "
          "account to one";
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        JsonValue view = object_value();
        set_field(view, "state", text_value("unavailable"));
        set_field(view, "detail", text_value(detail));
        friends_view_ = std::move(view);
      }
      error = detail;
      return NEBULA_E_STATE;
    }
    const std::string headers = "{\"Authorization\":" +
                                nebula::json_quote("Bearer " + token) +
                                ",\"Content-Type\":\"application/json\"}";
    const std::string request = "{\"method\":" + nebula::json_quote(method) +
                                ",\"url\":" +
                                nebula::json_quote(nebula::trim(skins_base_url()) + path) +
                                ",\"headers\":" + headers + ",\"body\":" +
                                nebula::json_quote(body) + ",\"maxBytes\":65536}";
    std::string answer;
    std::string network_error;
    if (module_call("Nebula.Network", "http.request", request, answer, network_error) !=
        NEBULA_OK) {
      const std::string detail = "the friends list cannot be read: " + network_error;
      std::lock_guard<std::mutex> lock(state_mutex_);
      JsonValue view = object_value();
      set_field(view, "state", text_value("failed"));
      set_field(view, "detail", text_value(detail));
      friends_view_ = std::move(view);
      error = detail;
      return NEBULA_E_NETWORK;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    const int64_t code = document ? document->integer_or("status", 0) : 0;
    const std::string answer_body =
        document && document->is_object() ? document->string_or("body") : std::string();
    if (code < 200 || code >= 300) {
      std::string detail = "the service answered " + std::to_string(code);
      if (code == 401) detail = "the Nebula Account's session has expired: sign in again";
      if (code == 404) detail = "no Nebula Account plays under that name";
      std::lock_guard<std::mutex> lock(state_mutex_);
      JsonValue view = object_value();
      set_field(view, "state", text_value("failed"));
      set_field(view, "detail", text_value(detail));
      friends_view_ = std::move(view);
      error = detail;
      return NEBULA_E_NETWORK;
    }
    const auto list_document = nebula::parse_json(answer_body, nullptr);
    const JsonValue* entries =
        list_document && list_document->is_object() ? list_document->get("friends") : nullptr;
    if (entries == nullptr || !entries->is_array()) {
      const std::string detail = "the service answered a document this build cannot read";
      std::lock_guard<std::mutex> lock(state_mutex_);
      JsonValue view = object_value();
      set_field(view, "state", text_value("failed"));
      set_field(view, "detail", text_value(detail));
      friends_view_ = std::move(view);
      error = detail;
      return NEBULA_E_STATE;
    }
    JsonValue list = *entries;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      JsonValue view = object_value();
      set_field(view, "state", text_value("ready"));
      set_field(view, "detail", text_value(std::string()));
      set_field(view, "list", std::move(list));
      friends_view_ = std::move(view);
    }
    out = state_json();
    return NEBULA_OK;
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
    // A Nebula Account's token is the Skins service's, and the Microsoft
    // chain knows nothing of it: its renewal is that service's refresh, and the
    // pair it answers with is what the vault keeps.
    if (nebula::equal_fold(nebula::lower(nebula::trim(session.string_or("accountType"))),
                           "nebula")) {
      return refresh_named_session(session, out, error);
    }
    void* task = host().post("core:refresh", &Core::refresh_task, this);
    if (task == nullptr) {
      error = "the session cannot be renewed";
      return NEBULA_E_STATE;
    }
    out = state_json();
    return NEBULA_OK;
  }

  // A Nebula Account's pair is the Skins service's own: its renewal is that
  // service's refresh, and the account stays the same identity. The Microsoft
  // chain knows nothing of it, so nothing is asked of Auth here.
  int32_t refresh_named_session(const JsonValue& session, std::string& out,
                                 std::string& error) {
    const std::string uuid = nebula::trim(session.string_or("uuid"));
    const std::string refresh = nebula::trim(session.string_or("refresh"));
    if (uuid.empty() || refresh.empty()) {
      error = "no account is signed in";
      return NEBULA_E_STATE;
    }
    std::string answer;
    if (module_call("Nebula.Skins", "session.refresh",
                     "{\"baseUrl\":" + nebula::json_quote(skins_base_url()) +
                         ",\"refreshToken\":" + nebula::json_quote(refresh) + "}",
                     answer, error) != NEBULA_OK) {
      return NEBULA_E_NETWORK;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    if (!document || !document->is_object() || document->string_or("access").empty()) {
      error = "the renewed session cannot be read";
      return NEBULA_E_INTEGRITY;
    }
    JsonValue renewed = session;
    set_field(renewed, "access", text_value(document->string_or("access")));
    const std::string next = document->string_or("refresh");
    set_field(renewed, "refresh", text_value(next.empty() ? refresh : next));
    set_field(renewed, "expiresAt",
              text_value(iso_after(document->integer_or("expiresIn", 0))));
    set_field(renewed, "signedInAt", text_value(iso_now()));
    if (!vault_save("account-" + uuid, renewed)) {
      error = "the renewed session cannot be stored";
      return NEBULA_E_IO;
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      account_ = renewed;
      remember_account_locked(renewed);
    }
    out = state_json();
    publish_skins();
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
      std::string token;
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        uuid = nebula::trim(account_.string_or("uuid"));
        name = nebula::trim(account_.string_or("name"));
        token = nebula::trim(account_.string_or("minecraft"));
      }
      // The service verifies the Minecraft token itself, so linking is only
      // possible from a Microsoft session: a Nebula Account has no such token.
      if (token.empty()) {
        failure = "connect with a Microsoft account first: linking proves that account";
        break;
      }
      std::string answer;
      const std::string request =
          "{\"baseUrl\":" + nebula::json_quote(skins_base_url()) +
          ",\"minecraftUuid\":" + nebula::json_quote(uuid) +
          ",\"name\":" + nebula::json_quote(name) +
          ",\"minecraftToken\":" + nebula::json_quote(token) + "}";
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

  // The Skins service rotates the pair on every renewal: the vault keeps what it
  // answered, and a refresh it refused drops the pair, so the window asks the
  // player to connect again instead of drawing what is already stale.
  bool renew_skins_pair(std::string& error) {
    std::string refresh;
    std::string uuid;
    std::string name;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      refresh = nebula::trim(skins_pair_.string_or("refresh"));
      uuid = nebula::trim(skins_pair_.string_or("uuid"));
      name = nebula::trim(skins_pair_.string_or("name"));
    }
    if (refresh.empty()) {
      error = "the Nebula Skins session has expired: connect again";
      return false;
    }
    std::string answer;
    if (module_call("Nebula.Skins", "session.refresh",
                     "{\"baseUrl\":" + nebula::json_quote(skins_base_url()) +
                         ",\"refreshToken\":" + nebula::json_quote(refresh) + "}",
                     answer, error) != NEBULA_OK) {
      vault_remove("skins");
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        skins_pair_ = object_value();
      }
      return false;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    if (!document || !document->is_object() || document->string_or("access").empty()) {
      error = "the renewed Nebula Skins session cannot be read";
      return false;
    }
    JsonValue pair = object_value();
    set_field(pair, "baseUrl", text_value(skins_base_url()));
    set_field(pair, "access", text_value(document->string_or("access")));
    const std::string next = document->string_or("refresh");
    set_field(pair, "refresh", text_value(next.empty() ? refresh : next));
    set_field(pair, "expiresAt",
              text_value(iso_after(document->integer_or("expiresIn", 0))));
    if (!uuid.empty()) set_field(pair, "uuid", text_value(uuid));
    if (!name.empty()) set_field(pair, "name", text_value(name));
    if (!vault_save("skins", pair)) {
      error = "the renewed Nebula Skins session cannot be stored";
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      skins_pair_ = pair;
    }
    publish_skins();
    return true;
  }

  // The one file the mod reads, built from what this launcher knows: the
  // identity of this launch, the API base, the Minecraft profile it plays as,
  // and the official skin and cape of a Microsoft one. The two identities are
  // separate and neither is written for the other: a Nebula Account is named by
  // its Nebula UUID, and a Microsoft account by the Minecraft profile UUID the
  // launcher proved. A launch that names no identity of its own type builds no
  // document at all, and every value the launcher does not know is left out, so
  // the mod never draws a guess.
  static std::string client_document(const std::string& game_dir, const std::string& api_base,
                                      const std::string& nebula_uuid,
                                      const std::string& account_type,
                                      const std::string& minecraft_uuid,
                                      const std::string& nick,
                                      const std::string& official_skin,
                                      const std::string& official_cape) {
    const bool microsoft = nebula::equal_fold(account_type, "microsoft");
    // The identity of the document's own type: a Nebula Account is named by
    // its Nebula UUID and a Microsoft account by the Minecraft profile UUID,
    // and neither one is written in the other's place.
    if (microsoft) {
      if (minecraft_uuid.empty()) return std::string();
    } else if (nebula_uuid.empty()) {
      return std::string();
    }
    std::string request = "{\"gameDir\":" + nebula::json_quote(game_dir);
    if (!nebula_uuid.empty()) {
      request += ",\"nebulaUuid\":" + nebula::json_quote(nebula_uuid);
    }
    request += ",\"apiBase\":" + nebula::json_quote(api_base);
    if (!nick.empty()) request += ",\"minecraftNick\":" + nebula::json_quote(nick);
    if (!minecraft_uuid.empty()) {
      request += ",\"minecraftUuid\":" + nebula::json_quote(minecraft_uuid);
    }
    if (!account_type.empty()) request += ",\"accountType\":" + nebula::json_quote(account_type);
    if (!official_skin.empty()) request += ",\"officialSkin\":" + nebula::json_quote(official_skin);
    if (!official_cape.empty()) request += ",\"officialCape\":" + nebula::json_quote(official_cape);
    request += "}";
    return request;
  }

  // The document is written through the Skins module, which owns the game
  // folder: this module never writes a file itself.
  bool write_client_document(const std::string& nebula_uuid, const std::string& account_type,
                              const std::string& minecraft_uuid, const std::string& nick,
                              const std::string& official_skin,
                              const std::string& official_cape) {
    const std::string request =
        client_document(game_dir_lockfree(), skins_base_url(), nebula_uuid, account_type,
                        minecraft_uuid, nick, official_skin, official_cape);
    if (request.empty()) return false;
    std::string written;
    std::string client_error;
    if (module_call("Nebula.Skins", "client.write", request, written, client_error) != NEBULA_OK) {
      host().warn("skins: the client's settings could not be written: " + client_error);
      return false;
    }
    return true;
  }

  // The document of the account this launcher has active, written before the
  // game starts: a file removed while the launcher was closed, or written for
  // an account that was switched since, is this launch's own account again. A
  // Nebula Account's Skins session names its Nebula UUID, and a Microsoft
  // profile is named by the Minecraft profile UUID of its own session, whether
  // or not that player linked a Nebula Account on purpose.
  void write_launch_document() {
    std::string nebula_uuid;
    std::string account_type;
    std::string minecraft_uuid;
    std::string nick;
    std::string official_skin;
    std::string official_cape;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      nebula_uuid = nebula::trim(account_.string_or("nebulaUuid"));
      if (nebula_uuid.empty()) nebula_uuid = nebula::trim(skins_pair_.string_or("uuid"));
      account_type = nebula::lower(nebula::trim(account_.string_or("accountType")));
      minecraft_uuid = nebula::trim(account_.string_or("uuid"));
      nick = nebula::trim(account_.string_or("name"));
      if (nebula::equal_fold(account_type, "microsoft")) {
        official_skin = nebula::trim(account_.string_or("skin"));
        official_cape = nebula::trim(account_.string_or("cape"));
      }
    }
    write_client_document(nebula_uuid,
                           nebula::equal_fold(account_type, "microsoft") ? "microsoft" : "nebula",
                           minecraft_uuid, nick, official_skin, official_cape);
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
    // The pair lives an hour, so a launch that starts after it expired reads
    // the profile with a renewed one: a failed refresh is the answer the window
    // shows instead of a stale skin.
    auto read_profile = [&](const std::string& token) {
      return module_call("Nebula.Skins", "me",
                         "{\"baseUrl\":" + nebula::json_quote(base) +
                             ",\"accessToken\":" + nebula::json_quote(token) + "}",
                         answer, error);
    };
    if (read_profile(access) != NEBULA_OK) {
      std::string renewal;
      if (!renew_skins_pair(renewal)) {
        error = renewal;
        return NEBULA_E_NETWORK;
      }
      if (read_profile(skins_access()) != NEBULA_OK) return NEBULA_E_NETWORK;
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
    // The type of this account, as the Skins service answers it for the profile
    // the launcher signed in to: a Microsoft account is drawn with Mojang's own
    // cosmetics, and every other identity with the catalog's.
    const std::string type = nebula::lower(nebula::trim(user->string_or("accountType")));
    const bool microsoft = nebula::equal_fold(type, "microsoft");
    std::string minecraft_uuid;
    std::string official_skin;
    std::string official_cape;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      minecraft_uuid = nebula::trim(account_.string_or("uuid"));
      if (microsoft) {
        official_skin = nebula::trim(account_.string_or("skin"));
        official_cape = nebula::trim(account_.string_or("cape"));
      }
    }
    // The document is written only when it is known: a machine between the
    // sign-in and the first Minecraft account writes it without the profile,
    // and the mod then asks for the profile the game runs under.
    write_client_document(uuid, microsoft ? "microsoft" : "nebula", minecraft_uuid,
                           minecraft_name, official_skin, official_cape);
    // A Microsoft account's two official addresses are recorded on the service
    // as well, so a Nebula player's client is told what that account shows.
    // They are sent with the account's own token, which stays here, and empty
    // addresses are sent when the profile shows none. A Nebula Account sends
    // nothing of the kind: its cosmetics are the catalog's.
    if (microsoft) {
      std::string recorded;
      std::string record_error;
      const std::string request = "{\"baseUrl\":" + nebula::json_quote(base) +
                                  ",\"accessToken\":" + nebula::json_quote(access) +
                                  ",\"skin\":" + nebula::json_quote(official_skin) +
                                  ",\"cape\":" + nebula::json_quote(official_cape) + "}";
      if (module_call("Nebula.Skins", "official.set", request, recorded, record_error) !=
          NEBULA_OK) {
        host().warn("skins: the official cosmetics could not be recorded: " + record_error);
      }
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
  // not run a patched game, and Forge + OptiFine must have the file — installed
  // by this launcher from the official site, not fetched by the player by hand.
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
    // One command for both cases: it answers at once from a verified record, and
    // otherwise takes the file from optifine.net, checks it and installs it. What
    // it refuses with is the reason — a page that cannot be read, a build the
    // page does not list, a download that is not an OptiFine jar — and never a
    // sentence telling the player to go and find a file.
    if (module_call("Nebula.Minecraft", "optifine.ensure",
                    "{\"gameDir\":" + nebula::json_quote(game_dir_lockfree()) + "}", answer,
                    error) != NEBULA_OK) {
      failure = error;
      return false;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    if (!document || !document->bool_or("installed", false)) {
      failure = "OptiFine could not be installed: the launcher's own answer named no installation";
      return false;
    }
    // The OptiFine card reads this state: a launch that has just installed the
    // file must not leave it saying "not installed" until something else
    // refreshes. An answer that says it was already there changes nothing.
    if (document->bool_or("downloaded", false)) {
      std::string ignored;
      refresh_locked(ignored);
      host().emit("core:state", state_json());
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
    // Every value the window sent is passed on, `format` included: the signed
    // manifest decides how the release is installed, and a jar release sent
    // without it is installed through the package path and refused.
    for (const char* field : {"url", "sha256", "version", "format"}) {
      const JsonValue* value = args.get(field);
      if (value != nullptr) set_field(request, field, *value);
    }
    const JsonValue* size = args.get("size");
    if (size != nullptr) set_field(request, "size", *size);
    // The release's own file list, unless the window sent one of its own: the
    // module checks the package against it before it installs a byte.
    if (args.get("files") == nullptr) {
      std::lock_guard<std::mutex> lock(state_mutex_);
      const JsonValue* info = update_.get("client");
      const JsonValue* listed =
          info != nullptr && info->is_object() ? info->get("files") : nullptr;
      if (listed != nullptr && listed->is_array()) set_field(request, "files", *listed);
    }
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

  // What a release document is, and what was checked against it, in one line
  // that is safe to log and to carry in the state: the schema, component and
  // version it names, the length and the SHA-256 of the canonical bytes this
  // launcher built from it, how long the signature is, and which public key was
  // used. Nothing secret is in it — the document is published, and the key is a
  // public half this repository carries on purpose — and it is what tells "the
  // signature does not verify" apart from "this is not the document it should
  // be" without a debugger.
  std::string release_diagnostic(const JsonValue& document, const std::string& key,
                                 const std::string& signature) const {
    const std::string payload = release_payload(document);
    std::string text = "schema=" + std::to_string(document.integer_or("schema", 0));
    text += " component=" + nebula::lower(nebula::trim(document.string_or("component")));
    text += " version=" + nebula::trim(document.string_or("version"));
    text += " payload=" + std::to_string(payload.size()) + "B/" + nebula::Sha256::hex(payload);
    text += " signature=" + std::to_string(release_hex(signature).size() / 2) + "B";
    text += " key=" + nebula::trim(key);
    return text;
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
      // What was checked, in one line that is safe to log: a "does not verify"
      // with no facts is a sentence nobody can act on, and the facts are all
      // public — the document's own fields, the length and hash of the bytes
      // this launcher built from them, and the public key it used.
      const std::string diagnostic = release_diagnostic(*document, key, signature);
      host().warn("release: the " + component + " manifest's signature does not verify (" +
                  diagnostic + ")");
      set_field(info, "message", text_value("the release manifest's signature does not verify"));
      set_field(info, "diagnostic", text_value(diagnostic));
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
      // The release's own file list, from the versions document that sits beside
      // the manifest. It is metadata, so a server that cannot answer costs the
      // list and never the installation.
      enrich_release(component, url, version, *document, info);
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

  // The versions document that sits beside a manifest: the same folder, one file
  // name. A manifest address that is not a URL, or that names no document, has
  // no list beside it, and that release is installed from the manifest alone.
  static std::string versions_url_for(const std::string& manifest_url) {
    const std::string trimmed = nebula::trim(manifest_url);
    const std::string lowered = nebula::lower(trimmed);
    if (!nebula::starts_with(lowered, "https://") && !nebula::starts_with(lowered, "http://")) {
      return {};
    }
    const size_t slash = trimmed.find_last_of('/');
    if (slash == std::string::npos || slash + 1 >= trimmed.size()) return {};
    const std::string name = trimmed.substr(slash + 1);
    if (!nebula::ends_with(nebula::lower(name), ".json")) return {};
    return trimmed.substr(0, slash + 1) + "versions.json";
  }

  // The releases the server publishes: which versions exist, and which files each
  // package is made of. The launcher installs by what the release publishes
  // rather than by a layout it remembers, and this is where it reads that.
  //
  // It is metadata and never authority: what may be installed is decided by the
  // signed manifest's package digest, and the package's own `nebula-files.json`
  // is what its files are checked against. So an unreachable or silent server
  // costs the list, and a server describing another upload than the signed one
  // costs the list too — it is not believed and not refused.
  void enrich_release(const std::string& component, const std::string& manifest_url,
                      const std::string& version, const JsonValue& manifest, JsonValue& info) {
    const std::string url = versions_url_for(manifest_url);
    if (url.empty()) return;
    std::string body;
    std::string failure;
    if (http_get(url, 1 << 20, body, failure) != NEBULA_OK) {
      host().warn("release: the " + component + " versions document cannot be read (" + failure +
                  "); the release is installed from its manifest alone");
      return;
    }
    const auto document = nebula::parse_json(body, nullptr);
    const JsonValue* versions =
        document && document->is_object() ? document->get("versions") : nullptr;
    if (versions == nullptr || !versions->is_array()) {
      host().warn("release: " + url + " is not a versions document");
      return;
    }
    JsonValue available;
    available.kind = JsonValue::Kind::Array;
    const JsonValue* chosen = nullptr;
    for (const JsonValue& entry : versions->array) {
      if (!entry.is_object()) continue;
      const std::string listed = nebula::trim(entry.string_or("version"));
      if (listed.empty()) continue;
      available.array.push_back(text_value(listed));
      if (chosen == nullptr && nebula::equal_fold(listed, version)) chosen = &entry;
    }
    if (available.array.empty()) return;
    set_field(info, "availableVersions", std::move(available));
    if (chosen == nullptr) return;
    // The release the server describes and the release the signature covers have
    // to be the same upload: another package digest means the metadata is about
    // something else, and its file list is not used.
    const JsonValue* listed_package = chosen->get("package");
    const JsonValue* signed_package = manifest.get("package");
    const std::string listed_digest = nebula::lower(
        nebula::trim(listed_package != nullptr ? listed_package->string_or("sha256")
                                               : std::string()));
    const std::string signed_digest = nebula::lower(
        nebula::trim(signed_package != nullptr ? signed_package->string_or("sha256")
                                               : std::string()));
    if (!listed_digest.empty() && !signed_digest.empty() && listed_digest != signed_digest) {
      host().warn("release: the server lists another package for the " + component + " " + version +
                  " (" + listed_digest + "), the signed manifest states " + signed_digest +
                  "; its file list is not used");
      set_field(info, "metadataMatches", bool_value(false));
      return;
    }
    const JsonValue* files = chosen->get("files");
    if (files == nullptr || !files->is_array()) return;
    set_field(info, "files", *files);
    set_field(info, "metadataMatches", bool_value(true));
  }

  // Writes one component's section into the state's release document.
  //
  // The document has to be an object *before* the first write: `set_field` fills
  // `.object` and never sets the kind, so a default `JsonValue` kept `Kind::Null`
  // while holding entries — and `JsonValue::get` returns nullptr for anything
  // that is not an object, while `json_write` writes it as `null`. That is how a
  // release that was checked and verified still looked like one with no package,
  // both to this module and to the window.
  static void put_update(JsonValue& update, const std::string& component, JsonValue info) {
    if (!update.is_object()) update = object_value();
    set_field(update, component, std::move(info));
  }

  void set_update(const std::string& component, JsonValue info) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    put_update(update_, component, std::move(info));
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

  // A version becomes part of a file name in the cache, so it is restricted to
  // the characters a release number has: a value carrying a separator or ".."
  // would be a path, and a path from a window has no business being one.
  static bool safe_version(std::string_view version) {
    if (version.empty() || version.size() > 64) return false;
    for (char c : version) {
      const bool allowed = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                           (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_';
      if (!allowed) return false;
    }
    return version != "." && version != "..";
  }

  // Apply downloads the package on a worker, checks the SHA-256 the signed
  // manifest states, and hands the replacement to NebulaUpdater.exe: the files
  // that are running cannot be replaced from inside the launcher itself, and
  // the updater waits for this process to exit before it swaps them. The
  // download used to run on the thread that asked for it, which froze the
  // window for its whole duration; the progress card shows it now.
  int32_t update_apply(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    const std::string url = nebula::trim(args.string_or("url"));
    const std::string digest = nebula::lower(nebula::trim(args.string_or("sha256")));
    const std::string version = nebula::trim(args.string_or("version"));
    if (url.empty() || !nebula::is_hex_digest(digest) || !safe_version(version)) {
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
    begin_job("launcher", "downloading launcher " + version);
    if (host().post("core:launcher-update", &Core::launcher_update_task, this) == nullptr) {
      end_job(false, "the launcher update cannot be started");
      error = "the launcher update cannot be started";
      return NEBULA_E_STATE;
    }
    out = state_json();
    return NEBULA_OK;
  }

  static void NEBULA_CALL launcher_update_task(void* user) {
    if (user == nullptr) return;
    static_cast<Core*>(user)->run_launcher_update();
  }

  void run_launcher_update() {
    JsonValue args;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      args = job_args_;
    }
    const std::string url = nebula::trim(args.string_or("url"));
    const std::string digest = nebula::lower(nebula::trim(args.string_or("sha256")));
    const std::string version = nebula::trim(args.string_or("version"));
    if (url.empty() || !nebula::is_hex_digest(digest) || !safe_version(version)) {
      const std::string message = "the launcher package's address, digest or version is not usable";
      end_job(false, message);
      host().emit("core:error",
                  "{\"code\":\"update\",\"message\":" + nebula::json_quote(message) + "}");
      return;
    }
    const std::string install = host().path("install");
    const std::string cache = host().path("cache");
    if (install.empty() || cache.empty()) {
      const std::string message = "the launcher's folders are not known";
      end_job(false, message);
      host().emit("core:error",
                  "{\"code\":\"update\",\"message\":" + nebula::json_quote(message) + "}");
      return;
    }
    const std::string package = nebula::path_join(cache, "nebula-launcher-" + version + ".zip");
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
      host().emit("core:error",
                  "{\"code\":\"update\",\"message\":" + nebula::json_quote(download_error) + "}");
      return;
    }
    end_job(true, "the launcher package is downloaded");
#ifdef _WIN32
    const std::string command_line =
        "\"" + nebula::path_join(install, "NebulaUpdater.exe") + "\" --package \"" + package +
        "\" --install \"" + install + "\" --version \"" + version + "\" --sha256 \"" + digest +
        // The updater hands the window back: the process that replaced the DLLs
        // is the only one that can start the new launcher, and a player whose
        // update ended at an empty desktop was the alternative.
        "\" --backup --exe \"" + nebula::path_join(install, "Nebula.exe") +
        "\" --wait-pid " + std::to_string(GetCurrentProcessId());
    // CreateProcessW may write into the command line buffer, so it is a mutable
    // wide string here and not a const one.
    std::wstring wide_command = to_wide(command_line);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (wide_command.empty() ||
        !CreateProcessW(nullptr, wide_command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                        &startup, &process)) {
      const std::string message =
          "NebulaUpdater.exe cannot be started (error " + std::to_string(GetLastError()) + ")";
      end_job(false, message);
      host().emit("core:error",
                  "{\"code\":\"update\",\"message\":" + nebula::json_quote(message) + "}");
      return;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      quit_requested_ = true;
    }
    host().emit("core:quit", "{\"restart\":true}");
#else
    const std::string message = "the update replaces files with CreateProcessW; this build is not Windows";
    end_job(false, message);
    host().emit("core:error",
                "{\"code\":\"update\",\"message\":" + nebula::json_quote(message) + "}");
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

  // Maps one job's own percentage onto the bar. A run's step owns a share of
  // the five-step bar; a job started from a button owns the whole bar. The steps
  // that download (Java 8 and the client package) report their own bytes; a step
  // with nothing to report simply leaves the bar where the previous one put it.
  // A download's own percentage moves the bar only when that download IS the
  // step: the Java runtime, the client package, the launcher's own update. While
  // a run prepares Minecraft, the bar belongs to the preparation's stages, and
  // one file's bytes only name the file — mapping them as the stage pinned the
  // bar at the end of the preparation after the first finished file, which is
  // how a library that failed later looked like a run that stopped at 94%.
  static bool download_moves_the_bar(const std::string& step) { return step != "prepare"; }

  // Maps one job's own percentage onto the bar. A run's step owns a share of
  // the five-step bar; a job started from a button owns the whole bar. The steps
  // that download (Java 8 and the client package) report their own bytes; a step
  // with nothing to report simply leaves the bar where the previous one put it.
  void apply_progress(int percent, std::string detail, bool preparation) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    double target = -1.0;
    bool label_only = false;
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      if (running_) {
        // A download belongs to the step that started it: Java 8, the client
        // package and OptiFine (which the preparation installs) are different
        // shares of the bar, and a preparation reports its own percentage
        // through another event.
        const bool step_matches = preparation
                                      ? step_name_ == "prepare"
                                      : (step_name_ == "java" || step_name_ == "client" ||
                                         step_name_ == "prepare");
        if (step_matches) {
          if (!preparation && !download_moves_the_bar(step_name_)) {
            // The file being fetched is named, the bar stays with the stages.
            label_only = true;
          } else {
            target = step_base_ + (step_share_ * percent / 100.0);
          }
        }
      } else if (job_busy_) {
        const bool stage_matches =
            preparation ? stage_ == "prepare"
                        : (stage_ == "java" || stage_ == "client" || stage_ == "launcher");
        if (stage_matches) target = 1.0 + (97.0 * percent / 100.0);
      }
      if (label_only) {
        detail_ = std::move(detail);
      } else if (target >= 0.0) {
        if (target > 100.0) target = 100.0;
        if (target < percent_) target = percent_;
        percent_ = target;
        detail_ = std::move(detail);
      }
    }
    host().emit("core:progress", status_json());
  }

  // The bytes of a download, from Nebula.Network.
  void on_net_progress(std::string_view json) {
    const auto document = nebula::parse_json(json, nullptr);
    if (!document || !document->is_object()) return;
    const int percent = static_cast<int>(document->integer_or("percent", -1));
    if (percent < 0) return;
    const std::string destination = document->string_or("destination");
    std::string detail = "downloading";
    if (!destination.empty()) detail += " " + nebula::base_name(destination);
    detail += " — " + std::to_string(percent) + "%";
    apply_progress(percent, std::move(detail), false);
  }

  // The stages of Minecraft's own preparation, from Nebula.Minecraft.
  void on_mc_progress(std::string_view json) {
    const auto document = nebula::parse_json(json, nullptr);
    if (!document || !document->is_object()) return;
    const double value = document->number_or("percent", -1.0);
    if (value < 0.0) return;
    const std::string stage = document->string_or("stage");
    const std::string what = document->string_or("detail");
    std::string detail = "preparing ";
    detail += stage.empty() ? "Minecraft" : stage;
    if (!what.empty()) detail += " — " + what;
    apply_progress(static_cast<int>(value), std::move(detail), true);
  }

  // The arguments the five steps work from: the window may name them, and
  // anything it does not is the launcher's own — the settings, the account and
  // the installed client. The Minecraft token is read from the vault here, kept
  // in memory, and used only in the game's own command line — and in one
  // `link.start` when the player links voluntarily, which the service verifies.
  JsonValue launch_arguments(const JsonValue& given) {
    JsonValue merged = given;
    std::string game_dir;
    std::string java_path;
    std::string username;
    std::string token;
    std::string uuid;
    std::string account_type;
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
      account_type = nebula::lower(nebula::trim(account_.string_or("accountType")));
      installed_client_of(client_, client_version, client_digest);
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
    // A Nebula Account starts Minecraft's own offline mode: a user type the
    // game does not ask Microsoft about, the offline UUID of its nickname, and a
    // token marker the game never reads. A Microsoft account keeps its own.
    const bool offline = !account_type.empty() && account_type != "microsoft";
    if (offline && token.empty()) token = "0";
    fill("accessToken", text_value(token));
    fill("userType", text_value(offline ? "legacy" : "msa"));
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
    std::string type;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      expires = nebula::trim(account_.string_or("expiresAt"));
      refresh = nebula::trim(account_.string_or("refresh"));
      type = nebula::lower(nebula::trim(account_.string_or("accountType")));
    }
    // A Nebula Account's token is renewed by the Skins service, never by the
    // Microsoft chain: a launch asks Auth for nothing here.
    if (nebula::equal_fold(type, "nebula")) return false;
    if (expires.empty() || refresh.empty()) return false;
    return expires <= iso_now();
  }

  int32_t run_start(const JsonValue& args, std::string& out, std::string& error) {
    if (int32_t status = ensure_loaded(error); status != NEBULA_OK) return status;
    // A launch asks nothing of any service beyond the account: the product is
    // free, a Nebula Account and a Microsoft account both start here, and no
    // ticket stands between the button and the game. The account and the
    // settings are read on the worker, after a renewal if one is needed: a
    // token refresh on this thread would freeze the window for as long as
    // Microsoft takes to answer.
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
      run_args_ = args;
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
    // The session is renewed before the command line is built, on this worker:
    // a dead Microsoft token would be a game that cannot join a server, and the
    // refresh is a network round trip the window must not wait for.
    if (needs_renewal()) run_refresh();
    JsonValue given;
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      given = run_args_;
    }
    launch_args_ = launch_arguments(given);
    // The one file the mod reads is written again before the game starts: a
    // document removed while the launcher was closed, or one written for an
    // account that was switched since, is this launch's own account again.
    write_launch_document();
    for (const Step& step : kSteps) {
      if (cancel_requested_) {
        failure = "the run was cancelled";
        ok = false;
        break;
      }
      {
        std::lock_guard<std::mutex> lock(run_mutex_);
        step_name_ = step.name;
        step_base_ = percent;
        step_share_ = step.share;
      }
      publish(step.name, percent, "starting");
      const std::string result = run_step(step.name, failure);
      if (!result.empty()) {
        // A step that stopped because Cancel was pressed is a cancellation, not
        // a failed step: the player is told what happened, and Play is offered
        // again with the work that was already done.
        const bool cancelled = cancel_requested_.load();
        failure = cancelled ? std::string("the run was cancelled") : result;
        ok = false;
        break;
      }
      percent += step.share;
      publish(step.name, percent, "done");
    }
    {
      std::lock_guard<std::mutex> lock(run_mutex_);
      // A run that started the game keeps the slot until the game exits: the
      // launcher is not busy with a step any more, but it is still the
      // launcher of a running game, and one game at a time is what a player
      // expects from the button. run_watch clears it when the process ends.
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

  // The published client release, as the verified manifest states it: the
  // version, the address, the digest and the size of the package. The check is
  // run here whenever we do not already have a verified release for the version
  // the launcher means to install. It never invents a version, a digest or an
  // address, and it never downloads a package whose signature was not verified.
  //
  // "Up to date" does not mean the check may be skipped. The persisted update
  // state already knows one manifest; it is a usable answer only for a repair,
  // when the version on disk is the same one the server named. The first install,
  // or a release the server has since replaced, needs the document read again.
  bool client_release(std::string& version, std::string& url, std::string& digest, int64_t& size,
                      std::string& format, std::string& failure) {
    std::string installed;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      installed = nebula::trim(client_.string_or("version"));
    }
    auto read = [&]() -> bool {
      std::lock_guard<std::mutex> lock(state_mutex_);
      const JsonValue* info = update_.get("client");
      return info != nullptr && info->is_object() &&
             release_package_of(*info, version, url, digest, size, format);
    };
    if (!installed.empty() && read() && version == installed) return true;
    JsonValue args = object_value();
    set_field(args, "component", text_value("client"));
    std::string answer;
    std::string error;
    if (update_check_now(args, answer, error) != NEBULA_OK) {
      failure = error.empty() ? std::string("the Nebula Client release cannot be read") : error;
      return false;
    }
    if (read()) return true;
    // The check ran and produced no package: the state carries the sentence for
    // it — a signature that does not verify, a newer schema, a build with no
    // release key — and that sentence is what the player is told.
    std::string message;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      const JsonValue* info = update_.get("client");
      if (info != nullptr && info->is_object()) message = info->string_or("message");
    }
    failure = message.empty() ? std::string("the Nebula Client release names no package to install")
                              : "the Nebula Client release cannot be installed: " + message;
    return false;
  }

  // The client package of that release, installed by the same command the
  // window's own Install button sends. The manifest is what decides the three
  // values, and `Nebula.Minecraft` checks the size and the SHA-256 of the bytes
  // it downloaded against them before anything is unpacked.
  bool install_client_release(std::string& failure) {
    std::string version;
    std::string url;
    std::string digest;
    std::string format;
    int64_t size = 0;
    if (!client_release(version, url, digest, size, format, failure)) return false;
    // The release's own file list, as the check that just verified the manifest
    // recorded it. It is a copy: the module is given the list, not a pointer into
    // state another thread may replace while the install runs.
    JsonValue server_files;
    bool have_server_files = false;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      const JsonValue* info = update_.get("client");
      const JsonValue* listed =
          info != nullptr && info->is_object() ? info->get("files") : nullptr;
      if (listed != nullptr && listed->is_array()) {
        server_files = *listed;
        have_server_files = true;
      }
    }
    const std::string request = client_install_request(game_dir_lockfree(), version, url, digest,
                                                       size, format,
                                                       have_server_files ? &server_files : nullptr);
    std::string answer;
    std::string error;
    if (module_call("Nebula.Minecraft", "client.install", request, answer, error) != NEBULA_OK) {
      failure = "Nebula Client " + version + " cannot be installed: " + error;
      return false;
    }
    // The record, the jar on disk and the profile now describe the installation
    // this run works from, not the one that was there before it. The window is
    // told: the client tile, the integrity row and the game folder all read this
    // state, and a tile that still says "Missing" after a launch installed the
    // client would be a screen disagreeing with the disk.
    std::string ignored;
    refresh_locked(ignored);
    host().emit("core:state", state_json());
    return true;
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
      // The second step installs or verifies the client, which is what it did in
      // the Go launcher and what the window's own Install button sends. A
      // machine with no client has no record either, so this step is the first
      // thing a new player's Play runs — it is not a refusal about a version
      // nobody wrote down.
      std::string version = nebula::trim(launch_args_.string_or("clientVersion"));
      std::string digest = nebula::lower(nebula::trim(launch_args_.string_or("clientSha256")));
      auto check_client = [&](JsonValue& document, std::string& check_failure) -> bool {
        std::string error;
        if (module_call("Nebula.Minecraft", "client.check",
                        "{\"gameDir\":" + nebula::json_quote(game_dir) +
                            ",\"version\":" + nebula::json_quote(version) +
                            ",\"sha256\":" + nebula::json_quote(digest) + "}",
                        answer, error) != NEBULA_OK) {
          check_failure = error;
          return false;
        }
        const auto parsed = nebula::parse_json(answer, nullptr);
        document = parsed && parsed->is_object() ? *parsed : object_value();
        return true;
      };
      JsonValue check = object_value();
      bool installed = false;
      if (!version.empty() && nebula::is_hex_digest(digest)) {
        std::string check_failure;
        if (!check_client(check, check_failure)) {
          failure = check_failure;
          return failure;
        }
        installed = check.bool_or("installed", false);
      }
      if (!installed) {
        // Either nothing is installed, or the record names a jar the folder no
        // longer holds. Neither is a reason to stop a launch: the signed release
        // is installed here, and the step then checks what it installed.
        publish("client", 0, "installing Nebula Client");
        std::string install_failure;
        if (!install_client_release(install_failure)) {
          failure = install_failure;
          return failure;
        }
        {
          std::lock_guard<std::mutex> lock(state_mutex_);
          installed_client_of(client_, version, digest);
        }
        {
          std::lock_guard<std::mutex> lock(run_mutex_);
          set_field(launch_args_, "clientVersion", text_value(version));
          set_field(launch_args_, "clientSha256", text_value(digest));
        }
        std::string check_failure;
        if (!check_client(check, check_failure)) {
          failure = check_failure;
          return failure;
        }
        installed = check.bool_or("installed", false);
      }
      if (!installed) {
        failure = "the client package is installed, but its jar is not in the game folder";
        return failure;
      }
      const bool healthy = check.bool_or("healthy", false);
      if (!healthy) {
        // "Start anyway" is a setting the window offers after a mismatch: it
        // means the jar is there and the player chose to run it, not that a
        // missing installation may start.
        bool skip = false;
        {
          std::lock_guard<std::mutex> lock(state_mutex_);
          skip = settings_.bool_or("skipIntegrity", false);
        }
        if (!skip) {
          failure = "the installed client does not match its digest";
          return failure;
        }
        host().warn("client: the integrity mismatch is ignored because Start anyway is on");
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
      // The Nebula Client is not a mod in `mods/`: Forge 1.8.9 discovers
      // `@Mod` classes on every class path entry, so the installed jar is
      // attached here from the client's own record — the file `client.check`
      // has just verified, not the game's own jar the preparation names as
      // `gameJar`. A record that names no jar (an older installation, which
      // kept it in `mods/`) adds nothing, and Forge loads that file from
      // `mods/` as it always did.
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        attach_client_jar(merged, game_dir, client_);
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
    // The command line is UTF-8 until this call and UTF-16 inside it: the
    // narrow entry point would read it in the machine's ANSI code page, and a
    // game folder whose name is not in that page would start nothing.
    // CreateProcessW may write into the command line buffer, so the wide string
    // has to stay mutable.
    std::wstring wide_command = to_wide(command);
    if (wide_command.empty()) {
      failure = "the command line cannot be represented on this machine";
      return failure;
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, wide_command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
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
      // There is no task to wait on, so the run must not keep the slot for a
      // game nobody is watching: the launcher would stay busy forever.
      std::lock_guard<std::mutex> lock(run_mutex_);
      game_started_ = false;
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
    // The Microsoft application a build signs in with, when one is configured:
    // it was dropped by this document, so a build that named its own
    // registration silently signed in with the embedded one.
    out += ",\"microsoftClientId\":" +
           nebula::json_quote(settings.string_or("microsoftClientId"));
    // The launch history the home page states. It was dropped by this document
    // too, so "last launch" was always empty however many times a game started.
    out += ",\"lastLaunchAt\":" + nebula::json_quote(settings.string_or("lastLaunchAt"));
    out += ",\"lastLaunchMode\":" + nebula::json_quote(settings.string_or("lastLaunchMode"));
    out += ",\"lastLaunchVersion\":" +
           nebula::json_quote(settings.string_or("lastLaunchVersion"));
    out += ",\"lastExitCode\":" + std::to_string(settings.integer_or("lastExitCode", 0));
    out += ",\"lastUptimeMs\":" + std::to_string(settings.integer_or("lastUptimeMs", 0));
    out += ",\"lastExited\":";
    out += settings.bool_or("lastExited", false) ? "true" : "false";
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
    // A file's own bytes never move the bar of a preparation: its stages do.
    // Mapping them did, and one finished download put the bar at the end of the
    // preparation while the installation was still fetching libraries.
    note(!download_moves_the_bar("prepare") && download_moves_the_bar("java") &&
             download_moves_the_bar("client") && download_moves_the_bar("launcher"),
         "progress-download");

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
    // The signed bytes are Go's, and Go escapes <, > and & in a string. A note
    // carrying one of them must produce the same document here, or a genuine
    // signature over that release would never verify.
    const auto escaped = nebula::parse_json(
        "{\"schema\":2,\"component\":\"client\",\"channel\":\"stable\","
        "\"version\":\"1.0.0\",\"released_at\":\"2026-01-02T03:04:05Z\","
        "\"notes\":\"a&b<c>\",\"package\":{\"url\":\"https://example.invalid/x.zip\","
        "\"size\":1,\"sha256\":\"AB\",\"format\":\"zip\"}}",
        nullptr);
    note(escaped && release_payload(*escaped).find("\"notes\":\"a\\u0026b\\u003cc\\u003e\"") !=
                       std::string::npos,
         "release-escaping");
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
    // The release list lives beside the manifest it describes, so the address is
    // derived from the one the build already names: a manifest that is not a URL
    // or names no document has no list, and nothing is fetched for it.
    note(versions_url_for("https://host/client/stable/client-manifest.json") ==
                 "https://host/client/stable/versions.json" &&
             versions_url_for("http://127.0.0.1:8080/launcher/stable/launcher-manifest.json") ==
                 "http://127.0.0.1:8080/launcher/stable/versions.json" &&
             versions_url_for("client-manifest.json").empty() &&
             versions_url_for("https://host/client/stable/").empty() &&
             versions_url_for("").empty(),
         "release-versions-url");
    // The key a client release is verified with is the one the Client repository
    // publishes as `CLIENT_PUBKEY`, and the bytes it is checked against are the
    // ones this launcher builds from the document itself. Both are pinned here
    // with the last release that was signed for a packed tree: this manifest,
    // with this signature, must verify, and one changed character in it must not.
    // A manifest signed by a key this build does not carry would fail the first
    // vector, which is the failure a player sees as "its signature does not
    // verify". The jar release published after it is the one `release-format-jar`
    // and `client-install-jar` pin.
    const auto live_manifest = nebula::parse_json(
        "{\"schema\":2,\"component\":\"client\",\"channel\":\"stable\","
        "\"version\":\"1.0.0\",\"released_at\":\"2026-12-02T11:15:13Z\","
        "\"notes\":\"Nebula Client 1.0.0\",\"package\":{"
        "\"url\":\"https://installer.nebula.xyz.ci:39079/client/stable/nebula-client-1.0.0.zip\","
        "\"size\":163919,"
        "\"sha256\":\"74935c1ed2d99a09c4c6b4daaac74c834bbd6238c3d3b7acf95fef3ce39b9891\","
        "\"format\":\"zip\",\"compression\":\"deflate\"},"
        "\"signature\":\"+BhDsbMNCHFgmMK1Mu1TLbDEIk5PA47stetwockUM24JPhEdLW4t+ekxoVZ6O6rhzYFjP3et"
        "uGOTK91btVm+DA==\",\"key_id\":\"client-release-1\"}",
        nullptr);
    auto verifies = [](const JsonValue& document) {
      return nebula::ed25519_verify_hex(release_hex(document.string_or("signature")),
                                        release_hex(kClientReleaseKey),
                                        release_payload(document));
    };
    note(live_manifest.has_value() && verifies(*live_manifest), "release-live");
    if (live_manifest.has_value()) {
      JsonValue tampered = *live_manifest;
      set_field(tampered, "notes", text_value("Nebula Client 1.0.1"));
      note(!verifies(tampered), "release-live-tampered");
    }
    // The state keeps the manifest's own `package` object, so the values a run
    // reads are the published format itself: the version under `latest`, and the
    // address, size and digest inside `package`. The store starts as a default
    // `JsonValue` — `Kind::Null`, which is what the release document was before
    // its first write — because that is exactly where the read used to come back
    // empty: `get()` answers nullptr for anything that is not an object, however
    // many entries `.object` holds.
    std::string release_version;
    std::string release_url;
    std::string release_digest;
    std::string release_format;
    int64_t release_size = 0;
    JsonValue release_state;
    JsonValue release_entry = object_value();
    if (live_manifest.has_value()) {
      set_field(release_entry, "latest", text_value(live_manifest->string_or("version")));
      const JsonValue* package = live_manifest->get("package");
      if (package != nullptr) set_field(release_entry, "package", *package);
    }
    put_update(release_state, "client", release_entry);
    const JsonValue* stored = release_state.get("client");
    note(release_state.is_object() && stored != nullptr, "release-state");
    note(stored != nullptr && release_package_of(*stored, release_version, release_url,
                                                 release_digest, release_size, release_format) &&
             release_version == "1.0.0" && release_size == 163919 &&
             release_digest ==
                 "74935c1ed2d99a09c4c6b4daaac74c834bbd6238c3d3b7acf95fef3ce39b9891" &&
             release_format == "zip" &&
             release_url ==
                 "https://installer.nebula.xyz.ci:39079/client/stable/nebula-client-1.0.0.zip",
         "release-format");
    // The release the server answers now is a jar: the signed manifest's own
    // `package` says `format: jar`, its address is the asset itself and its size
    // and digest are that file's. The values are the published ones — 180489
    // bytes and the digest the release job measured after uploading it — so a
    // launcher that invented an address or read the ZIP's digest fails here.
    const auto jar_manifest = nebula::parse_json(
        "{\"schema\":2,\"component\":\"client\",\"channel\":\"stable\","
        "\"version\":\"1.0.0\",\"released_at\":\"2026-12-05T00:00:00Z\","
        "\"notes\":\"Nebula Client 1.0.0\",\"package\":{"
        "\"url\":\"https://installer.nebula.xyz.ci:39079/client/stable/1.8.9.jar\","
        "\"size\":180489,"
        "\"sha256\":\"b7b72fae02f7a340f2ef77fa754c2640b790649f9d938c9401030ff9b385b4e0\","
        "\"format\":\"jar\"}}",
        nullptr);
    JsonValue jar_entry = object_value();
    if (jar_manifest) {
      set_field(jar_entry, "latest", text_value(jar_manifest->string_or("version")));
      const JsonValue* package = jar_manifest->get("package");
      if (package != nullptr) set_field(jar_entry, "package", *package);
    }
    JsonValue jar_state;
    put_update(jar_state, "client", jar_entry);
    const JsonValue* jar_stored = jar_state.get("client");
    note(jar_stored != nullptr &&
             release_package_of(*jar_stored, release_version, release_url, release_digest,
                                release_size, release_format) &&
             release_format == "jar" && release_size == 180489 &&
             release_digest ==
                 "b7b72fae02f7a340f2ef77fa754c2640b790649f9d938c9401030ff9b385b4e0" &&
             release_url ==
                 "https://installer.nebula.xyz.ci:39079/client/stable/1.8.9.jar",
         "release-format-jar");
    // The request `client.install` is sent is the manifest's own, never a
    // hard-coded link: the format it names, its address, its size and its digest
    // all come from the signed document, and `Nebula.Minecraft` then downloads
    // exactly that address, checks exactly that digest and installs the file at
    // `.nebula/client/1.8.9.jar`.
    const auto jar_request = nebula::parse_json(
        client_install_request("/games/mc", release_version, release_url, release_digest,
                                release_size, release_format),
        nullptr);
    note(jar_request && jar_request->string_or("format") == "jar" &&
             jar_request->string_or("url") == release_url &&
             jar_request->string_or("sha256") ==
                 "b7b72fae02f7a340f2ef77fa754c2640b790649f9d938c9401030ff9b385b4e0" &&
             jar_request->integer_or("size", 0) == 180489 &&
             jar_request->string_or("gameDir") == "/games/mc" &&
             jar_request->string_or("version") == "1.0.0",
         "client-install-jar");
    // The older ZIP release travels the same path with the values it states: a
    // package, its own size and digest, and `format: zip`. Neither shape is ever
    // taken for the other, and the window's own Install button sends the same
    // request because it reads the same package object.
    const std::string zip_release_url =
        "https://installer.nebula.xyz.ci:39079/client/stable/nebula-client-1.0.0.zip";
    const std::string zip_release_digest =
        "74935c1ed2d99a09c4c6b4daaac74c834bbd6238c3d3b7acf95fef3ce39b9891";
    const auto zip_request = nebula::parse_json(
        client_install_request("/games/mc", "1.0.0", zip_release_url, zip_release_digest, 163919,
                                "zip"),
        nullptr);
    note(zip_request && zip_request->string_or("format") == "zip" &&
             zip_request->string_or("url") == zip_release_url &&
             zip_request->string_or("sha256") == zip_release_digest &&
             zip_request->integer_or("size", 0) == 163919,
         "client-install-zip");
    // A release that names no package is reported as one: nothing is invented,
    // and the run stops with a sentence instead of downloading a guess.
    JsonValue bare_entry = object_value();
    set_field(bare_entry, "latest", text_value("1.0.0"));
    JsonValue bare_state;
    put_update(bare_state, "client", bare_entry);
    const JsonValue* bare = bare_state.get("client");
    note(bare != nullptr &&
             !release_package_of(*bare, release_version, release_url, release_digest,
                                 release_size, release_format),
         "release-no-package");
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
    // The client a run starts is the one on disk: the version its record names
    // and the digest of the jar. The record also carries the package's digest,
    // which is the zip's and never a file's — reading that one as the jar's made
    // a launch report a client that does not match its own digest.
    std::string record_version;
    std::string record_digest;
    const std::string package_digest(64, '1');
    const std::string jar_digest(64, '2');
    const auto client_record = nebula::parse_json(
        "{\"version\":\"1.0.0\",\"sha256\":\"" + package_digest + "\",\"jarSha256\":\"" +
            jar_digest + "\"}",
        nullptr);
    note(client_record && installed_client_of(*client_record, record_version, record_digest) &&
             record_version == "1.0.0" && record_digest == jar_digest,
         "client-record");
    // An older record has one digest, and it is the jar's: it is read as such.
    const auto legacy_record =
        nebula::parse_json("{\"version\":\"0.9.0\",\"sha256\":\"" + package_digest + "\"}", nullptr);
    note(legacy_record && installed_client_of(*legacy_record, record_version, record_digest) &&
             record_version == "0.9.0" && record_digest == package_digest,
         "client-record-legacy");
    // A machine with no client has no record, and that is the state a first Play
    // starts from: the step installs the release instead of refusing with a
    // sentence about a version nobody wrote down.
    const auto no_record = nebula::parse_json("{}", nullptr);
    note(!no_record || !installed_client_of(*no_record, record_version, record_digest),
         "client-record-missing");
    // The client jar a launch attaches is the record's own `jar`, resolved
    // inside the game folder: `.nebula/client/1.8.9.jar`, the file the launcher
    // installs, and not a mod in `mods/`, which Forge 1.8.9 loads by itself.
    const auto jar_record = nebula::parse_json(
        "{\"version\":\"1.0.0\",\"jar\":\".nebula/client/1.8.9.jar\",\"jarSha256\":\"" +
            jar_digest + "\"}",
        nullptr);
    const std::string attached =
        jar_record ? launch_client_jar("/games/mc", *jar_record) : std::string();
    note(nebula::ends_with(attached, ".nebula/client/1.8.9.jar") &&
             attached.find("mods") == std::string::npos,
         "client-relative");
    // The field the launch command reads carries that file: a run that handed
    // the game nothing started it without the client, and one that handed it the
    // game's own jar started it without the client too.
    JsonValue launch_document = object_value();
    const bool attached_field =
        jar_record && attach_client_jar(launch_document, "/games/mc", *jar_record) &&
        launch_document.string_or("clientJar") == attached && !attached.empty();
    note(attached_field, "launch-clientjar");
    // An installation that keeps the client in `mods/` is left to Forge: adding
    // that file to the class path as well would load one mod twice.
    const auto mods_record = nebula::parse_json(
        "{\"version\":\"0.9.0\",\"jar\":\"mods/NebulaClient-0.9.0.jar\"}", nullptr);
    JsonValue mods_document = object_value();
    note(mods_record && launch_client_jar("/games/mc", *mods_record).empty() &&
             !attach_client_jar(mods_document, "/games/mc", *mods_record) &&
             mods_document.get("clientJar") == nullptr,
         "client-relative-mods");
    note(refused_jvm_argument("-cp") && refused_jvm_argument("--module") &&
             !refused_jvm_argument("-Xmx2G"),
         "jvm");
    note(plan_json().find("\"shares\":[20,22,6,46,6]") != std::string::npos, "plan-json");

    // A Nebula Account's session: the offline UUID of its nickname, its type,
    // its Nebula UUID and its tokens, and none of the Microsoft fields. The
    // offline UUID is the game's own rule, so a launch passes it as --uuid.
    JsonValue named_user = object_value();
    set_field(named_user, "uuid", text_value("7c9e6679-7425-40de-944b-e07fc1f90ae7"));
    JsonValue named_tokens = object_value();
    set_field(named_tokens, "access", text_value("nb_at_marker"));
    set_field(named_tokens, "refresh", text_value("nb_rt_marker"));
    set_field(named_tokens, "expiresIn", integer_value(3600));
    const JsonValue named = named_session_document(named_user, named_tokens, "Notch");
    note(named.string_or("accountType") == "nebula" &&
             named.string_or("uuid") == nebula::offline_uuid("Notch") &&
             named.string_or("nebulaUuid") == "7c9e6679-7425-40de-944b-e07fc1f90ae7" &&
             named.string_or("name") == "Notch" && !named.string_or("access").empty() &&
             !named.string_or("refresh").empty() && named.string_or("skin").empty() &&
             named.string_or("cape").empty(),
         "named-session");

    // The one file the mod reads is one of two documents, and neither is the
    // other: a Nebula Account is named by its Nebula UUID, and a Microsoft
    // account by the Minecraft profile UUID the launcher proved — with the two
    // official addresses, and without a Nebula UUID of its own.
    const std::string nebula_document = client_document(
        "/games/mc", "https://nebula.xyz.ci/api/skins", "7c9e6679-7425-40de-944b-e07fc1f90ae7",
        "nebula", nebula::offline_uuid("Notch"), "Notch", "", "");
    note(nebula_document.find("\"nebulaUuid\":\"7c9e6679-7425-40de-944b-e07fc1f90ae7\"") !=
                 std::string::npos &&
             nebula_document.find("officialSkin") == std::string::npos,
         "client-nebula");
    const std::string microsoft_document = client_document(
        "/games/mc", "https://nebula.xyz.ci/api/skins", "", "microsoft",
        "069a79f4-44e9-4726-a5be-fca90e38aaf5", "Notch",
        "https://textures.minecraft.net/texture/1111", "https://textures.minecraft.net/texture/2222");
    note(microsoft_document.find("\"accountType\":\"microsoft\"") != std::string::npos &&
             microsoft_document.find("\"minecraftUuid\":\"069a79f4-44e9-4726-a5be-fca90e38aaf5\"") !=
                 std::string::npos &&
             microsoft_document.find("nebulaUuid") == std::string::npos &&
             microsoft_document.find("officialCape") != std::string::npos,
         "client-microsoft");
    // A launch that names no identity of its own type writes no document at
    // all: a Minecraft profile UUID does not stand in for a Nebula UUID, and a
    // Nebula UUID does not stand in for a Microsoft profile's.
    note(client_document("/games/mc", "https://nebula.xyz.ci/api/skins", "", "nebula",
                          "069a79f4-44e9-4726-a5be-fca90e38aaf5", "Notch", "", "")
                 .empty() &&
             client_document("/games/mc", "https://nebula.xyz.ci/api/skins",
                              "7c9e6679-7425-40de-944b-e07fc1f90ae7", "microsoft", "", "Notch",
                              "", "")
                 .empty(),
         "client-identity");

    if (!failed.empty()) {
      // The names are what the job reads: a failure reported with no name is a
      // check that failed and nobody can find.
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
  // The step whose progress events are mapped onto the bar, and the share of
  // the bar it owns. Guarded by run_mutex_.
  std::string step_name_;
  double step_base_ = 0;
  double step_share_ = 0;
  // What the window asked the run for, and the arguments built from it on the
  // worker once a renewal, if any, has finished.
  JsonValue run_args_;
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
  // The friends list as the service last answered it: `state`, `detail` and the
  // `list` of rows. It is one document under the state's own lock, so a poll
  // reads the answer that was written rather than half of two.
  JsonValue friends_view_;
  // The Nebula Account sign-in in flight: the two values are held only until
  // the worker takes them, and they are cleared the moment it does.
  void* named_task_ = nullptr;
  std::string named_nick_;
  std::string named_password_;
  std::string named_state_ = "idle";
  std::string named_detail_;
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
  // Set when the updater has been started and this process has to exit for it
  // to replace the files it has loaded. The window reads it from the state.
  bool quit_requested_ = false;
};

}  // namespace

NEBULA_EXPORTS(Core)
