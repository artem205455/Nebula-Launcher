// Nebula.Skins: the launcher's own client of the Nebula Skins API.
//
// The API is the one `docs/CONTRACT-SKINS.md` describes and the Go launcher
// already called: nothing here is a guessed endpoint. The launcher never sees a
// Minecraft token here and never sends one: the only credential this module
// carries is the Skins service's own pair, which its caller keeps in the vault.
//
// The commands, all JSON in and JSON out through the module ABI:
//
//   selftest                          the PNG checks and the base64 round trip
//   link.start {baseUrl,minecraftUuid,name}
//                                     POST /v1/link/start
//   link.poll  {baseUrl,state}         GET  /v1/link/{state}
//   me         {baseUrl,accessToken}    GET  /v1/me
//   skins.list {baseUrl,accessToken}    GET  /v1/me/skins
//   skin.set   {baseUrl,accessToken,model,png}
//                                     POST /v1/me/skin?model=…
//   skin.delete{baseUrl,accessToken}    DELETE /v1/me/skin
//   skin.image {baseUrl,url,sha256}     the file, verified, as a data URL
//   session.refresh {baseUrl,refreshToken}
//                                     POST /v1/tokens/refresh
//   session.logout  {baseUrl,accessToken}
//                                     POST /v1/logout
//   cape.list  {baseUrl}               GET  /v1/capes
//   cape.set   {baseUrl,accessToken,capeId}
//                                     POST /v1/me/cape
//   cape.delete{baseUrl,accessToken}    DELETE /v1/me/cape
//   client.write {gameDir,nebulaUuid,apiBase[,minecraftNick]}
//                                     <gamedir>/.nebula/nebula.json
//   client.remove{gameDir}
//   licence.status   {baseUrl,accessToken}
//                                     GET  /v1/licence
//   licence.activate {baseUrl,accessToken,deviceId[,name]}
//                                     POST /v1/licence/activate
//   licence.revoke   {baseUrl,accessToken,deviceId}
//                                     POST /v1/licence/revoke
//   licence.ticket   {baseUrl,accessToken,deviceId}
//                                     POST /v1/licence/ticket
//   licence.key      {baseUrl}         GET  /v1/licence/key
//   licence.write    {gameDir,device,ticket}
//                                     <gamedir>/.nebula/licence.json
//   licence.remove   {gameDir}
//
// The licence is the service's own (docs/LICENCE-SERVICE.md in the installer
// repository, `skins/internal/httpapi/licence.go`): no field here is guessed,
// and this module never verifies a ticket — it cannot, it does not depend on
// Nebula.Security. What it does is fetch the ticket and write it where the game
// reads it; the verification is Core's, with the key the build pins.
//
// A refused request keeps the service's own sentence: "the skin is not 64x64" is
// a sentence a player can act on, and "HTTP 400" is not.
#include "abi.hpp"
#include "hash.hpp"
#include "text.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace {

using nebula::JsonValue;

constexpr size_t kMaxPngBytes = 64u * 1024u;
constexpr size_t kMaxAnswerBytes = 1u << 20;
constexpr int kMinDimension = 32;
constexpr int kMaxDimension = 128;

// ---------------------------------------------------------------------------
// base64, for the PNG that goes in and the data URL that comes out
// ---------------------------------------------------------------------------
std::string base64_encode(std::string_view bytes) {
  static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((bytes.size() + 2) / 3 * 4);
  size_t i = 0;
  while (i + 3 <= bytes.size()) {
    const auto a = static_cast<unsigned char>(bytes[i]);
    const auto b = static_cast<unsigned char>(bytes[i + 1]);
    const auto c = static_cast<unsigned char>(bytes[i + 2]);
    out += table[a >> 2];
    out += table[((a & 3) << 4) | (b >> 4)];
    out += table[((b & 15) << 2) | (c >> 6)];
    out += table[c & 63];
    i += 3;
  }
  if (i + 1 == bytes.size()) {
    const auto a = static_cast<unsigned char>(bytes[i]);
    out += table[a >> 2];
    out += table[(a & 3) << 4];
    out += "==";
  } else if (i + 2 == bytes.size()) {
    const auto a = static_cast<unsigned char>(bytes[i]);
    const auto b = static_cast<unsigned char>(bytes[i + 1]);
    out += table[a >> 2];
    out += table[((a & 3) << 4) | (b >> 4)];
    out += table[(b & 15) << 2];
    out += '=';
  }
  return out;
}

int base64_value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

