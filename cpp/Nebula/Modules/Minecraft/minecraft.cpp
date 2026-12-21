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
//                                     (a runtime folder is searched one level
//                                     down for the folder Adoptium unpacks)
//   java.install {dir}                Adoptium's Windows x64 Java 8 JRE
//   library.path{name}                group:artifact:version -> libraries/...
//   arguments.expand {template,values} the game's own argument list
//   profile.merge {version,install,id} 1.8.9 Forge profile, tweak class added
//   client.check {gameDir,version,sha256} the installed jar, hashed by Security
//   client.install {gameDir,url,sha256,version,format,files} the published client —
//                                     a jar (the mod itself) or a packed tree,
//                                     checked against the package's own
//                                     nebula-files.json and, when the release
//                                     check passed them on, against the file
//                                     list the server publishes
//   mc.prepare  {gameDir}             the whole 1.8.9 Forge installation
//   mc.cancel                         stop a preparation between two files
//   launch.command {...}              the command line the game is started with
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
#include <ctime>
#include <fstream>
#include <map>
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

// The two values the launcher states in its settings, and the one Forge needs.
// The installed client: one file, `1.8.9.jar`, in the launcher's own folder
// inside the game directory — never in `mods/`, where a player's own mods live.
// Forge 1.8.9 discovers `@Mod` classes on every class path entry, so the file
// is attached to the class path of the launch command instead of being copied.
const char kClientJarName[] = "1.8.9.jar";
const char kClientJarPath[] = ".nebula/client/1.8.9.jar";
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
// Stein GFX draws the Nebula interface over OpenGL, the primary graphics API.
// The launch carries the choice explicitly, so a saved Vulkan preference in
// the Stein video options cannot switch the game away from OpenGL.
const char kSteinGfxOpenGL[] = "-Dsteinbridge.gfx.api=opengl";

// Everything the install talks to. All of it is official, public and HTTPS, and
// every one of these addresses is the Go launcher's own (internal/config).
const char kVersionManifestURL[] =
    "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json";
const char kLibrariesBase[] = "https://libraries.minecraft.net/";
const char kResourcesBase[] = "https://resources.download.minecraft.net/";
const char kForgeMavenBase[] = "https://maven.minecraftforge.net";
const char kForgeInstallerURL[] =
    "https://maven.minecraftforge.net/net/minecraftforge/forge/1.8.9-11.15.1.2318-1.8.9/"
    "forge-1.8.9-11.15.1.2318-1.8.9-installer.jar";
const char kAdoptiumAPI[] =
    "https://api.adoptium.net/v3/assets/latest/8/hotspot"
    "?architecture=x64&image_type=jre&os=windows&vendor=eclipse";
const char kGameVersion[] = "1.8.9";
const char kForgeVersion[] = "11.15.1.2318";
const char kForgeProfile[] = "1.8.9-forge";

// OptiFine comes from its own site, through the two pages it serves: the
// downloads page lists every build of every Minecraft version, and a row's
// `adloadx?f=<file>` link answers a small page whose only link is
// `downloadx?f=<file>&x=<token>` — the file itself. Both are optifine.net, so
// nothing here is taken from a mirror of it.
const char kOptiFinePageURL[] = "https://optifine.net/downloads";
const char kOptiFineAdPrefix[] = "https://optifine.net/adloadx?f=";
const char kOptiFineSitePrefix[] = "https://optifine.net/";
// The Forge build this launcher installs (11.15.1.2318). It is what decides
// whether a build the page names can be used here.
constexpr int kForgeBuildNumber = 2318;
// What this launcher was written against, named when nothing better is known.
const char kOptiFineBuild[] = "M5";
const char kOptiFineFile[] = "OptiFine_1.8.9_HD_U_M5.jar";

// One release the downloads page offers: the file, its build, and the Forge
// build the page names for it (0 when the page says N/A).
struct OptiFineBuild {
  std::string minecraft;
  std::string build;
  std::string file;
  int forge = 0;
};

constexpr int64_t kMaxMetadataBytes = 8ll << 20;
constexpr int64_t kMaxIndexBytes = 64ll << 20;

// The stages of one preparation, in order, with the share of the bar each owns.
// The shares are the Go launcher's (internal/mc/prepare.go), so a returning
// player sees the same bar move the same way.
struct Stage {
  const char* name;
  double weight;
};

const Stage kStages[] = {
    {"version", 2},
    {"forge", 3},
    {"libraries", 40},
    {"natives", 5},
    {"assets", 50},
};

// ---------------------------------------------------------------------------
// Maven: group:artifact:version[:classifier][@extension]
// ---------------------------------------------------------------------------
// A parsed coordinate. The path a file has inside a repository is computable
// from it, which is what lets the launcher check an address against the file it
// is meant to name — instead of learning at 94% of an installation that the
// address contained `net/net/` and could never have answered.
struct MavenName {
  std::string group;
  std::string artifact;
  std::string version;
  std::string classifier;
  std::string extension = "jar";
};

bool parse_maven(std::string_view coordinate, MavenName& out, std::string& error) {
  out = MavenName();
  std::string text(coordinate);
  const size_t at = text.find('@');
  if (at != std::string::npos) {
    out.extension = text.substr(at + 1);
    text = text.substr(0, at);
    if (out.extension.empty()) {
      error = "a library coordinate names an empty extension: " + std::string(coordinate);
      return false;
    }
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
  out.group = fields[0];
  out.artifact = fields[1];
  out.version = fields[2];
  out.classifier = fields.size() == 4 ? fields[3] : std::string();
  // The classifier is the one part that may be empty: a library without one is
  // the ordinary case, and refusing an empty classifier refused every plain
  // library — which is what the module's own `maven` vector caught.
  for (const std::string* part : {&out.group, &out.artifact, &out.version}) {
    if (part->empty() || part->find("..") != std::string::npos ||
        part->find('/') != std::string::npos || part->find('\\') != std::string::npos) {
      error = "a library name cannot name a folder: " + std::string(coordinate);
      return false;
    }
  }
  if (!out.classifier.empty() && (out.classifier.find("..") != std::string::npos ||
                                  out.classifier.find('/') != std::string::npos ||
                                  out.classifier.find('\\') != std::string::npos)) {
    error = "a library classifier cannot name a folder: " + std::string(coordinate);
    return false;
  }
  return true;
}

// The file's path inside a Maven repository, slash separated: the group's dots
// become folders, then artifact/version/artifact-version[-classifier].extension.
std::string maven_path(const MavenName& name) {
  std::string folder;
  std::string segment;
  for (char c : name.group) {
    if (c == '.') {
      folder += segment + "/";
      segment.clear();
    } else {
      segment += c;
    }
  }
  folder += segment;
  std::string out = folder + "/" + name.artifact + "/" + name.version + "/" + name.artifact + "-" +
                    name.version;
  if (!name.classifier.empty()) out += "-" + name.classifier;
  out += "." + name.extension;
  return out;
}

bool maven_relative_path(std::string_view coordinate, std::string& out, std::string& error) {
  MavenName name;
  if (!parse_maven(coordinate, name, error)) return false;
  out = maven_path(name);
  return true;
}

// ---------------------------------------------------------------------------
// Where a library comes from
// ---------------------------------------------------------------------------
// Maven Central is the official mirror of the same coordinates, and it is the
// last address a library is tried at — only when the profile states the digest
// the file must have. A mirror that carries a different build fails that digest,
// so a fallback can never substitute another artifact for the one the game was
// built against.
const char* const kMavenCentralBase = "https://repo1.maven.org/maven2/";

// What a library entry of a version profile is:
//
//   artifact   the metadata names the file — its path, its URL and its digest.
//              That is the ordinary case, and the only shape that is a class
//              path entry by definition.
//   natives    only the per-platform jars exist. `net.java.jinput:jinput-platform`
//              and `tv.twitch:twitch-platform` are the two in 1.8.9, and asking
//              Mojang's own repository for `jinput-platform-2.0.5.jar` answers
//              404 — there is no such file, only `…-natives-windows.jar`. Such an
//              entry belongs to `ensure_natives` and to no class path.
//   coordinate an older profile that names no file: the coordinate is the path.
enum class LibraryKind { Artifact, Natives, Coordinate };

LibraryKind library_kind(const JsonValue& library) {
  const JsonValue* downloads = library.get("downloads");
  const JsonValue* artifact = downloads != nullptr ? downloads->get("artifact") : nullptr;
  if (artifact != nullptr && artifact->is_object()) {
    const std::string path = nebula::trim(artifact->string_or("path"));
    const std::string url = nebula::trim(artifact->string_or("url"));
    if (!path.empty() || !url.empty()) return LibraryKind::Artifact;
  }
  const JsonValue* natives = library.get("natives");
  if (natives != nullptr && natives->is_object()) return LibraryKind::Natives;
  return LibraryKind::Coordinate;
}

// Forge 1.8.9 publishes no plain jar at its own coordinate, and its own profile
// says so: the installer's install_profile.json names
// `net.minecraftforge:forge:…:universal` in `install.filePath`, and the
// repository holds only that file — the classifier-less name answers 404 on the
// Forge Maven and on Mojang's libraries host alike. The rule is applied to that
// one group and artifact, only when the profile names no classifier, and the
// preflight proves the universal file exists before any installation starts. It
// is the profile's own answer, not a guess about a version or a mirror.
MavenName forge_universal(MavenName name) {
  if (name.classifier.empty() && nebula::equal_fold(name.group, "net.minecraftforge") &&
      nebula::equal_fold(name.artifact, "forge")) {
    name.classifier = "universal";
  }
  return name;
}

// http -> https for the repositories that publish the same path over both. A
// 1.8.9-era Forge profile still names `http://files.minecraftforge.net/maven/`,
// and the downloader only speaks https. An unknown host is left exactly as it
// is: a plain-http address the metadata invented is a visible refusal, not a
// silent rewrite.
std::string secure_url(std::string url) {
  const std::string lowered = nebula::lower(url);
  if (!nebula::starts_with(lowered, "http://")) return url;
  static const char* const kHttpsHosts[] = {"files.minecraftforge.net", "maven.minecraftforge.net",
                                            "libraries.minecraft.net", "repo.maven.apache.org",
                                            "repo1.maven.org"};
  const std::string rest = lowered.substr(7);
  const size_t slash = rest.find('/');
  const std::string host = slash == std::string::npos ? rest : rest.substr(0, slash);
  for (const char* known : kHttpsHosts) {
    if (host == known) return "https://" + url.substr(7);
  }
  return url;
}

// A repository address with the file's path appended. Exactly one slash between
// them, whatever the base ended with — which is what keeps `net/net/` out.
std::string repository_url(const std::string& base, const std::string& relative) {
  std::string trimmed = nebula::trim(base);
  while (!trimmed.empty() && trimmed.back() == '/') trimmed.pop_back();
  std::string path = relative;
  while (!path.empty() && path.front() == '/') path.erase(0, 1);
  return secure_url(trimmed + "/" + path);
}

// Whether an address really names the file its coordinate says it does: its path
// must end with the file's relative path, and the part before it must not repeat
// the path's beginning. `…/net/net/minecraftforge/…` is a base that already
// carried `net/`, and it is named as a defect before the request is sent rather
// than discovered as a 404 half an hour later.
bool address_names(const std::string& url, const std::string& relative) {
  const size_t scheme = url.find("://");
  const size_t slash = url.find('/', scheme == std::string::npos ? 0 : scheme + 3);
  if (slash == std::string::npos || relative.empty()) return false;
  const std::string path = url.substr(slash + 1);
  if (path.size() < relative.size() ||
      path.compare(path.size() - relative.size(), relative.size(), relative) != 0) {
    return false;
  }
  auto segments = [](const std::string& text) {
    std::vector<std::string> parts;
    std::string part;
    for (char c : text) {
      if (c == '/') {
        if (!part.empty()) parts.push_back(part);
        part.clear();
      } else {
        part += c;
      }
    }
    if (!part.empty()) parts.push_back(part);
    return parts;
  };
  const std::string prefix = path.substr(0, path.size() - relative.size());
  const std::vector<std::string> before = segments(prefix);
  const std::vector<std::string> after = segments(relative);
  const size_t limit = std::min(before.size(), after.size());
  for (size_t count = 1; count <= limit; ++count) {
    bool repeats = true;
    for (size_t index = 0; index < count; ++index) {
      if (before[before.size() - count + index] != after[index]) {
        repeats = false;
        break;
      }
    }
    if (repeats) return false;
  }
  return true;
}

// The path one library's file has inside the repository: the metadata's own
// `path` when it names one, the coordinate otherwise — with the Forge universal
// rule applied, because that coordinate's plain file does not exist.
bool library_relative_path(const JsonValue& library, std::string& relative, std::string& error) {
  const JsonValue* downloads = library.get("downloads");
  const JsonValue* artifact =
      downloads != nullptr && downloads->is_object() ? downloads->get("artifact") : nullptr;
  if (artifact != nullptr && artifact->is_object()) {
    relative = nebula::trim(artifact->string_or("path"));
    if (!relative.empty()) return true;
  }
  MavenName name;
  if (!parse_maven(nebula::trim(library.string_or("name")), name, error)) return false;
  relative = maven_path(forge_universal(name));
  return true;
}

// The digest a library's file must have: the one the metadata states, or — for a
// pre-1.13 Forge profile — the first entry of its `checksums` list, which is the
// artefact's own and whose further entries are its mirrors.
std::string library_digest(const JsonValue& library, const JsonValue* artifact) {
  if (artifact != nullptr && artifact->is_object()) {
    const std::string stated = nebula::lower(nebula::trim(artifact->string_or("sha1")));
    if (!stated.empty()) return stated;
  }
  const JsonValue* checksums = library.get("checksums");
  if (checksums != nullptr && checksums->is_array()) {
    for (const JsonValue& entry : checksums->array) {
      if (!entry.is_string()) continue;
      const std::string stated = nebula::lower(nebula::trim(entry.text));
      if (!stated.empty()) return stated;
    }
  }
  return {};
}

// The addresses a native jar is tried at. A native jar is a different file from
// the library's own artifact, so its own classifier entry (when the profile has
// one) decides; otherwise the entry's declared repository, and the standard ones
// last.
std::vector<std::string> native_sources(const JsonValue& library, const JsonValue* artifact,
                                        const std::string& relative, const std::string& digest) {
  std::vector<std::string> out;
  auto add = [&out](const std::string& url) {
    if (url.empty()) return;
    for (const std::string& kept : out) {
      if (kept == url) return;
    }
    out.push_back(url);
  };
  const std::string artifact_url =
      artifact != nullptr && artifact->is_object() ? nebula::trim(artifact->string_or("url"))
                                                   : std::string();
  if (!artifact_url.empty()) {
    add(secure_url(artifact_url));
    return out;
  }
  const std::string declared = nebula::trim(library.string_or("url"));
  if (!declared.empty()) {
    add(repository_url(declared, relative));
    if (nebula::lower(declared).find("files.minecraftforge.net") != std::string::npos) {
      add(repository_url(kForgeMavenBase, relative));
    }
    return out;
  }
  add(repository_url(kLibrariesBase, relative));
  add(repository_url(kForgeMavenBase, relative));
  if (!digest.empty()) add(repository_url(kMavenCentralBase, relative));
  return out;
}

// The addresses one library file is tried at, in order — and only official ones:
//
//   * the address the metadata names for the file itself, alone;
//   * the repository the entry names on itself (`url`), and no other: a profile
//     that says where its file lives is believed;
//   * otherwise Mojang's libraries, the Forge Maven, and Maven Central last and
//     only when the profile states a digest.
//
// `files.minecraftforge.net` is the pre-2019 official Forge host; its successor
// is `maven.minecraftforge.net`, and the same path is tried there when the old
// name is used. That is one publisher under two names, not a mirror.
std::vector<std::string> library_sources(const JsonValue& library, const std::string& relative,
                                         const std::string& digest) {
  std::vector<std::string> sources;
  auto add = [&sources](const std::string& url) {
    if (url.empty()) return;
    for (const std::string& kept : sources) {
      if (kept == url) return;
    }
    sources.push_back(url);
  };
  const JsonValue* downloads = library.get("downloads");
  const JsonValue* artifact =
      downloads != nullptr && downloads->is_object() ? downloads->get("artifact") : nullptr;
  const std::string artifact_url =
      artifact != nullptr && artifact->is_object() ? nebula::trim(artifact->string_or("url"))
                                                   : std::string();
  if (!artifact_url.empty()) {
    add(secure_url(artifact_url));
    return sources;
  }
  const std::string declared = nebula::trim(library.string_or("url"));
  if (!declared.empty()) {
    add(repository_url(declared, relative));
    if (nebula::lower(declared).find("files.minecraftforge.net") != std::string::npos) {
      add(repository_url(kForgeMavenBase, relative));
    }
    return sources;
  }
  add(repository_url(kLibrariesBase, relative));
  add(repository_url(kForgeMavenBase, relative));
  if (!digest.empty()) add(repository_url(kMavenCentralBase, relative));
  return sources;
}

// Whether a failed request is worth trying again on the same address: a server
// that is busy (429) or broken (5xx), or a connection that did not finish. A
// 404 or a 403 is an answer, and a file that does not match its digest is a
// decision about bytes, so neither is retried.
bool retryable_failure(const std::string& error) {
  const std::string text = nebula::lower(error);
  for (const char* phrase : {"answered 429", "answered 500", "answered 502", "answered 503",
                             "answered 504", "cannot be reached", "request failed",
                             "answer stopped early", "did not answer", "timed out", "timeout"}) {
    if (text.find(phrase) != std::string::npos) return true;
  }
  return false;
}

// A metadata document is asked for this many times when the answer says the
// server is busy or the connection did not finish. It is bounded, and the delay
// grows, so a dead host is an error in seconds rather than a loop.
constexpr int kMetadataAttempts = 3;
constexpr int kRetryDelayMs = 300;

// The room an installation needs before it starts. The 1.8.9 assets are about
// 200 MB and the libraries, natives and client jar about 80 MB, so 768 MB
// leaves the download its own copy of any one file.
constexpr uintmax_t kRequiredFreeBytes = 768ull << 20;
// What a folder an installation already lives in needs: room for one file, not
// for the whole game.
constexpr uintmax_t kRepairFreeBytes = 64ull << 20;

// The SHA-1 a Maven repository publishes as a file of its own: a 40 character
// hexadecimal token, sometimes followed by the file's name. Anything else in
// that file is not a checksum and is not read as one.
std::string first_sha1(const std::string& text) {
  size_t start = 0;
  while (start < text.size() &&
         std::isspace(static_cast<unsigned char>(text[start])) != 0) {
    ++start;
  }
  size_t end = start;
  while (end < text.size() && std::isxdigit(static_cast<unsigned char>(text[end])) != 0) {
    ++end;
  }
  const std::string token = nebula::lower(text.substr(start, end - start));
  if (token.size() != 40) return {};
  for (char c : token) {
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    if (!hex) return {};
  }
  return token;
}

// The classifier a `natives` value names for this machine. 1.8.9 writes
// `natives-windows-${arch}` for Twitch, which is `natives-windows-64` on the x64
// runtime this launcher installs — the same expansion Mojang's own launcher
// applies. A placeholder this launcher cannot fill returns false, so the caller
// can skip that entry instead of asking for a file named `${something}`.
bool expand_classifier(std::string& classifier) {
  const std::string arch = "${arch}";
  for (size_t at = classifier.find(arch); at != std::string::npos;
       at = classifier.find(arch, at)) {
    classifier.replace(at, arch.size(), "64");
    at += 2;
  }
  return classifier.find("${") == std::string::npos;
}

// One folder that has to be writable before an installation starts. The probe is
// a small file, removed as soon as it is made: a folder that refuses it is the
// answer, and the sentence names the folder rather than the file.
bool folder_is_writable(const std::string& folder, std::string& error) {
  std::error_code create_error;
  std::filesystem::create_directories(nebula::fs_path(folder), create_error);
  if (create_error) {
    error = "the folder " + folder + " cannot be created: " + create_error.message();
    return false;
  }
  const std::string probe = nebula::path_join(folder, ".nebula-write-probe");
  {
    std::ofstream out(nebula::fs_path(probe), std::ios::binary | std::ios::trunc);
    if (!out) {
      error = "the folder " + folder + " cannot be written (permissions or a read-only disk)";
      return false;
    }
    out << "nebula";
    out.flush();
    if (!out) {
      error = "the folder " + folder + " accepted no bytes (the disk may be full)";
      return false;
    }
  }
  std::error_code remove_error;
  std::filesystem::remove(nebula::fs_path(probe), remove_error);
  return true;
}

// What an installation needs free, and whether the disk has it. A fresh game
// directory needs the whole of it; one that already holds the game needs room
// for one downloaded file.
struct SpaceVerdict {
  bool ok = true;
  uintmax_t required = 0;
  std::string message;
};

SpaceVerdict space_verdict(uintmax_t available, bool installed) {
  SpaceVerdict verdict;
  verdict.required = installed ? kRepairFreeBytes : kRequiredFreeBytes;
  // A platform that reports nothing is not a platform that has no room: zero is
  // "unknown", and the download's own error is then the one that speaks.
  if (available > 0 && available < verdict.required) {
    verdict.ok = false;
    verdict.message = "there is not enough free space for Minecraft: " +
                      std::to_string(available) + " bytes are free, and this installation needs " +
                      "about " + std::to_string(verdict.required) + " bytes";
  }
  return verdict;
}

// The first thing a finished preparation is missing, or an empty string when it
// is ready: every file the launch reads has to exist, be a file and hold bytes.
std::string readiness_problem(const std::vector<std::string>& classpath,
                              const std::string& game_jar, const std::string& natives_dir,
                              const std::string& asset_index) {
  auto missing = [](const std::string& path, const char* what) -> std::string {
    std::error_code size_error;
    if (std::filesystem::is_regular_file(nebula::fs_path(path), size_error)) {
      const auto bytes = std::filesystem::file_size(nebula::fs_path(path), size_error);
      if (!size_error && bytes > 0) return {};
    }
    return std::string(what) + " is missing or empty: " + path;
  };
  std::string problem = missing(game_jar, "the Minecraft client jar");
  if (!problem.empty()) return problem;
  for (const std::string& entry : classpath) {
    problem = missing(entry, "a library on the class path");
    if (!problem.empty()) return problem;
  }
  problem = missing(asset_index, "the asset index");
  if (!problem.empty()) return problem;
  // One native library is what makes the difference between a game that starts
  // and one that dies inside LWJGL with UnsatisfiedLinkError.
  std::error_code listing_error;
  bool native = false;
  for (const auto& entry :
       std::filesystem::directory_iterator(nebula::fs_path(natives_dir), listing_error)) {
    std::error_code kind_error;
    if (!entry.is_regular_file(kind_error)) continue;
    const std::string name = nebula::lower(nebula::utf8_path(entry.path().filename()));
    if (!nebula::ends_with(name, ".dll")) continue;
    // A native that holds no bytes is a file the game cannot load either: the
    // same rule as for a library, because an empty copy is what an interrupted
    // write leaves behind.
    std::error_code size_error;
    const auto bytes = entry.file_size(size_error);
    if (size_error || bytes == 0) continue;
    native = true;
    break;
  }
  if (!native) return "the natives folder holds no .dll, so the game cannot start: " + natives_dir;
  return {};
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

// A 64-bit runtime is the only one that can take the launcher's two-gigabyte
// heap: a 32-bit Java 8 starts and then dies allocating it, which reads as a
// broken game. The Go launcher required the same thing; the rewrite lost it.
// It is outside the Windows block because the selftest checks it everywhere.
bool java_is_64bit(std::string_view output) {
  return nebula::lower(output).find("64-bit") != std::string::npos;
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

// One argument, quoted the way CreateProcessW parses a command line. A run of
// backslashes before a quote is doubled, and a trailing run inside the quotes is
// doubled too, because otherwise it would escape the closing quote.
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
      out.append(backslashes * 2 + 1, '\\');
      out += '"';
      backslashes = 0;
      continue;
    }
    out.append(backslashes, '\\');
    backslashes = 0;
    out += c;
  }
  out.append(backslashes * 2, '\\');
  out += '"';
  return out;
}

