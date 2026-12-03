#include "text.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace nebula {
namespace {

bool is_space(unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

bool is_invisible(uint32_t rune) {
  switch (rune) {
    case 0x00AD: case 0x180E: case 0x200B: case 0x200C: case 0x200D: case 0x200E:
    case 0x200F: case 0x202A: case 0x202B: case 0x202C: case 0x202D: case 0x202E:
    case 0x2060: case 0x2061: case 0x2062: case 0x2063: case 0x2064: case 0xFEFF:
      return true;
    default:
      return rune < 0x20 || rune == 0x7F;
  }
}

// Decodes one UTF-8 sequence; returns the rune and advances `i`. A malformed
// sequence is returned as its own byte so nothing is silently dropped.
uint32_t next_rune(std::string_view text, size_t& i) {
  const auto byte = static_cast<unsigned char>(text[i]);
  if (byte < 0x80) {
    ++i;
    return byte;
  }
  int extra = 0;
  uint32_t rune = 0;
  if ((byte & 0xE0) == 0xC0) { extra = 1; rune = byte & 0x1F; }
  else if ((byte & 0xF0) == 0xE0) { extra = 2; rune = byte & 0x0F; }
  else if ((byte & 0xF8) == 0xF0) { extra = 3; rune = byte & 0x07; }
  else { ++i; return byte; }
  if (i + static_cast<size_t>(extra) >= text.size()) { ++i; return byte; }
  for (int k = 1; k <= extra; ++k) {
    const auto cont = static_cast<unsigned char>(text[i + k]);
    if ((cont & 0xC0) != 0x80) { ++i; return byte; }
    rune = (rune << 6) | (cont & 0x3F);
  }
  i += static_cast<size_t>(extra) + 1;
  return rune;
}

void append_rune(std::string& out, uint32_t rune) {
  if (rune < 0x80) {
    out += static_cast<char>(rune);
  } else if (rune < 0x800) {
    out += static_cast<char>(0xC0 | (rune >> 6));
    out += static_cast<char>(0x80 | (rune & 0x3F));
  } else if (rune < 0x10000) {
    out += static_cast<char>(0xE0 | (rune >> 12));
    out += static_cast<char>(0x80 | ((rune >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (rune & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (rune >> 18));
    out += static_cast<char>(0x80 | ((rune >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((rune >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (rune & 0x3F));
  }
}

int hex_value(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

}  // namespace

// ---------------------------------------------------------------------------
// Versions
// ---------------------------------------------------------------------------
std::optional<Version> parse_version(std::string_view text) {
  std::string cleaned = trim(text);
  size_t start = 0;
  while (start < cleaned.size() && (cleaned[start] == 'v' || cleaned[start] == 'V')) ++start;
  // The suffix after '-' is not part of the ordering.
  const size_t dash = cleaned.find('-', start);
  std::string core = cleaned.substr(start, dash == std::string::npos ? std::string::npos : dash - start);
  if (core.empty()) return std::nullopt;

  int parts[3] = {0, 0, 0};
  size_t index = 0;
  size_t begin = 0;
  while (begin <= core.size() && index < 3) {
    const size_t dot = core.find('.', begin);
    const std::string piece = core.substr(begin, dot == std::string::npos ? std::string::npos : dot - begin);
    if (piece.empty()) return std::nullopt;
    for (char c : piece) {
      if (c < '0' || c > '9') return std::nullopt;
    }
    parts[index++] = std::atoi(piece.c_str());
    if (dot == std::string::npos) break;
    begin = dot + 1;
  }
  if (index == 0) return std::nullopt;
  Version version;
  version.major = parts[0];
  version.minor = parts[1];
  version.patch = parts[2];
  version.raw = std::string(text);
  return version;
}

int compare_versions(const Version& a, const Version& b) {
  if (a.major != b.major) return a.major < b.major ? -1 : 1;
  if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
  if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
  return 0;
}

bool is_newer(std::string_view candidate, std::string_view current) {
  const auto next = parse_version(candidate);
  if (!next) return false;
  const std::string trimmed = trim(current);
  if (trimmed.empty()) return true;  // nothing installed yet
  const auto now = parse_version(trimmed);
  if (!now) return true;  // an unreadable version never blocks an update
  return compare_versions(*next, *now) > 0;
}

bool version_at_least(std::string_view candidate, std::string_view minimum) {
  const std::string floor = trim(minimum);
  if (floor.empty()) return true;
  const auto value = parse_version(candidate);
  if (!value) return false;
  const auto required = parse_version(floor);
  if (!required) return true;
  return compare_versions(*value, *required) >= 0;
}

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------
std::string trim(std::string_view text) {
  size_t begin = 0;
  size_t end = text.size();
  while (begin < end && is_space(static_cast<unsigned char>(text[begin]))) ++begin;
  while (end > begin && is_space(static_cast<unsigned char>(text[end - 1]))) --end;
  return std::string(text.substr(begin, end - begin));
}

std::string lower(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

bool equal_fold(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    char x = a[i];
    char y = b[i];
    if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
    if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
    if (x != y) return false;
  }
  return true;
}

bool starts_with(std::string_view text, std::string_view prefix) {
  return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

bool ends_with(std::string_view text, std::string_view suffix) {
  return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

std::vector<std::string> split_fields(std::string_view text, size_t limit) {
  std::vector<std::string> fields;
  size_t i = 0;
  while (i < text.size() && fields.size() < limit) {
    while (i < text.size() && is_space(static_cast<unsigned char>(text[i]))) ++i;
    if (i >= text.size()) break;
    const size_t begin = i;
    while (i < text.size() && !is_space(static_cast<unsigned char>(text[i]))) ++i;
    fields.emplace_back(text.substr(begin, i - begin));
  }
  return fields;
}

std::string hex_encode(const uint8_t* data, size_t size) {
  static const char* kHex = "0123456789abcdef";
  std::string out;
  out.resize(size * 2);
  for (size_t i = 0; i < size; ++i) {
    out[i * 2] = kHex[(data[i] >> 4) & 0xF];
    out[i * 2 + 1] = kHex[data[i] & 0xF];
  }
  return out;
}

std::string hex_encode(std::string_view text) {
  return hex_encode(reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

bool hex_decode(std::string_view text, std::vector<uint8_t>& out) {
  if (text.size() % 2 != 0) return false;
  out.clear();
  out.reserve(text.size() / 2);
  for (size_t i = 0; i < text.size(); i += 2) {
    const int high = hex_value(text[i]);
    const int low = hex_value(text[i + 1]);
    if (high < 0 || low < 0) return false;
    out.push_back(static_cast<uint8_t>((high << 4) | low));
  }
  return true;
}

bool is_hex_digest(std::string_view text, size_t expected_bytes) {
  if (text.size() != expected_bytes * 2) return false;
  for (char c : text) {
    if (hex_value(c) < 0) return false;
  }
  return true;
}

bool constant_time_equal(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  unsigned char difference = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    difference |= static_cast<unsigned char>(a[i] ^ b[i]);
  }
  return difference == 0;
}

std::string clean_url(std::string_view raw) {
  std::string out;
  out.reserve(raw.size());
  size_t i = 0;
  while (i < raw.size()) {
    const uint32_t rune = next_rune(raw, i);
    if (is_invisible(rune)) continue;
    append_rune(out, rune);
  }
  return out;
}

// ---------------------------------------------------------------------------
// Paths
// ---------------------------------------------------------------------------
char path_separator() {
#ifdef _WIN32
  return '\\';
#else
  return '/';
#endif
}

std::string path_join(std::string_view a, std::string_view b) {
  std::string out(a);
  if (!out.empty() && out.back() != '/' && out.back() != '\\') out += path_separator();
  out.append(b);
  return out;
}

std::string base_name(std::string_view path) {
  size_t end = path.size();
  while (end > 0 && (path[end - 1] == '/' || path[end - 1] == '\\')) --end;
  const size_t slash = path.substr(0, end).find_last_of("/\\");
  if (slash == std::string_view::npos) return std::string(path.substr(0, end));
  return std::string(path.substr(slash + 1, end - slash - 1));
}

std::string parent_path(std::string_view path) {
  size_t end = path.size();
  while (end > 0 && (path[end - 1] == '/' || path[end - 1] == '\\')) --end;
  const size_t slash = path.substr(0, end).find_last_of("/\\");
  if (slash == std::string_view::npos) return {};
  return std::string(path.substr(0, slash));
}

std::string file_name_stem(std::string_view path) {
  std::string name = base_name(path);
  const size_t dot = name.find_last_of('.');
  if (dot == std::string::npos || dot == 0) return name;
  return name.substr(0, dot);
}

std::optional<std::string> safe_join(std::string_view root, std::string_view relative) {
  std::string rel = trim(relative);
  if (rel.empty()) return std::nullopt;
  if (rel.find('\0') != std::string::npos) return std::nullopt;
  std::replace(rel.begin(), rel.end(), '\\', '/');
  // An absolute path, a drive letter or a UNC prefix is refused before it is
  // joined: "/etc/passwd", "C:\Windows" and "\\\\server\\share" are all
  // outside the folder this archive was told to unpack into.
  if (rel.front() == '/') return std::nullopt;
  if (rel.size() >= 2 && rel[1] == ':') return std::nullopt;
  if (rel.rfind("//", 0) == 0) return std::nullopt;

  std::string normalised;
  size_t i = 0;
  while (i <= rel.size()) {
    const size_t slash = rel.find('/', i);
    const std::string piece = rel.substr(i, slash == std::string::npos ? std::string::npos : slash - i);
    if (piece.empty() || piece == ".") {
      // nothing
    } else if (piece == "..") {
      return std::nullopt;  // traversal, in any position
    } else {
      if (!normalised.empty()) normalised += '/';
      normalised += piece;
    }
    if (slash == std::string::npos) break;
    i = slash + 1;
  }
  if (normalised.empty()) return std::nullopt;
  return path_join(root, normalised);
}

namespace {

// Normalises an absolute path lexically: "/a/./b/../c" -> "/a/c". The filesystem
// is not asked, so this works for a path that does not exist yet.
std::string lexical_absolute(std::string_view path) {
  std::string input(path);
  std::replace(input.begin(), input.end(), '\\', '/');
  std::string prefix;
#ifdef _WIN32
  if (input.size() >= 2 && input[1] == ':') {
    prefix = input.substr(0, 2);
    input = input.substr(2);
  }
#endif
  std::vector<std::string> pieces;
  size_t i = 0;
  while (i <= input.size()) {
    const size_t slash = input.find('/', i);
    const std::string piece = input.substr(i, slash == std::string::npos ? std::string::npos : slash - i);
    if (piece == "..") {
      if (!pieces.empty()) pieces.pop_back();
    } else if (!piece.empty() && piece != ".") {
      pieces.push_back(piece);
    }
    if (slash == std::string::npos) break;
    i = slash + 1;
  }
  std::string out = prefix;
  for (const std::string& piece : pieces) {
    out += '/';
    out += piece;
  }
  if (out.empty()) out = "/";
  return out;
}

}  // namespace

bool path_is_inside(std::string_view root, std::string_view path) {
  const std::string a = lower(lexical_absolute(root));
  const std::string b = lower(lexical_absolute(path));
  if (a.empty() || b.empty()) return false;
  if (a == b) return true;
  std::string prefix = a;
  if (prefix.back() != '/') prefix += '/';
  return b.rfind(prefix, 0) == 0;
}

// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------
const JsonValue* JsonValue::get(std::string_view key) const {
  if (kind != Kind::Object) return nullptr;
  for (const auto& entry : object) {
    if (entry.first == key) return &entry.second;
  }
  return nullptr;
}

std::string JsonValue::string_or(std::string_view key, std::string_view fallback) const {
  const JsonValue* value = get(key);
  if (value == nullptr || !value->is_string()) return std::string(fallback);
  return value->text;
}

double JsonValue::number_or(std::string_view key, double fallback) const {
  const JsonValue* value = get(key);
  if (value == nullptr || !value->is_number()) return fallback;
  return value->number;
}

bool JsonValue::bool_or(std::string_view key, bool fallback) const {
  const JsonValue* value = get(key);
  if (value == nullptr || !value->is_bool()) return fallback;
  return value->boolean;
}

int64_t JsonValue::integer_or(std::string_view key, int64_t fallback) const {
  const JsonValue* value = get(key);
  if (value == nullptr || !value->is_number()) return fallback;
  return static_cast<int64_t>(std::llround(value->number));
}

namespace {

class Parser {
 public:
  Parser(std::string_view text, std::string* error) : text_(text), error_(error) {}

  std::optional<JsonValue> parse() {
    skip_space();
    std::optional<JsonValue> value = parse_value(0);
    if (!value) return std::nullopt;
    skip_space();
    if (index_ != text_.size()) {
      fail("trailing characters");
      return std::nullopt;
    }
    return value;
  }

 private:
  void fail(const char* what) {
    if (error_ != nullptr && error_->empty()) {
      *error_ = std::string(what) + " at byte " + std::to_string(index_);
    }
  }
  void skip_space() {
    while (index_ < text_.size() && is_space(static_cast<unsigned char>(text_[index_]))) ++index_;
  }
  bool consume(char c) {
    if (index_ < text_.size() && text_[index_] == c) {
      ++index_;
      return true;
    }
    return false;
  }

  std::optional<JsonValue> parse_value(int depth) {
    if (depth > 64) {
      fail("nesting is too deep");
      return std::nullopt;
    }
    if (index_ >= text_.size()) {
      fail("unexpected end of document");
      return std::nullopt;
    }
    switch (text_[index_]) {
      case '{': return parse_object(depth);
      case '[': return parse_array(depth);
      case '"': {
        JsonValue value;
        value.kind = JsonValue::Kind::String;
        if (!parse_string(value.text)) return std::nullopt;
        return value;
      }
      case 't':
        if (text_.substr(index_, 4) == "true") {
          index_ += 4;
          JsonValue value;
          value.kind = JsonValue::Kind::Bool;
          value.boolean = true;
          return value;
        }
        fail("expected true");
        return std::nullopt;
      case 'f':
        if (text_.substr(index_, 5) == "false") {
          index_ += 5;
          JsonValue value;
          value.kind = JsonValue::Kind::Bool;
          value.boolean = false;
          return value;
        }
        fail("expected false");
        return std::nullopt;
      case 'n':
        if (text_.substr(index_, 4) == "null") {
          index_ += 4;
          return JsonValue{};
        }
        fail("expected null");
        return std::nullopt;
      default: return parse_number();
    }
  }

  std::optional<JsonValue> parse_number() {
    const size_t begin = index_;
    if (index_ < text_.size() && (text_[index_] == '-' || text_[index_] == '+')) ++index_;
    while (index_ < text_.size() && text_[index_] >= '0' && text_[index_] <= '9') ++index_;
    if (index_ < text_.size() && text_[index_] == '.') {
      ++index_;
      while (index_ < text_.size() && text_[index_] >= '0' && text_[index_] <= '9') ++index_;
    }
    if (index_ < text_.size() && (text_[index_] == 'e' || text_[index_] == 'E')) {
      ++index_;
      if (index_ < text_.size() && (text_[index_] == '-' || text_[index_] == '+')) ++index_;
      while (index_ < text_.size() && text_[index_] >= '0' && text_[index_] <= '9') ++index_;
    }
    if (index_ == begin) {
      fail("expected a value");
      return std::nullopt;
    }
    std::string number(text_.substr(begin, index_ - begin));
    JsonValue value;
    value.kind = JsonValue::Kind::Number;
    value.number = std::strtod(number.c_str(), nullptr);
    value.text = number;
    return value;
  }

  bool parse_string(std::string& out) {
    if (!consume('"')) {
      fail("expected a string");
      return false;
    }
    out.clear();
    while (index_ < text_.size()) {
      const char c = text_[index_++];
      if (c == '"') return true;
      if (c != '\\') {
        out += c;
        continue;
      }
      if (index_ >= text_.size()) break;
      const char escape = text_[index_++];
      switch (escape) {
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        case '/': out += '/'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
          if (index_ + 4 > text_.size()) {
            fail("truncated \\u escape");
            return false;
          }
          uint32_t rune = 0;
          for (int k = 0; k < 4; ++k) {
            const int digit = hex_value(text_[index_++]);
            if (digit < 0) {
              fail("bad \\u escape");
              return false;
            }
            rune = (rune << 4) | static_cast<uint32_t>(digit);
          }
          append_rune(out, rune);
          break;
        }
        default:
          fail("unknown escape");
          return false;
      }
    }
    fail("unterminated string");
    return false;
  }

  std::optional<JsonValue> parse_array(int depth) {
    ++index_;  // '['
    JsonValue value;
    value.kind = JsonValue::Kind::Array;
    skip_space();
    if (consume(']')) return value;
    for (;;) {
      skip_space();
      std::optional<JsonValue> item = parse_value(depth + 1);
      if (!item) return std::nullopt;
      value.array.push_back(std::move(*item));
      skip_space();
      if (consume(',')) continue;
      if (consume(']')) return value;
      fail("expected , or ]");
      return std::nullopt;
    }
  }

  std::optional<JsonValue> parse_object(int depth) {
    ++index_;  // '{'
    JsonValue value;
    value.kind = JsonValue::Kind::Object;
    skip_space();
    if (consume('}')) return value;
    for (;;) {
      skip_space();
      std::string key;
      if (!parse_string(key)) return std::nullopt;
      skip_space();
      if (!consume(':')) {
        fail("expected :");
        return std::nullopt;
      }
      skip_space();
      std::optional<JsonValue> item = parse_value(depth + 1);
      if (!item) return std::nullopt;
      value.object.emplace_back(std::move(key), std::move(*item));
      skip_space();
      if (consume(',')) continue;
      if (consume('}')) return value;
      fail("expected , or }");
      return std::nullopt;
    }
  }

  std::string_view text_;
  std::string* error_;
  size_t index_ = 0;
};

}  // namespace

std::optional<JsonValue> parse_json(std::string_view text, std::string* error) {
  Parser parser(text, error);
  return parser.parse();
}

std::string json_escape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 16);
  for (unsigned char c : text) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      // Go's encoding/json escapes these three by default, and a release
      // manifest is signed over Go's bytes. A signature check compares the
      // canonical document byte for byte, so the launcher escapes exactly what
      // the signer does: a note containing "&" is signed as \u0026.
      case '<': out += "\\u003c"; break;
      case '>': out += "\\u003e"; break;
      case '&': out += "\\u0026"; break;
      default:
        if (c < 0x20) {
          static const char* kHex = "0123456789abcdef";
          out += "\\u00";
          out += kHex[(c >> 4) & 0xF];
          out += kHex[c & 0xF];
        } else {
          out += static_cast<char>(c);
        }
    }
  }
  return out;
}

std::string json_quote(std::string_view text) { return "\"" + json_escape(text) + "\""; }

namespace {
void write_value(const JsonValue& value, std::string& out) {
  switch (value.kind) {
    case JsonValue::Kind::Null:
      out += "null";
      break;
    case JsonValue::Kind::Bool:
      out += value.boolean ? "true" : "false";
      break;
    case JsonValue::Kind::Number: {
      char buffer[40];
      std::snprintf(buffer, sizeof(buffer), "%.17g", value.number);
      out += buffer;
      break;
    }
    case JsonValue::Kind::String:
      out += json_quote(value.text);
      break;
    case JsonValue::Kind::Array:
      out += '[';
      for (size_t i = 0; i < value.array.size(); ++i) {
        if (i != 0) out += ',';
        write_value(value.array[i], out);
      }
      out += ']';
      break;
    case JsonValue::Kind::Object:
      out += '{';
      for (size_t i = 0; i < value.object.size(); ++i) {
        if (i != 0) out += ',';
        out += json_quote(value.object[i].first);
        out += ':';
        write_value(value.object[i].second, out);
      }
      out += '}';
      break;
  }
}
}  // namespace

std::string json_write(const JsonValue& value) {
  std::string out;
  write_value(value, out);
  return out;
}

// ---------------------------------------------------------------------------
// UTF-8 <-> filesystem
// ---------------------------------------------------------------------------
std::filesystem::path fs_path(std::string_view utf8) {
  // A UTF-8 string is a u8string, not a narrow string: on Windows the narrow
  // form of a path is the ANSI code page, which cannot name every folder a
  // player has, and on Linux the bytes are the path.
  std::u8string text;
  text.resize(utf8.size());
  for (size_t i = 0; i < utf8.size(); ++i) {
    text[i] = static_cast<char8_t>(static_cast<unsigned char>(utf8[i]));
  }
  return std::filesystem::path(text);
}

std::string utf8_path(const std::filesystem::path& path) {
  const std::u8string text = path.u8string();
  std::string out;
  out.resize(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    out[i] = static_cast<char>(static_cast<unsigned char>(text[i]));
  }
  return out;
}

// ---------------------------------------------------------------------------
// Base64
// ---------------------------------------------------------------------------
std::string base64_encode(std::string_view text) {
  static const char kAlphabet[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((text.size() + 2) / 3 * 4);
  size_t index = 0;
  while (index + 3 <= text.size()) {
    const uint32_t value =
        (static_cast<uint32_t>(static_cast<unsigned char>(text[index])) << 16) |
        (static_cast<uint32_t>(static_cast<unsigned char>(text[index + 1])) << 8) |
        static_cast<uint32_t>(static_cast<unsigned char>(text[index + 2]));
    out += kAlphabet[(value >> 18) & 0x3F];
    out += kAlphabet[(value >> 12) & 0x3F];
    out += kAlphabet[(value >> 6) & 0x3F];
    out += kAlphabet[value & 0x3F];
    index += 3;
  }
  const size_t rest = text.size() - index;
  if (rest == 1) {
    const uint32_t value = static_cast<uint32_t>(static_cast<unsigned char>(text[index])) << 16;
    out += kAlphabet[(value >> 18) & 0x3F];
    out += kAlphabet[(value >> 12) & 0x3F];
    out += "==";
  } else if (rest == 2) {
    const uint32_t value =
        (static_cast<uint32_t>(static_cast<unsigned char>(text[index])) << 16) |
        (static_cast<uint32_t>(static_cast<unsigned char>(text[index + 1])) << 8);
    out += kAlphabet[(value >> 18) & 0x3F];
    out += kAlphabet[(value >> 12) & 0x3F];
    out += kAlphabet[(value >> 6) & 0x3F];
    out += '=';
  }
  return out;
}

bool base64_decode(std::string_view text, std::string& out) {
  out.clear();
  out.reserve(text.size() / 4 * 3);
  uint32_t value = 0;
  int bits = -8;
  for (char c : text) {
    int digit = -1;
    if (c >= 'A' && c <= 'Z') {
      digit = c - 'A';
    } else if (c >= 'a' && c <= 'z') {
      digit = c - 'a' + 26;
    } else if (c >= '0' && c <= '9') {
      digit = c - '0' + 52;
    } else if (c == '+' || c == '-') {
      digit = 62;
    } else if (c == '/' || c == '_') {
      digit = 63;
    } else if (c == '=' || c == ' ' || c == '\n' || c == '\r' || c == '\t') {
      continue;
    } else {
      out.clear();
      return false;
    }
    value = (value << 6) + static_cast<uint32_t>(digit);
    bits += 6;
    if (bits >= 0) {
      out += static_cast<char>((value >> bits) & 0xFF);
      bits -= 8;
    }
  }
  return true;
}

}  // namespace nebula