bool base64_decode(std::string_view text, std::string& out) {
  out.clear();
  uint32_t buffer = 0;
  int bits = 0;
  for (char c : text) {
    if (c == '=' || c == '\n' || c == '\r') continue;
    const int value = base64_value(c);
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

// ---------------------------------------------------------------------------
// A skin file: PNG, 64x64 or 64x32, 8-bit RGBA, and no larger than the API
// accepts. The service re-encodes it, but a file this launcher sends unchecked
// is a round trip that ends in a refusal it could have given itself.
// ---------------------------------------------------------------------------
bool png_size(const std::string& bytes, int& width, int& height, std::string& error) {
  static const unsigned char kSignature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  if (bytes.size() < 33) {
    error = "the file is too small to be a PNG";
    return false;
  }
  if (std::memcmp(bytes.data(), kSignature, sizeof(kSignature)) != 0) {
    error = "the file is not a PNG";
    return false;
  }
  const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
  if (std::memcmp(data + 12, "IHDR", 4) != 0) {
    error = "the PNG carries no IHDR chunk";
    return false;
  }
  auto be32 = [data](size_t at) -> uint32_t {
    return (static_cast<uint32_t>(data[at]) << 24) | (static_cast<uint32_t>(data[at + 1]) << 16) |
           (static_cast<uint32_t>(data[at + 2]) << 8) | static_cast<uint32_t>(data[at + 3]);
  };
  const uint32_t w = be32(16);
  const uint32_t h = be32(20);
  if (w < static_cast<uint32_t>(kMinDimension) || w > static_cast<uint32_t>(kMaxDimension) ||
      h < static_cast<uint32_t>(kMinDimension) || h > static_cast<uint32_t>(kMaxDimension)) {
    error = "the skin is " + std::to_string(w) + "x" + std::to_string(h) +
            ", and a skin is 64x64 or 64x32";
    return false;
  }
  if (w != 64 || (h != 64 && h != 32)) {
    error = "the skin is " + std::to_string(w) + "x" + std::to_string(h) +
            ", and a skin is 64x64 or 64x32";
    return false;
  }
  if (data[24] != 8 || data[25] != 6) {
    error = "the skin is not 8-bit RGBA";
    return false;
  }
  width = static_cast<int>(w);
  height = static_cast<int>(h);
  return true;
}

// A UUID the API names: 36 characters, dashes at the five places, hex
// everywhere else.
bool valid_uuid(std::string_view value) {
  if (value.size() != 36) return false;
  for (size_t i = 0; i < value.size(); ++i) {
    const char c = value[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-') return false;
      continue;
    }
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    if (!hex) return false;
  }
  return true;
}

// A link state is a token the API issued: letters, digits, '-' and '_' only, so
// it cannot become a path segment of something else.
bool valid_state(std::string_view value) {
  if (value.empty() || value.size() > 128) return false;
  for (char c : value) {
    const bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                      (c >= '0' && c <= '9') || c == '-' || c == '_';
    if (!safe) return false;
  }
  return true;
}

// A Minecraft display name: letters, digits and underscores, at most sixteen of
// them. It is the name the mod asks the service for, so a value that is not one
// is refused here rather than written into the game's folder.
bool valid_nick(std::string_view nick) {
  if (nick.empty() || nick.size() > 16) return false;
  for (char c : nick) {
    const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    const bool digit = c >= '0' && c <= '9';
    if (!letter && !digit && c != '_') return false;
  }
  return true;
}

// A device identifier the licence service accepts: 16 to 128 characters of
// letters, digits, '-', '_', '.' and ':' (the service hashes what it is given).
bool valid_device_id(std::string_view value) {
  if (value.size() < 16 || value.size() > 128) return false;
  for (char c : value) {
    const bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                      (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == ':';
    if (!safe) return false;
  }
  return true;
}

// A SHA-256 in hexadecimal: the device a ticket names is the hash of the
// identifier, never the identifier itself.
bool valid_hex_digest(std::string_view value) {
  if (value.size() != 64) return false;
  for (char c : value) {
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    if (!hex) return false;
  }
  return true;
}

// The licence row as the launcher reads it: the status the service issues, the
// seats it carries and the seats themselves. A status this build does not read
// is a refusal, not a licence.
bool licence_shape(const JsonValue& document, std::string& error) {
  const std::string status = nebula::lower(nebula::trim(document.string_or("status")));
  if (status != "active" && status != "revoked") {
    error = "the licence answer carries no status this build reads";
    return false;
  }
  const JsonValue* devices = document.get("devices");
  if (devices != nullptr && !devices->is_array()) {
    error = "the licence answer's devices are not a list";
    return false;
  }
  return true;
}

// One licence and its seats, in the shape the launcher's state carries.
std::string licence_json(const JsonValue& document) {
  std::string out = "{\"status\":" +
                    nebula::json_quote(nebula::lower(nebula::trim(document.string_or("status")))) +
                    ",\"seats\":" + std::to_string(document.integer_or("seats", 0)) +
                    ",\"devices\":[";
  bool first = true;
  const JsonValue* devices = document.get("devices");
  if (devices != nullptr && devices->is_array()) {
    for (const JsonValue& device : devices->array) {
      if (!device.is_object()) continue;
      if (!first) out += ",";
      first = false;
      out += "{\"id\":" + std::to_string(device.integer_or("id", 0)) +
             ",\"name\":" + nebula::json_quote(device.string_or("name")) +
             ",\"activatedAt\":" + nebula::json_quote(device.string_or("activatedAt")) +
             ",\"lastSeenAt\":" + nebula::json_quote(device.string_or("lastSeenAt")) +
             ",\"revokedAt\":" + nebula::json_quote(device.string_or("revokedAt")) + "}";
    }
  }
  out += "]}";
  return out;
}

std::string trim_base(std::string_view base) {
  std::string text = nebula::trim(base);
  while (!text.empty() && text.back() == '/') text.pop_back();
  return text;
}

bool check_base(std::string_view base, std::string& error) {
  if (!nebula::starts_with(base, "https://")) {
    error = "the Skins address must be https: " + std::string(base);
    return false;
  }
  if (base.size() <= std::strlen("https://")) {
    error = "the Skins address carries no host";
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// One call to the service. A status that is not 2xx is the service refusing,
// and the answer's own `error` field is the sentence the caller reads.
// ---------------------------------------------------------------------------
class Skins final : public nebula::Module {
 public:
  using Module::Module;

  static const NebulaModuleInfo& info() {
    static const NebulaDep dependencies[] = {
        {NEBULA_LIT("Nebula.Network"), NEBULA_LIT("1.0.0")},
    };
    static const NebulaModuleInfo value = {sizeof(NebulaModuleInfo),
                                          NEBULA_ABI_VERSION,
                                          NEBULA_LIT("Nebula.Skins"),
                                          NEBULA_LIT("1.0.0"),
                                          NEBULA_LIT("1.0.0"),
                                          1,
                                          dependencies,
                                          0,
                                          NEBULA_LIT("Nebula.Skins")};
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
    if (command == "link.start") return link_start(*document, out, error);
    if (command == "link.poll") return link_poll(*document, out, error);
    if (command == "me") return me(*document, out, error);
    if (command == "skins.list") return skins_list(*document, out, error);
    if (command == "skin.set") return skin_set(*document, out, error);
    if (command == "skin.delete") return skin_delete(*document, out, error);
    if (command == "skin.image") return skin_image(*document, out, error);
    if (command == "session.refresh") return session_refresh(*document, out, error);
    if (command == "session.logout") return session_logout(*document, out, error);
    if (command == "cape.list") return cape_list(*document, out, error);
    if (command == "cape.set") return cape_set(*document, out, error);
    if (command == "cape.delete") return cape_delete(*document, out, error);
    if (command == "client.write") return client_write(*document, out, error);
    if (command == "client.remove") return client_remove(*document, out, error);
    if (command == "licence.status") return licence_status(*document, out, error);
    if (command == "licence.activate") return licence_activate(*document, out, error);
    if (command == "licence.revoke") return licence_revoke(*document, out, error);
    if (command == "licence.ticket") return licence_ticket(*document, out, error);
    if (command == "licence.key") return licence_key(*document, out, error);
    if (command == "licence.write") return licence_write(*document, out, error);
    if (command == "licence.remove") return licence_remove(*document, out, error);
    error = "unknown command " + command;
    return NEBULA_E_NOT_FOUND;
  }

 private:
  // The service's own sentence for a refusal: the error code it sends
  // (`licence_revoked`, `seat_limit`, `invalid_request`), or the human message
  // beside it. The code is what the licence's states are read from, so it is
  // kept instead of being replaced by a sentence about the network.
  static std::string refusal_reason(const std::string& body, int64_t status) {
    const auto document = nebula::parse_json(body, nullptr);
    if (document && document->is_object()) {
      const std::string code = nebula::trim(document->string_or("error"));
      if (!code.empty()) return code;
      const std::string message = nebula::trim(document->string_or("message"));
      if (!message.empty()) return message;
    }
    return "the Skins service answered " + std::to_string(status);
  }

  // One request through Nebula.Network. `body` is sent as it is (a PNG is not
  // text), and every header the service needs is set here. A completed
  // exchange is an answer whatever its status: a 4xx is the service refusing,
  // and its own sentence is the one the caller shows.
  int32_t request(const std::string& method, const std::string& url, const std::string& bearer,
                  const std::string& body, const std::string& content_type, std::string& answer,
                  std::string& error) const {
    if (!host().available("Nebula.Network")) {
      error = "Nebula Skins needs Nebula.Network, which is not loaded";
      return NEBULA_E_STATE;
    }
    std::string headers = "{\"Accept\":\"application/json\"";
    if (!content_type.empty()) {
      headers += ",\"Content-Type\":" + nebula::json_quote(content_type);
    }
    if (!bearer.empty()) {
      headers += ",\"Authorization\":" + nebula::json_quote("Bearer " + bearer);
    }
    headers += "}";
    const std::string arguments = "{\"method\":" + nebula::json_quote(method) +
                                  ",\"url\":" + nebula::json_quote(url) +
                                  ",\"headers\":" + headers +
                                  ",\"body\":" + nebula::json_quote(body) +
                                  ",\"maxBytes\":" + std::to_string(kMaxAnswerBytes) + "}";
    std::string raw;
    const int32_t status = host().call("Nebula.Network", "http.request", arguments, raw);
    if (status != NEBULA_OK) {
      // A transport failure: DNS, TLS, a timeout, an answer too large. The
      // service answered nothing, and the sentence is the module's own.
      error = raw;
      const auto refusal = nebula::parse_json(raw, nullptr);
      if (refusal && refusal->is_object() && !refusal->string_or("error").empty()) {
        error = refusal->string_or("error");
      }
      return status;
    }
    const auto document = nebula::parse_json(raw, nullptr);
    if (!document || !document->is_object()) {
      error = "the Skins service answered without a body";
      return NEBULA_E_STATE;
    }
    answer = document->string_or("body");
    const int64_t code = document->integer_or("status", 0);
    if (code < 200 || code >= 300) {
      error = refusal_reason(answer, code);
      return NEBULA_E_NETWORK;
    }
    return NEBULA_OK;
  }

  // The JSON answer of the service, or the sentence of a broken one.
  static bool parse_answer(const std::string& text, JsonValue& out, std::string& error) {
    const auto document = nebula::parse_json(text, nullptr);
    if (!document || !document->is_object()) {
      error = "the Skins answer is not a JSON object";
      return false;
    }
    const std::string problem = document->string_or("error");
    if (!problem.empty()) {
      error = problem;
      return false;
    }
    out = *document;
    return true;
  }

  static std::string quote(std::string_view text) { return nebula::json_quote(text); }

  // The commands that talk to the service are const members: the host belongs
  // to the instance, and a static function cannot name one.
  int32_t link_start(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string uuid = nebula::trim(args.string_or("minecraftUuid"));
    const std::string name = nebula::trim(args.string_or("name"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (!valid_uuid(uuid)) {
      error = "the Minecraft UUID is not a UUID: " + uuid;
      return NEBULA_E_ARGUMENT;
    }
    if (name.empty()) {
      error = "link.start needs the player's name";
      return NEBULA_E_ARGUMENT;
    }
    std::string body = "{\"minecraftUuid\":" + quote(uuid) + ",\"name\":" + quote(name) + "}";
    const std::string url = base + "/v1/link/start";
    std::string answer;
    const int32_t status =
        request("POST", url, "", body, "application/json", answer, error);
    if (status != NEBULA_OK) return status;
    JsonValue document;
    if (!parse_answer(answer, document, error)) return NEBULA_E_INTEGRITY;
    if (document.string_or("state").empty() || document.string_or("code").empty()) {
      error = "the link answer carries no code";
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"state\":" + quote(document.string_or("state")) +
          ",\"code\":" + quote(document.string_or("code")) +
          ",\"url\":" + quote(document.string_or("url")) +
          ",\"expiresIn\":" + std::to_string(document.integer_or("expiresIn", 0)) + "}";
    return NEBULA_OK;
  }

  int32_t link_poll(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string state = nebula::trim(args.string_or("state"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (!valid_state(state)) {
      error = "the link state is not the token the API issued";
      return NEBULA_E_ARGUMENT;
    }
    std::string answer;
    const int32_t status =         request("GET", base + "/v1/link/" + state, "", "", "",
                                            answer, error);
    if (status != NEBULA_OK) return status;
    JsonValue document;
    if (!parse_answer(answer, document, error)) return NEBULA_E_INTEGRITY;
    const std::string link = document.string_or("status");
    if (link.empty()) {
      error = "the link answer carries no status";
      return NEBULA_E_INTEGRITY;
    }
    // pending and expired carry no user; confirmed carries the profile and the
    // pair the caller keeps in its vault.
    out = "{\"status\":" + quote(link);
    const JsonValue* user = document.get("user");
    if (user != nullptr && user->is_object()) {
      out += ",\"user\":{\"uuid\":" + quote(user->string_or("uuid")) +
             ",\"name\":" + quote(user->string_or("name")) +
             ",\"accountType\":" + quote(user->string_or("accountType")) + "}";
    }
    const JsonValue* tokens = document.get("tokens");
    if (tokens != nullptr && tokens->is_object()) {
      out += ",\"tokens\":{\"access\":" + quote(tokens->string_or("access")) +
             ",\"refresh\":" + quote(tokens->string_or("refresh")) +
             ",\"expiresIn\":" + std::to_string(tokens->integer_or("expiresIn", 0)) + "}";
    }
    out += "}";
    return NEBULA_OK;
  }

  int32_t me(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string access = nebula::trim(args.string_or("accessToken"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (access.empty()) {
      error = "me needs the access token the service issued";
      return NEBULA_E_ARGUMENT;
    }
    std::string answer;
    const int32_t status =         request("GET", base + "/v1/me", access, "", "", answer, error);
    if (status != NEBULA_OK) return status;
    JsonValue document;
    if (!parse_answer(answer, document, error)) return NEBULA_E_INTEGRITY;
    const JsonValue* user = document.get("user");
    if (user == nullptr || !user->is_object() || user->string_or("uuid").empty()) {
      error = "the /v1/me answer carries no user";
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"user\":" + user_json(*user) + "}";
    const JsonValue* tokens = document.get("tokens");
    if (tokens != nullptr && tokens->is_object()) {
      out = "{\"user\":" + user_json(*user) +
            ",\"tokens\":{\"expiresAt\":" + quote(tokens->string_or("expiresAt")) + "}}";
    }
    return NEBULA_OK;
  }

  int32_t skins_list(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string access = nebula::trim(args.string_or("accessToken"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (access.empty()) {
      error = "skins.list needs the access token the service issued";
      return NEBULA_E_ARGUMENT;
    }
    std::string answer;
    const int32_t status =
        request("GET", base + "/v1/me/skins", access, "", "", answer, error);
    if (status != NEBULA_OK) return status;
    JsonValue document;
    if (!parse_answer(answer, document, error)) return NEBULA_E_INTEGRITY;
    const JsonValue* skins = document.get("skins");
    if (skins == nullptr || !skins->is_array()) {
      error = "the history carries no skins";
      return NEBULA_E_INTEGRITY;
    }
    std::string list;
    for (const JsonValue& entry : skins->array) {
      if (!entry.is_object()) continue;
      if (!list.empty()) list += ",";
      list += skin_json(entry);
    }
    out = "{\"skins\":[" + list + "]}";
    return NEBULA_OK;
  }

  int32_t skin_set(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string access = nebula::trim(args.string_or("accessToken"));
    const std::string model = nebula::lower(nebula::trim(args.string_or("model", "classic")));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (access.empty()) {
      error = "skin.set needs the access token the service issued";
      return NEBULA_E_ARGUMENT;
    }
    if (model != "classic" && model != "slim") {
      error = "a skin is classic or slim, not " + model;
      return NEBULA_E_ARGUMENT;
    }
    std::string bytes;
    if (!base64_decode(args.string_or("png"), bytes)) {
      error = "the skin is not base64";
      return NEBULA_E_ARGUMENT;
    }
    if (bytes.size() > kMaxPngBytes) {
      error = "the skin is larger than " + std::to_string(kMaxPngBytes) + " bytes";
      return NEBULA_E_ARGUMENT;
    }
    int width = 0;
    int height = 0;
    if (!png_size(bytes, width, height, error)) return NEBULA_E_ARGUMENT;
    std::string answer;
    const int32_t status =         request("POST", base + "/v1/me/skin?model=" + model, access,
                                            bytes, "image/png", answer, error);
    if (status != NEBULA_OK) return status;
    JsonValue document;
    if (!parse_answer(answer, document, error)) return NEBULA_E_INTEGRITY;
    const JsonValue* skin = document.get("skin");
    if (skin == nullptr || !skin->is_object()) {
      error = "the skin answer carries no skin";
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"skin\":" + skin_json(*skin) +
          ",\"changed\":" + (document.bool_or("changed", true) ? "true" : "false") +
          ",\"width\":" + std::to_string(width) + ",\"height\":" + std::to_string(height) + "}";
    return NEBULA_OK;
  }

  int32_t skin_delete(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string access = nebula::trim(args.string_or("accessToken"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (access.empty()) {
      error = "skin.delete needs the access token the service issued";
      return NEBULA_E_ARGUMENT;
    }
    std::string answer;
    const int32_t status =
        request("DELETE", base + "/v1/me/skin", access, "", "", answer, error);
    if (status != NEBULA_OK) return status;
    out = "{\"removed\":true}";
    return NEBULA_OK;
  }

  // The file behind a skin URL, hashed before it is shown: the launcher never
  // draws a picture it did not verify, and the digest is the one the service
  // names in the same answer.
  int32_t skin_image(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string url = nebula::trim(args.string_or("url"));
    const std::string expected = nebula::lower(nebula::trim(args.string_or("sha256")));
    if (!nebula::starts_with(url, "https://")) {
      error = "a skin file must be https: " + url;
      return NEBULA_E_ARGUMENT;
    }
    std::string answer;
    const int32_t status =         request("GET", url, "", "", "", answer, error);
    if (status != NEBULA_OK) return status;
    const auto document = nebula::parse_json(answer, nullptr);
    if (!document || !document->is_object()) {
      error = "the skin file answered without a body";
      return NEBULA_E_STATE;
    }
    const std::string bytes = document->string_or("body");
    if (bytes.size() > kMaxPngBytes) {
      error = "the skin file is larger than " + std::to_string(kMaxPngBytes) + " bytes";
      return NEBULA_E_INTEGRITY;
    }
    int width = 0;
    int height = 0;
    if (!png_size(bytes, width, height, error)) return NEBULA_E_INTEGRITY;
    const std::string digest = nebula::Sha256::hex(bytes);
    if (!expected.empty() && !nebula::constant_time_equal(digest, expected)) {
      error = "the skin file does not match the digest the service named";
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"dataUrl\":" + quote("data:image/png;base64," + base64_encode(bytes)) +
          ",\"sha256\":" + quote(digest) +
          ",\"width\":" + std::to_string(width) + ",\"height\":" + std::to_string(height) + "}";
    return NEBULA_OK;
  }

  int32_t session_refresh(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string refresh = nebula::trim(args.string_or("refreshToken"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (refresh.empty()) {
      error = "session.refresh needs the refresh token the service issued";
      return NEBULA_E_ARGUMENT;
    }
    const std::string body = "{\"refresh\":" + quote(refresh) + "}";
    std::string answer;
    const int32_t status =
        request("POST", base + "/v1/tokens/refresh", "", body, "application/json",
                          answer, error);
    if (status != NEBULA_OK) return status;
    JsonValue document;
    if (!parse_answer(answer, document, error)) return NEBULA_E_INTEGRITY;
    if (document.string_or("access").empty()) {
      error = "the refresh answer carries no access token";
      return NEBULA_E_INTEGRITY;
    }
    // The service rotates the pair; when it does not answer with a new refresh
    // token, the old one is what the vault keeps.
    std::string kept = document.string_or("refresh");
    if (kept.empty()) kept = refresh;
    out = "{\"access\":" + quote(document.string_or("access")) +
          ",\"refresh\":" + quote(kept) +
          ",\"expiresIn\":" + std::to_string(document.integer_or("expiresIn", 0)) + "}";
    return NEBULA_OK;
  }

  int32_t session_logout(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string access = nebula::trim(args.string_or("accessToken"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (access.empty()) {
      error = "session.logout needs the access token the service issued";
      return NEBULA_E_ARGUMENT;
    }
    std::string answer;
    const int32_t status =
        request("POST", base + "/v1/logout", access, "", "", answer, error);
    if (status != NEBULA_OK) return status;
    out = "{\"loggedOut\":true}";
    return NEBULA_OK;
  }

  int32_t cape_list(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    std::string answer;
    const int32_t status =
        request("GET", base + "/v1/capes", "", "", "", answer, error);
    if (status != NEBULA_OK) return status;
    JsonValue document;
    if (!parse_answer(answer, document, error)) return NEBULA_E_INTEGRITY;
    const JsonValue* capes = document.get("capes");
    if (capes == nullptr || !capes->is_array()) {
      error = "the catalogue carries no capes";
      return NEBULA_E_INTEGRITY;
    }
    std::string list;
    for (const JsonValue& entry : capes->array) {
      if (!entry.is_object()) continue;
      if (!list.empty()) list += ",";
      list += "{\"id\":" + std::to_string(entry.integer_or("id", 0)) +
              ",\"name\":" + quote(entry.string_or("name")) +
              ",\"kind\":" + quote(entry.string_or("kind")) +
              ",\"url\":" + quote(entry.string_or("url")) +
              ",\"sha256\":" + quote(entry.string_or("sha256")) + "}";
    }
    out = "{\"capes\":[" + list + "]}";
    return NEBULA_OK;
  }

  int32_t cape_set(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string access = nebula::trim(args.string_or("accessToken"));
    const int64_t cape = args.integer_or("capeId", 0);
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (access.empty()) {
      error = "cape.set needs the access token the service issued";
      return NEBULA_E_ARGUMENT;
    }
    if (cape <= 0) {
      error = "cape.set needs the cape's id";
      return NEBULA_E_ARGUMENT;
    }
    const std::string body = "{\"capeId\":" + std::to_string(cape) + "}";
    std::string answer;
    const int32_t status =         request("POST", base + "/v1/me/cape", access, body,
                                            "application/json", answer, error);
    if (status != NEBULA_OK) return status;
    JsonValue document;
    if (!parse_answer(answer, document, error)) return NEBULA_E_INTEGRITY;
    const JsonValue* chosen = document.get("cape");
    if (chosen == nullptr || !chosen->is_object()) {
      error = "the cape answer carries no cape";
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"cape\":{\"id\":" + std::to_string(chosen->integer_or("id", 0)) +
          ",\"name\":" + quote(chosen->string_or("name")) +
          ",\"url\":" + quote(chosen->string_or("url")) +
          ",\"sha256\":" + quote(chosen->string_or("sha256")) + "}}";
    return NEBULA_OK;
  }

  int32_t cape_delete(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string access = nebula::trim(args.string_or("accessToken"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (access.empty()) {
      error = "cape.delete needs the access token the service issued";
      return NEBULA_E_ARGUMENT;
    }
    std::string answer;
    const int32_t status =
        request("DELETE", base + "/v1/me/cape", access, "", "", answer, error);
    if (status != NEBULA_OK) return status;
    out = "{\"removed\":true}";
    return NEBULA_OK;
  }

  // -------------------------------------------------------------------------
  // The licence: the row the service holds, the seat this device takes, and the
  // five-minute ticket a launch is verified with. Every field name is the one
  // `skins/internal/httpapi/licence.go` writes, and the ticket is only carried
  // here — the signature is verified by Core, with the key the build pins.
  // -------------------------------------------------------------------------
  int32_t licence_status(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string access = nebula::trim(args.string_or("accessToken"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (access.empty()) {
      error = "licence.status needs the access token the service issued";
      return NEBULA_E_ARGUMENT;
    }
    std::string answer;
    const int32_t status = request("GET", base + "/v1/licence", access, "", "", answer, error);
    if (status != NEBULA_OK) return status;
    JsonValue document;
    if (!parse_answer(answer, document, error)) return NEBULA_E_INTEGRITY;
    if (!licence_shape(document, error)) return NEBULA_E_INTEGRITY;
    out = licence_json(document);
    return NEBULA_OK;
  }

  int32_t licence_activate(const JsonValue& args, std::string& out,
                           std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string access = nebula::trim(args.string_or("accessToken"));
    const std::string device = nebula::trim(args.string_or("deviceId"));
    const std::string name = nebula::trim(args.string_or("name"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (access.empty()) {
      error = "licence.activate needs the access token the service issued";
      return NEBULA_E_ARGUMENT;
    }
    if (!valid_device_id(device)) {
      error = "the device identifier is not one the service accepts";
      return NEBULA_E_ARGUMENT;
    }
    std::string body = "{\"deviceId\":" + quote(device) + ",\"name\":" +
                       quote(name.empty() ? "Nebula on this PC" : name) + "}";
    std::string answer;
    const int32_t status = request("POST", base + "/v1/licence/activate", access, body,
                                   "application/json", answer, error);
    if (status != NEBULA_OK) return status;
    JsonValue document;
    if (!parse_answer(answer, document, error)) return NEBULA_E_INTEGRITY;
    const JsonValue* licence_row = document.get("licence");
    if (licence_row == nullptr || !licence_row->is_object()) {
      error = "the activation answer carries no licence";
      return NEBULA_E_INTEGRITY;
    }
    if (!licence_shape(*licence_row, error)) return NEBULA_E_INTEGRITY;
    out = licence_json(*licence_row);
    return NEBULA_OK;
  }

  int32_t licence_revoke(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string access = nebula::trim(args.string_or("accessToken"));
    const std::string device = nebula::trim(args.string_or("deviceId"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (access.empty()) {
      error = "licence.revoke needs the access token the service issued";
      return NEBULA_E_ARGUMENT;
    }
    if (!valid_device_id(device)) {
      error = "the device identifier is not one the service accepts";
      return NEBULA_E_ARGUMENT;
    }
    const std::string body = "{\"deviceId\":" + quote(device) + "}";
    std::string answer;
    const int32_t status = request("POST", base + "/v1/licence/revoke", access, body,
                                   "application/json", answer, error);
    if (status != NEBULA_OK) return status;
    out = "{\"revoked\":true}";
    return NEBULA_OK;
  }

  int32_t licence_ticket(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    const std::string access = nebula::trim(args.string_or("accessToken"));
    const std::string device = nebula::trim(args.string_or("deviceId"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    if (access.empty()) {
      error = "licence.ticket needs the access token the service issued";
      return NEBULA_E_ARGUMENT;
    }
    if (!valid_device_id(device)) {
      error = "the device identifier is not one the service accepts";
      return NEBULA_E_ARGUMENT;
    }
    const std::string body = "{\"deviceId\":" + quote(device) + "}";
    std::string answer;
    const int32_t status = request("POST", base + "/v1/licence/ticket", access, body,
                                   "application/json", answer, error);
    if (status != NEBULA_OK) return status;
    JsonValue document;
    if (!parse_answer(answer, document, error)) return NEBULA_E_INTEGRITY;
    const std::string ticket = nebula::trim(document.string_or("ticket"));
    const int64_t expires_in = document.integer_or("expiresIn", 0);
    // A ticket is two base64url segments; anything else is not one this build
    // carries into a game folder, and an answer without a lifetime is not one a
    // launcher can schedule.
    if (ticket.size() < 3 || ticket.size() > 2048 || ticket.find('.') == std::string::npos ||
        expires_in <= 0) {
      error = "the ticket answer carries no ticket this build reads";
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"ticket\":" + quote(ticket) + ",\"expiresIn\":" + std::to_string(expires_in) + "}";
    return NEBULA_OK;
  }

  int32_t licence_key(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string base = trim_base(args.string_or("baseUrl"));
    if (!check_base(base, error)) return NEBULA_E_ARGUMENT;
    std::string answer;
    const int32_t status = request("GET", base + "/v1/licence/key", "", "", "", answer, error);
    if (status != NEBULA_OK) return status;
    JsonValue document;
    if (!parse_answer(answer, document, error)) return NEBULA_E_INTEGRITY;
    const std::string key = nebula::trim(document.string_or("key"));
    if (key.empty()) {
      error = "the service publishes no licence key";
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"key\":" + quote(key) + "}";
    return NEBULA_OK;
  }

  // The file the mod reads: <gamedir>/.nebula/licence.json, the shape the mod's
  // own `licence/Licence.java` reads. The device is the SHA-256 the ticket
  // names — never the identifier the launcher sent — and the ticket is the
  // service's, byte for byte. No key and no secret is written here.
  static int32_t licence_write(const JsonValue& args, std::string& out, std::string& error) {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    const std::string device = nebula::lower(nebula::trim(args.string_or("device")));
    const std::string ticket = nebula::trim(args.string_or("ticket"));
    if (game_dir.empty()) {
      error = "licence.write needs the game directory";
      return NEBULA_E_ARGUMENT;
    }
    if (!valid_hex_digest(device)) {
      error = "the device is not the SHA-256 the ticket names";
      return NEBULA_E_ARGUMENT;
    }
    if (ticket.size() < 3 || ticket.find('.') == std::string::npos) {
      error = "licence.write needs the ticket the service signed";
      return NEBULA_E_ARGUMENT;
    }
    const std::string folder = nebula::path_join(nebula::path_join(game_dir, ".nebula"),
                                                 "licence.json");
    std::error_code filesystem_error;
    std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(folder)),
                                        filesystem_error);
    if (filesystem_error) {
      error = "the game folder cannot be written: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
    const std::string body = "{\"schema\":1,\"device\":" + quote(device) +
                             ",\"ticket\":" + quote(ticket) + "}";
    const std::string temporary = folder + ".tmp";
    {
      std::ofstream stream(nebula::fs_path(temporary), std::ios::binary | std::ios::trunc);
      if (!stream) {
        error = "the licence cannot be written";
        return NEBULA_E_IO;
      }
      stream.write(body.data(), static_cast<std::streamsize>(body.size()));
      stream.put('\n');
      stream.flush();
      if (!stream) {
        error = "the licence was not written";
        return NEBULA_E_IO;
      }
    }
#ifdef _WIN32
    const std::filesystem::path from = nebula::fs_path(temporary);
    const std::filesystem::path to = nebula::fs_path(folder);
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) {
      std::filesystem::remove(nebula::fs_path(temporary), filesystem_error);
      error = "the licence could not be put in place";
      return NEBULA_E_IO;
    }
#else
    std::filesystem::rename(nebula::fs_path(temporary), nebula::fs_path(folder),
                            filesystem_error);
    if (filesystem_error) {
      std::filesystem::remove(nebula::fs_path(temporary), filesystem_error);
      error = "the licence could not be put in place";
      return NEBULA_E_IO;
    }
#endif
    out = "{\"path\":" + quote(folder) + ",\"bytes\":" + std::to_string(body.size() + 1) + "}";
    return NEBULA_OK;
  }

  static int32_t licence_remove(const JsonValue& args, std::string& out, std::string& error) {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    if (game_dir.empty()) {
      error = "licence.remove needs the game directory";
      return NEBULA_E_ARGUMENT;
    }
    const std::string folder = nebula::path_join(nebula::path_join(game_dir, ".nebula"),
                                                 "licence.json");
    std::error_code filesystem_error;
    const bool removed = std::filesystem::remove(nebula::fs_path(folder), filesystem_error);
    if (filesystem_error) {
      error = "the licence cannot be removed: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
    out = std::string("{\"removed\":") + (removed ? "true" : "false") + "}";
    return NEBULA_OK;
  }

  // The file the mod reads: <gamedir>/.nebula/nebula.json, one small document
  // naming the player's Nebula UUID, the Minecraft profile the player chose and
  // where the API answers. A temporary file is renamed onto it, so a power cut
  // leaves either the old file or the new one.
  //
  // The profile is optional: a caller that does not know it yet writes the
  // document with the UUID alone, and the mod then asks for the profile the
  // game is running under — which is the same one. No token and no secret is
  // ever written here.
  static int32_t client_write(const JsonValue& args, std::string& out, std::string& error) {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    const std::string uuid = nebula::lower(nebula::trim(args.string_or("nebulaUuid")));
    const std::string base = trim_base(args.string_or("apiBase"));
    const std::string nick = nebula::trim(args.string_or("minecraftNick"));
    if (game_dir.empty()) {
      error = "client.write needs the game directory";
      return NEBULA_E_ARGUMENT;
    }
    if (!valid_uuid(uuid)) {
      error = "the Nebula UUID is not a UUID: " + uuid;
      return NEBULA_E_ARGUMENT;
    }
    if (!nebula::starts_with(base, "https://")) {
      error = "the API base must be https: " + base;
      return NEBULA_E_ARGUMENT;
    }
    if (!nick.empty() && !valid_nick(nick)) {
      error = "the Minecraft profile is not a Minecraft name: " + nick;
      return NEBULA_E_ARGUMENT;
    }
    const std::string folder = nebula::path_join(nebula::path_join(game_dir, ".nebula"),
                                                 "nebula.json");
    std::error_code filesystem_error;
    std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(folder)),
                                        filesystem_error);
    if (filesystem_error) {
      error = "the game folder cannot be written: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
    std::string body = "{\"schema\":2,\"nebulaUuid\":" + quote(uuid) +
                       ",\"apiBase\":" + quote(base);
    if (!nick.empty()) {
      body += ",\"minecraftNick\":" + quote(nick);
    }
    body += "}";
    const std::string temporary = folder + ".tmp";
    {
      std::ofstream stream(nebula::fs_path(temporary), std::ios::binary | std::ios::trunc);
      if (!stream) {
        error = "the mod's settings cannot be written";
        return NEBULA_E_IO;
      }
      stream.write(body.data(), static_cast<std::streamsize>(body.size()));
      stream.put('\n');
      stream.flush();
      if (!stream) {
        error = "the mod's settings were not written";
        return NEBULA_E_IO;
      }
    }
#ifdef _WIN32
    const std::filesystem::path from = nebula::fs_path(temporary);
    const std::filesystem::path to = nebula::fs_path(folder);
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) {
      std::filesystem::remove(nebula::fs_path(temporary), filesystem_error);
      error = "the mod's settings could not be put in place";
      return NEBULA_E_IO;
    }
#else
    std::filesystem::rename(nebula::fs_path(temporary), nebula::fs_path(folder),
                             filesystem_error);
    if (filesystem_error) {
      std::filesystem::remove(nebula::fs_path(temporary), filesystem_error);
      error = "the mod's settings could not be put in place";
      return NEBULA_E_IO;
    }
#endif
    out = "{\"path\":" + quote(folder) + ",\"bytes\":" + std::to_string(body.size() + 1) + "}";
    return NEBULA_OK;
  }

  static int32_t client_remove(const JsonValue& args, std::string& out, std::string& error) {
    const std::string game_dir = nebula::trim(args.string_or("gameDir"));
    if (game_dir.empty()) {
      error = "client.remove needs the game directory";
      return NEBULA_E_ARGUMENT;
    }
    const std::string folder = nebula::path_join(nebula::path_join(game_dir, ".nebula"),
                                                 "nebula.json");
    std::error_code filesystem_error;
    const bool removed = std::filesystem::remove(nebula::fs_path(folder), filesystem_error);
    if (filesystem_error) {
      error = "the mod's settings cannot be removed: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
    out = std::string("{\"removed\":") + (removed ? "true" : "false") + "}";
    return NEBULA_OK;
  }

  // The answer's own shapes, so every command returns the same document for
  // the same skin, whatever endpoint it came from.
  static std::string skin_json(const JsonValue& skin) {
    return "{\"url\":" + quote(skin.string_or("url")) +
           ",\"sha256\":" + quote(skin.string_or("sha256")) +
           ",\"model\":" + quote(skin.string_or("model")) +
           ",\"width\":" + std::to_string(skin.integer_or("width", 0)) +
           ",\"height\":" + std::to_string(skin.integer_or("height", 0)) +
           ",\"updatedAt\":" + quote(skin.string_or("updatedAt")) +
           ",\"current\":" + (skin.bool_or("current", false) ? "true" : "false") + "}";
  }

  static std::string user_json(const JsonValue& user) {
    std::string out = "{\"uuid\":" + quote(user.string_or("uuid")) +
                      ",\"name\":" + quote(user.string_or("name")) +
                      ",\"accountType\":" + quote(user.string_or("accountType"));
    const JsonValue* skin = user.get("skin");
    out += skin != nullptr && skin->is_object() ? ",\"skin\":" + skin_json(*skin) : ",\"skin\":null";
    out += "}";
    return out;
  }

  // The module itself, from a static command: a command that talks to the
  // network needs the host, and the host belongs to the instance.

  static int32_t selftest(std::string& out, std::string& error);
};

int32_t Skins::selftest(std::string& out, std::string& error) {
  std::string failed;
  auto note = [&failed](bool ok, const char* name) {
    if (ok) return;
    if (!failed.empty()) failed += ", ";
    failed += name;
  };

  // base64, both ways, with a value whose length is not a multiple of three.
  const std::string source("\xfb\xff\x01" "nebula?", 10);
  std::string decoded;
  note(base64_decode(base64_encode(source), decoded) && decoded == source, "base64");
  note(base64_encode(std::string_view("\x00", 1)) == "AA==", "base64-one");
  note(!base64_decode("not base64!", decoded), "base64-refusal");

  // A PNG the checks accept and three they refuse: a text file, a 32x32 skin
  // and a file whose signature is right and whose IHDR is not.
  std::string png;
  png += static_cast<char>(0x89);
  png += "PNG\r\n";
  png += static_cast<char>(0x1A);
  png += '\n';
  auto be32 = [](std::string& target, uint32_t value) {
    target += static_cast<char>((value >> 24) & 0xFF);
    target += static_cast<char>((value >> 16) & 0xFF);
    target += static_cast<char>((value >> 8) & 0xFF);
    target += static_cast<char>(value & 0xFF);
  };
  be32(png, 13);
  png += "IHDR";
  be32(png, 64);
  be32(png, 32);
  png += static_cast<char>(8);
  png += static_cast<char>(6);
  png += static_cast<char>(0);
  png += static_cast<char>(0);
  png += static_cast<char>(0);
  // The IHDR checksum and the first byte of the next chunk: the size check
  // reads a whole file, not only the header.
  for (int i = 0; i < 5; ++i) png += '\0';
  int width = 0;
  int height = 0;
  note(png_size(png, width, height, error) && width == 64 && height == 32, "png");
  std::string text = "this is not a png at all, but it is long enough to be one";
  note(!png_size(text, width, height, error), "png-signature");
  std::string square = png;
  square[19] = static_cast<char>(32);
  square[23] = static_cast<char>(64);
  note(!png_size(square, width, height, error), "png-size");

  // The identifiers the API names.
  note(valid_uuid("7c9e6679-7425-40de-944b-e07fc1f90ae7"), "uuid");
  note(!valid_uuid("7c9e6679742540de944be07fc1f90ae7"), "uuid-no-dashes");
  note(!valid_uuid("not-a-uuid"), "uuid-refusal");
  note(valid_state("state-1_A"), "state");
  note(!valid_state("../start"), "state-refusal");

  // The address the launcher calls, and what it refuses. The API is a path on
  // the product's main domain: the distribution host keeps the releases.
  std::string base_error;
  note(check_base("https://nebula.xyz.ci/api/skins", base_error), "base");
  note(!check_base("http://nebula.xyz.ci/api/skins", base_error), "base-http");
  note(trim_base("https://example.test/api/skins///") == "https://example.test/api/skins",
       "base-trim");

  // The licence's own identifiers and answers: the shapes the service writes.
  note(valid_device_id("f0e1d2c3b4a5968778695a4b3c2d1e0f"), "licence-device");
  note(!valid_device_id("short"), "licence-device-short");
  note(!valid_device_id("a device with spaces"), "licence-device-space");
  note(valid_hex_digest(std::string(64, 'a')), "licence-digest");
  note(!valid_hex_digest(std::string(63, 'a')), "licence-digest-short");
  note(!valid_hex_digest(std::string(64, 'A')), "licence-digest-upper");
  JsonValue licence_answer;
  std::string licence_error;
  note(parse_answer("{\"status\":\"active\",\"seats\":2,\"devices\":[]}", licence_answer,
                    licence_error) &&
           licence_shape(licence_answer, licence_error) &&
           licence_json(licence_answer) == "{\"status\":\"active\",\"seats\":2,\"devices\":[]}",
       "licence-answer");
  note(parse_answer("{\"error\":\"licence_revoked\"}", licence_answer, licence_error) == false &&
           licence_error == "licence_revoked",
       "licence-refusal");
  note(parse_answer("{\"status\":\"something else\"}", licence_answer, licence_error) &&
           !licence_shape(licence_answer, licence_error),
       "licence-status-refusal");

  // The Minecraft profile the launcher writes for the game, and what it refuses.
  note(valid_nick("Notch"), "nick");
  note(valid_nick("nebula_client_1"), "nick-underscore");
  note(!valid_nick("not a name"), "nick-space");
  note(!valid_nick("abcdefghijklmnopq"), "nick-long");
  note(!valid_nick(""), "nick-empty");

  // The shape of a refusal: the service's sentence, not a number.
  JsonValue document;
  std::string parse_error;
  note(parse_answer("{\"error\":\"the skin is not 64x64\"}", document, parse_error) == false &&
           parse_error == "the skin is not 64x64",
       "refusal");
  note(parse_answer("{\"status\":\"pending\"}", document, parse_error) && document.is_object(),
       "answer");
  // A refusal's code is what the licence's states are read from, so it survives
  // the answer: a 403 of `licence_revoked` is that code, not a network error.
  note(refusal_reason("{\"error\":\"licence_revoked\",\"message\":\"x\"}", 403) ==
               "licence_revoked" &&
           refusal_reason("", 500) == "the Skins service answered 500",
       "refusal-code");

  if (!failed.empty()) {
    error = "failed: " + failed;
    return NEBULA_E_INTEGRITY;
  }
  out = "{\"module\":\"Nebula.Skins\",\"abi\":" + std::to_string(NEBULA_ABI_VERSION) +
        ",\"base64\":true,\"png\":true,\"licence\":true,\"api\":" +
        quote("https://nebula.xyz.ci/api/skins") + "}";
  return NEBULA_OK;
}

}  // namespace

NEBULA_EXPORTS(Skins)