bool run_capture(const std::string& program, const std::vector<std::string>& arguments,
                 std::string& output,
                 uint32_t& exit_code, std::string& error) {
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
    if (command == "profile.merge") return profile_merge(*document, out, error);
    if (command == "client.check") return client_check(*document, out, error);
    if (command == "launch.command") return launch_command(*document, out, error);
    if (command == "mc.prepare") return mc_prepare(*document, out, error);
    if (command == "java.install") return java_install(*document, out, error);
    if (command == "client.install") return client_install(*document, out, error);
    if (command == "optifine.info") return optifine_info(*document, out, error);
    if (command == "optifine.available") return optifine_available(*document, out, error);
    if (command == "optifine.ensure") return optifine_ensure(*document, out, error);
    if (command == "optifine.install") return optifine_install(*document, out, error);
    if (command == "optifine.remove") return optifine_remove(*document, out, error);
    if (command == "profile.remove") return profile_remove(*document, out, error);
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
      // The Adoptium archive unpacks into a folder of its own
      // (`jdk8u412-b08-jre`), so a runtime folder that the launcher named is
      // that folder's parent: the executable is one level down and is never
      // guessed from a name.
      std::error_code listing_error;
      if (std::filesystem::is_directory(nebula::fs_path(path), filesystem_error)) {
        for (const auto& entry :
             std::filesystem::directory_iterator(nebula::fs_path(path), listing_error)) {
          std::error_code kind_error;
          if (!entry.is_directory(kind_error)) continue;
          const std::string candidate =
              nebula::path_join(nebula::path_join(nebula::path_join(path, entry.path().filename().string()),
                                                  "bin"),
                                "java.exe");
          if (!std::filesystem::exists(nebula::fs_path(candidate), filesystem_error)) continue;
          executable = candidate;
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
    if (major != 8) {
      // Minecraft 1.8.9 runs on Java 8 and on nothing newer; saying so, with the
      // version that was found, is the only useful answer here.
      error = "Minecraft 1.8.9 needs Java 8, this is Java " + std::to_string(major) + " (" +
              version + ")";
      return NEBULA_E_ARGUMENT;
    }
    if (!java_is_64bit(output)) {
      error = "Java " + version + " is not a 64-bit runtime; Minecraft 1.8.9 needs a 64-bit Java 8";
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
    const JsonValue* base_libraries = version_value->get("libraries");
    if (base_libraries != nullptr && base_libraries->is_array()) {
      for (const JsonValue& library : base_libraries->array) {
        if (library_name(library).empty()) continue;
        libraries.array.push_back(library);
      }
    }
    const JsonValue* profile_libraries = profile.get("libraries");
    if (profile_libraries != nullptr && profile_libraries->is_array()) {
      for (const JsonValue& library : profile_libraries->array) {
        const std::string name = library_name(library);
        if (name.empty()) continue;
        // The installer's copy of a library wins, and it replaces the base one
        // in place: it is the copy this Forge build just wrote, and its address
        // and digest are the ones that exist for it. Dropping it — which is what
        // a plain "already listed" check did — kept Mojang's older entry and
        // asked the wrong repository for a file Forge had moved.
        bool replaced = false;
        for (JsonValue& existing : libraries.array) {
          if (library_name(existing) != name) continue;
          existing = library;
          replaced = true;
          break;
        }
        if (replaced) continue;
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
    // The installed client is the launcher's own file, not a mod in `mods/`: the
    // version comes from the record, and the file is named after the game.
    const std::string jar = nebula::path_join(game_dir, kClientJarPath);
    std::error_code filesystem_error;
    if (!std::filesystem::exists(nebula::fs_path(jar), filesystem_error)) {
      FilesReport absent;
      absent.status = "unchecked";
      absent.detail = "the client jar is not installed";
      out = std::string("{\"installed\":false,\"healthy\":false,\"jarHealthy\":false") +
            ",\"jar\":" + nebula::json_quote(jar) +
            ",\"files\":" + report_json(absent) + "}";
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
    // The jar is one file of the package: the package's own manifest decides
    // about the rest of them, and an installation is healthy only when both
    // agree with what was published.
    const bool jar_healthy = nebula::constant_time_equal(expected, hex);
    FilesReport report;
    std::string report_error;
    check_files(game_dir, report, report_error);
    const bool healthy = jar_healthy && report.status == "ok";
    out = std::string("{\"installed\":true,\"healthy\":") + (healthy ? "true" : "false") +
          ",\"jarHealthy\":" + (jar_healthy ? "true" : "false") +
          ",\"jar\":" + nebula::json_quote(jar) + ",\"sha256\":" + nebula::json_quote(hex) +
          ",\"files\":" + report_json(report) + "}";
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
    // The client is not a mod in `mods/`: Forge 1.8.9 discovers `@Mod` classes
    // on every class path entry, and this is the entry the launcher installed. A
    // client that is recorded but not on disk would start a game without it, so a
    // missing file stops the launch instead — and so do an empty file, a client
    // in `mods/` (Forge loads that one itself, and attaching it here would
    // load one mod twice) and a jar the profile's own class path already names.
    const std::string client_jar = nebula::trim(args.string_or("clientJar"));
    if (!client_jar.empty()) {
      std::error_code client_error;
      if (!std::filesystem::is_regular_file(nebula::fs_path(client_jar), client_error)) {
        error = "the installed client jar is not there: " + client_jar;
        return NEBULA_E_STATE;
      }
      const auto client_bytes =
          std::filesystem::file_size(nebula::fs_path(client_jar), client_error);
      if (client_error || client_bytes == 0) {
        error = "the installed client jar cannot be read, or is empty: " + client_jar;
        return NEBULA_E_STATE;
      }
      if (nebula::path_is_inside(nebula::path_join(game_dir, "mods"), client_jar)) {
        error = "the client jar is a mod in mods/, which Forge already loads: " + client_jar;
        return NEBULA_E_STATE;
      }
      for (const JsonValue& entry : classpath_value->array) {
        if (entry.is_string() && nebula::equal_fold(entry.text, client_jar)) {
          error = "the class path already carries the client jar: " + client_jar;
          return NEBULA_E_STATE;
        }
      }
      classpath += nebula::path_separator() == '\\' ? ";" : ":";
      classpath += client_jar;
    }

    std::vector<std::string> jvm_arguments;
    bool gfx_api_chosen = false;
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
        if (entry.text.rfind("-Dsteinbridge.gfx.api=", 0) == 0) gfx_api_chosen = true;
        jvm_arguments.push_back(entry.text);
      }
    }

    std::vector<std::string> command;
    command.push_back(java);
    command.push_back("-Xmx" + std::to_string(memory) + "M");
    // OpenGL is the product's graphics API: every launch names it, unless the
    // caller already chose one explicitly.
    if (!gfx_api_chosen) command.push_back(kSteinGfxOpenGL);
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

  // -------------------------------------------------------------------------
  // The install: Mojang's own metadata, the client jar, the libraries, the
  // natives, the assets and the Forge profile.
  //
  // Every file is checked against the digest its source publishes — SHA-1 for
  // Mojang's metadata, libraries, natives and assets, SHA-256 for an Adoptium
  // package and for the client package — and a file that does not match is
  // deleted and fetched again once, then refused. Nothing here trusts a name.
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

  // A small document, fetched again when the server is busy or the connection
  // did not finish. Bounded, with a growing delay: a host that is down is an
  // error in a few seconds, and a 404 or a 403 — which is an answer — is not
  // asked again at all.
  int32_t http_text(const std::string& url, int64_t max_bytes, std::string& body,
                    std::string& error) const {
    std::string last;
    int32_t kind = NEBULA_E_NETWORK;
    for (int attempt = 0; attempt < kMetadataAttempts; ++attempt) {
      std::string answer;
      std::string refusal;
      const int32_t status = bridge("Nebula.Network", "http.fetch",
                                    "{\"url\":" + nebula::json_quote(url) +
                                        ",\"maxBytes\":" + std::to_string(max_bytes) + "}",
                                    answer, refusal);
      if (status == NEBULA_OK) {
        const auto document = nebula::parse_json(answer, nullptr);
        body = document && document->is_object() ? document->string_or("body") : std::string();
        if (!body.empty()) return NEBULA_OK;
        last = "the host answered nothing";
        kind = NEBULA_E_NETWORK;
      } else {
        last = refusal.empty() ? std::string("the request was refused") : refusal;
        kind = status;
      }
      if (!retryable_failure(last)) break;
      if (attempt + 1 < kMetadataAttempts) {
        std::this_thread::sleep_for(std::chrono::milliseconds(kRetryDelayMs * (attempt + 1)));
      }
    }
    body.clear();
    error = last;
    return kind == NEBULA_OK ? NEBULA_E_NETWORK : kind;
  }

  // The length a digest of that algorithm has. A SHA-1 is 20 bytes and a SHA-256
  // 32, and asking for a SHA-1 with the SHA-256 length is what reported "answered
  // without a digest" for every Mojang file the preparation hashes.
  static bool digest_is_valid_for(const std::string& algorithm, const std::string& hex) {
    size_t bytes = 32;
    if (algorithm == "sha1") bytes = 20;
    else if (algorithm == "sha512") bytes = 64;
    return nebula::is_hex_digest(hex, bytes);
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
    if (!digest_is_valid_for(algorithm, hex)) {
      error = "Nebula.Security answered without a " + std::string(algorithm) + " digest for " + path;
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
    std::string request = "{\"url\":" + nebula::json_quote(url) +
                          ",\"dest\":" + nebula::json_quote(destination);
    if (size > 0) request += ",\"size\":" + std::to_string(size);
    request += "}";
    const std::string download_args = request;
    // A download that arrives and does not match its digest is removed and
    // fetched once more: a truncated transfer or an entry left by an earlier
    // version is the usual reason, and both are cured by asking again. The
    // second failure is the answer, so this cannot loop.
    for (int attempt = 0; attempt < 2; ++attempt) {
      std::string answer;
      // The kind of failure is the module's: a full disk or a folder it cannot
      // write is `NEBULA_E_IO`, and calling that a network failure sent a player
      // to check a connection for a file that never had room. A cancelled run
      // stays cancelled, and a damaged download stays an integrity failure.
      const int32_t status = bridge("Nebula.Network", "download", download_args, answer, error);
      if (status != NEBULA_OK) {
        switch (status) {
          case NEBULA_E_IO:
          case NEBULA_E_INTEGRITY:
          case NEBULA_E_CANCELLED:
            return status;
          default:
            return NEBULA_E_NETWORK;
        }
      }
      fetched = true;
      if (digest.empty()) return NEBULA_OK;
      std::string hex;
      std::string hash_error;
      if (digest_file(destination, "sha1", hex, hash_error) != NEBULA_OK) return NEBULA_E_INTEGRITY;
      if (nebula::constant_time_equal(hex, nebula::lower(digest))) return NEBULA_OK;
      // A file that does not match is not kept: the next attempt downloads it
      // again rather than believing what is on disk.
      remove_file(destination);
      error.clear();
    }
    error = "a file does not match the checksum its source published: " + destination;
    return NEBULA_E_INTEGRITY;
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
  // or the last matching allow/disallow rule an allow. A pre-1.13 profile also
  // states `clientreq: false` for what only a server needs, which is how jline
  // and the server-only half of Forge's list are kept out of a client install.
  static bool allowed_on_windows(const JsonValue& library) {
    // A profile that says `clientreq: false` is describing a library only a
    // server needs, which is how jline and the server half of Forge's list are
    // kept out of a client install.
    if (!library.bool_or("clientreq", true)) return false;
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

  int32_t ensure_vanilla(const std::string& game_dir, bool fetch_jar, JsonValue& version,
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
          // The metadata only: the dependency check reads the library list and
          // the jar's address before the jar itself is fetched.
          if (!fetch_jar) return NEBULA_OK;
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
    if (!fetch_jar) return NEBULA_OK;
    return ensure_client_jar(version, jar_path, error);
  }

  // The SHA-1 a Maven repository publishes beside an artifact, or the copy of it
  // kept beside the cached file.
  //
  // A checksum that cannot be read is an error: the Forge installer jar is
  // unpacked and its profile believed, so a file nobody vouched for is not used.
  // The digest is written beside the cached jar, which makes a reinstall on the
  // same machine verifiable without asking the network again.
  std::string published_sha1(const std::string& file, const std::string& url,
                             std::string& error) const {
    const std::string sidecar = file + ".sha1";
    std::string text;
    uint64_t bytes = 0;
    bool directory = false;
    if (stat_file(file, bytes, directory) && !directory && bytes > 0 && read_text(sidecar, text)) {
      const std::string kept = first_sha1(text);
      if (!kept.empty()) {
        std::string actual;
        std::string digest_error;
        if (digest_file(file, "sha1", actual, digest_error) == NEBULA_OK &&
            nebula::constant_time_equal(actual, kept)) {
          return kept;
        }
      }
    }
    if (http_text(url + ".sha1", 4ll << 10, text, error) != NEBULA_OK) {
      error = "its published checksum cannot be read: " + error;
      return {};
    }
    const std::string digest = first_sha1(text);
    if (digest.empty()) {
      error = "the checksum published beside it is not a SHA-1";
      return {};
    }
    std::string write_error;
    write_text(sidecar, digest + "\n", write_error);
    return digest;
  }

  // Before anything is downloaded: the folders have to be writable and the disk
  // has to have room.
  //
  // The metadata check is the first request the preparation makes, so it is not
  // repeated here: asking the same host twice before the installation starts
  // would cost a round trip and prove nothing the real fetch does not.
  int32_t preflight(const std::string& game_dir, std::string& error) const {
    const std::string cache = host().path("cache");
    if (cache.empty()) {
      error = "the host named no cache folder";
      return NEBULA_E_STATE;
    }
    // A folder that cannot be written is found now, not after 200 MB of assets
    // have been fetched. Both folders are probed, because both are written to.
    for (const std::string& folder : {game_dir, cache}) {
      if (!folder_is_writable(folder, error)) return NEBULA_E_IO;
    }
    // The room the installation needs depends on what is already here: a fresh
    // game directory needs the whole of it, one that already holds the game
    // needs room for one downloaded file.
    const std::string game_jar =
        nebula::path_join(nebula::path_join(nebula::path_join(game_dir, "versions"),
                                            std::string(kGameVersion)),
                          std::string(kGameVersion) + ".jar");
    std::error_code jar_error;
    const bool installed = std::filesystem::is_regular_file(nebula::fs_path(game_jar), jar_error);
    std::error_code space_error;
    const auto space = std::filesystem::space(nebula::fs_path(game_dir), space_error);
    if (!space_error) {
      const SpaceVerdict verdict = space_verdict(space.available, installed);
      if (!verdict.ok) {
        error = verdict.message;
        return NEBULA_E_IO;
      }
    }
    return NEBULA_OK;
  }

  // The installation is ready when every file the launch will read is there and
  // not empty: the game jar, every class path entry, the asset index and at
  // least one native library. It runs after the download stages, so a file that
  // was fetched but never written — or a natives archive that unpacked nothing —
  // is named here instead of becoming a crash inside the game.
  int32_t verify_ready(const std::vector<std::string>& classpath, const std::string& game_jar,
                       const std::string& natives_dir, const std::string& asset_index,
                       std::string& error) const {
    const std::string problem =
        readiness_problem(classpath, game_jar, natives_dir, asset_index);
    if (problem.empty()) return NEBULA_OK;
    error = problem;
    return NEBULA_E_INTEGRITY;
  }

  // The Forge profile is not invented here: the official installer carries the
  // version profile Forge itself publishes — under version.json, or under
  // install_profile.json's versionInfo for the 1.8.9 generation — so that
  // document is what gets written, with the id and the parent this launcher
  // uses so every reader agrees on the name.
  int32_t ensure_forge(const std::string& game_dir, JsonValue& forge, std::string& error) const {
    const std::string folder =
        nebula::path_join(nebula::path_join(game_dir, "versions"), kForgeProfile);
    const std::string json_path =
        nebula::path_join(folder, std::string(kForgeProfile) + ".json");
    uint64_t bytes = 0;
    bool directory = false;
    if (stat_file(json_path, bytes, directory) && !directory && bytes > 0) {
      std::string text;
      if (read_text(json_path, text)) {
        const auto document = nebula::parse_json(text, nullptr);
        if (document && document->is_object()) {
          forge = *document;
          return NEBULA_OK;
        }
      }
    }

    const std::string cache = host().path("cache");
    if (cache.empty()) {
      error = "the host named no cache folder";
      return NEBULA_E_STATE;
    }
    if (make_dir(cache, error) != NEBULA_OK) return NEBULA_E_IO;
    const std::string installer = nebula::path_join(cache, "forge-1.8.9-forge-installer.jar");
    bool fetched = false;
    // The installer jar is what the whole Forge profile is read out of, and it
    // used to be fetched with no digest at all: an interrupted or substituted
    // download was unpacked and believed. The Forge repository publishes
    // `<file>.sha1` for every artifact it holds, so that is what the file is
    // checked against — and refused when the checksum cannot be read.
    const std::string expected = published_sha1(installer, kForgeInstallerURL, error);
    if (expected.empty()) {
      error = "the Forge installer cannot be verified: " + error;
      return NEBULA_E_NETWORK;
    }
    const int32_t forge_status =
        fetch_verified(kForgeInstallerURL, installer, expected, 0, fetched, error);
    if (forge_status != NEBULA_OK) {
      error = "the Forge installer: " + error;
      return forge_status;
    }
    std::string document_text;
    if (zip_read(installer, "version.json", document_text, error) != NEBULA_OK) {
      std::string profile_text;
      if (zip_read(installer, "install_profile.json", profile_text, error) != NEBULA_OK) {
        error = "the Forge installer has neither version.json nor install_profile.json: " + error;
        return NEBULA_E_INTEGRITY;
      }
      const auto wrapper = nebula::parse_json(profile_text, nullptr);
      const JsonValue* info = wrapper && wrapper->is_object() ? wrapper->get("versionInfo")
                                                             : nullptr;
      if (info == nullptr || !info->is_object()) {
        error = "the Forge install_profile.json carries no versionInfo";
        return NEBULA_E_INTEGRITY;
      }
      document_text = nebula::json_write(*info);
    }
    const auto document = nebula::parse_json(document_text, nullptr);
    if (!document || !document->is_object()) {
      error = "the Forge version profile is not a JSON object";
      return NEBULA_E_INTEGRITY;
    }
    JsonValue profile = *document;
    set_field(profile, "id", string_value(kForgeProfile));
    if (nebula::trim(profile.string_or("inheritsFrom")).empty()) {
      set_field(profile, "inheritsFrom", string_value(kGameVersion));
    }
    if (make_dir(folder, error) != NEBULA_OK) return NEBULA_E_IO;
    if (write_text(json_path, nebula::json_write(profile), error) != NEBULA_OK) {
      return NEBULA_E_IO;
    }
    forge = std::move(profile);
    return NEBULA_OK;
  }

  // One library file, from the first repository that publishes it.
  //
  // `sources` is ordered by the caller: the profile's own address, the official
  // Forge repository, and — only with a stated digest — Maven Central. A 404
  // means "this repository does not have it" and moves to the next address;
  // anything else (a 5xx, a timeout, a full disk, bytes that do not match the
  // digest) is a refusal of the file and stops here, because another copy of it
  // would not be the file the game was built against.
  //
  // When nothing has it, the sentence names every address that was tried and
  // what each answered, so a report of "library … 404" carries the coordinate,
  // the file and the repositories in one line.
  int32_t fetch_from_sources(const std::vector<std::string>& sources, const std::string& relative,
                             const std::string& destination, const std::string& digest,
                             int64_t size, bool& fetched, std::string& error) const {
    fetched = false;
    std::string tried;
    for (size_t index = 0; index < sources.size(); ++index) {
      const std::string& source = sources[index];
      std::string refusal;
      bool attempt_fetched = false;
      const int32_t status =
          fetch_verified(source, destination, digest, size, attempt_fetched, refusal);
      if (status == NEBULA_OK) {
        fetched = attempt_fetched;
        if (index > 0) {
          host().info("library " + relative + " came from " + source + ": " + sources.front() +
                      " does not publish it");
        }
        error.clear();
        return NEBULA_OK;
      }
      if (!tried.empty()) tried += "; ";
      tried += source + " — " + refusal;
      if (status_of(refusal) != NEBULA_E_NOT_FOUND) {
        error = "library " + relative + " could not be downloaded: " + refusal + " (from " +
                source + ")";
        return status;
      }
    }
    error = "library " + relative + " is not published by any repository this launcher reads (" +
            tried + ")";
    return NEBULA_E_NOT_FOUND;
  }

  int32_t ensure_libraries(const std::string& libraries_root, const JsonValue& version,
                           std::vector<std::string>& classpath, int& count, int& fetched_count,
                           std::string& error) {
    const JsonValue* libraries = version.get("libraries");
    if (libraries == nullptr || !libraries->is_array()) {
      error = "the 1.8.9 Forge profile carries no libraries";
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
      // A natives-only entry has no ordinary jar: the per-platform jar is the
      // whole artifact, and its own coordinate is a 404 on the very repository
      // the game is installed from — `net.java.jinput:jinput-platform:2.0.5` is
      // exactly that, and `tv.twitch:twitch-platform:6.5` is the other one in
      // 1.8.9. Vanilla adds such an entry to no class path, and neither does
      // this launcher: `ensure_natives` is what installs it.
      if (library_kind(library) == LibraryKind::Natives) {
        ++done;
        report("libraries", name, done, total);
        continue;
      }
      const JsonValue* downloads = library.get("downloads");
      const JsonValue* artifact =
          downloads != nullptr && downloads->is_object() ? downloads->get("artifact") : nullptr;
      std::string relative;
      std::string path_error;
      if (!library_relative_path(library, relative, path_error)) {
        // A library whose name is not a coordinate is one the game cannot load
        // from a path, and the profile is what named it.
        ++done;
        report("libraries", name, done, total);
        continue;
      }
      const std::string digest = library_digest(library, artifact);
      const int64_t size = artifact != nullptr && artifact->is_object()
                               ? artifact->integer_or("size", 0) : 0;
      const auto destination = nebula::safe_join(libraries_root, relative);
      if (!destination) {
        error = "a library names a path outside libraries/: " + name;
        return NEBULA_E_INTEGRITY;
      }
      bool fetched = false;
      const int32_t status = fetch_from_sources(library_sources(library, relative, digest), relative,
                                                *destination, digest, size, fetched, error);
      if (status != NEBULA_OK) {
        error = "the library " + name + " could not be installed: " + error;
        return status;
      }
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
                         int& fetched_count, std::string& error) {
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
      const std::string classifier = nebula::trim(natives->string_or("windows"));
      if (classifier.empty()) continue;
      // A library the rules exclude on Windows is not one this machine loads,
      // and its native files have no business being unpacked beside the game.
      if (!allowed_on_windows(library)) continue;
      // `natives.windows` is a classifier, not a file name: 1.8.9 writes
      // `natives-windows-${arch}` for Twitch, which is `natives-windows-64` on
      // the x64 runtime this launcher installs. A placeholder this launcher
      // cannot fill is an entry it cannot name a file for, and asking for the
      // literal `${arch}` file was a 404 nobody could explain.
      std::string classifier_name = classifier;
      if (!expand_classifier(classifier_name)) {
        host().info("no native files for " + name + ": the classifier " + classifier +
                    " names a placeholder this launcher cannot fill");
        ++done;
        report("natives", name, done, total);
        continue;
      }
      // The native jar is the classifier of the same coordinate. A profile that
      // names the classifier entry says so; one written before that entry
      // existed names only the coordinate, and `name:classifier` is then the
      // file itself — which is what vanilla downloads for it too. Skipping such
      // an entry entirely left the game starting without the native libraries
      // LWJGL needs, which reads as a launch failure much later.
      std::string relative;
      std::string digest;
      int64_t size = 0;
      const JsonValue* downloads = library.get("downloads");
      const JsonValue* classifiers = downloads != nullptr ? downloads->get("classifiers") : nullptr;
      const JsonValue* artifact =
          classifiers != nullptr ? classifiers->get(classifier_name) : nullptr;
      const bool named = artifact != nullptr && artifact->is_object();
      if (named) {
        relative = nebula::trim(artifact->string_or("path"));
        digest = library_digest(library, artifact);
        size = artifact->integer_or("size", 0);
      }
      if (relative.empty()) {
        std::string path_error;
        MavenName coordinate;
        if (!parse_maven(name, coordinate, path_error)) {
          error = "the natives of " + name + " are not a Maven coordinate: " + path_error;
          return NEBULA_E_STATE;
        }
        coordinate.classifier = classifier_name;
        relative = maven_path(coordinate);
      }
      if (digest.empty() && named) digest = library_digest(library, artifact);
      // A native jar is a different file from the library's own artifact, so its
      // addresses are its own: the classifier entry's URL, the entry's declared
      // repository, or the standard repositories — never the artifact's URL,
      // which names the plain jar.
      const std::vector<std::string> sources = native_sources(library, artifact, relative, digest);
      const std::string jar = nebula::path_join(cache, nebula::base_name(relative));
      bool fetched = false;
      const int32_t status =
          fetch_from_sources(sources, relative, jar, digest, size, fetched, error);
      if (status != NEBULA_OK) {
        // A path derived from the coordinate is a best effort: a library that
        // names a classifier its repository does not hold has no native files
        // for this platform, and the game runs without them. A path the profile
        // named is different — that file is expected to exist, and its absence
        // is the profile's fault, so it stops the installation.
        if (!named && status == NEBULA_E_NOT_FOUND) {
          host().info("no native files for " + name + " (" + classifier_name + "): " + error);
          ++done;
          report("natives", name, done, total);
          continue;
        }
        error = "the natives of " + name + " (" + classifier_name +
                ") could not be installed: " + error;
        return status;
      }
      if (fetched) ++fetched_count;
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

  // The asset index: the file kept in assets/indexes, fetched when it is absent
  // and checked against the digest the metadata publishes. Its text is what both
  // the dependency plan and the download stage read.
  int32_t load_asset_index(const std::string& assets_root, const JsonValue& version,
                           std::string& index_id, std::string& text, std::string& error) const {
    index_id = nebula::trim(version.string_or("assets"));
    const JsonValue* index = version.get("assetIndex");
    if (index != nullptr && index->is_object()) {
      const std::string given = nebula::trim(index->string_or("id"));
      if (!given.empty()) index_id = given;
    }
    if (index_id.empty()) index_id = kGameVersion;
    const std::string indexes = nebula::path_join(assets_root, "indexes");
    const std::string index_path = nebula::path_join(indexes, index_id + ".json");
    text.clear();
    uint64_t bytes = 0;
    bool directory = false;
    if (stat_file(index_path, bytes, directory) && !directory && bytes > 0 &&
        read_text(index_path, text) && nebula::parse_json(text, nullptr)) {
      return NEBULA_OK;
    }
    text.clear();
    if (index == nullptr || !index->is_object()) {
      error = "the Minecraft metadata names no asset index";
      return NEBULA_E_STATE;
    }
    const std::string url = secure_url(nebula::trim(index->string_or("url")));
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
    return NEBULA_OK;
  }

  // The asset index and every object it lists. The file name of an object is
  // its own SHA-1, so a size match is enough before fetching it, and anything
  // that had to be downloaded is then hashed.
  int32_t ensure_assets(const std::string& assets_root, const JsonValue& version,
                        std::string& index_id, int& count, int& fetched_count,
                        std::string& error) {
    std::string text;
    if (int32_t status = load_asset_index(assets_root, version, index_id, text, error);
        status != NEBULA_OK) {
      return status;
    }
    const std::string objects = nebula::path_join(assets_root, "objects");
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

  // -------------------------------------------------------------------------
  // The dependency plan, and the check that runs before anything is downloaded
  // -------------------------------------------------------------------------
  // One file the installation needs, and the addresses it may come from. The
  // plan is built from the merged profile before a single byte is fetched, so an
  // installation that cannot finish is stopped in seconds instead of at 94%.
  struct PlannedFile {
    std::string purpose;   // "game", "library", "natives", "index", "asset"
    std::string what;      // the coordinate, the asset key, or the file's name
    std::string relative;  // the file's path inside its repository
    std::string digest;
    int64_t size = 0;
    std::vector<std::string> sources;
    // A repository file's address must end with its path; a URL the metadata
    // publishes whole (the client jar, an asset index) is its own path.
    bool check_path = true;
    // A native jar whose classifier this launcher derived rather than read: a
    // 404 for it means "this platform has none", and the game runs without.
    bool optional = false;
  };

  struct ProbedFile {
    bool available = false;
    bool tolerated = false;
    int status = 0;
    std::string method;
    std::string url;
    std::string reason;
  };

  static constexpr size_t kProbeWorkers = 6;
  static constexpr int kProbeAttempts = 3;
  static constexpr int64_t kCheckCacheSeconds = 3600;
  static constexpr size_t kMaxReportedProblems = 4;
  static constexpr size_t kMaxPlanEntries = 20000;

  // The plan: the game jar, every library on the class path, every native jar,
  // the asset index and every object it lists.
  static bool build_plan(const JsonValue& merged, const JsonValue* asset_objects,
                         std::vector<PlannedFile>& plan, std::string& error) {
    plan.clear();
    const JsonValue* downloads = merged.get("downloads");
    const JsonValue* client =
        downloads != nullptr && downloads->is_object() ? downloads->get("client") : nullptr;
    if (client == nullptr || !client->is_object()) {
      error = "the Minecraft metadata names no client jar";
      return false;
    }
    const std::string client_url = secure_url(nebula::trim(client->string_or("url")));
    if (client_url.empty()) {
      error = "the Minecraft client jar has no download address";
      return false;
    }
    {
      PlannedFile file;
      file.purpose = "game";
      file.what = std::string("Minecraft ") + kGameVersion + " client jar";
      file.relative = std::string("versions/") + kGameVersion + "/" + kGameVersion + ".jar";
      file.digest = nebula::lower(nebula::trim(client->string_or("sha1")));
      file.size = client->integer_or("size", 0);
      file.sources.push_back(client_url);
      file.check_path = false;
      plan.push_back(std::move(file));
    }
    const JsonValue* libraries = merged.get("libraries");
    if (libraries != nullptr && libraries->is_array()) {
      for (const JsonValue& library : libraries->array) {
        if (!allowed_on_windows(library)) continue;
        const std::string name = nebula::trim(library.string_or("name"));
        if (name.empty()) continue;
        const JsonValue* entry_downloads = library.get("downloads");
        if (library_kind(library) != LibraryKind::Natives) {
          std::string relative;
          std::string why;
          if (library_relative_path(library, relative, why)) {
            const JsonValue* artifact =
                entry_downloads != nullptr && entry_downloads->is_object()
                    ? entry_downloads->get("artifact") : nullptr;
            PlannedFile file;
            file.purpose = "library";
            file.what = name;
            file.relative = relative;
            file.digest = library_digest(library, artifact);
            file.size = artifact != nullptr && artifact->is_object()
                            ? artifact->integer_or("size", 0) : 0;
            file.sources = library_sources(library, relative, file.digest);
            plan.push_back(std::move(file));
          }
        }
        const JsonValue* natives = library.get("natives");
        if (natives == nullptr || !natives->is_object()) continue;
        std::string classifier = nebula::trim(natives->string_or("windows"));
        if (classifier.empty() || !expand_classifier(classifier)) continue;
        const JsonValue* classifiers = entry_downloads != nullptr && entry_downloads->is_object()
                                           ? entry_downloads->get("classifiers") : nullptr;
        const JsonValue* artifact =
            classifiers != nullptr ? classifiers->get(classifier) : nullptr;
        const bool named = artifact != nullptr && artifact->is_object();
        std::string relative;
        if (named) relative = nebula::trim(artifact->string_or("path"));
        if (relative.empty()) {
          MavenName coordinate;
          std::string why;
          if (!parse_maven(name, coordinate, why)) continue;
          coordinate.classifier = classifier;
          relative = maven_path(coordinate);
        }
        PlannedFile file;
        file.purpose = "natives";
        file.what = name + ":" + classifier;
        file.relative = relative;
        if (named) {
          file.digest = library_digest(library, artifact);
          file.size = artifact->integer_or("size", 0);
        }
        file.sources = native_sources(library, artifact, relative, file.digest);
        file.optional = !named;
        plan.push_back(std::move(file));
      }
    }
    const JsonValue* index = merged.get("assetIndex");
    if (index != nullptr && index->is_object()) {
      const std::string url = nebula::trim(index->string_or("url"));
      if (!url.empty()) {
        PlannedFile file;
        file.purpose = "index";
        file.what = "asset index";
        file.relative = "indexes";
        file.digest = nebula::lower(nebula::trim(index->string_or("sha1")));
        file.sources.push_back(secure_url(url));
        file.check_path = false;
        plan.push_back(std::move(file));
      }
    }
    // The objects are content addressed: an object's path is its digest's first
    // two characters and its name is the digest, so a missing one is a broken
    // installation and not a version difference.
    if (asset_objects != nullptr && asset_objects->is_object()) {
      for (const auto& field : asset_objects->object) {
        const std::string hash = nebula::lower(nebula::trim(field.second.string_or("hash")));
        if (hash.size() < 4) continue;
        PlannedFile file;
        file.purpose = "asset";
        file.what = field.first;
        file.relative = hash.substr(0, 2) + "/" + hash;
        file.digest = hash;
        file.size = field.second.integer_or("size", 0);
        file.sources.push_back(std::string(kResourcesBase) + file.relative);
        plan.push_back(std::move(file));
      }
    }
    if (plan.size() > kMaxPlanEntries) {
      error = "the installation names " + std::to_string(plan.size()) +
              " files, more than this launcher checks in one go";
      return false;
    }
    return true;
  }

  int32_t probe_address(const std::string& url, int& status, std::string& method,
                        std::string& error) const {
    std::string answer;
    if (bridge("Nebula.Network", "http.probe", "{\"url\":" + nebula::json_quote(url) + "}", answer,
               error) != NEBULA_OK) {
      return NEBULA_E_NETWORK;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    if (!document || !document->is_object()) {
      error = "the probe answered nothing";
      return NEBULA_E_NETWORK;
    }
    status = static_cast<int>(document->integer_or("status", 0));
    method = document->string_or("method");
    if (status == 0) {
      error = "the probe answered no status";
      return NEBULA_E_NETWORK;
    }
    return NEBULA_OK;
  }

  // One planned file, at the first address that has it. A 404 moves to the next
  // address the metadata earned; a 403 or a broken server is that address's
  // answer, and substituting another host there would be inventing a source.
  //
  // A busy or broken server (429, 5xx) and a connection that did not finish are
  // asked again, within a fixed count and with a short pause: a check that gave
  // up on one 503 would stop an installation that a retry would have let through.
  ProbedFile probe_file(const PlannedFile& file) const {
    ProbedFile result;
    for (const std::string& url : file.sources) {
      result.url = url;
      result.status = 0;
      result.method.clear();
      result.reason.clear();
      if (file.check_path && !address_names(url, file.relative)) {
        // A defect here, not a 404 later: the plan knows the path the file must
        // have, and an address that does not end with it cannot be right.
        result.reason = "the address does not name " + file.relative;
        continue;
      }
      bool answered = false;
      for (int attempt = 0; attempt < kProbeAttempts; ++attempt) {
        if (attempt > 0) {
          std::this_thread::sleep_for(std::chrono::milliseconds(250 * attempt));
        }
        int status = 0;
        std::string method;
        std::string why;
        if (probe_address(url, status, method, why) != NEBULA_OK) {
          result.reason = why.empty() ? std::string("the host did not answer") : why;
          result.status = 0;
          continue;
        }
        result.status = status;
        result.method = method;
        if (status == 429 || (status >= 500 && status <= 599)) {
          result.reason = "answered " + std::to_string(status) +
                          (method.empty() ? std::string() : " (" + method + ")");
          continue;
        }
        answered = true;
        break;
      }
      if (!answered) continue;
      if (result.status == 200 || result.status == 204 || result.status == 206) {
        result.available = true;
        result.reason.clear();
        return result;
      }
      result.reason = "answered " + std::to_string(result.status) +
                      (result.method.empty() ? std::string() : " (" + result.method + ")");
      if (result.status == 404 || result.status == 410) continue;
      return result;
    }
    result.tolerated = file.optional;
    return result;
  }

  // The addresses a check proved, with the time it proved them: a second Play
  // within the hour does not ask the repositories again, and an entry older than
  // that is checked afresh.
  std::string check_cache_path() const {
    const std::string cache = host().path("cache");
    return cache.empty() ? std::string()
                         : nebula::path_join(cache, "mc-dependencies.json");
  }

  std::map<std::string, int> load_check_cache() const {
    std::map<std::string, int> statuses;
    const std::string path = check_cache_path();
    if (path.empty()) return statuses;
    std::string text;
    if (!read_text(path, text)) return statuses;
    const auto document = nebula::parse_json(text, nullptr);
    if (!document || !document->is_object()) return statuses;
    const JsonValue* at = document->get("at");
    if (at == nullptr || !at->is_number()) return statuses;
    const int64_t then = static_cast<int64_t>(at->number);
    if (then > 0 && static_cast<int64_t>(std::time(nullptr)) - then > kCheckCacheSeconds) {
      return statuses;
    }
    const JsonValue* entries = document->get("statuses");
    if (entries == nullptr || !entries->is_object()) return statuses;
    for (const auto& field : entries->object) {
      if (!field.second.is_number()) continue;
      statuses[field.first] = static_cast<int>(field.second.number);
    }
    return statuses;
  }

  void save_check_cache(const std::map<std::string, int>& statuses) const {
    const std::string path = check_cache_path();
    if (path.empty()) return;
    std::string entries;
    for (const auto& field : statuses) {
      if (!entries.empty()) entries += ",";
      entries += nebula::json_quote(field.first) + ":" + std::to_string(field.second);
    }
    const std::string text = "{\"schema\":1,\"at\":" +
                             std::to_string(static_cast<int64_t>(std::time(nullptr))) +
                             ",\"statuses\":{" + entries + "}}";
    std::string write_error;
    write_text(path, text, write_error);
  }

  // Whether every file the installation needs is published. It runs on a few
  // workers so a hundred addresses are a few seconds rather than a minute, and
  // it never starts a download: the answer is a verdict, and a refusal that
  // names the files.
  bool check_dependencies(const std::vector<PlannedFile>& plan, int& available_count,
                          int& checked_count, std::string& error) {
    const size_t count = plan.size();
    std::vector<ProbedFile> probed(count);
    std::map<std::string, int> cached = load_check_cache();
    std::map<std::string, int> fresh;
    std::atomic<size_t> next{0};
    size_t workers = std::min<size_t>(kProbeWorkers, count == 0 ? 1 : count);
    if (workers == 0) workers = 1;
    std::vector<std::thread> threads;
    threads.reserve(workers);
    for (size_t worker = 0; worker < workers; ++worker) {
      threads.emplace_back([this, &plan, &probed, &cached, &fresh, &next]() {
        for (;;) {
          const size_t index = next.fetch_add(1);
          if (index >= plan.size()) return;
          if (cancel_) {
            probed[index].reason = "the installation was cancelled";
            continue;
          }
          const PlannedFile& file = plan[index];
          // An address the cache proved recently is not asked again.
          bool settled = true;
          int status = 0;
          for (const std::string& source : file.sources) {
            const auto kept = cached.find(source);
            if (kept == cached.end()) {
              settled = false;
              break;
            }
            status = kept->second;
            if (status == 200 || status == 204 || status == 206) break;
          }
          if (settled) {
            ProbedFile result;
            result.status = status;
            result.url = file.sources.empty() ? std::string() : file.sources.back();
            result.method = "cache";
            result.available = status == 200 || status == 204 || status == 206;
            result.tolerated = !result.available && file.optional;
            if (!result.available) result.reason = "answered " + std::to_string(status) + " (cache)";
            probed[index] = std::move(result);
            continue;
          }
          probed[index] = probe_file(file);
        }
      });
    }
    for (std::thread& thread : threads) thread.join();
    if (cancel_) {
      error = "the installation was cancelled";
      return false;
    }
    int unavailable = 0;
    int tolerated = 0;
    std::string problems;
    std::string report = "{\"schema\":1,\"at\":" +
                         std::to_string(static_cast<int64_t>(std::time(nullptr))) + ",\"files\":[";
    bool first_report = true;
    for (size_t index = 0; index < count; ++index) {
      const ProbedFile& result = probed[index];
      const PlannedFile& file = plan[index];
      if (result.available) {
        ++available_count;
      } else if (result.tolerated) {
        ++tolerated;
      } else {
        ++unavailable;
        const std::string line = file.purpose + " " + file.what + ": " +
                                 (result.url.empty() ? std::string("no address") : result.url) +
                                 (result.reason.empty() ? std::string() : " — " + result.reason);
        host().warn("dependency unavailable: " + line);
        if (problems.size() < kMaxReportedProblems) {
          static const size_t kMaxProblemChars = 700;
          if (problems.size() + line.size() <= kMaxProblemChars) {
            if (!problems.empty()) problems += "; ";
            problems += line;
          }
        }
      }
      if (result.available && !result.url.empty()) fresh[result.url] = result.status;
      if (!result.available && !result.url.empty() && result.status > 0) {
        fresh[result.url] = result.status;
      }
      if (!first_report) report += ",";
      first_report = false;
      report += "{\"purpose\":" + nebula::json_quote(file.purpose) +
                ",\"what\":" + nebula::json_quote(file.what) +
                ",\"url\":" + nebula::json_quote(result.url) +
                ",\"status\":" + std::to_string(result.status) +
                ",\"method\":" + nebula::json_quote(result.method) +
                ",\"digest\":" + nebula::json_quote(file.digest) +
                ",\"available\":" + ((result.available || result.tolerated) ? "true" : "false") +
                ",\"reason\":" + nebula::json_quote(result.reason) + "}";
    }
    report += "]}";
    const std::string report_path = check_cache_path();
    if (!report_path.empty()) {
      std::string write_error;
      write_text(nebula::path_join(host().path("cache"), "mc-dependencies-report.json"), report,
                 write_error);
      save_check_cache(fresh);
    }
    checked_count = static_cast<int>(count - tolerated);
    host().info("dependency check: " + std::to_string(available_count) + " of " +
                std::to_string(checked_count) + " files available, " +
                std::to_string(tolerated) + " optional native jars not published" +
                (unavailable > 0 ? ", " + std::to_string(unavailable) + " unavailable" : ""));
    if (unavailable > 0) {
      error = "the installation cannot start: " + std::to_string(unavailable) + " of " +
              std::to_string(checked_count) +
              " required files are not available — " + problems +
              " (every address that was checked is in mc-dependencies-report.json in the launcher's cache folder)";
      return false;
    }
    return true;
  }

  // mc.prepare: everything the game needs on disk, in the order the Go launcher
  // used, and the class path the merged profile produces.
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
    // What has to be true before a byte is downloaded: the folders are writable
    // and the disk has room for an installation. A failure here costs a
    // sentence, not the 200 MB of assets that used to be fetched first.
    if (int32_t status = preflight(game_dir, error); status != NEBULA_OK) return status;

    const std::string versions = nebula::path_join(game_dir, "versions");
    const std::string libraries_root = nebula::path_join(game_dir, "libraries");
    const std::string assets_root = nebula::path_join(game_dir, "assets");
    const std::string natives_dir =
        nebula::path_join(nebula::path_join(versions, kForgeProfile), "natives");
    if (make_dir(versions, error) != NEBULA_OK) return NEBULA_E_IO;

    // The metadata first: the version document, Forge's own profile and the
    // asset index. None of them is the game, and all three are small.
    stage("version");
    report("version", std::string("Minecraft ") + kGameVersion, 0, 0);
    JsonValue vanilla;
    if (int32_t status = ensure_vanilla(game_dir, false, vanilla, error); status != NEBULA_OK) {
      error = "preparing Minecraft stopped at the version metadata: " + error;
      return status;
    }

    stage("forge");
    report("forge", std::string("Forge ") + kForgeVersion, 0, 0);
    JsonValue forge;
    if (int32_t status = ensure_forge(game_dir, forge, error); status != NEBULA_OK) {
      error = "preparing Minecraft stopped at Forge: " + error;
      return status;
    }

    // The merged profile is Forge's on top of Mojang's 1.8.9: both library
    // lists, Forge's main class and its tweaker. It is the same merge the
    // launch command line is built from, so there is one profile, not two.
    JsonValue merge_args;
    merge_args.kind = JsonValue::Kind::Object;
    merge_args.object.emplace_back("version", vanilla);
    JsonValue installer_document;
    installer_document.kind = JsonValue::Kind::Object;
    installer_document.object.emplace_back("versionInfo", forge);
    merge_args.object.emplace_back("install", std::move(installer_document));
    merge_args.object.emplace_back("id", string_value(kForgeProfile));
    std::string merged_text;
    if (int32_t status = profile_merge(merge_args, merged_text, error); status != NEBULA_OK) {
      return status;
    }
    const auto merged = nebula::parse_json(merged_text, nullptr);
    if (!merged || !merged->is_object()) {
      error = "the merged 1.8.9 Forge profile cannot be read";
      return NEBULA_E_INTEGRITY;
    }

    // The asset index is read here, because its objects are part of what has to
    // be checked: a version whose index is missing is one no download will fix.
    std::string index_id;
    std::string index_text;
    if (int32_t status = load_asset_index(assets_root, *merged, index_id, index_text, error);
        status != NEBULA_OK) {
      error = "preparing Minecraft stopped at the asset index: " + error;
      return status;
    }
    const auto index_document = nebula::parse_json(index_text, nullptr);
    const JsonValue* asset_objects =
        index_document ? index_document->get("objects") : nullptr;

    // Everything the installation will read, checked before a byte of the game
    // is fetched. This is the step that turns "the run stopped at 94%, 39
    // minutes in" into "these two files are not published, here are their
    // addresses".
    std::vector<PlannedFile> plan;
    if (!build_plan(*merged, asset_objects, plan, error)) return NEBULA_E_INTEGRITY;
    int checked_files = 0;
    int available_files = 0;
    report("libraries", "checking " + std::to_string(plan.size()) + " files", 0, 0);
    if (!check_dependencies(plan, available_files, checked_files, error)) {
      return NEBULA_E_NETWORK;
    }
    host().emit("mc:check", "{\"checked\":" + std::to_string(checked_files) +
                                ",\"available\":" + std::to_string(available_files) + "}");

    // The game jar is part of the plan that just passed; the metadata call reuses
    // the document it already wrote and fetches the jar.
    stage("version");
    report("version", std::string("Minecraft ") + kGameVersion + " client jar", 0, 0);
    if (int32_t status = ensure_vanilla(game_dir, true, vanilla, error); status != NEBULA_OK) {
      error = "preparing Minecraft stopped at the client jar: " + error;
      return status;
    }

    stage("libraries");
    std::vector<std::string> classpath;
    int libraries = 0;
    int fetched_libraries = 0;
    if (int32_t status = ensure_libraries(libraries_root, *merged, classpath, libraries,
                                          fetched_libraries, error);
        status != NEBULA_OK) {
      // The stage is part of the sentence: "a library could not be installed"
      // with no stage sent a player looking at the wrong step of the bar.
      error = "preparing Minecraft stopped at the libraries: " + error;
      return status;
    }

    stage("natives");
    int fetched_natives = 0;
    if (int32_t status = ensure_natives(natives_dir, *merged, fetched_natives, error);
        status != NEBULA_OK) {
      error = "preparing Minecraft stopped at the natives: " + error;
      return status;
    }

    stage("assets");
    int assets = 0;
    int fetched_assets = 0;
    if (int32_t status = ensure_assets(assets_root, *merged, index_id, assets, fetched_assets, error);
        status != NEBULA_OK) {
      error = "preparing Minecraft stopped at the assets: " + error;
      return status;
    }

    // The game's own jar goes last in the class path: launchwrapper starts
    // from it. It is the Minecraft client and not the Nebula Client — the
    // launcher's mod jar is attached separately (`clientJar`), from the client's
    // own record — so this answer names it `gameJar`. An answer that called
    // both of them `clientJar` handed the game its vanilla jar as the mod, and
    // a launch then started a game with no Nebula Client at all.
    std::string jar_id = nebula::trim(merged->string_or("jar"));
    if (jar_id.empty()) jar_id = kGameVersion;
    const std::string client_jar =
        nebula::path_join(nebula::path_join(versions, jar_id), jar_id + ".jar");
    classpath.push_back(client_jar);

    std::string list;
    for (const std::string& entry : classpath) {
      if (!list.empty()) list += ",";
      list += nebula::json_quote(entry);
    }
    // Everything the launch will read has to be on disk now: a library that
    // reported success but was never written, a natives folder that unpacked
    // nothing, or an asset index that vanished is named here, with its path,
    // instead of becoming an error inside the game.
    const std::string index_path =
        nebula::path_join(nebula::path_join(assets_root, "indexes"), index_id + ".json");
    if (int32_t status = verify_ready(classpath, client_jar, natives_dir, index_path, error);
        status != NEBULA_OK) {
      return status;
    }
    report("assets", "ready", 1, 1);
    out = "{\"prepared\":true,\"ready\":true,\"id\":" + nebula::json_quote(kForgeProfile) +
          ",\"minecraft\":" + nebula::json_quote(kGameVersion) +
          ",\"forge\":" + nebula::json_quote(kForgeVersion) +
          ",\"assetIndex\":" + nebula::json_quote(index_id) +
          ",\"assetsDir\":" + nebula::json_quote(assets_root) +
          ",\"nativesDir\":" + nebula::json_quote(natives_dir) +
          ",\"gameJar\":" + nebula::json_quote(client_jar) +
          ",\"mainClass\":" + nebula::json_quote(merged->string_or("mainClass", kLaunchMainClass)) +
          ",\"libraries\":" + std::to_string(libraries) +
          ",\"assets\":" + std::to_string(assets) +
          ",\"downloaded\":" + std::to_string(fetched_libraries + fetched_assets + fetched_natives) +
          ",\"dependencies\":{\"checked\":" + std::to_string(checked_files) +
          ",\"available\":" + std::to_string(available_files) + "}" +
          ",\"classpath\":[" + list + "]}";
    return NEBULA_OK;
  }

  int32_t mc_cancel(std::string& out) {
    cancel_ = true;
    out = "{\"cancelled\":true}";
    return NEBULA_OK;
  }

  // java.install: the current Windows x64 Java 8 JRE from Adoptium, checked
  // against the SHA-256 Adoptium publishes, unpacked into its own versioned
  // folder and then started once to prove it really is Java 8.
  //
  // `dir` is the launcher's runtime root, not one fixed runtime: a new release
  // becomes `runtime/jdk8u412-b08-jre` (the name Adoptium gives the archive), so
  // an update never overwrites the runtime a running game is using, and the
  // folder that was there before is left for the caller to retire.
  int32_t java_install(const JsonValue& args, std::string& out, std::string& error) {
    std::string root = nebula::trim(args.string_or("dir"));
    if (root.empty()) {
      const std::string data = host().path("data");
      if (data.empty()) {
        error = "the host named no data folder";
        return NEBULA_E_STATE;
      }
      root = nebula::path_join(data, "runtime");
    }
    const std::string cache = host().path("cache");
    if (cache.empty()) {
      error = "the host named no cache folder";
      return NEBULA_E_STATE;
    }
    std::string body;
    if (http_text(kAdoptiumAPI, kMaxMetadataBytes, body, error) != NEBULA_OK) {
      error = "Adoptium cannot be asked for a Java 8 runtime: " + error;
      return NEBULA_E_NETWORK;
    }
    const auto document = nebula::parse_json(body, nullptr);
    const JsonValue* first = document && document->is_array() && !document->array.empty()
                                 ? &document->array[0]
                                 : nullptr;
    const JsonValue* binary = first != nullptr ? first->get("binary") : nullptr;
    const JsonValue* package = binary != nullptr ? binary->get("package") : nullptr;
    if (package == nullptr || !package->is_object()) {
      error = "Adoptium published no Java 8 JRE for Windows x64";
      return NEBULA_E_STATE;
    }
    const std::string link = nebula::trim(package->string_or("link"));
    const std::string checksum = nebula::lower(nebula::trim(package->string_or("checksum")));
    const std::string name = nebula::trim(package->string_or("name"));
    if (link.empty() || name.empty()) {
      error = "the Adoptium package has no address";
      return NEBULA_E_STATE;
    }
    if (!nebula::is_hex_digest(checksum)) {
      // Adoptium publishes a SHA-256 for every package, and a download without
      // one is a download this launcher cannot verify: it is refused rather than
      // unpacked on trust.
      error = "Adoptium published no SHA-256 for " + name;
      return NEBULA_E_INTEGRITY;
    }
    if (!nebula::starts_with(link, "https://")) {
      error = "the Adoptium package is not an https address: " + link;
      return NEBULA_E_INTEGRITY;
    }
    const std::string archive = nebula::path_join(cache, name);
    if (make_dir(cache, error) != NEBULA_OK) return NEBULA_E_IO;
    // A copy from an earlier attempt that still matches the published digest is
    // not downloaded again: the archive is 40 MB, and the check is one hash.
    bool cached = false;
    uint64_t archive_bytes = 0;
    bool archive_is_dir = false;
    if (stat_file(archive, archive_bytes, archive_is_dir) && !archive_is_dir && archive_bytes > 0) {
      std::string present;
      std::string digest_error;
      if (digest_file(archive, "sha256", present, digest_error) == NEBULA_OK) {
        cached = nebula::constant_time_equal(present, checksum);
      }
    }
    if (!cached) {
      std::string answer;
      std::string download_args = "{\"url\":" + nebula::json_quote(link) +
                                  ",\"dest\":" + nebula::json_quote(archive) +
                                  ",\"sha256\":" + nebula::json_quote(checksum);
      const int64_t size = package->integer_or("size", 0);
      if (size > 0) download_args += ",\"size\":" + std::to_string(size);
      download_args += "}";
      const int32_t status =
          bridge("Nebula.Network", "download", download_args, answer, error);
      if (status == NEBULA_E_CANCELLED) {
        // Cancel was pressed while the bytes were arriving: the partial archive
        // stays in the cache, and the next install resumes from it.
        error = "the Java 8 download was cancelled";
        return NEBULA_E_CANCELLED;
      }
      if (status != NEBULA_OK) {
        error = "the Java 8 runtime cannot be downloaded: " + error;
        return NEBULA_E_NETWORK;
      }
    }
    // The archive's own name is the version: `jdk8u412-b08-jre.zip` becomes the
    // folder `jdk8u412-b08-jre`, which is what the next `java.find` reads.
    const std::string folder = nebula::file_name_stem(name);
    if (folder.empty() || !nebula::path_is_inside(root, nebula::path_join(root, folder))) {
      error = "the Adoptium package is not one this launcher can unpack: " + name;
      return NEBULA_E_INTEGRITY;
    }
    const std::string target = nebula::path_join(root, folder);
    if (make_dir(target, error) != NEBULA_OK) return NEBULA_E_IO;
    std::string answer_extract;
    std::string extract_error;
    if (bridge("Nebula.Network", "zip.extract",
               "{\"archive\":" + nebula::json_quote(archive) +
                   ",\"dest\":" + nebula::json_quote(target) + "}",
               answer_extract, extract_error) != NEBULA_OK) {
      error = "the Java 8 archive cannot be unpacked: " + extract_error;
      return NEBULA_E_IO;
    }
    // The archive holds one runtime folder; the executable is inside it, and it
    // is the only thing that proves the download is a JRE.
    std::string home;
    uint64_t bytes = 0;
    bool directory = false;
    const std::string direct = nebula::path_join(nebula::path_join(target, "bin"), "java.exe");
    if (stat_file(direct, bytes, directory) && !directory) {
      home = target;
    } else {
      std::string listing;
      std::string listing_error;
      if (bridge("Nebula.Storage", "list", "{\"dir\":" + nebula::json_quote(target) + "}", listing,
                 listing_error) == NEBULA_OK) {
        const auto entries = nebula::parse_json(listing, nullptr);
        const JsonValue* list = entries ? entries->get("entries") : nullptr;
        if (list != nullptr && list->is_array()) {
          for (const JsonValue& entry : list->array) {
            if (!entry.bool_or("dir", false)) continue;
            const std::string candidate =
                nebula::path_join(nebula::path_join(nebula::path_join(target, entry.string_or(
                                                                               "name")),
                                                    "bin"),
                                  "java.exe");
            uint64_t candidate_bytes = 0;
            bool candidate_dir = false;
            if (!stat_file(candidate, candidate_bytes, candidate_dir) || candidate_dir) continue;
            home = nebula::path_join(target, entry.string_or("name"));
            break;
          }
        }
      }
    }
    if (home.empty()) {
      // A folder that is not a runtime is not left behind: the next attempt
      // would otherwise unpack into it again and fail the same way.
      std::error_code ignored;
      std::filesystem::remove_all(nebula::fs_path(target), ignored);
      error = "the Java 8 archive holds no java.exe";
      return NEBULA_E_INTEGRITY;
    }
    JsonValue find_args;
    find_args.kind = JsonValue::Kind::Object;
    find_args.object.emplace_back("path", string_value(home));
    std::string found;
    if (int32_t status = java_find(find_args, found, error); status != NEBULA_OK) {
      error = "the downloaded Java 8 runtime cannot be used: " + error;
      return status;
    }
    out = "{\"installed\":true,\"archive\":" + nebula::json_quote(name) +
          ",\"dir\":" + nebula::json_quote(target) + ",\"home\":" + nebula::json_quote(home) +
          ",\"java\":" + found + "}";
    return NEBULA_OK;
  }

  // The Nebula jars in mods/ that are not the one a package installs. A client
  // update used to leave the previous jar beside the new one; the package's own
  // manifest then reported that file as "not part of this package", and the
  // very next launch refused to start because the installation was unhealthy.
  static std::vector<std::string> stale_client_jars(const std::string& mods,
                                                     const std::string& keep) {
    std::vector<std::string> stale;
    std::error_code listing_error;
    std::filesystem::directory_iterator entries(nebula::fs_path(mods), listing_error);
    if (listing_error) return stale;
    for (const auto& entry : entries) {
      std::error_code entry_error;
      if (!entry.is_regular_file(entry_error)) continue;
      const std::string name = nebula::utf8_path(entry.path().filename());
      if (!nebula::starts_with(name, "NebulaClient") || !nebula::ends_with(name, ".jar")) continue;
      if (nebula::equal_fold(name, keep)) continue;
      stale.push_back(nebula::utf8_path(entry.path()));
    }
    return stale;
  }

  // The jar files in the launcher's own client folder that are not the one this
  // build installs. An earlier jar layout left `<version>.jar` beside the file,
  // and two client jars in one folder is an installation no launch can decide
  // about: the launcher attaches one of them, and Forge would see both if the
  // other one were ever on the class path.
  static std::vector<std::string> stale_client_jars_in(const std::string& folder,
                                                       const std::string& keep) {
    std::vector<std::string> stale;
    std::error_code listing_error;
    std::filesystem::directory_iterator entries(nebula::fs_path(folder), listing_error);
    if (listing_error) return stale;
    for (const auto& entry : entries) {
      std::error_code entry_error;
      if (!entry.is_regular_file(entry_error)) continue;
      const std::string name = nebula::utf8_path(entry.path().filename());
      if (!nebula::ends_with(nebula::lower(name), ".jar")) continue;
      if (nebula::equal_fold(name, keep)) continue;
      stale.push_back(nebula::utf8_path(entry.path()));
    }
    return stale;
  }

  // Whether the file at `path` is already the jar the signed manifest
  // publishes: its SHA-256 is `digest`, and its size is the one the manifest
  // states when it states one. A reinstall of the same release is then no
  // download at all — the bytes on disk are the published bytes, which is why
  // the shape check below is true of them by construction.
  static bool installed_jar_matches(const std::string& path, const std::string& digest,
                                    int64_t size) {
    std::error_code filesystem_error;
    if (!std::filesystem::is_regular_file(nebula::fs_path(path), filesystem_error)) return false;
    const std::uintmax_t bytes = std::filesystem::file_size(nebula::fs_path(path), filesystem_error);
    if (filesystem_error || bytes == 0) return false;
    if (size > 0 && static_cast<int64_t>(bytes) != size) return false;
    const std::string actual = nebula::file_digest(path, nebula::DigestKind::Sha256);
    return nebula::constant_time_equal(actual, digest);
  }

  // The shape of a jar package, checked as a list before a byte is copied: the
  // mod entry point, its metadata, no Minecraft classes — and nothing that
  // belongs to the older package format. A zip that carries `nebula-files.json`
  // or a `mods/` entry is a package, not a jar, whatever the manifest calls it.
  static bool client_jar_shape(const JsonValue& entries, std::string& reason) {
    bool entry_point = false;
    bool mod_info = false;
    bool packaged = false;
    bool game = false;
    for (const JsonValue& entry : entries.array) {
      if (!entry.is_object()) continue;
      const std::string name = entry.string_or("name");
      if (name == "com/nebula/client/Nebula.class") entry_point = true;
      if (name == "mcmod.info") mod_info = true;
      if (name == "nebula-files.json" || nebula::starts_with(name, "mods/")) packaged = true;
      if (nebula::starts_with(name, "net/minecraft/")) game = true;
    }
    if (packaged) {
      reason = "the signed manifest names a jar and the download is a client package";
      return false;
    }
    if (!entry_point || !mod_info) {
      reason = "the download carries no mod entry point or no mcmod.info";
      return false;
    }
    if (game) {
      reason = "the download carries Minecraft's own classes, so it is not a mod jar";
      return false;
    }
    return true;
  }

  // One file a client package installs, at the path the package itself gives
  // it. Nothing is renamed here: a release that puts the mod in `mods/` and says
  // so is a release this launcher installs, and the path in this struct is the
  // archive's own.
  struct ClientPackageFile {
    std::string path;
    int64_t size = 0;
    std::string sha256;
  };

  // What a client package is going to install, read from the package's own
  // checksum manifest: every file it describes, and the one of them that is the
  // mod jar.
  struct ClientPackagePlan {
    std::vector<ClientPackageFile> files;
    std::string jar;
    int64_t jar_size = 0;
    std::string jar_sha256;
  };

  // A path a package may install to: relative, plain, and inside the folder it
  // is unpacked into once joined to it. The same rule `zip.check` applies, and
  // it is applied here first so a release is refused by its own description
  // rather than after a write.
  static bool valid_package_path(const std::string& path) {
    if (path.empty() || path.size() > 240) return false;
    if (path.find('\\') != std::string::npos) return false;
    if (path.front() == '/') return false;
    if (path.size() > 1 && path[1] == ':') return false;
    for (char c : path) {
      if (static_cast<unsigned char>(c) < 0x20) return false;
    }
    size_t start = 0;
    while (start <= path.size()) {
      const size_t end = path.find('/', start);
      const std::string part =
          path.substr(start, end == std::string::npos ? std::string::npos : end - start);
      if (part.empty() || part == "." || part == "..") return false;
      if (end == std::string::npos) break;
      start = end + 1;
    }
    return true;
  }

  // The release contract, read from the release itself.
  //
  // A client package carries `nebula-files.json`: every file it installs, with
  // its size and its SHA-256. That document is *inside* the archive, so the
  // package's own digest — the one the signed manifest states, and the one
  // `Nebula.Network download` checked against the bytes it received — covers it.
  // The contract is therefore the release's, never this build's idea of a
  // layout: the paths are the archive's, the jar is whichever described entry is
  // a jar, and a package carrying a file it does not describe is refused.
  static bool client_package_contract(const JsonValue& entries, const std::string& manifest_text,
                                      ClientPackagePlan& plan, std::string& reason) {
    const auto document = nebula::parse_json(manifest_text, nullptr);
    const JsonValue* described =
        document && document->is_object() ? document->get("files") : nullptr;
    if (described == nullptr || !described->is_array() || described->array.empty()) {
      reason = "the client package's nebula-files.json describes no files";
      return false;
    }
    plan = ClientPackagePlan();
    for (const JsonValue& entry : described->array) {
      if (!entry.is_object()) {
        reason = "nebula-files.json holds an entry that is not an object";
        return false;
      }
      ClientPackageFile file;
      file.path = nebula::trim(entry.string_or("path"));
      file.size = entry.integer_or("size", -1);
      file.sha256 = nebula::lower(nebula::trim(entry.string_or("sha256")));
      if (!valid_package_path(file.path)) {
        reason = "nebula-files.json names a path a package cannot install to: " + file.path;
        return false;
      }
      if (file.path == "nebula-files.json") {
        reason = "nebula-files.json describes itself";
        return false;
      }
      if (file.size < 0) {
        reason = "nebula-files.json names no size for " + file.path;
        return false;
      }
      if (!nebula::is_hex_digest(file.sha256, 32)) {
        reason = "nebula-files.json names no SHA-256 for " + file.path;
        return false;
      }
      for (const ClientPackageFile& kept : plan.files) {
        if (nebula::equal_fold(kept.path, file.path)) {
          reason = "nebula-files.json describes " + file.path + " twice";
          return false;
        }
      }
      if (nebula::ends_with(nebula::lower(file.path), ".jar")) {
        if (!plan.jar.empty()) {
          reason = "the client package describes two jars: " + plan.jar + " and " + file.path;
          return false;
        }
        plan.jar = file.path;
        plan.jar_size = file.size;
        plan.jar_sha256 = file.sha256;
      }
      plan.files.push_back(std::move(file));
    }
    if (plan.jar.empty()) {
      reason = "the client package describes no jar, so it installs no client";
      return false;
    }
    // A client release is one jar and its own checksum manifest: a described
    // file that is not the jar is a file this launcher would not install, and
    // an installation that silently skips what a release names is worse than a
    // refusal that names it.
    for (const ClientPackageFile& file : plan.files) {
      if (file.path == plan.jar) continue;
      reason = "the client package describes " + file.path +
               ", which this launcher would not install; a client release is one jar";
      return false;
    }
    // The archive and its own description have to agree, in both directions: a
    // file the description does not name would be written without a checksum,
    // and a file it names but the archive lacks is an installation that would
    // report success and then fail a check.
    for (const JsonValue& entry : entries.array) {
      if (!entry.is_object()) continue;
      if (entry.bool_or("dir", false)) continue;
      const std::string name = entry.string_or("name");
      bool found = name == "nebula-files.json";
      for (const ClientPackageFile& file : plan.files) {
        if (file.path == name) found = true;
      }
      if (!found) {
        reason = "the client package carries " + name +
                 ", which its nebula-files.json does not describe";
        return false;
      }
    }
    for (const ClientPackageFile& file : plan.files) {
      bool found = false;
      for (const JsonValue& entry : entries.array) {
        if (!entry.is_object() || entry.bool_or("dir", false)) continue;
        if (entry.string_or("name") == file.path) {
          found = true;
          break;
        }
      }
      if (!found) {
        reason = "nebula-files.json describes " + file.path +
                 ", which the client package does not carry";
        return false;
      }
    }
    return true;
  }

  // The release as the server lists it, against the package as it describes
  // itself. It is a consistency check, not a trust anchor: the package's digest
  // is what the signed manifest authenticates, and this catches metadata that
  // has drifted from the release it claims to describe before an installation
  // starts, instead of after it fails.
  static bool client_package_matches_server(const ClientPackagePlan& plan,
                                            const JsonValue& server_files,
                                            std::string& reason) {
    if (!server_files.is_array()) {
      reason = "the release's file list is not a list";
      return false;
    }
    size_t matched = 0;
    for (const JsonValue& entry : server_files.array) {
      if (!entry.is_object()) continue;
      const std::string path = nebula::trim(entry.string_or("path"));
      // The server lists every file of the archive, the checksum manifest
      // included; that document is not something this launcher installs.
      if (path == "nebula-files.json") continue;
      const int64_t size = entry.integer_or("size", -1);
      const std::string digest = nebula::lower(nebula::trim(entry.string_or("sha256")));
      bool found = false;
      for (const ClientPackageFile& file : plan.files) {
        if (file.path != path) continue;
        found = true;
        ++matched;
        if (size >= 0 && size != file.size) {
          reason = "the release lists " + std::to_string(size) + " bytes for " + path +
                   ", the package states " + std::to_string(file.size);
          return false;
        }
        if (!digest.empty() && digest != file.sha256) {
          reason = "the SHA-256 the release lists for " + path + " is not the package's";
          return false;
        }
        break;
      }
      if (!found) {
        reason = "the release lists " + path + ", which the client package does not carry";
        return false;
      }
    }
    if (matched < plan.files.size()) {
      reason = "the release lists " + std::to_string(matched) + " of the " +
               std::to_string(plan.files.size()) + " files the client package carries";
      return false;
    }
    return true;
  }

  // The one request both installers hand to Nebula.Network: the address the
  // signed manifest states, the destination in the cache, its SHA-256 and its size
  // when it states one. Neither installer invents an address, and neither hands
  // the other shape's digest: the downloader checks both against the bytes it
  // received, and refuses a file that is not the published one.
  static std::string client_download_request(const std::string& url,
                                            const std::string& destination,
                                            const std::string& digest, int64_t size) {
    std::string request = "{\"url\":" + nebula::json_quote(url) +
                          ",\"dest\":" + nebula::json_quote(destination) +
                          ",\"sha256\":" + nebula::json_quote(digest);
    if (size > 0) request += ",\"size\":" + std::to_string(size);
    request += "}";
    return request;
  }

  // Which installer a format names: the mod jar itself, or the older package
  // that carries it. An empty format is the package, which is what a manifest
  // written before the field existed says; anything else is refused rather than
  // guessed, because unpacking a jar or downloading a package is a different
  // installation.
  enum class ClientShape { Jar, Package };

  static bool client_shape_of(const std::string& format, ClientShape& shape) {
    const std::string normalized = nebula::lower(nebula::trim(format));
    if (normalized.empty() || normalized == "zip") {
      shape = ClientShape::Package;
      return true;
    }
    if (normalized == "jar") {
      shape = ClientShape::Jar;
      return true;
    }
    return false;
  }

  // client.install, for the format the client publishes now: the mod jar itself.
  // It is installed as `.nebula/client/1.8.9.jar`, the launcher's own folder,
  // and never in `mods/`: Forge 1.8.9 discovers `@Mod` classes on every class
  // path entry, so the launcher attaches this file to the launch command's class
  // path instead (`launch.command`). The digest and the size are the signed
  // manifest's, checked against the download and again against the file on disk;
  // a reinstall of the same release finds that file in place and installs
  // nothing.
  int32_t client_install_jar(const JsonValue& args, std::string& out,
                             std::string& error) const {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    const std::string url = nebula::trim(args.string_or("url"));
    const std::string digest = nebula::lower(nebula::trim(args.string_or("sha256")));
    const std::string version = nebula::trim(args.string_or("version"));
    if (game_dir.empty() || url.empty() || version.empty()) {
      error = "client.install needs the game folder, the jar's address and its version";
      return NEBULA_E_ARGUMENT;
    }
    if (!nebula::is_hex_digest(digest)) {
      error = "client.install needs the SHA-256 the signed manifest states";
      return NEBULA_E_ARGUMENT;
    }
    const std::string name = nebula::starts_with(version, "v") ? version.substr(1) : version;
    const int64_t size = args.integer_or("size", 0);
    const std::string folder = nebula::path_join(game_dir, ".nebula/client");
    if (make_dir(folder, error) != NEBULA_OK) return NEBULA_E_IO;
    const std::string relative = kClientJarPath;
    const auto target = nebula::safe_join(game_dir, relative);
    if (!target) {
      error = "the client jar name is not a file name";
      return NEBULA_E_INTEGRITY;
    }
    // The same release is already installed: the file on disk is the jar the
    // signed manifest describes, byte for byte, so nothing is downloaded and
    // nothing is copied. Play on an installed client then costs no network at
    // all, and a repaired folder gets exactly the bytes that were published.
    if (!installed_jar_matches(*target, digest, size)) {
      const std::string cache = host().path("cache");
      if (cache.empty()) {
        error = "the host named no cache folder";
        return NEBULA_E_STATE;
      }
      if (make_dir(cache, error) != NEBULA_OK) return NEBULA_E_IO;
      const std::string downloaded = nebula::path_join(cache, "nebula-client-" + name + ".jar");
      std::string answer;
      const std::string download_args =
          client_download_request(url, downloaded, digest, size);
      if (bridge("Nebula.Network", "download", download_args, answer, error) != NEBULA_OK) {
        error = "the client jar cannot be downloaded: " + error;
        return NEBULA_E_NETWORK;
      }
      JsonValue entries;
      if (zip_entries(downloaded, entries, error) != NEBULA_OK) {
        error = "the client jar cannot be read: " + error;
        return NEBULA_E_INTEGRITY;
      }
      std::string reason;
      if (!client_jar_shape(entries, reason)) {
        error = reason;
        return NEBULA_E_INTEGRITY;
      }
      std::string mod_info;
      if (zip_read(downloaded, "mcmod.info", mod_info, error) != NEBULA_OK ||
          mod_info.find("Nebula") == std::string::npos) {
        error = "the download is not a Nebula Client jar: its mcmod.info does not name Nebula";
        return NEBULA_E_INTEGRITY;
      }
      if (!copy_file(downloaded, *target, error)) return NEBULA_E_IO;
    }
    uint64_t bytes = 0;
    bool directory = false;
    if (!stat_file(*target, bytes, directory) || directory || bytes == 0) {
      error = "the client jar was not written";
      return NEBULA_E_IO;
    }
    // Neither layout that came before keeps a client beside this one: the older
    // package installed `mods/NebulaClient-*.jar`, and the first jar layout left
    // `.nebula/client/<other version>.jar`. Forge loads whatever is in `mods/`
    // and whatever the class path names, so both are removed here and one
    // installation never holds two clients.
    for (const std::string& stale :
         stale_client_jars(nebula::path_join(game_dir, "mods"), std::string())) {
      std::error_code remove_error;
      if (!std::filesystem::remove(nebula::fs_path(stale), remove_error) || remove_error) {
        error = "an older client jar cannot be removed (close the game and try again): " + stale;
        return NEBULA_E_IO;
      }
    }
    for (const std::string& stale : stale_client_jars_in(folder, kClientJarName)) {
      std::error_code remove_error;
      if (!std::filesystem::remove(nebula::fs_path(stale), remove_error) || remove_error) {
        error = "an older client jar cannot be removed (close the game and try again): " + stale;
        return NEBULA_E_IO;
      }
    }
    // The copy is the file that is on disk, so its digest is the one the record
    // keeps. For a jar package that is also the package's digest, and both fields
    // say so rather than one of them being invented.
    std::string jar_digest;
    if (digest_file(*target, "sha256", jar_digest, error) != NEBULA_OK) return NEBULA_E_INTEGRITY;
    if (!nebula::constant_time_equal(jar_digest, digest)) {
      error = "the installed client jar is not the file the manifest describes";
      return NEBULA_E_INTEGRITY;
    }
    // The checksum manifest an integrity pass reads: a jar package has none of its
    // own, so this states what was installed, from the file that was installed.
    const std::string files_json =
        "{\"schema\":1,\"client\":" + nebula::json_quote(name) + ",\"files\":[{\"path\":" +
        nebula::json_quote(relative) + ",\"size\":" + std::to_string(bytes) +
        ",\"sha256\":" + nebula::json_quote(jar_digest) + "}]}";
    if (write_text(files_manifest_path(game_dir), files_json, error) != NEBULA_OK) {
      return NEBULA_E_IO;
    }
    const std::string record =
        "{\"product\":\"Nebula Client\",\"version\":" + nebula::json_quote(name) +
        ",\"channel\":\"stable\",\"format\":\"jar\",\"jar\":" + nebula::json_quote(relative) +
        ",\"sha256\":" + nebula::json_quote(digest) + ",\"jarSize\":" + std::to_string(bytes) +
        ",\"jarSha256\":" + nebula::json_quote(jar_digest) + "}";
    std::string record_answer;
    std::string record_error;
    if (bridge("Nebula.Storage", "record.save",
               "{\"name\":\"client\",\"json\":" + record + "}", record_answer,
               record_error) != NEBULA_OK) {
      error = "the client record cannot be written: " + record_error;
      return NEBULA_E_IO;
    }
    out = "{\"version\":" + nebula::json_quote(name) + ",\"format\":\"jar\",\"jar\":" +
          nebula::json_quote(*target) + ",\"sha256\":" + nebula::json_quote(jar_digest) +
          ",\"record\":" + record + "}";
    return NEBULA_OK;
  }

  // client.install. The format the signed manifest names decides how the release
  // is installed, and neither shape is ever taken for the other.
  int32_t client_install(const JsonValue& args, std::string& out, std::string& error) const {
    ClientShape shape = ClientShape::Package;
    if (!client_shape_of(args.string_or("format", "zip"), shape)) {
      error = "the signed manifest names a package format this launcher cannot install: " +
              nebula::lower(nebula::trim(args.string_or("format", "zip")));
      return NEBULA_E_ARGUMENT;
    }
    if (shape == ClientShape::Jar) return client_install_jar(args, out, error);
    return client_install_package(args, out, error);
  }

  // client.install, for a release published as a packed tree: the package
  // carries the mod and its own `nebula-files.json`, and that document — which
  // the package's signed SHA-256 covers — is the release contract. It names the
  // paths the release used, so a package that puts the mod at
  // `mods/NebulaClient-1.0.0.jar` and a package that puts it at
  // `.nebula/client/1.8.9.jar` are both installed by what they say about
  // themselves rather than by what this build expects.
  //
  // The package is unpacked into `<gamedir>/.nebula-client-staging`, never into
  // the game folder: a file the contract refuses is a staging folder that is
  // deleted, not a half-installed client a player has to find and remove. Only
  // after every described file is present, the right size and the right digest
  // is the jar copied to `.nebula/client/1.8.9.jar` and the record written.
  int32_t client_install_package(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    const std::string url = nebula::trim(args.string_or("url"));
    const std::string digest = nebula::lower(nebula::trim(args.string_or("sha256")));
    const std::string version = nebula::trim(args.string_or("version"));
    if (game_dir.empty() || url.empty() || version.empty()) {
      error = "client.install needs the game folder, the package address and its version";
      return NEBULA_E_ARGUMENT;
    }
    if (!nebula::is_hex_digest(digest)) {
      error = "client.install needs the SHA-256 the signed manifest states";
      return NEBULA_E_ARGUMENT;
    }
    const std::string cache = host().path("cache");
    if (cache.empty()) {
      error = "the host named no cache folder";
      return NEBULA_E_STATE;
    }
    if (make_dir(cache, error) != NEBULA_OK) return NEBULA_E_IO;
    const std::string name = nebula::starts_with(version, "v") ? version.substr(1) : version;
    const std::string archive = nebula::path_join(cache, "nebula-client-" + name + ".zip");
    std::string answer;
    const int64_t size = args.integer_or("size", 0);
    const std::string download_args = client_download_request(url, archive, digest, size);
    if (bridge("Nebula.Network", "download", download_args, answer, error) != NEBULA_OK) {
      error = "the client package cannot be downloaded: " + error;
      return NEBULA_E_NETWORK;
    }
    // Every refusal below leaves the game folder as it was: the staging folder
    // is removed, and the jar and the record are written only at the end.
    const std::string staging = nebula::path_join(game_dir, ".nebula-client-staging");
    auto abort_with = [&staging](std::string message) {
      std::error_code cleanup_error;
      std::filesystem::remove_all(nebula::fs_path(staging), cleanup_error);
      return message;
    };
    {
      std::error_code stale_error;
      std::filesystem::remove_all(nebula::fs_path(staging), stale_error);
    }
    if (make_dir(staging, error) != NEBULA_OK) return NEBULA_E_IO;
    std::string extract_error;
    if (bridge("Nebula.Network", "zip.extract",
               "{\"archive\":" + nebula::json_quote(archive) +
                   ",\"dest\":" + nebula::json_quote(staging) + "}",
               answer, extract_error) != NEBULA_OK) {
      error = abort_with("the client package cannot be unpacked: " + extract_error);
      return NEBULA_E_IO;
    }
    // The package's own description of what it installs, read from the archive
    // that was just verified against the signed digest.
    std::string manifest_text;
    if (!read_text(nebula::path_join(staging, "nebula-files.json"), manifest_text)) {
      error = abort_with("the client package carries no nebula-files.json, "
                         "so nothing describes what it installs");
      return NEBULA_E_INTEGRITY;
    }
    JsonValue entries;
    std::string listing_error;
    if (zip_entries(archive, entries, listing_error) != NEBULA_OK) {
      error = abort_with("the client package cannot be listed: " + listing_error);
      return NEBULA_E_INTEGRITY;
    }
    ClientPackagePlan plan;
    std::string reason;
    if (!client_package_contract(entries, manifest_text, plan, reason)) {
      error = abort_with(reason);
      return NEBULA_E_INTEGRITY;
    }
    // The release as the server listed it, when the check passed one on: a
    // server whose metadata no longer describes the package is caught here,
    // before a byte is installed, rather than by a replay of the same mismatch.
    if (const JsonValue* listed = args.get("files"); listed != nullptr) {
      if (!client_package_matches_server(plan, *listed, reason)) {
        error = abort_with(reason);
        return NEBULA_E_INTEGRITY;
      }
    }
    // `zip.check` states the same contract from the archive's side, and it is
    // what enforces the size limits on an archive nothing has unpacked yet.
    std::string allowed;
    for (const ClientPackageFile& file : plan.files) {
      if (!allowed.empty()) allowed += ",";
      allowed += nebula::json_quote(file.path);
    }
    if (!allowed.empty()) allowed += ",";
    allowed += nebula::json_quote("nebula-files.json");
    const std::string check_request =
        "{\"entries\":" + nebula::json_write(entries) + ",\"allow\":[" + allowed +
        "],\"maxFiles\":" + std::to_string(plan.files.size() + 1) + ",\"maxBytes\":" +
        std::to_string(64 * 1024 * 1024) + "}";
    std::string check_answer;
    std::string check_error;
    if (bridge("Nebula.Network", "zip.check", check_request, check_answer, check_error) !=
        NEBULA_OK) {
      error = abort_with(check_error.empty()
                             ? std::string("the client package is outside the release contract")
                             : check_error);
      return NEBULA_E_INTEGRITY;
    }
    // Every file the package describes, checked where it was unpacked: a
    // package whose bytes do not match its own manifest installs nothing.
    for (const ClientPackageFile& file : plan.files) {
      const auto staged = nebula::safe_join(staging, file.path);
      if (!staged) {
        error = abort_with("the client package names a path that is not a file name: " + file.path);
        return NEBULA_E_INTEGRITY;
      }
      uint64_t present = 0;
      bool is_directory = false;
      if (!stat_file(*staged, present, is_directory) || is_directory || present == 0) {
        error = abort_with("the client package did not unpack " + file.path);
        return NEBULA_E_INTEGRITY;
      }
      if (static_cast<int64_t>(present) != file.size) {
        error = abort_with(file.path + " is " + std::to_string(present) +
                           " bytes, the package describes " + std::to_string(file.size));
        return NEBULA_E_INTEGRITY;
      }
      std::string actual;
      std::string digest_error;
      if (digest_file(*staged, "sha256", actual, digest_error) != NEBULA_OK) {
        error = abort_with(digest_error);
        return NEBULA_E_INTEGRITY;
      }
      if (!nebula::constant_time_equal(actual, file.sha256)) {
        error = abort_with(file.path + " is not the file the package describes");
        return NEBULA_E_INTEGRITY;
      }
    }
    // The jar is a Nebula Client before its bytes go anywhere the game reads.
    const auto staged_jar = nebula::safe_join(staging, plan.jar);
    if (!staged_jar) {
      error = abort_with("the client package's jar name is not a file name: " + plan.jar);
      return NEBULA_E_INTEGRITY;
    }
    JsonValue jar_entries;
    if (zip_entries(*staged_jar, jar_entries, reason) != NEBULA_OK) {
      error = abort_with("the client package's " + plan.jar + " cannot be read: " + reason);
      return NEBULA_E_INTEGRITY;
    }
    if (!client_jar_shape(jar_entries, reason)) {
      error = abort_with(reason);
      return NEBULA_E_INTEGRITY;
    }
    std::string mod_info;
    if (zip_read(*staged_jar, "mcmod.info", mod_info, reason) != NEBULA_OK ||
        mod_info.find("Nebula") == std::string::npos) {
      error = abort_with("the client package's jar is not a Nebula Client: "
                         "its mcmod.info does not name Nebula");
      return NEBULA_E_INTEGRITY;
    }
    // The installed path is the launcher's, whichever folder the release used:
    // one file, attached to the launch command's class path, never a mod in the
    // player's `mods/` folder.
    const std::string relative = kClientJarPath;
    const std::string directory = nebula::path_join(game_dir, ".nebula/client");
    if (make_dir(directory, error) != NEBULA_OK) {
      error = abort_with(error);
      return NEBULA_E_IO;
    }
    const auto target = nebula::safe_join(game_dir, relative);
    if (!target) {
      error = abort_with("the client jar name is not a file name");
      return NEBULA_E_INTEGRITY;
    }
    if (!copy_file(*staged_jar, *target, error)) {
      error = abort_with(error);
      return NEBULA_E_IO;
    }
    uint64_t bytes = 0;
    bool is_directory = false;
    if (!stat_file(*target, bytes, is_directory) || is_directory || bytes == 0) {
      error = abort_with("the client jar was not written");
      return NEBULA_E_IO;
    }
    std::string jar_digest;
    if (digest_file(*target, "sha256", jar_digest, error) != NEBULA_OK) {
      error = abort_with(error);
      return NEBULA_E_INTEGRITY;
    }
    if (!nebula::constant_time_equal(jar_digest, plan.jar_sha256)) {
      error = abort_with("the installed client jar is not the file the package describes");
      return NEBULA_E_INTEGRITY;
    }
    // A package replaces every layout that came before it: the older package
    // installed `mods/NebulaClient-*.jar`, and an earlier jar layout left
    // another `.nebula/client/*.jar`. One installation never holds two clients.
    for (const std::string& stale :
         stale_client_jars(nebula::path_join(game_dir, "mods"), std::string())) {
      std::error_code remove_error;
      if (!std::filesystem::remove(nebula::fs_path(stale), remove_error) || remove_error) {
        error = abort_with("an older client jar cannot be removed (close the game and try again): " +
                           stale);
        return NEBULA_E_IO;
      }
    }
    for (const std::string& stale : stale_client_jars_in(directory, kClientJarName)) {
      std::error_code remove_error;
      if (!std::filesystem::remove(nebula::fs_path(stale), remove_error) || remove_error) {
        error = abort_with("an older client jar cannot be removed (close the game and try again): " +
                           stale);
        return NEBULA_E_IO;
      }
    }
    // The checksum manifest the integrity pass reads, describing the file that
    // was installed at the path it was installed to — not the path the package
    // happened to use, which would leave the client reporting itself damaged.
    const std::string files_json =
        "{\"schema\":1,\"client\":" + nebula::json_quote(name) + ",\"files\":[{\"path\":" +
        nebula::json_quote(relative) + ",\"size\":" + std::to_string(bytes) +
        ",\"sha256\":" + nebula::json_quote(jar_digest) + "}]}";
    std::string manifest_error;
    if (write_text(files_manifest_path(game_dir), files_json, manifest_error) != NEBULA_OK) {
      error = abort_with("the client's checksum manifest cannot be stored: " + manifest_error);
      return NEBULA_E_IO;
    }
    // The record the client reads (integrity/InstallRecord.java): `sha256` is the
    // package's digest and `jarSha256` is the jar's, which is what the client
    // hashes its own file against. Writing the jar's digest into `sha256` left
    // `jarSha256` empty, and a record without it is an installation the client
    // reports as having no checksum at all.
    const std::string record = "{\"product\":\"Nebula Client\",\"version\":" +
                               nebula::json_quote(name) +
                               ",\"channel\":\"stable\",\"format\":\"zip\",\"jar\":" +
                               nebula::json_quote(relative) +
                               ",\"sha256\":" + nebula::json_quote(digest) +
                               ",\"jarSize\":" + std::to_string(bytes) +
                               ",\"jarSha256\":" + nebula::json_quote(jar_digest) + "}";
    std::string record_answer;
    std::string record_error;
    if (bridge("Nebula.Storage", "record.save",
               "{\"name\":\"client\",\"json\":" + record + "}", record_answer,
               record_error) != NEBULA_OK) {
      error = abort_with("the client record cannot be written: " + record_error);
      return NEBULA_E_IO;
    }
    {
      std::error_code cleanup_error;
      std::filesystem::remove_all(nebula::fs_path(staging), cleanup_error);
    }
    // `source` is the path the release used inside its package: the record says
    // where the file came from, and `jar` says where it is.
    out = "{\"version\":" + nebula::json_quote(name) + ",\"format\":\"zip\",\"source\":" +
          nebula::json_quote(plan.jar) + ",\"jar\":" + nebula::json_quote(*target) +
          ",\"sha256\":" + nebula::json_quote(jar_digest) + ",\"files\":" +
          std::to_string(plan.files.size()) + ",\"record\":" + record + "}";
    return NEBULA_OK;
  }

  // -------------------------------------------------------------------------
  // OptiFine, and the one folder a removal is allowed to touch
  // -------------------------------------------------------------------------

  // The official name: OptiFine_<minecraft>_HD_U_<build>[_preview].jar.
  static bool parse_optifine_name(std::string_view name, std::string& minecraft,
                                  std::string& build) {
    const std::string text(name);
    const std::string prefix = "OptiFine_";
    const std::string suffix = ".jar";
    if (!nebula::starts_with(text, prefix) || !nebula::ends_with(text, suffix)) return false;
    std::string middle = text.substr(prefix.size(), text.size() - prefix.size() - suffix.size());
    const std::string preview = "_preview";
    if (nebula::ends_with(middle, preview)) middle.resize(middle.size() - preview.size());
    const std::string marker = "_HD_U_";
    const size_t at = middle.find(marker);
    if (at == std::string::npos) return false;
    const std::string version = middle.substr(0, at);
    std::string build_text = middle.substr(at + marker.size());
    if (version.empty() || build_text.empty()) return false;
    for (char c : version) {
      if (!std::isdigit(static_cast<unsigned char>(c)) && c != '.') return false;
    }
    for (char c : build_text) {
      if (!std::isalnum(static_cast<unsigned char>(c))) return false;
    }
    minecraft = version;
    build.clear();
    for (char c : build_text) {
      build += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return true;
  }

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

  // What the player saved has to be an OptiFine jar and not a patched game: the
  // archive carries OptiFine's own package and no class of Minecraft's.
  int32_t looks_like_optifine(const std::string& archive, std::string& error) const {
    JsonValue entries;
    if (zip_entries(archive, entries, error) != NEBULA_OK) {
      error = "that file is not an OptiFine jar";
      return NEBULA_E_ARGUMENT;
    }
    bool has_optifine = false;
    bool has_game = false;
    int classes = 0;
    for (const JsonValue& entry : entries.array) {
      const std::string name = nebula::lower(entry.string_or("name"));
      if (nebula::ends_with(name, ".class")) ++classes;
      if (nebula::starts_with(name, "net/minecraft/")) has_game = true;
      if (name.find("optifine/") != std::string::npos) has_optifine = true;
    }
    if (has_game) {
      error = "that file carries Minecraft's own classes: it is a patched game, not an OptiFine jar";
      return NEBULA_E_ARGUMENT;
    }
    if (!has_optifine || classes == 0) {
      error = "that file is not an OptiFine jar";
      return NEBULA_E_ARGUMENT;
    }
    return NEBULA_OK;
  }

  static std::string optifine_record_path(const std::string& game_dir) {
    return nebula::path_join(nebula::path_join(game_dir, ".nebula"), "optifine.json");
  }

  // The jar a record names, and only when the file on disk is still the file
  // the record describes: a record whose jar changed is not an installation,
  // and a deletion that trusted only the name could remove somebody else's mod.
  static bool optifine_jar_path(const std::string& game_dir, const JsonValue& record,
                                std::string& jar) {
    const std::string file = nebula::trim(record.string_or("file"));
    const std::string digest = nebula::lower(nebula::trim(record.string_or("sha256")));
    const int64_t size = record.integer_or("size", 0);
    if (file.empty() || !nebula::is_hex_digest(digest) || size <= 0) return false;
    const auto target = nebula::safe_join(nebula::path_join(game_dir, "mods"), file);
    if (!target) return false;
    std::error_code filesystem_error;
    if (!std::filesystem::is_regular_file(nebula::fs_path(*target), filesystem_error)) {
      return false;
    }
    const auto bytes = std::filesystem::file_size(nebula::fs_path(*target), filesystem_error);
    if (filesystem_error || bytes != static_cast<uint64_t>(size)) return false;
    const std::string actual = nebula::file_digest(*target, nebula::DigestKind::Sha256);
    if (!nebula::constant_time_equal(actual, digest)) return false;
    jar = *target;
    return true;
  }

  // The record text and the file it names, verified without touching the host:
  // the jar has to be on disk, of the recorded size, and still hashing to the
  // recorded digest. This is the check `optifine.ensure` answers from, and the
  // one the module's own vectors can run on any machine.
  static bool optifine_record_verified(const std::string& game_dir, std::string_view text,
                                       JsonValue& record) {
    const auto document = nebula::parse_json(text, nullptr);
    if (!document || !document->is_object()) return false;
    std::string jar;
    if (!optifine_jar_path(game_dir, *document, jar)) return false;
    record = *document;
    return true;
  }

  // A verified record for this game is the installation a launch uses as it is:
  // nothing has to be fetched, and the file is never downloaded twice.
  static bool optifine_reusable(const JsonValue& record) {
    return nebula::equal_fold(record.string_or("minecraftVersion"), kGameVersion) &&
           !nebula::trim(record.string_or("version")).empty();
  }

  bool optifine_installed(const std::string& game_dir, JsonValue& record) const {
    std::string text;
    if (!read_text(optifine_record_path(game_dir), text)) return false;
    return optifine_record_verified(game_dir, text, record);
  }

  // -------------------------------------------------------------------------
  // OptiFine, as its own site publishes it
  // -------------------------------------------------------------------------
  // Every build the downloads page lists, read from the page itself: each row
  // carries the `adloadx?f=<file>` link of one release, and the text up to the
  // next row carries the Forge build that release names. A preview is not a
  // release — its file starts with `preview_`, which the name parser refuses —
  // so only the releases anybody can actually run are offered.
  static std::vector<OptiFineBuild> optifine_builds(std::string_view page) {
    std::vector<OptiFineBuild> builds;
    const std::string text(page);
    const std::string marker = "adloadx?f=";
    size_t cursor = 0;
    while (cursor < text.size()) {
      const size_t row = text.find(marker, cursor);
      if (row == std::string::npos) break;
      size_t at = row + marker.size();
      std::string file;
      while (at < text.size()) {
        const char c = text[at];
        if (c == '"' || c == '\'' || c == '&' || c == '>' || c == ' ' || c == '\n' || c == '\r') {
          break;
        }
        file += c;
        ++at;
      }
      // The row's own text ends where the next row or another version begins.
      const size_t next_row = text.find(marker, row + 1);
      size_t end = next_row == std::string::npos ? text.size() : next_row;
      const std::string row_text = text.substr(at, end - at);
      int forge = 0;
      const size_t forge_at = row_text.find("Forge ");
      if (forge_at != std::string::npos) {
        size_t index = forge_at + std::strlen("Forge ");
        // The page writes the build as "#1902", and "N/A" for a build that is not
        // for Forge at all; the '#' is part of how it writes it, not of the number.
        while (index < row_text.size() &&
               (row_text[index] == '#' || row_text[index] == ' ')) {
          ++index;
        }
        int value = 0;
        bool digits = false;
        while (index < row_text.size() && row_text[index] >= '0' && row_text[index] <= '9') {
          value = value * 10 + (row_text[index] - '0');
          ++index;
          digits = true;
        }
        // "Forge N/A" names no build, and 0 says exactly that.
        if (digits) forge = value;
      }
      std::string minecraft;
      std::string build;
      if (!file.empty() && parse_optifine_name(file, minecraft, build)) {
        OptiFineBuild entry;
        entry.minecraft = minecraft;
        entry.build = build;
        entry.file = file;
        entry.forge = forge;
        builds.push_back(entry);
      }
      cursor = next_row == std::string::npos ? text.size() : next_row;
    }
    return builds;
  }

  // OptiFine's own ordering: the letter first, then the number, so M5 is newer
  // than L5 and M6 newer than M5.
  static bool optifine_build_newer(std::string_view a, std::string_view b) {
    auto split = [](std::string_view text, char& letter, int& number) {
      letter = 0;
      number = 0;
      if (text.empty()) return false;
      letter = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
      size_t index = 1;
      while (index < text.size() && text[index] >= '0' && text[index] <= '9') {
        number = number * 10 + (text[index] - '0');
        ++index;
      }
      return true;
    };
    char left_letter = 0;
    char right_letter = 0;
    int left_number = 0;
    int right_number = 0;
    if (!split(a, left_letter, left_number) || !split(b, right_letter, right_number)) return false;
    if (left_letter != right_letter) return left_letter > right_letter;
    return left_number > right_number;
  }

  // The newest release for one Minecraft version that this Forge can run.
  //
  // A release whose row says "Forge N/A" was made for vanilla and is not a
  // candidate for an installation that runs Forge; one that names a *newer*
  // Forge than the installed one cannot be assumed to work either. An older one
  // is the ordinary case — OptiFine's last 1.8.9 release names #1902 while Forge
  // itself went on to #2318, which is the pair this launcher installs.
  static bool optifine_choose(const std::vector<OptiFineBuild>& builds, std::string_view minecraft,
                              int forge, OptiFineBuild& chosen, std::string& reason) {
    bool listed = false;
    bool names_forge = false;
    bool newer_forge = false;
    for (const OptiFineBuild& candidate : builds) {
      if (!nebula::equal_fold(candidate.minecraft, minecraft)) continue;
      listed = true;
      if (forge > 0) {
        if (candidate.forge <= 0) continue;
        names_forge = true;
        if (candidate.forge > forge) {
          newer_forge = true;
          continue;
        }
      } else if (candidate.forge > 0) {
        names_forge = true;
      }
      if (chosen.file.empty() || optifine_build_newer(candidate.build, chosen.build)) {
        chosen = candidate;
      }
    }
    if (!chosen.file.empty()) return true;
    if (!listed) {
      reason = "the official OptiFine page lists no build for Minecraft " + std::string(minecraft);
    } else if (forge > 0 && !names_forge) {
      reason = "no OptiFine build for Minecraft " + std::string(minecraft) +
               " runs with Forge: the page names it for vanilla only";
    } else if (newer_forge) {
      reason = "every OptiFine build for Minecraft " + std::string(minecraft) +
               " names a newer Forge than the one installed here";
    } else {
      reason = "the official OptiFine page names no downloadable file for Minecraft " +
               std::string(minecraft);
    }
    return false;
  }

  // The one link the ad page carries: downloadx with the token the site
  // generated for that exact file.
  static bool optifine_download_link(std::string_view page, std::string_view file,
                                     std::string& link) {
    const std::string text(page);
    const std::string expected = "downloadx?f=" + std::string(file) + "&x=";
    const size_t at = text.find(expected);
    if (at == std::string::npos) return false;
    link = kOptiFineSitePrefix + expected;
    size_t index = at + expected.size();
    while (index < text.size()) {
      const char c = text[index];
      if (c == '"' || c == '\'' || c == '>' || c == ' ' || c == '\n' || c == '\r') break;
      link += c;
      ++index;
    }
    if (link.size() <= std::strlen(kOptiFineSitePrefix) + expected.size()) return false;
    return true;
  }

  int32_t optifine_info(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    if (game_dir.empty()) {
      error = "optifine.info needs the game folder";
      return NEBULA_E_ARGUMENT;
    }
    JsonValue record;
    const bool installed = optifine_installed(game_dir, record);
    std::string path;
    if (installed) {
      path = nebula::path_join(nebula::path_join(game_dir, "mods"), record.string_or("file"));
    }
    out = std::string("{\"installed\":") + (installed ? "true" : "false") +
          ",\"known\":{\"version\":" + nebula::json_quote(kOptiFineBuild) +
          ",\"file\":" + nebula::json_quote(kOptiFineFile) + "}" +
          ",\"version\":" + nebula::json_quote(installed ? record.string_or("version") : "") +
          ",\"file\":" + nebula::json_quote(installed ? record.string_or("file") : "") +
          ",\"sha256\":" + nebula::json_quote(installed ? record.string_or("sha256") : "") +
          ",\"path\":" + nebula::json_quote(path) +
          ",\"pageUrl\":" + nebula::json_quote(kOptiFinePageURL) + "}";
    return NEBULA_OK;
  }

  // One file, copied byte for byte, through a temporary in the same folder: a
  // reader never sees half a mod, and a crash leaves the old one.
  static bool copy_file(const std::string& source, const std::string& target,
                        std::string& error) {
    std::ifstream input(nebula::fs_path(source), std::ios::binary);
    if (!input) {
      error = "the OptiFine file cannot be read: " + source;
      return false;
    }
    const std::string temporary = target + ".tmp";
    {
      std::ofstream output(nebula::fs_path(temporary), std::ios::binary | std::ios::trunc);
      if (!output) {
        error = "the OptiFine file cannot be written: " + target;
        return false;
      }
      output << input.rdbuf();
      output.flush();
      if (!output) {
        error = "the OptiFine file was not written completely: " + target;
        return false;
      }
    }
    std::error_code filesystem_error;
    std::filesystem::remove(nebula::fs_path(target), filesystem_error);
    filesystem_error.clear();
    std::filesystem::rename(nebula::fs_path(temporary), nebula::fs_path(target),
                            filesystem_error);
    if (filesystem_error) {
      std::error_code ignored;
      std::filesystem::remove(nebula::fs_path(temporary), ignored);
      error = "the OptiFine file cannot be put in place: " + filesystem_error.message();
      return false;
    }
    return true;
  }

  // The build the player's file names is the build that is installed: a file
  // that is newer than this launcher's table is still accepted, and one for
  // another Minecraft version is not.
  int32_t optifine_install(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    const std::string source = nebula::trim(args.string_or("source"));
    if (game_dir.empty()) {
      error = "optifine.install needs the game folder";
      return NEBULA_E_ARGUMENT;
    }
    JsonValue record;
    if (optifine_installed(game_dir, record) && optifine_reusable(record)) {
      out = std::string("{\"installed\":true,\"copied\":false,\"version\":") +
            nebula::json_quote(record.string_or("version")) +
            ",\"file\":" + nebula::json_quote(record.string_or("file")) +
            ",\"path\":" + nebula::json_quote(nebula::path_join(nebula::path_join(game_dir, "mods"),
                                                                record.string_or("file"))) +
            ",\"sha256\":" + nebula::json_quote(record.string_or("sha256")) + "}";
      return NEBULA_OK;
    }
    if (source.empty()) {
      error = "the OptiFine file has to be chosen from the official page first (" +
              std::string(kOptiFineFile) + ")";
      return NEBULA_E_ARGUMENT;
    }
    std::error_code filesystem_error;
    if (!std::filesystem::is_regular_file(nebula::fs_path(source), filesystem_error)) {
      error = "the OptiFine file cannot be read: " + source;
      return NEBULA_E_NOT_FOUND;
    }
    const std::string name = nebula::base_name(source);
    std::string minecraft;
    std::string build;
    if (!parse_optifine_name(name, minecraft, build)) {
      error = "that file is not an OptiFine jar: " + name;
      return NEBULA_E_ARGUMENT;
    }
    if (!nebula::equal_fold(minecraft, kGameVersion)) {
      error = "that file is for Minecraft " + minecraft + ", this launcher runs " + kGameVersion;
      return NEBULA_E_ARGUMENT;
    }
    if (int32_t status = looks_like_optifine(source, error); status != NEBULA_OK) return status;
    const std::string digest = nebula::file_digest(source, nebula::DigestKind::Sha256);
    if (!nebula::is_hex_digest(digest)) {
      error = "the OptiFine file cannot be hashed";
      return NEBULA_E_INTEGRITY;
    }
    const auto size = std::filesystem::file_size(nebula::fs_path(source), filesystem_error);
    if (filesystem_error || size == 0) {
      error = "the OptiFine file is empty";
      return NEBULA_E_INTEGRITY;
    }
    const std::string target_name =
        "OptiFine_" + std::string(kGameVersion) + "_HD_U_" + build + ".jar";
    const std::string mods = nebula::path_join(game_dir, "mods");
    if (make_dir(mods, error) != NEBULA_OK) return NEBULA_E_IO;
    const auto target = nebula::safe_join(mods, target_name);
    if (!target) {
      error = "the OptiFine file name names a path outside mods/";
      return NEBULA_E_INTEGRITY;
    }
    // The build a player switches away from is this launcher's own file. Two
    // OptiFine jars in `mods/` is a game that dies on start, so the one the
    // record names is removed before the new one is copied in — and only that
    // one: an OptiFine the player put there by hand is not the record's, and
    // stays.
    std::string previous;
    if (read_text(optifine_record_path(game_dir), previous)) {
      const auto earlier = nebula::parse_json(previous, nullptr);
      const std::string earlier_file =
          earlier && earlier->is_object() ? earlier->string_or("file") : std::string();
      if (!earlier_file.empty() && !nebula::equal_fold(earlier_file, target_name)) {
        const auto stale = nebula::safe_join(mods, earlier_file);
        if (stale) {
          std::error_code remove_error;
          std::filesystem::remove(nebula::fs_path(*stale), remove_error);
        }
      }
    }
    if (!copy_file(source, *target, error)) return NEBULA_E_IO;
    // The copy is what the game will load, so it is the file that has to hash to
    // what was read: a truncated copy is removed rather than recorded.
    std::string installed_digest;
    if (digest_file(*target, "sha256", installed_digest, error) != NEBULA_OK) {
      return NEBULA_E_INTEGRITY;
    }
    if (!nebula::constant_time_equal(installed_digest, digest)) {
      remove_file(*target);
      error = "the OptiFine file was not copied as it was read";
      return NEBULA_E_INTEGRITY;
    }
    const std::string text = "{\"minecraftVersion\":" + nebula::json_quote(kGameVersion) +
                             ",\"version\":" + nebula::json_quote(build) +
                             ",\"file\":" + nebula::json_quote(target_name) +
                             ",\"sha256\":" + nebula::json_quote(digest) +
                             ",\"size\":" + std::to_string(size) + "}";
    std::string answer;
    std::string write_error;
    if (write_text(optifine_record_path(game_dir), text, write_error) != NEBULA_OK) {
      error = "the OptiFine record cannot be written: " + write_error;
      return NEBULA_E_IO;
    }
    out = "{\"installed\":true,\"copied\":true,\"version\":" + nebula::json_quote(build) +
          ",\"file\":" + nebula::json_quote(target_name) +
          ",\"path\":" + nebula::json_quote(*target) +
          ",\"sha256\":" + nebula::json_quote(digest) + "}";
    return NEBULA_OK;
  }

  // What the official page offers this installation, without installing it: the
  // version, its file, the Forge build the page names and the two addresses the
  // download goes through. `available:false` carries the reason instead, so the
  // window can say why rather than telling a player to go and find a file.
  int32_t optifine_available(const JsonValue& args, std::string& out,
                             std::string& error) const {
    const std::string minecraft = nebula::trim(args.string_or("minecraft", kGameVersion));
    const int forge = static_cast<int>(args.integer_or("forge", kForgeBuildNumber));
    std::string page;
    if (http_text(kOptiFinePageURL, 4ll << 20, page, error) != NEBULA_OK) {
      error = "the official OptiFine page cannot be read: " + error;
      return NEBULA_E_NETWORK;
    }
    OptiFineBuild chosen;
    std::string reason;
    if (!optifine_choose(optifine_builds(page), minecraft, forge, chosen, reason)) {
      out = std::string("{\"available\":false,\"reason\":") + nebula::json_quote(reason) +
            ",\"page\":" + nebula::json_quote(kOptiFinePageURL) + "}";
      return NEBULA_OK;
    }
    out = std::string("{\"available\":true,\"version\":") + nebula::json_quote(chosen.build) +
          ",\"file\":" + nebula::json_quote(chosen.file) +
          ",\"forge\":" + std::to_string(chosen.forge) +
          ",\"adload\":" + nebula::json_quote(kOptiFineAdPrefix + chosen.file) +
          ",\"page\":" + nebula::json_quote(kOptiFinePageURL) + "}";
    return NEBULA_OK;
  }

  // OptiFine for this installation, installed by the launcher itself.
  //
  // A verified installation answers at once and touches no network: a launch
  // that already has its OptiFine works offline, and the file is never fetched a
  // second time. Otherwise the official page decides what exists, the ad page of
  // that one file gives the download link, and the install goes through the same
  // checks and the same record as a file the player chose by hand.
  int32_t optifine_ensure(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    if (game_dir.empty()) {
      error = "optifine.ensure needs the game folder";
      return NEBULA_E_ARGUMENT;
    }
    JsonValue record;
    if (optifine_installed(game_dir, record) && optifine_reusable(record)) {
      out = std::string("{\"installed\":true,\"downloaded\":false,\"version\":") +
            nebula::json_quote(record.string_or("version")) +
            ",\"file\":" + nebula::json_quote(record.string_or("file")) +
            ",\"sha256\":" + nebula::json_quote(record.string_or("sha256")) + "}";
      return NEBULA_OK;
    }

    JsonValue available_args;
    available_args.kind = JsonValue::Kind::Object;
    set_field(available_args, "minecraft", string_value(kGameVersion));
    JsonValue forge_value;
    forge_value.kind = JsonValue::Kind::Number;
    forge_value.number = kForgeBuildNumber;
    set_field(available_args, "forge", std::move(forge_value));
    std::string available;
    if (int32_t status = optifine_available(available_args, available, error); status != NEBULA_OK) {
      return status;
    }
    const auto choice = nebula::parse_json(available, nullptr);
    if (!choice || !choice->is_object() || !choice->bool_or("available", false)) {
      const std::string reason =
          choice && choice->is_object()
              ? choice->string_or("reason")
              : std::string("the official OptiFine page answered nothing this launcher can use");
      error = reason + ". The page " + kOptiFinePageURL + " states what exists for " + kGameVersion;
      return NEBULA_E_NOT_FOUND;
    }
    const std::string file = choice->string_or("file");
    const std::string version = choice->string_or("version");

    std::string adload;
    if (http_text(choice->string_or("adload"), 1ll << 20, adload, error) != NEBULA_OK) {
      error = "the OptiFine download page for " + file + " cannot be read: " + error;
      return NEBULA_E_NETWORK;
    }
    std::string link;
    if (!optifine_download_link(adload, file, link)) {
      error = "the OptiFine download page for " + file + " carries no download link";
      return NEBULA_E_NOT_FOUND;
    }

    const std::string cache = host().path("cache");
    if (cache.empty()) {
      error = "the host named no cache folder";
      return NEBULA_E_STATE;
    }
    if (make_dir(cache, error) != NEBULA_OK) return NEBULA_E_IO;
    const std::string archive = nebula::path_join(cache, file);
    // An earlier attempt is not trusted: the file has to arrive from this
    // download, through the link that page generated for it.
    remove_file(archive);
    std::string answer;
    if (bridge("Nebula.Network", "download",
               "{\"url\":" + nebula::json_quote(link) + ",\"dest\":" +
                   nebula::json_quote(archive) + "}",
               answer, error) != NEBULA_OK) {
      error = "OptiFine " + version + " cannot be downloaded: " + error;
      return NEBULA_E_NETWORK;
    }

    // optifine.net publishes no checksum of its files, so the file has to prove
    // what it is: the name the page gave it, a real jar that carries OptiFine's
    // own classes and none of Minecraft's, and a size that is not empty. The
    // digest this launcher computes from those bytes is what the record keeps,
    // so every later launch verifies the installation exactly.
    uint64_t bytes = 0;
    bool directory = false;
    if (!stat_file(archive, bytes, directory) || directory || bytes == 0) {
      remove_file(archive);
      error = "the OptiFine download is empty";
      return NEBULA_E_INTEGRITY;
    }
    if (int32_t status = looks_like_optifine(archive, error); status != NEBULA_OK) {
      remove_file(archive);
      error = "the OptiFine download is not an OptiFine jar: " + error;
      return NEBULA_E_INTEGRITY;
    }

    JsonValue install_args;
    install_args.kind = JsonValue::Kind::Object;
    set_field(install_args, "gameDir", string_value(game_dir));
    set_field(install_args, "source", string_value(archive));
    std::string installed;
    if (int32_t status = optifine_install(install_args, installed, error); status != NEBULA_OK) {
      return status;
    }
    // Installed is not the same as usable: the record has to name a jar that is
    // on disk and still hashes to what was recorded, or the launch would start
    // with half an OptiFine.
    JsonValue fresh;
    if (!optifine_installed(game_dir, fresh)) {
      error = "OptiFine was installed but the file does not verify";
      return NEBULA_E_INTEGRITY;
    }
    // The same shape the already-installed answer has, with `downloaded` saying
    // what this call did: the caller refreshes its state on that, and nothing has
    // to guess from an answer that has no such field.
    out = std::string("{\"installed\":true,\"downloaded\":true,\"version\":") +
          nebula::json_quote(fresh.string_or("version")) +
          ",\"file\":" + nebula::json_quote(fresh.string_or("file")) +
          ",\"sha256\":" + nebula::json_quote(fresh.string_or("sha256")) + "}";
    return NEBULA_OK;
  }

  // Remove takes out the jar this launcher installed and the record that named
  // it, and nothing else: an OptiFine the player put in mods/ by hand stays,
  // and so does any file the record names that no longer matches its digest.
  int32_t optifine_remove(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    if (game_dir.empty()) {
      error = "optifine.remove needs the game folder";
      return NEBULA_E_ARGUMENT;
    }
    std::string text;
    const std::string record_path = optifine_record_path(game_dir);
    if (!read_text(record_path, text)) {
      out = "{\"removed\":false,\"verified\":false,\"reason\":\"this launcher installed no OptiFine\"}";
      return NEBULA_OK;
    }
    const auto document = nebula::parse_json(text, nullptr);
    bool removed = false;
    bool verified = false;
    if (document && document->is_object()) {
      std::string jar;
      if (optifine_jar_path(game_dir, *document, jar)) {
        verified = true;
        std::error_code filesystem_error;
        removed = std::filesystem::remove(nebula::fs_path(jar), filesystem_error) &&
                  !filesystem_error;
      }
    }
    std::string answer;
    std::string remove_error;
    bridge("Nebula.Storage", "remove", "{\"path\":" + nebula::json_quote(record_path) + "}", answer,
           remove_error);
    out = std::string("{\"removed\":") + (removed ? "true" : "false") +
          ",\"verified\":" + (verified ? "true" : "false") + "}";
    return NEBULA_OK;
  }

  // The one folder a removal is allowed to delete: the version the launcher
  // prepared. Worlds, mods, resource packs, screenshots and the client's own
  // settings live beside it and are never a target.
  int32_t profile_remove(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    if (game_dir.empty()) {
      error = "profile.remove needs the game folder";
      return NEBULA_E_ARGUMENT;
    }
    const std::string versions = nebula::path_join(game_dir, "versions");
    const std::string folder = nebula::path_join(versions, kForgeProfile);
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
    // The classifier a native library names is a classifier, not a file name:
    // 1.8.9's Twitch entry writes `natives-windows-${arch}`, and the file Mojang
    // publishes for it is `natives-windows-64`. A placeholder this launcher
    // cannot fill is refused rather than requested literally.
    std::string twitch_classifier = "natives-windows-${arch}";
    std::string plain_classifier = "natives-windows";
    std::string unknown_classifier = "natives-windows-${os}";
    note(expand_classifier(twitch_classifier) && twitch_classifier == "natives-windows-64" &&
             expand_classifier(plain_classifier) && plain_classifier == "natives-windows" &&
             !expand_classifier(unknown_classifier),
         "natives-classifier");
    // A library entry is one of three shapes, and only one of them is a class
    // path file. `net.java.jinput:jinput-platform:2.0.5` — the entry that stopped
    // an installation on `…/jinput-platform-2.0.5.jar 404` — is the second: the
    // per-platform jar is the whole artifact, and its own coordinate is not
    // published by any repository.
    const auto artifact_library = nebula::parse_json(
        "{\"name\":\"com.mojang:netty:1.6\",\"downloads\":{\"artifact\":{"
        "\"path\":\"com/mojang/netty/1.6/netty-1.6.jar\",\"sha1\":\"abcd\",\"size\":1}}}",
        nullptr);
    const auto natives_only_library = nebula::parse_json(
        "{\"name\":\"net.java.jinput:jinput-platform:2.0.5\","
        "\"natives\":{\"windows\":\"natives-windows\"}}",
        nullptr);
    const auto coordinate_library =
        nebula::parse_json("{\"name\":\"net.java.jinput:jinput:2.0.5\"}", nullptr);
    note(artifact_library && library_kind(*artifact_library) == LibraryKind::Artifact &&
             natives_only_library && library_kind(*natives_only_library) == LibraryKind::Natives &&
             coordinate_library && library_kind(*coordinate_library) == LibraryKind::Coordinate,
         "library-shapes");
    // The addresses, in order: the profile's own first, the official Forge
    // repository next, and Maven Central last and only when the profile states a
    // digest — which is what keeps a mirror from quietly substituting a build.
    const std::string jinput_relative =
        "net/java/jinput/jinput-platform/2.0.5/jinput-platform-2.0.5.jar";
    const auto plain_sources = library_sources(*natives_only_library, jinput_relative, "");
    const auto digest_sources =
        library_sources(*natives_only_library, jinput_relative, std::string(40, 'a'));
    note(plain_sources.size() == 2 &&
             plain_sources[0] == std::string(kLibrariesBase) + jinput_relative &&
             plain_sources[1] == std::string(kForgeMavenBase) + "/" + jinput_relative,
         "library-sources");
    note(digest_sources.size() == 3 &&
             digest_sources.back() == std::string(kMavenCentralBase) + jinput_relative,
         "library-sources-digest");
    // A coordinate is parsed, not glued: the path of a Forge library has one
    // `net/`, and the classifier-less Forge entry resolves to the universal jar
    // — the only file published at that coordinate. The doubled segment a log
    // showed once is what the path vector now rules out.
    MavenName forge_name;
    std::string maven_error;
    note(parse_maven("net.minecraftforge:forge:1.8.9-11.15.1.2318-1.8.9", forge_name, maven_error) &&
             maven_path(forge_name) ==
                 "net/minecraftforge/forge/1.8.9-11.15.1.2318-1.8.9/"
                 "forge-1.8.9-11.15.1.2318-1.8.9.jar" &&
             maven_path(forge_name).find("net/net/") == std::string::npos,
         "maven-path");
    note(maven_path(forge_universal(forge_name)) ==
                 "net/minecraftforge/forge/1.8.9-11.15.1.2318-1.8.9/"
                 "forge-1.8.9-11.15.1.2318-1.8.9-universal.jar",
         "forge-universal");
    MavenName universal_named;
    note(parse_maven("net.minecraftforge:forge:1.8.9-11.15.1.2318-1.8.9:universal", universal_named,
                     maven_error) &&
             maven_path(forge_universal(universal_named)) == maven_path(universal_named),
         "forge-universal-named");
    MavenName other_group;
    note(parse_maven("net.minecraft:launchwrapper:1.12", other_group, maven_error) &&
             maven_path(forge_universal(other_group)) ==
                 "net/minecraft/launchwrapper/1.12/launchwrapper-1.12.jar",
         "forge-universal-other");
    // A base and a path join with one slash, and the result is checked against
    // the path the coordinate gives — that is what makes a wrong address a
    // refused check instead of a 404 at the end of an installation.
    const std::string joined = repository_url("https://libraries.minecraft.net/", jinput_relative);
    const std::string doubled =
        repository_url("https://libraries.minecraft.net/net/", jinput_relative);
    note(joined == std::string(kLibrariesBase) + jinput_relative &&
             address_names(joined, jinput_relative) &&
             !address_names(doubled, jinput_relative) && doubled.find("net/net/") != std::string::npos,
         "repository-url");
    note(secure_url("http://files.minecraftforge.net/maven/x.jar") ==
                 "https://files.minecraftforge.net/maven/x.jar" &&
             secure_url("https://maven.minecraftforge.net/x.jar") ==
                 "https://maven.minecraftforge.net/x.jar" &&
             secure_url("http://unknown.example/x.jar") == "http://unknown.example/x.jar",
         "secure-url");
    // An address the metadata names for the file itself is used alone; a
    // repository it names on the entry is used (with the official successor of
    // the old Forge host), and nothing else.
    const auto declared = nebula::parse_json(
        "{\"name\":\"org.lwjgl.lwjgl:lzma:0.0.1\",\"url\":\"http://files.minecraftforge.net/maven/\"}",
        nullptr);
    const auto artifact_named = nebula::parse_json(
        "{\"name\":\"com.mojang:netty:1.8.8\",\"downloads\":{\"artifact\":{"
        "\"path\":\"com/mojang/netty/1.8.8/netty-1.8.8.jar\","
        "\"url\":\"https://libraries.minecraft.net/com/mojang/netty/1.8.8/netty-1.8.8.jar\"}}}",
        nullptr);
    const char* lzma = "org/lwjgl/lwjgl/lzma/0.0.1/lzma-0.0.1.jar";
    if (declared && artifact_named) {
      const auto declared_sources = library_sources(*declared, lzma, "");
      const auto artifact_sources = library_sources(*artifact_named,
                                                    "com/mojang/netty/1.8.8/netty-1.8.8.jar", "");
      note(declared_sources.size() == 2 &&
               declared_sources[0] == std::string("https://files.minecraftforge.net/maven/") + lzma &&
               declared_sources[1] == std::string(kForgeMavenBase) + "/" + lzma,
           "library-declared-url");
      note(artifact_sources.size() == 1 &&
               artifact_sources[0] == "https://libraries.minecraft.net/com/mojang/netty/1.8.8/"
                                       "netty-1.8.8.jar",
           "library-artifact-url");
    } else {
      note(false, "library-declared-url");
    }
    // A profile's own filter: `clientreq:false` is a server-only library.
    const auto server_only =
        nebula::parse_json("{\"name\":\"com.example:serveronly:1.0\",\"clientreq\":false}", nullptr);
    note(server_only && !allowed_on_windows(*server_only), "library-clientreq");
    // The plan of a 1.8.9 + Forge installation: the game jar, each library, each
    // native jar with `${arch}` resolved, the index and every asset object — and
    // no entry whose address is not the file it names.
    std::string profile_parse_error;
    const auto plan_profile = nebula::parse_json(
        "{\"downloads\":{\"client\":{\"url\":\"https://launcher.mojang.com/v1/objects/abc/client.jar\","
        "\"sha1\":\"3870888a6c3d349d3771a3e9d16c9bf5e076b908\",\"size\":8461484}},"
        "\"assetIndex\":{\"id\":\"1.8\",\"sha1\":\"f6ad102bcaa53b1a58358f16e376d548d44933ec\","
        "\"url\":\"https://launchermeta.mojang.com/v1/packages/abc/1.8.json\"},"
        "\"libraries\":["
        "{\"name\":\"net.minecraftforge:forge:1.8.9-11.15.1.2318-1.8.9\","
        "\"url\":\"http://files.minecraftforge.net/maven/\"},"
        "{\"name\":\"net.java.jinput:jinput-platform:2.0.5\","
        "\"natives\":{\"windows\":\"natives-windows\"}},"
        "{\"name\":\"tv.twitch:twitch-platform:6.5\","
        "\"natives\":{\"windows\":\"natives-windows-${arch}\"}},"
        "{\"name\":\"com.mojang:netty:1.8.8\",\"downloads\":{\"artifact\":{"
        "\"path\":\"com/mojang/netty/1.8.8/netty-1.8.8.jar\","
        "\"sha1\":\"0a796914d1c8a55b4da9f4a8856dd9623375d8bb\",\"size\":15966,"
        "\"url\":\"https://libraries.minecraft.net/com/mojang/netty/1.8.8/netty-1.8.8.jar\"}}},"
        "{\"name\":\"com.example:serveronly:1.0\",\"clientreq\":false}"
        "]}",
        &profile_parse_error);
    const auto plan_objects = nebula::parse_json(
        "{\"objects\":{\"icons/icon_16x16.png\":{\"hash\":\"abcdef0123456789\",\"size\":10}}}",
        nullptr);
    std::vector<PlannedFile> plan;
    std::string plan_error;
    note(plan_profile.has_value(), "plan-profile-parsed");
    note(plan_objects.has_value(), "plan-objects-parsed");
    if (!plan_profile || !plan_objects) {
      // A fixture this launcher cannot parse is a defect in the test, and the
      // parser's own sentence is what says which one.
      error = "the dependency plan fixture is not valid JSON: " + profile_parse_error;
      return NEBULA_E_INTEGRITY;
    }
    {
      const bool planned =
          build_plan(*plan_profile, plan_objects->get("objects"), plan, plan_error);
      bool forge_universal_entry = false;
      bool twitch_native = false;
      bool every_address_names_its_file = true;
      for (const PlannedFile& file : plan) {
        if (file.what == "net.minecraftforge:forge:1.8.9-11.15.1.2318-1.8.9" &&
            nebula::ends_with(file.relative, "-universal.jar")) {
          forge_universal_entry = true;
        }
        if (nebula::ends_with(file.relative, "twitch-platform-6.5-natives-windows-64.jar")) {
          twitch_native = true;
        }
        for (const std::string& url : file.sources) {
          if (file.check_path && !address_names(url, file.relative)) {
            every_address_names_its_file = false;
          }
        }
      }
      note(planned, "plan-built");
      note(plan.size() == 7, "plan-size");
      note(forge_universal_entry, "plan-forge-universal");
      note(twitch_native, "plan-native-arch");
      note(every_address_names_its_file, "plan-addresses");
      note(plan_error.empty(), "plan-error");
    }
    // Which failures are asked again: a busy or broken server and a connection
    // that did not finish; never a 404, never a 403, and never bytes that do not
    // match their digest.
    note(retryable_failure("the host answered 503") &&
             retryable_failure("the host answered 429") &&
             retryable_failure("the host cannot be reached") &&
             retryable_failure("the request failed (error 12002)") &&
             !retryable_failure("the host answered 404") &&
             !retryable_failure("the host answered 403") &&
             !retryable_failure("a file does not match the checksum its source published: x"),
         "retryable-failure");
    // A published SHA-1 is a 40 character token; anything else is not one, and a
    // SHA-256 is never read as one.
    note(first_sha1("ec0293ff0776b8831f2ed90511bab76e635dda0c") ==
                 "ec0293ff0776b8831f2ed90511bab76e635dda0c" &&
             first_sha1("ec0293ff0776b8831f2ed90511bab76e635dda0c  forge-installer.jar\n") ==
                 "ec0293ff0776b8831f2ed90511bab76e635dda0c" &&
             first_sha1("EC0293FF0776B8831F2ED90511BAB76E635DDA0C") ==
                 "ec0293ff0776b8831f2ed90511bab76e635dda0c" &&
             first_sha1(std::string(64, 'a')).empty() && first_sha1("").empty() &&
             first_sha1("not a checksum").empty(),
         "published-sha1");
    note(refusal, "refusal");
    note(eight, "java8");
    note(newer, "java17");
    note(unreadable, "java-unreadable");
    note(arguments, "arguments");
    note(jvm, "jvm");
    note(merged_profile, "profile");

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

    // The OptiFine name is read the way the official file names its build, and
    // a file for another game is refused rather than installed.
    std::string optifine_minecraft;
    std::string optifine_build;
    const bool optifine_name =
        parse_optifine_name("OptiFine_1.8.9_HD_U_M5.jar", optifine_minecraft, optifine_build) &&
        optifine_minecraft == "1.8.9" && optifine_build == "M5";
    std::string preview_minecraft;
    std::string preview_build;
    const bool optifine_preview =
        parse_optifine_name("OptiFine_1.8.9_HD_U_M5_preview.jar", preview_minecraft,
                            preview_build) &&
        preview_minecraft == "1.8.9" && preview_build == "M5";
    std::string other_minecraft;
    std::string other_build;
    const bool optifine_other =
        parse_optifine_name("OptiFine_1.12.2_HD_U_G5.jar", other_minecraft, other_build) &&
        other_minecraft == "1.12.2";
    std::string not_minecraft;
    std::string not_build;
    const bool optifine_refusal =
        !parse_optifine_name("OptiFine_1.8.9.jar", not_minecraft, not_build) &&
        !parse_optifine_name("some-mod.jar", not_minecraft, not_build);
    note(optifine_name, "optifine-name");
    note(optifine_preview, "optifine-preview");
    note(optifine_other, "optifine-other");
    note(optifine_refusal, "optifine-refusal");

    // The official downloads page, in the shape the site serves it: one row per
    // release with its `adloadx?f=` link and the Forge build it names, and the
    // previews listed above the release. A preview is not a release — its file
    // starts with `preview_`, which the name parser refuses — so it is never
    // offered as the version to install.
    const std::string downloads_page =
        "<h2>Minecraft 1.8.9</h2>"
        "<a href=\"http://optifine.net/adloadx?f=preview_OptiFine_1.8.9_HD_U_M6_pre2.jar\">"
        "Mirror</a> <a href=\"https://optifine.net/changelog?f=preview_OptiFine_1.8.9_HD_U_M6_pre2."
        "jar\">Changelog</a></td><td>Forge #1902</td></tr>"
        "<a href=\"http://optifine.net/adloadx?f=preview_OptiFine_1.8.9_HD_U_M6_pre1.jar\">"
        "Mirror</a> <a href=\"https://optifine.net/changelog?f=preview_OptiFine_1.8.9_HD_U_M6_pre1."
        "jar\">Changelog</a></td><td>Forge #1902</td></tr>"
        "<a href=\"http://optifine.net/adloadx?f=OptiFine_1.8.9_HD_U_M5.jar\">Mirror</a> "
        "<a href=\"https://optifine.net/changelog?f=OptiFine_1.8.9_HD_U_M5.jar\">Changelog</a>"
        "</td><td>Forge #1902</td></tr>"
        "<a href=\"http://optifine.net/adloadx?f=OptiFine_1.8.9_HD_U_L5.jar\">Mirror</a> "
        "<a href=\"https://optifine.net/changelog?f=OptiFine_1.8.9_HD_U_L5.jar\">Changelog</a>"
        "</td><td>Forge #1902</td></tr>"
        "<h2>Minecraft 1.8.8</h2>"
        "<a href=\"http://optifine.net/adloadx?f=OptiFine_1.8.8_HD_U_I7.jar\">Mirror</a>"
        "</td><td>Forge #1655</td></tr>";
    const std::vector<OptiFineBuild> optifine_page = optifine_builds(downloads_page);
    note(optifine_page.size() == 3, "optifine-builds");
    OptiFineBuild optifine_pick;
    std::string optifine_reason;
    note(optifine_choose(optifine_page, "1.8.9", kForgeBuildNumber, optifine_pick,
                         optifine_reason) &&
             optifine_pick.file == "OptiFine_1.8.9_HD_U_M5.jar" && optifine_pick.build == "M5" &&
             optifine_pick.forge == 1902,
         "optifine-select");
    // The newest release is M5 even though the page lists a newer *preview* above
    // it, and M5 is newer than L5 by OptiFine's own ordering.
    note(optifine_build_newer("M5", "L5") && optifine_build_newer("M6", "M5") &&
             !optifine_build_newer("L5", "M5") && !optifine_build_newer("M5", "M5"),
         "optifine-order");
    // A release that names a Forge newer than the one installed here cannot be
    // assumed to run, so nothing is selected and the reason says why.
    OptiFineBuild optifine_old;
    std::string optifine_old_reason;
    note(!optifine_choose(optifine_page, "1.8.9", 1500, optifine_old, optifine_old_reason) &&
             optifine_old_reason.find("newer Forge") != std::string::npos,
         "optifine-forge");
    // A build the page names for vanilla — "Forge N/A" — is not a candidate for an
    // installation that runs Forge.
    const std::string vanilla_page =
        "<h2>Minecraft 1.8.9</h2>"
        "<a href=\"http://optifine.net/adloadx?f=OptiFine_1.8.9_HD_U_M5.jar\">Mirror</a>"
        "</td><td>Forge N/A</td></tr>";
    OptiFineBuild optifine_vanilla;
    std::string optifine_vanilla_reason;
    note(!optifine_choose(optifine_builds(vanilla_page), "1.8.9", kForgeBuildNumber,
                          optifine_vanilla, optifine_vanilla_reason) &&
             optifine_vanilla_reason.find("runs with Forge") != std::string::npos,
         "optifine-vanilla");
    // A Minecraft version the page does not list at all.
    OptiFineBuild optifine_none;
    std::string optifine_none_reason;
    note(!optifine_choose(optifine_page, "1.7.10", kForgeBuildNumber, optifine_none,
                          optifine_none_reason) &&
             optifine_none_reason.find("no build for Minecraft 1.7.10") != std::string::npos,
         "optifine-missing");
    // The ad page of one file, and the link the site generates for it.
    const std::string adload_page =
        "<a href=\"https://optifine.net/downloadx?f=OptiFine_1.8.9_HD_U_M5.jar&x="
        "326883effaf7ef50544e6cb16619a738\">Download</a>";
    std::string optifine_link;
    note(optifine_download_link(adload_page, "OptiFine_1.8.9_HD_U_M5.jar", optifine_link) &&
             optifine_link ==
                 "https://optifine.net/downloadx?f=OptiFine_1.8.9_HD_U_M5.jar&x="
                 "326883effaf7ef50544e6cb16619a738",
         "optifine-link");
    note(!optifine_download_link(adload_page, "OptiFine_1.8.9_HD_U_M4.jar", optifine_link) &&
             !optifine_download_link("<p>no link here</p>", "OptiFine_1.8.9_HD_U_M5.jar",
                                     optifine_link),
         "optifine-no-link");

    // An installation that verifies is what `optifine.ensure` answers from
    // without a request: the record has to name a jar that is on disk, of the
    // recorded size and digest, and that record has to be for this game — which
    // is why a launch with OptiFine works offline and the file is fetched once.
    std::error_code optifine_ignored;
    const std::string optifine_root =
        nebula::path_join(nebula::utf8_path(std::filesystem::temp_directory_path()),
                          "nebula-optifine-selftest");
    std::filesystem::remove_all(nebula::fs_path(optifine_root), optifine_ignored);
    std::filesystem::create_directories(
        nebula::fs_path(nebula::path_join(optifine_root, "mods")), optifine_ignored);
    const std::string optifine_mod =
        nebula::path_join(nebula::path_join(optifine_root, "mods"), "OptiFine_1.8.9_HD_U_M5.jar");
    {
      std::ofstream stream(nebula::fs_path(optifine_mod), std::ios::binary | std::ios::trunc);
      stream << "optifine jar";
    }
    const std::string optifine_mod_digest =
        nebula::file_digest(optifine_mod, nebula::DigestKind::Sha256);
    const std::string optifine_record_text =
        "{\"minecraftVersion\":\"1.8.9\",\"version\":\"M5\","
        "\"file\":\"OptiFine_1.8.9_HD_U_M5.jar\",\"sha256\":" +
        nebula::json_quote(optifine_mod_digest) + ",\"size\":12}";
    JsonValue optifine_state;
    note(optifine_record_verified(optifine_root, optifine_record_text, optifine_state) &&
             optifine_reusable(optifine_state) &&
             optifine_state.string_or("version") == "M5",
         "optifine-installed");
    // A record whose digest is not the file's is not an installation: the launch
    // installs the file again rather than running a jar nobody verified.
    const std::string optifine_tampered =
        "{\"minecraftVersion\":\"1.8.9\",\"version\":\"M5\","
        "\"file\":\"OptiFine_1.8.9_HD_U_M5.jar\",\"sha256\":" +
        nebula::json_quote(std::string(64, '0')) + ",\"size\":12}";
    JsonValue optifine_bad;
    note(!optifine_record_verified(optifine_root, optifine_tampered, optifine_bad),
         "optifine-record-mismatch");
    // The same file with a record for another game is not reused: 1.8.9 is the
    // only version this launcher runs.
    const std::string optifine_other_record =
        "{\"minecraftVersion\":\"1.12.2\",\"version\":\"G5\","
        "\"file\":\"OptiFine_1.8.9_HD_U_M5.jar\",\"sha256\":" +
        nebula::json_quote(optifine_mod_digest) + ",\"size\":12}";
    JsonValue optifine_other_value;
    note(optifine_record_verified(optifine_root, optifine_other_record, optifine_other_value) &&
             !optifine_reusable(optifine_other_value),
         "optifine-other-game");
    std::filesystem::remove_all(nebula::fs_path(optifine_root), optifine_ignored);

    // A 32-bit Java 8 cannot take the heap this launcher starts the game with.
    const bool java64 =
        java_is_64bit("java version \"1.8.0_391\"\nJava HotSpot(TM) 64-Bit Server VM") &&
        !java_is_64bit("java version \"1.8.0_391\"\nJava HotSpot(TM) Client VM");
    note(java64, "java-64bit");

    // The client package's own manifest: a clean installation, a changed file, a
    // missing file, a Nebula jar the manifest does not name, a manifest that is
    // not JSON and one that names a path outside the game folder. Every case is
    // one the window shows a sentence for.
    const std::string temp_root = nebula::utf8_path(std::filesystem::temp_directory_path());
    const std::string root = nebula::path_join(temp_root, "nebula-minecraft-files-selftest");
    std::error_code ignored;
    std::filesystem::remove_all(nebula::fs_path(root), ignored);
    std::filesystem::create_directories(nebula::fs_path(nebula::path_join(root, "mods")), ignored);
    std::filesystem::create_directories(nebula::fs_path(nebula::path_join(root, ".nebula")),
                                        ignored);
    const std::string jar_path =
        nebula::path_join(root, "mods/NebulaClient-1.0.0.jar");
    auto write_file = [](const std::string& path, const std::string& text) {
      std::ofstream output(nebula::fs_path(path), std::ios::binary | std::ios::trunc);
      output << text;
    };
    // The preflight writes one file, removes it, and reports a folder it cannot
    // write before a byte is downloaded. A path whose parent is a regular file
    // cannot become a folder on any platform, which is the refusal.
    const std::string probe_root = nebula::path_join(temp_root, "nebula-probe-selftest");
    std::filesystem::remove_all(nebula::fs_path(probe_root), ignored);
    const std::string probe_folder = nebula::path_join(probe_root, "game");
    std::string probe_error;
    const bool writable = folder_is_writable(probe_folder, probe_error);
    const bool probe_removed = !std::filesystem::exists(
        nebula::fs_path(nebula::path_join(probe_folder, ".nebula-write-probe")));
    write_file(nebula::path_join(probe_root, "not-a-folder"), "x");
    std::string refusal_error;
    const bool refused =
        !folder_is_writable(nebula::path_join(nebula::path_join(probe_root, "not-a-folder"), "game"),
                            refusal_error) &&
        !refusal_error.empty();
    note(writable && probe_removed && refused, "preflight-write-probe");
    // The room an installation needs: a fresh one needs the whole of it, a repair
    // one downloaded file, and a platform that reports nothing is not refused.
    const SpaceVerdict fresh_space = space_verdict(100, false);
    const SpaceVerdict repair_space = space_verdict(100, true);
    const SpaceVerdict unknown_space = space_verdict(0, false);
    note(!fresh_space.ok && fresh_space.required == kRequiredFreeBytes && !repair_space.ok &&
             repair_space.required == kRepairFreeBytes && unknown_space.ok &&
             fresh_space.message.find("free space") != std::string::npos,
         "preflight-space");
    // Readiness: the game jar, every class path entry, the asset index and one
    // native library. Each missing piece is its own sentence.
    const std::string ready_root = nebula::path_join(temp_root, "nebula-ready-selftest");
    std::filesystem::remove_all(nebula::fs_path(ready_root), ignored);
    const std::string ready_natives = nebula::path_join(ready_root, "natives");
    std::filesystem::create_directories(nebula::fs_path(ready_natives), ignored);
    const std::string ready_jar = nebula::path_join(ready_root, "versions/1.8.9/1.8.9.jar");
    std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(ready_jar)), ignored);
    write_file(ready_jar, "the game");
    const std::string ready_library = nebula::path_join(ready_root, "libraries/netty.jar");
    std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(ready_library)),
                                        ignored);
    write_file(ready_library, "a library");
    const std::string ready_index = nebula::path_join(ready_root, "assets/indexes/1.8.json");
    std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(ready_index)), ignored);
    write_file(ready_index, "{}");
    write_file(nebula::path_join(ready_natives, "lwjgl64.dll"), "a native");
    const std::vector<std::string> ready_classpath{ready_library, ready_jar};
    note(readiness_problem(ready_classpath, ready_jar, ready_natives, ready_index).empty(),
         "readiness-ready");
    note(readiness_problem(ready_classpath, ready_jar, ready_natives,
                           nebula::path_join(ready_root, "assets/indexes/absent.json"))
                 .find("asset index") != std::string::npos,
         "readiness-asset-index");
    note(readiness_problem(ready_classpath, nebula::path_join(ready_root, "versions/absent.jar"),
                           ready_natives, ready_index)
                 .find("client jar") != std::string::npos,
         "readiness-game-jar");
    note(readiness_problem(ready_classpath, ready_jar, ready_natives, ready_index)
                 .find("class path") == std::string::npos,
         "readiness-classpath");
    write_file(nebula::path_join(ready_natives, "lwjgl64.dll"), "");
    write_file(nebula::path_join(ready_natives, "readme.txt"), "no native here");
    note(readiness_problem(ready_classpath, ready_jar, ready_natives, ready_index)
                 .find(".dll") != std::string::npos,
         "readiness-natives");
    std::filesystem::remove_all(nebula::fs_path(ready_root), ignored);
    std::filesystem::remove_all(nebula::fs_path(probe_root), ignored);
    write_file(jar_path, "client jar");
    const std::string jar_digest = nebula::file_digest(jar_path, nebula::DigestKind::Sha256);
    const std::string entry = "{\"path\":\"mods/NebulaClient-1.0.0.jar\",\"size\":10,\"sha256\":" +
                              nebula::json_quote(jar_digest) + "}";
    write_file(files_manifest_path(root), "{\"schema\":1,\"client\":\"1.0.0\",\"files\":[" + entry + "]}");

    FilesReport clean;
    std::string files_error;
    const bool files_clean = check_files(root, clean, files_error) == NEBULA_OK &&
                             clean.status == "ok" && clean.checked == 1;
    write_file(jar_path, "other bytes");
    FilesReport changed;
    const bool files_changed = check_files(root, changed, files_error) == NEBULA_OK &&
                               changed.status == "mismatch" && changed.mismatched == 1;
    std::filesystem::remove(nebula::fs_path(jar_path), ignored);
    FilesReport absent;
    const bool files_missing = check_files(root, absent, files_error) == NEBULA_OK &&
                               absent.status == "mismatch" && absent.missing == 1;
    write_file(jar_path, "client jar");
    write_file(nebula::path_join(root, "mods/NebulaClient-0.9.0.jar"), "old");
    FilesReport surplus;
    const bool files_extra = check_files(root, surplus, files_error) == NEBULA_OK &&
                             surplus.status == "mismatch" && surplus.extra == 1;
    write_file(files_manifest_path(root), "not json");
    FilesReport broken;
    const bool files_broken = check_files(root, broken, files_error) == NEBULA_OK &&
                              broken.status == "mismatch";
    write_file(files_manifest_path(root),
               "{\"files\":[{\"path\":\"../escape.dll\",\"size\":1,\"sha256\":" +
                   nebula::json_quote(jar_digest) + "}]}");
    FilesReport escaping;
    const bool files_escape = check_files(root, escaping, files_error) == NEBULA_OK &&
                              escaping.status == "mismatch" && escaping.mismatched == 1;
    // The client update removes the previous jar, and only that one: a file
    // that merely lives in mods/ is the player's.
    const auto stale = stale_client_jars(nebula::path_join(root, "mods"),
                                          "NebulaClient-1.0.0.jar");
    const bool stale_ok =
        stale.size() == 1 && nebula::ends_with(stale[0], "NebulaClient-0.9.0.jar");
    // A removal trusts a record only when the jar still matches it: a record
    // that names a file whose digest changed is not an installation to delete.
    const std::string optifine_jar =
        nebula::path_join(nebula::path_join(root, "mods"), "OptiFine_1.8.9_HD_U_M5.jar");
    write_file(optifine_jar, "optifine jar");
    const std::string optifine_digest =
        nebula::file_digest(optifine_jar, nebula::DigestKind::Sha256);
    const auto optifine_record = nebula::parse_json(
        "{\"file\":\"OptiFine_1.8.9_HD_U_M5.jar\",\"sha256\":" +
            nebula::json_quote(optifine_digest) + ",\"size\":12}",
        nullptr);
    std::string verified_jar;
    const bool optifine_verified =
        optifine_record && optifine_jar_path(root, *optifine_record, verified_jar) &&
        verified_jar == optifine_jar;
    write_file(optifine_jar, "changed bytes");
    std::string rejected_jar;
    const bool optifine_rejected =
        optifine_record && !optifine_jar_path(root, *optifine_record, rejected_jar);
    std::filesystem::remove_all(nebula::fs_path(root), ignored);
    note(files_clean, "files-clean");
    note(files_changed, "files-changed");
    note(files_missing, "files-missing");
    note(files_extra, "files-extra");
    note(files_broken, "files-broken");
    note(files_escape, "files-escape");
    note(stale_ok, "client-stale");

    // A jar package is the mod itself: entry point, metadata, no Minecraft
    // classes. A package that carries `nebula-files.json` or a `mods/` entry is
    // the older shape and is not a jar, whatever the manifest calls it; a jar
    // without the entry point is not this client.
    const auto jar_entries = nebula::parse_json(
        "[{\"name\":\"com/nebula/client/Nebula.class\"},{\"name\":\"mcmod.info\"},"
        "{\"name\":\"com/nebula/client/core/Brand.class\"}]",
        nullptr);
    const auto package_entries = nebula::parse_json(
        "[{\"name\":\"nebula-files.json\"},{\"name\":\"mods/NebulaClient-1.0.0.jar\"}]",
        nullptr);
    const auto game_entries = nebula::parse_json(
        "[{\"name\":\"com/nebula/client/Nebula.class\"},{\"name\":\"mcmod.info\"},"
        "{\"name\":\"net/minecraft/client/Minecraft.class\"}]",
        nullptr);
    const auto stub_entries = nebula::parse_json("[{\"name\":\"mcmod.info\"}]", nullptr);
    std::string shape_reason;
    note(jar_entries && client_jar_shape(*jar_entries, shape_reason), "client-jar-shape");
    note(package_entries && !client_jar_shape(*package_entries, shape_reason) &&
             shape_reason.find("client package") != std::string::npos,
         "client-jar-refuses-package");
    note(game_entries && !client_jar_shape(*game_entries, shape_reason) &&
             shape_reason.find("Minecraft") != std::string::npos,
         "client-jar-refuses-game");
    note(stub_entries && !client_jar_shape(*stub_entries, shape_reason),
         "client-jar-refuses-stub");

    // The installed client is one file in the launcher's own folder, never a mod
    // in `mods/`: a reinstall of the same release downloads nothing (the file
    // on disk is the published jar), and a different byte, another size or no
    // file at all is not that file and is installed again.
    const std::string client_root =
        nebula::path_join(temp_root, "nebula-minecraft-client-selftest");
    std::filesystem::remove_all(nebula::fs_path(client_root), ignored);
    std::filesystem::create_directories(nebula::fs_path(nebula::path_join(client_root, "mods")),
                                        ignored);
    std::filesystem::create_directories(
        nebula::fs_path(nebula::path_join(client_root, ".nebula/client")), ignored);
    const std::string installed_jar = nebula::path_join(client_root, kClientJarPath);
    write_file(installed_jar, "the client jar");
    const std::string installed_digest =
        nebula::file_digest(installed_jar, nebula::DigestKind::Sha256);
    const bool client_reinstall =
        installed_jar_matches(installed_jar, installed_digest, 14) &&
        installed_jar_matches(installed_jar, installed_digest, 0) &&
        !installed_jar_matches(installed_jar, std::string(64, '0'), 14) &&
        !installed_jar_matches(installed_jar, installed_digest, 15) &&
        !installed_jar_matches(nebula::path_join(client_root, "absent.jar"), installed_digest, 14);
    note(client_reinstall, "client-reinstall");
    // An update from the first jar layout leaves `<version>.jar` in the
    // launcher's own folder; it is removed, and the file it installs is not.
    write_file(nebula::path_join(client_root, ".nebula/client/1.0.0.jar"), "older version");
    const auto older_client_jars =
        stale_client_jars_in(nebula::path_join(client_root, ".nebula/client"), kClientJarName);
    note(older_client_jars.size() == 1 &&
             nebula::ends_with(older_client_jars[0], "1.0.0.jar"),
         "client-stale-folder");

    // The launch command attaches the installed jar to the class path, after the
    // profile's own entries, and refuses a client that is empty, that is a mod
    // in `mods/` or that the class path already names — the game would load
    // that one twice, or start without a client at all.
    const std::string game_jar = nebula::path_join(client_root, "versions/1.8.9/1.8.9.jar");
    std::filesystem::create_directories(
        nebula::fs_path(nebula::path_join(client_root, "versions/1.8.9")), ignored);
    write_file(game_jar, "minecraft");
    write_file(nebula::path_join(client_root, "mods/NebulaClient-0.9.0.jar"), "older client");
    auto launch_document = [&client_root, &game_jar](const std::vector<std::string>& entries,
                                                    const std::string& client) {
      JsonValue classpath_entries;
      classpath_entries.kind = JsonValue::Kind::Array;
      classpath_entries.array.push_back(string_value(game_jar));
      for (const std::string& entry : entries) {
        classpath_entries.array.push_back(string_value(entry));
      }
      JsonValue document;
      document.kind = JsonValue::Kind::Object;
      document.object.emplace_back("java", string_value("java"));
      document.object.emplace_back("gameDir", string_value(client_root));
      document.object.emplace_back("assetsDir",
                                   string_value(nebula::path_join(client_root, "assets")));
      document.object.emplace_back("classpath", std::move(classpath_entries));
      if (!client.empty()) document.object.emplace_back("clientJar", string_value(client));
      return document;
    };
    std::string launched;
    std::string launch_error;
    const bool launch_attached =
        launch_command(launch_document({}, installed_jar), launched, launch_error) == NEBULA_OK;
    // The one `-cp` value carries the game's own jar first and the client jar
    // after it: launchwrapper starts from the first entry, and Forge then finds
    // the mod on the last one. Searching the JSON text for a quoted path would
    // find neither, because the class path is one argument, not one per jar.
    const auto launched_document = nebula::parse_json(launched, nullptr);
    const JsonValue* argv = launched_document && launched_document->is_object()
                                ? launched_document->get("argv")
                                : nullptr;
    std::string launch_classpath;
    if (argv != nullptr && argv->is_array()) {
      for (size_t i = 0; i + 1 < argv->array.size(); ++i) {
        if (argv->array[i].is_string() && argv->array[i].text == "-cp" &&
            argv->array[i + 1].is_string()) {
          launch_classpath = argv->array[i + 1].text;
          break;
        }
      }
    }
    const size_t game_in_classpath = launch_classpath.find(game_jar);
    const size_t client_in_classpath = launch_classpath.find(installed_jar);
    note(launch_attached && !launch_classpath.empty() &&
             game_in_classpath != std::string::npos &&
             client_in_classpath != std::string::npos &&
             game_in_classpath < client_in_classpath &&
             nebula::ends_with(launch_classpath, installed_jar),
         "launch-client-jar");
    std::string refused_launch;
    const bool launch_refusals =
        launch_command(launch_document({}, nebula::path_join(client_root,
                                                            "mods/NebulaClient-0.9.0.jar")),
                       refused_launch, launch_error) == NEBULA_E_STATE &&
        launch_command(launch_document({installed_jar}, installed_jar), refused_launch,
                       launch_error) == NEBULA_E_STATE &&
        launch_command(launch_document({}, nebula::path_join(client_root, "absent.jar")),
                       refused_launch, launch_error) == NEBULA_E_STATE;
    note(launch_refusals, "launch-client-jar-refusal");
    // The format the signed manifest names decides which installer runs, and the
    // two shapes are never taken for the other: `jar` is the released
    // 1.8.9.jar downloaded and installed as it is, `zip` is the older package.
    // An empty format is a package, which is what a manifest written before the
    // field existed says, and any other value is refused rather than guessed.
    ClientShape shape = ClientShape::Package;
    note(client_shape_of("jar", shape) && shape == ClientShape::Jar, "client-format-jar");
    note(client_shape_of("zip", shape) && shape == ClientShape::Package, "client-format-zip");
    note(client_shape_of("", shape) && shape == ClientShape::Package &&
             !client_shape_of("tar", shape) && !client_shape_of("JAR.gz", shape),
         "client-format-refused");
    // The release contract is the package's own checksum manifest, so the shapes
    // this launcher installs are the shapes a release can have: the jar at the
    // launcher's path, and the jar at the older `mods/` path. Both are accepted
    // by the description the package carries, and neither is renamed here.
    const std::string contract_sha(64, 'a');
    auto contract_entries = [](const std::string& jar_path, int64_t bytes) {
      return nebula::parse_json(
          "[{\"name\":\"nebula-files.json\",\"bytes\":120,\"dir\":false}," "{\"name\":" +
              nebula::json_quote(jar_path) + ",\"bytes\":" + std::to_string(bytes) +
              ",\"dir\":false}]",
          nullptr);
    };
    auto contract_text = [&contract_sha](const std::string& jar_path, int64_t bytes) {
      return "{\"schema\":1,\"files\":[{\"path\":" + nebula::json_quote(jar_path) +
             ",\"size\":" + std::to_string(bytes) +
             ",\"sha256\":" + nebula::json_quote(contract_sha) + "}]}";
    };
    ClientPackagePlan client_plan;
    std::string contract_reason;
    {
      const auto entries = contract_entries(kClientJarPath, 4096);
      note(entries && client_package_contract(*entries, contract_text(kClientJarPath, 4096),
                                              client_plan, contract_reason) &&
               client_plan.jar == kClientJarPath && client_plan.files.size() == 1,
           "client-contract-package");
    }
    {
      // The published 1.0.0 package names the mod at `mods/NebulaClient-1.0.0.jar`.
      // The contract accepts the path the release uses; the install command is
      // what puts the jar at the launcher's own path afterwards.
      const std::string legacy = "mods/NebulaClient-1.0.0.jar";
      const auto entries = contract_entries(legacy, 2048);
      note(entries && client_package_contract(*entries, contract_text(legacy, 2048), client_plan,
                                              contract_reason) &&
               client_plan.jar == legacy && client_plan.files.size() == 1,
           "client-contract-legacy");
    }
    {
      // A file the package does not describe, and a description the package does
      // not carry: both are refused before anything is written.
      const auto extra = nebula::parse_json(
          "[{\"name\":\"nebula-files.json\",\"bytes\":120,\"dir\":false},"
          "{\"name\":\".nebula/client/1.8.9.jar\",\"bytes\":4096,\"dir\":false},"
          "{\"name\":\"saves/world/level.dat\",\"bytes\":10,\"dir\":false}]",
          nullptr);
      note(extra && !client_package_contract(*extra, contract_text(kClientJarPath, 4096),
                                             client_plan, contract_reason) &&
               contract_reason.find("saves/world/level.dat") != std::string::npos,
           "client-contract-refuses-extra");
      const auto empty =
          nebula::parse_json("[{\"name\":\"nebula-files.json\",\"bytes\":120}]", nullptr);
      note(empty && !client_package_contract(*empty, contract_text(kClientJarPath, 4096),
                                             client_plan, contract_reason) &&
               contract_reason.find("does not carry") != std::string::npos,
           "client-contract-refuses-missing");
    }
    {
      // Two jars, a path that leaves the folder it unpacks into, and a digest
      // that is not one: each is its own refusal.
      const auto two =
          nebula::parse_json("[{\"name\":\"nebula-files.json\",\"bytes\":1},"
                             "{\"name\":\"a.jar\",\"bytes\":1},{\"name\":\"b.jar\",\"bytes\":1}]",
                             nullptr);
      const std::string two_text =
          "{\"files\":[{\"path\":\"a.jar\",\"size\":1,\"sha256\":\"" + contract_sha +
          "\"},{\"path\":\"b.jar\",\"size\":1,\"sha256\":\"" + contract_sha + "\"}]}";
      note(two && !client_package_contract(*two, two_text, client_plan, contract_reason) &&
               contract_reason.find("two jars") != std::string::npos,
           "client-contract-refuses-two-jars");
      const auto escape = contract_entries("../client.jar", 1);
      note(escape && !client_package_contract(*escape, contract_text("../client.jar", 1),
                                              client_plan, contract_reason),
           "client-contract-refuses-escape");
      const auto digestless = contract_entries(kClientJarPath, 4096);
      note(digestless && !client_package_contract(
                              *digestless,
                              "{\"files\":[{\"path\":\".nebula/client/1.8.9.jar\",\"size\":4096}]}",
                              client_plan, contract_reason),
           "client-contract-refuses-no-digest");
      // A second described file is one this launcher would not install, so the
      // release is refused rather than installed in part.
      const auto second = nebula::parse_json(
          "[{\"name\":\"nebula-files.json\",\"bytes\":1},"
          "{\"name\":\".nebula/client/1.8.9.jar\",\"bytes\":4096},"
          "{\"name\":\".nebula/client/extra.json\",\"bytes\":2}]",
          nullptr);
      const std::string second_text =
          "{\"files\":[{\"path\":\".nebula/client/1.8.9.jar\",\"size\":4096,\"sha256\":\"" +
          contract_sha + "\"},{\"path\":\".nebula/client/extra.json\",\"size\":2,\"sha256\":\"" +
          contract_sha + "\"}]}";
      note(second && !client_package_contract(*second, second_text, client_plan, contract_reason) &&
               contract_reason.find("one jar") != std::string::npos,
           "client-contract-refuses-second-file");
    }
    {
      // The release the server lists, against the package: the same files pass;
      // a size the server states differently, or a file the package does not
      // carry, is a refusal — metadata and release have to agree before an
      // installation starts.
      const auto entries = contract_entries(kClientJarPath, 4096);
      contract_reason.clear();
      if (entries) {
        client_package_contract(*entries, contract_text(kClientJarPath, 4096), client_plan,
                                contract_reason);
      }
      const auto matching = nebula::parse_json(
          "[{\"path\":\"nebula-files.json\",\"size\":120},{\"path\":\".nebula/client/1.8.9.jar\","
          "\"size\":4096,\"sha256\":\"" +
              contract_sha + "\"}]",
          nullptr);
      note(matching && client_package_matches_server(client_plan, *matching, contract_reason),
           "client-contract-server-agrees");
      const auto other_size =
          nebula::parse_json("[{\"path\":\".nebula/client/1.8.9.jar\",\"size\":1}]", nullptr);
      note(other_size && !client_package_matches_server(client_plan, *other_size, contract_reason),
           "client-contract-server-size");
      const auto stranger =
          nebula::parse_json("[{\"path\":\"mods/x.jar\",\"size\":1}]", nullptr);
      note(stranger && !client_package_matches_server(client_plan, *stranger, contract_reason),
           "client-contract-server-stranger");
    }
    // The request the downloader is given is the published one: the address of
    // 1.8.9.jar, its size and its SHA-256 as the release measured them after
    // uploading the asset, and the file the launcher installs — never a path in
    // `mods/`, and never the older ZIP's address or digest.
    const std::string published_url =
        "https://installer.nebula.xyz.ci:39079/client/stable/1.8.9.jar";
    const std::string published_digest =
        "b7b72fae02f7a340f2ef77fa754c2640b790649f9d938c9401030ff9b385b4e0";
    const std::string jar_destination = nebula::path_join(client_root, kClientJarPath);
    const auto download_request = nebula::parse_json(
        client_download_request(published_url, jar_destination, published_digest, 180489), nullptr);
    note(download_request && download_request->string_or("url") == published_url &&
             download_request->string_or("dest") == jar_destination &&
             download_request->string_or("sha256") == published_digest &&
             download_request->integer_or("size", 0) == 180489 &&
             jar_destination.find("mods") == std::string::npos &&
             nebula::ends_with(jar_destination, ".nebula/client/1.8.9.jar"),
         "client-jar-download");
    std::filesystem::remove_all(nebula::fs_path(client_root), ignored);
    // A SHA-1 is 40 hex characters and a SHA-256 64. The preparation hashes
    // Mojang's metadata with SHA-1, and checking that against the SHA-256 length
    // is what reported "Nebula.Security answered without a digest".
    note(digest_is_valid_for("sha1", std::string(40, 'a')) &&
             !digest_is_valid_for("sha1", std::string(64, 'a')) &&
             digest_is_valid_for("sha256", std::string(64, 'a')) &&
             !digest_is_valid_for("sha256", std::string(40, 'a')),
         "digest-length");
    note(optifine_verified, "optifine-record");
    note(optifine_rejected, "optifine-record-mismatch");
    // The Adoptium archive's own name is the runtime folder: an install must
    // never reuse one fixed name, or an update would overwrite the runtime a
    // running game is using.
    note(nebula::file_name_stem("jdk8u412-b08-jre.zip") == "jdk8u412-b08-jre" &&
             nebula::file_name_stem("jdk8u412-b08-jre.tar.gz") == "jdk8u412-b08-jre.tar",
         "java-folder");
    if (!failed.empty()) {
      error = "failed: " + failed;
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"module\":\"Nebula.Minecraft\",\"abi\":" + std::to_string(NEBULA_ABI_VERSION) +
          ",\"maven\":true,\"java\":true,\"arguments\":true,\"jvm\":true,\"forge\":true"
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
