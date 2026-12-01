// Small, dependency-free helpers shared by Nebula.exe and every module.
//
// They are here rather than in a module because the bootstrap needs them
// before any module is loaded: version comparison for the module manifest,
// hex for digests, argument splitting for the game's command line, and the
// path checks that keep a downloaded archive inside the folder it targets.
#ifndef NEBULA_TEXT_HPP
#define NEBULA_TEXT_HPP

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nebula {

// ---------------------------------------------------------------------------
// Versions: MAJOR.MINOR.PATCH, with an optional leading "v" and an optional
// "-something" suffix that is ignored, exactly as the Go launcher compared the
// versions of its two manifests.
// ---------------------------------------------------------------------------
struct Version {
  int major = 0;
  int minor = 0;
  int patch = 0;
  std::string raw;
};

std::optional<Version> parse_version(std::string_view text);
int compare_versions(const Version& a, const Version& b);
// True when `candidate` is a later release than `current`; a missing current
// version means "nothing is installed", which any version satisfies.
bool is_newer(std::string_view candidate, std::string_view current);
// True when `candidate` satisfies the minimum `minimum`.
bool version_at_least(std::string_view candidate, std::string_view minimum);

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------
std::string trim(std::string_view text);
std::string lower(std::string_view text);
bool equal_fold(std::string_view a, std::string_view b);
bool starts_with(std::string_view text, std::string_view prefix);
bool ends_with(std::string_view text, std::string_view suffix);
std::vector<std::string> split_fields(std::string_view text, size_t limit = 32);
std::string hex_encode(const uint8_t* data, size_t size);
std::string hex_encode(std::string_view text);
bool hex_decode(std::string_view text, std::vector<uint8_t>& out);
bool is_hex_digest(std::string_view text, size_t expected_bytes = 32);
bool constant_time_equal(std::string_view a, std::string_view b);

// The characters the launcher strips from a URL before it uses one: spaces and
// invisible formatting runes. A zero-width character pasted into a repository
// variable is invisible everywhere it is displayed and turns every request into
// a 404.
std::string clean_url(std::string_view raw);

// ---------------------------------------------------------------------------
// Base64 (RFC 4648, padded)
// ---------------------------------------------------------------------------
// The vault hands its bytes over as text and the Skins API carries a PNG the
// same way, so both sides of a module boundary need this. Decoding accepts the
// standard and the URL-safe alphabets, and ignores padding and line breaks: a
// token or a digest that was written with either is the same bytes.
std::string base64_encode(std::string_view text);
bool base64_decode(std::string_view text, std::string& out);

// ---------------------------------------------------------------------------
// Paths
// ---------------------------------------------------------------------------
// Joins `relative` under `root` and refuses anything that would escape it:
// a "..", an absolute path, a drive letter, a UNC prefix or a NUL byte.
// Windows separators are normalised, so an archive written on Windows and
// unpacked on Linux behaves the same way.
std::optional<std::string> safe_join(std::string_view root, std::string_view relative);
// True when `path` resolves inside `root` (both absolute and normalised).
bool path_is_inside(std::string_view root, std::string_view path);
char path_separator();
std::string path_join(std::string_view a, std::string_view b);
std::string base_name(std::string_view path);
std::string parent_path(std::string_view path);
std::string file_name_stem(std::string_view path);

// The one conversion between the launcher's UTF-8 paths and the filesystem.
// On Windows the narrow form of a path is the machine's ANSI code page, which
// cannot represent every name a player has; every std::filesystem call goes
// through this, so a Cyrillic or Japanese folder name is opened correctly.
std::filesystem::path fs_path(std::string_view utf8);
// The UTF-8 text of a filesystem path, for the log, the settings and events.
std::string utf8_path(const std::filesystem::path& path);

// ---------------------------------------------------------------------------
// JSON: just enough to read a manifest, a version profile and a settings file.
// Writing JSON is the job of the module that owns the document; reading it is
// needed before Qt exists, so a small parser lives here.
// ---------------------------------------------------------------------------
struct JsonValue {
  enum class Kind { Null, Bool, Number, String, Array, Object };
  Kind kind = Kind::Null;
  bool boolean = false;
  double number = 0;
  std::string text;
  std::vector<JsonValue> array;
  std::vector<std::pair<std::string, JsonValue>> object;

  bool is_null() const { return kind == Kind::Null; }
  bool is_object() const { return kind == Kind::Object; }
  bool is_array() const { return kind == Kind::Array; }
  bool is_string() const { return kind == Kind::String; }
  bool is_number() const { return kind == Kind::Number; }
  bool is_bool() const { return kind == Kind::Bool; }

  const JsonValue* get(std::string_view key) const;
  std::string string_or(std::string_view key, std::string_view fallback = {}) const;
  double number_or(std::string_view key, double fallback = 0) const;
  bool bool_or(std::string_view key, bool fallback = false) const;
  int64_t integer_or(std::string_view key, int64_t fallback = 0) const;
};

std::optional<JsonValue> parse_json(std::string_view text, std::string* error = nullptr);
std::string json_escape(std::string_view text);
// A quoted JSON string, for building the documents the modules read back.
std::string json_quote(std::string_view text);
// A JSON value as compact text. It lives here rather than in one module because
// the launcher writes documents from both sides: a record from a module and a
// manifest from its tool, and both must produce what the other can read.
std::string json_write(const JsonValue& value);

}  // namespace nebula

#endif  // NEBULA_TEXT_HPP
