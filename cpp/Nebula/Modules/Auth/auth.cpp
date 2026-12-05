// Nebula.Auth: the Microsoft sign-in and the Minecraft chain behind it.
//
// The module owns exactly one thing: turning a player's Microsoft account into
// the Minecraft session the game is started with. It never shows a password
// form, and it never invents an endpoint: every address below is the one the
// registered application and the Minecraft launcher protocol use, and they are
// the same addresses the Go launcher used.
//
// The commands, all JSON in and JSON out through the module ABI:
//
//   selftest                          the RFC 7636 vector and the parsers
//   pkce                              {verifier, challenge} for one attempt
//   authorize.url {clientId,redirectUri,state,challenge,scope}
//                                     the page the system browser opens
//   token.exchange {clientId,code,redirectUri,verifier,scope}
//                                     a code for the Microsoft tokens
//   token.refresh {clientId,refreshToken,scope}
//                                     a refresh token for new tokens
//   chain {accessToken}               Xbox Live, XSTS, Minecraft Services,
//                                     the entitlement and the profile
//   loopback.start {port}            the listener on 127.0.0.1 only
//   loopback.wait {state,timeoutMs}   one answer from the browser
//   loopback.stop
//
// Nothing here writes a token to the log, and the loopback listener binds
// 127.0.0.1 only: no other machine can reach it.
#include "abi.hpp"
#include "hash.hpp"
#include "text.hpp"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
// winsock2.h leads: windows.h pulls in the old winsock.h otherwise, and the
// two cannot be in one translation unit.
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
#  include <bcrypt.h>
#endif

namespace {

using nebula::JsonValue;

// The addresses the Go launcher used, unchanged.
constexpr char kAuthorizeURL[] = "https://login.microsoftonline.com/consumers/oauth2/v2.0/authorize";
constexpr char kTokenURL[] = "https://login.microsoftonline.com/consumers/oauth2/v2.0/token";
constexpr char kXBLURL[] = "https://user.auth.xboxlive.com/user/authenticate";
constexpr char kXSTSURL[] = "https://xsts.auth.xboxlive.com/xsts/authorize";
constexpr char kMinecraftURL[] = "https://api.minecraftservices.com/authentication/login_with_xbox";
constexpr char kEntitlementURL[] = "https://api.minecraftservices.com/entitlements/mcstore";
constexpr char kProfileURL[] = "https://api.minecraftservices.com/minecraft/profile";
constexpr char kScope[] = "XboxLive.signin offline_access";

// Bounds: a token answer is small, and an attempt that never answers must not
// keep the launcher waiting forever.
constexpr size_t kMaxAnswerBytes = 1u << 20;
constexpr int kDefaultTimeoutMs = 120000;
constexpr int kMaxTimeoutMs = 600000;

// The page the browser is shown once Microsoft has answered: no script, no
// external resource, the same colours as the launcher.
constexpr char kCallbackPage[] =
    "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><title>Nebula</title>"
    "<style>body{background:#0a0e16;color:#edf2f8;font:15px \"Segoe UI\",Arial,sans-serif;"
    "display:grid;place-items:center;height:100vh;margin:0;text-align:center}"
    "h1{font-weight:300;letter-spacing:.24em;font-size:26px}p{color:#9aa7b8}</style>"
    "<h1>NEBULA</h1><p>The sign-in finished. You can close this page and return to the "
    "launcher.</p></html>";

// ---------------------------------------------------------------------------
// base64url, RFC 4648 §5 without padding: the alphabet PKCE uses.
// ---------------------------------------------------------------------------
std::string base64url_encode(std::string_view bytes) {
  static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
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
  } else if (i + 2 == bytes.size()) {
    const auto a = static_cast<unsigned char>(bytes[i]);
    const auto b = static_cast<unsigned char>(bytes[i + 1]);
    out += table[a >> 2];
    out += table[((a & 3) << 4) | (b >> 4)];
    out += table[(b & 15) << 2];
  }
  return out;
}

int base64url_value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '-') return 62;
  if (c == '_') return 63;
  return -1;
}

bool base64url_decode(std::string_view text, std::string& out) {
  out.clear();
  uint32_t buffer = 0;
  int bits = 0;
  for (char c : text) {
    if (c == '=') continue;
    const int value = base64url_value(c);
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

// A form body: application/x-www-form-urlencoded, where a space is "+" and
// every reserved character is percent-encoded. A token endpoint accepts no
// other shape.
std::string form_encode(std::string_view text) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : text) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
        c == '-' || c == '_' || c == '.' || c == '~') {
      out += static_cast<char>(c);
    } else if (c == ' ') {
      out += '+';
    } else {
      out += '%';
      out += hex[(c >> 4) & 0xF];
      out += hex[c & 0xF];
    }
  }
  return out;
}

// The same escaping the browser sends in a query string, decoded: a code can
// arrive with %XX in it.
bool form_decode(std::string_view text, std::string& out) {
  out.clear();
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '+') {
      out += ' ';
      continue;
    }
    if (text[i] != '%') {
      out += text[i];
      continue;
    }
    if (i + 2 >= text.size()) return false;
    const auto high = static_cast<unsigned char>(text[i + 1]);
    const auto low = static_cast<unsigned char>(text[i + 2]);
    auto digit = [](unsigned char c) -> int {
      if (c >= '0' && c <= '9') return c - '0';
      if (c >= 'a' && c <= 'f') return c - 'a' + 10;
      if (c >= 'A' && c <= 'F') return c - 'A' + 10;
      return -1;
    };
    const int first = digit(high);
    const int second = digit(low);
    if (first < 0 || second < 0) return false;
    out += static_cast<char>((first << 4) | second);
    i += 2;
  }
  return true;
}

// A form query, read into pairs: "a=1&b=2" -> {{"a","1"},{"b","2"}}.
void parse_query(std::string_view query, std::vector<std::pair<std::string, std::string>>& out) {
  out.clear();
  size_t start = 0;
  while (start <= query.size()) {
    const size_t next = query.find('&', start);
    const std::string_view pair =
        query.substr(start, next == std::string_view::npos ? std::string_view::npos : next - start);
    if (!pair.empty()) {
      const size_t equals = pair.find('=');
      const std::string_view name = equals == std::string_view::npos ? pair : pair.substr(0, equals);
      const std::string_view value =
          equals == std::string_view::npos ? std::string_view{} : pair.substr(equals + 1);
      std::string decoded_name;
      std::string decoded_value;
      if (form_decode(name, decoded_name) && form_decode(value, decoded_value)) {
        out.emplace_back(decoded_name, decoded_value);
      }
    }
    if (next == std::string_view::npos) break;
    start = next + 1;
  }
}

std::string query_value(const std::vector<std::pair<std::string, std::string>>& pairs,
                        std::string_view name) {
  for (const auto& pair : pairs) {
    if (pair.first == name) return pair.second;
  }
  return {};
}

// ---------------------------------------------------------------------------
// The answers, read through one place each: a field that is missing or of the
// wrong type is a broken answer, never a random value.
// ---------------------------------------------------------------------------
bool parse_token_answer(const std::string& text, std::string& access_token,
                        std::string& refresh_token, int64_t& expires_in, std::string& error) {
  const auto document = nebula::parse_json(text, nullptr);
  if (!document || !document->is_object()) {
    error = "the token answer is not a JSON object";
    return false;
  }
  if (!document->string_or("error").empty()) {
    error = document->string_or("error") + ": " + document->string_or("error_description");
    return false;
  }
  access_token = document->string_or("access_token");
  refresh_token = document->string_or("refresh_token");
  expires_in = document->integer_or("expires_in", 0);
  if (access_token.empty()) {
    error = "the token answer carries no access token";
    return false;
  }
  return true;
}

bool parse_xbl(const std::string& text, std::string& token, std::string& user_hash,
               std::string& error) {
  const auto document = nebula::parse_json(text, nullptr);
  if (!document || !document->is_object()) {
    error = "the Xbox Live answer is not a JSON object";
    return false;
  }
  token = document->string_or("Token");
  const JsonValue* claims = document->get("DisplayClaims");
  if (token.empty() || claims == nullptr || !claims->is_object()) {
    error = "the Xbox Live answer carries no token";
    return false;
  }
  const JsonValue* xui = claims->get("xui");
  if (xui == nullptr || !xui->is_array() || xui->array.empty() || !xui->array[0].is_object()) {
    error = "the Xbox Live answer carries no user hash";
    return false;
  }
  user_hash = xui->array[0].string_or("uhs");
  if (user_hash.empty()) {
    error = "the Xbox Live answer carries no user hash";
    return false;
  }
  return true;
}

bool parse_xsts(const std::string& text, std::string& token, int64_t& xerr, std::string& error) {
  const auto document = nebula::parse_json(text, nullptr);
  if (!document || !document->is_object()) {
    error = "the XSTS answer is not a JSON object";
    return false;
  }
  xerr = document->integer_or("XErr", 0);
  token = document->string_or("Token");
  if (token.empty()) {
    error = "the XSTS answer carries no token";
    return false;
  }
  return true;
}

bool parse_minecraft(const std::string& text, std::string& token, int64_t& expires_in,
                     std::string& error) {
  const auto document = nebula::parse_json(text, nullptr);
  if (!document || !document->is_object()) {
    error = "the Minecraft answer is not a JSON object";
    return false;
  }
  token = document->string_or("access_token");
  expires_in = document->integer_or("expires_in", 0);
  if (token.empty()) {
    error = "the Minecraft answer carries no token";
    return false;
  }
  return true;
}

// A UUID with dashes, from one with or without them; a profile whose id is not
// a UUID is a broken answer.
bool normalise_uuid(std::string_view raw, std::string& out) {
  std::string clean;
  for (char c : raw) {
    if (c == '-') continue;
    if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
    clean += c;
  }
  if (!nebula::is_hex_digest(clean, 16)) return false;
  out = clean.substr(0, 8) + "-" + clean.substr(8, 4) + "-" + clean.substr(12, 4) + "-" +
        clean.substr(16, 4) + "-" + clean.substr(20, 12);
  return true;
}

// The address of the one ACTIVE texture of a profile's list: the skin's list is
// `skins` and the cape's is `capes`, and a list this build cannot read leaves
// the address empty rather than believed.
void texture_url(const JsonValue* list, std::string& url) {
  url.clear();
  if (list == nullptr || !list->is_array()) return;
  for (const JsonValue& entry : list->array) {
    if (!entry.is_object()) continue;
    if (!nebula::equal_fold(nebula::trim(entry.string_or("state")), "ACTIVE")) continue;
    const std::string address = nebula::trim(entry.string_or("url"));
    if (nebula::starts_with(address, "https://")) {
      url = address;
      break;
    }
  }
}

bool parse_profile(const std::string& text, std::string& uuid, std::string& name,
                   std::string& skin, std::string& cape, std::string& error) {
  const auto document = nebula::parse_json(text, nullptr);
  if (!document || !document->is_object()) {
    error = "the profile answer is not a JSON object";
    return false;
  }
  if (!normalise_uuid(document->string_or("id"), uuid)) {
    error = "the profile UUID is not a UUID";
    return false;
  }
  name = nebula::trim(document->string_or("name"));
  if (name.empty()) {
    error = "the profile carries no name";
    return false;
  }
  texture_url(document->get("skins"), skin);
  texture_url(document->get("capes"), cape);
  return true;
}

bool parse_entitlement(const std::string& text, bool& entitled, std::string& error) {
  const auto document = nebula::parse_json(text, nullptr);
  if (!document || !document->is_object()) {
    error = "the entitlements answer is not a JSON object";
    return false;
  }
  const JsonValue* items = document->get("items");
  entitled = false;
  if (items != nullptr && items->is_array()) {
    for (const JsonValue& entry : items->array) {
      if (!entry.is_object()) continue;
      const std::string name = nebula::lower(nebula::trim(entry.string_or("name")));
      if (name == "product_minecraft" || name == "game_minecraft" ||
          name == "product_minecraft_bedrock") {
        entitled = true;
        break;
      }
    }
  }
  return true;
}

bool uuid_text(std::string_view text) {
  std::string uuid;
  return normalise_uuid(text, uuid);
}

// The redirect a loopback sign-in may name: http on the loopback name and a
// port, and nothing else. "http://localhost.example/cb" starts with the same
// letters and is somebody else's host, so the host is read rather than a prefix
// being trusted.
bool loopback_redirect(std::string_view redirect) {
  std::string prefix;
  if (nebula::starts_with(redirect, "http://localhost:")) {
    prefix = "http://localhost:";
  } else if (nebula::starts_with(redirect, "http://127.0.0.1:")) {
    prefix = "http://127.0.0.1:";
  } else {
    return false;
  }
  const std::string port = std::string(redirect.substr(prefix.size()));
  if (port.empty() || port.size() > 5) return false;
  for (char c : port) {
    if (c < '0' || c > '9') return false;
  }
  const int number = std::atoi(port.c_str());
  return number >= 1 && number <= 65535;
}

class Auth final : public nebula::Module {
 public:
  using Module::Module;

  static const NebulaModuleInfo& info() {
    static const NebulaDep dependencies[] = {
        {NEBULA_LIT("Nebula.Network"), NEBULA_LIT("1.0.0")},
    };
    static const NebulaModuleInfo value = {sizeof(NebulaModuleInfo),
                                          NEBULA_ABI_VERSION,
                                          NEBULA_LIT("Nebula.Auth"),
                                          NEBULA_LIT("1.0.0"),
                                          NEBULA_LIT("1.0.0"),
                                          1,
                                          dependencies,
                                          0,
                                          NEBULA_LIT("Nebula.Auth")};
    return value;
  }

  int32_t handle(const std::string& command, const std::string& args, std::string& out,
                 std::string& error) override {
    if (command == "selftest") return selftest(out, error);
    if (command == "loopback.stop") return loopback_stop(out);
    std::string parse_error;
    const auto document = nebula::parse_json(args, &parse_error);
    if (!document || !document->is_object()) {
      error = "the arguments are not a JSON object: " + parse_error;
      return NEBULA_E_ARGUMENT;
    }
    if (command == "pkce") return pkce_command(out, error);
    if (command == "authorize.url") return authorize_url(*document, out, error);
    if (command == "token.exchange") return token_exchange(*document, out, error);
    if (command == "token.refresh") return token_refresh(*document, out, error);
    if (command == "chain") return chain(*document, out, error);
    if (command == "loopback.start") return loopback_start(*document, out, error);
    if (command == "loopback.wait") return loopback_wait(*document, out, error);
    error = "unknown command " + command;
    return NEBULA_E_NOT_FOUND;
  }

 private:
  // -------------------------------------------------------------------------
  // Microsoft, through Nebula.Network
  // -------------------------------------------------------------------------
  int32_t call_network(const std::string& method, const std::string& url,
                       const std::string& headers, const std::string& body, std::string& answer,
                       std::string& error) const {
    if (!host().available("Nebula.Network")) {
      error = "the sign-in needs Nebula.Network, which is not loaded";
      return NEBULA_E_STATE;
    }
    std::string arguments = "{\"method\":" + nebula::json_quote(method) +
                            ",\"url\":" + nebula::json_quote(url) +
                            ",\"headers\":" + headers + ",\"body\":" + nebula::json_quote(body) +
                            ",\"maxBytes\":" + std::to_string(kMaxAnswerBytes) + "}";
    std::string raw;
    const int32_t status = host().call("Nebula.Network", "http.request", arguments, raw);
    if (status != NEBULA_OK) {
      error = "Nebula.Network refused the request: " + raw;
      return status;
    }
    const auto document = nebula::parse_json(raw, nullptr);
    if (!document || !document->is_object()) {
      error = "Nebula.Network answered without a body";
      return NEBULA_E_STATE;
    }
    // The body is kept whatever the status: an OAuth refusal is a document with
    // `error` in it, and the caller reads that document rather than a number.
    answer = document->string_or("body");
    const int64_t code = document->integer_or("status", 0);
    if (code < 200 || code >= 300) {
      error = "the service answered " + std::to_string(code) + ": " + answer;
      return NEBULA_E_NETWORK;
    }
    return NEBULA_OK;
  }

  // The token endpoint's refusal: `invalid_grant` is "sign in again" and
  // anything else is a failure to retry. Reading the endpoint's own document is
  // what makes an expired session and a broken network two different answers.
  static int32_t token_refusal(const std::string& body) {
    return body.find("invalid_grant") != std::string::npos ? NEBULA_E_NOT_FOUND
                                                          : NEBULA_E_NETWORK;
  }

  // The token endpoint: a form POST, and the only place a code or a refresh
  // token is sent.
  int32_t token_request(const std::string& client_id, const std::string& form,
                        std::string& out, std::string& error) const {
    const std::string headers = "{\"Content-Type\":\"application/x-www-form-urlencoded\","
                                "\"Accept\":\"application/json\"}";
    std::string answer;
    const int32_t status = call_network("POST", kTokenURL, headers, form, answer, error);
    if (status != NEBULA_OK) return token_refusal(answer);
    std::string access_token;
    std::string refresh_token;
    int64_t expires_in = 0;
    if (!parse_token_answer(answer, access_token, refresh_token, expires_in, error)) {
      return NEBULA_E_NETWORK;
    }
    out = "{\"accessToken\":" + nebula::json_quote(access_token) +
          ",\"refreshToken\":" + nebula::json_quote(refresh_token) +
          ",\"expiresIn\":" + std::to_string(expires_in) +
          ",\"clientId\":" + nebula::json_quote(client_id) + "}";
    return NEBULA_OK;
  }

  static int32_t pkce_command(std::string& out, std::string& error) {
#ifdef _WIN32
    unsigned char raw[32] = {0};
    if (BCryptGenRandom(nullptr, raw, sizeof(raw), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
      error = "Windows refused to generate random bytes";
      return NEBULA_E_STATE;
    }
    // The OAuth state is its own unguessable value, not a slice of the public
    // code challenge: the challenge is in the URL the browser opens, and a
    // callback can only be trusted when the state was never shown with it.
    unsigned char state_raw[24] = {0};
    if (BCryptGenRandom(nullptr, state_raw, sizeof(state_raw), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
      error = "Windows refused to generate random bytes";
      return NEBULA_E_STATE;
    }
    const std::string verifier = base64url_encode(
        std::string_view(reinterpret_cast<const char*>(raw), sizeof(raw)));
    uint8_t digest[32];
    nebula::Sha256 hash;
    hash.update(verifier.data(), verifier.size());
    hash.final(digest);
    const std::string challenge =
        base64url_encode(std::string_view(reinterpret_cast<const char*>(digest), sizeof(digest)));
    const std::string state =
        base64url_encode(std::string_view(reinterpret_cast<const char*>(state_raw), sizeof(state_raw)));
    out = "{\"verifier\":" + nebula::json_quote(verifier) +
          ",\"challenge\":" + nebula::json_quote(challenge) +
          ",\"state\":" + nebula::json_quote(state) + "}";
    return NEBULA_OK;
#else
    error = "generating a verifier needs Windows' random source; this build is not Windows";
    return NEBULA_E_UNSUPPORTED;
#endif
  }

  static int32_t authorize_url(const JsonValue& args, std::string& out, std::string& error) {
    const std::string client_id = nebula::trim(args.string_or("clientId"));
    const std::string redirect = nebula::trim(args.string_or("redirectUri"));
    const std::string state = args.string_or("state");
    const std::string challenge = nebula::trim(args.string_or("challenge"));
    if (!uuid_text(client_id)) {
      error = "the client id is not an application id: " + client_id;
      return NEBULA_E_ARGUMENT;
    }
    if (!loopback_redirect(redirect)) {
      error = "the redirect must be the registered http://localhost:<port> loopback: " + redirect;
      return NEBULA_E_ARGUMENT;
    }
    if (state.empty() || challenge.empty()) {
      error = "authorize.url needs a state and a code challenge";
      return NEBULA_E_ARGUMENT;
    }
    std::string scope = nebula::trim(args.string_or("scope"));
    if (scope.empty()) scope = kScope;
    std::string url = kAuthorizeURL;
    url += "?client_id=" + form_encode(client_id);
    url += "&response_type=code";
    url += "&redirect_uri=" + form_encode(redirect);
    url += "&response_mode=query";
    url += "&scope=" + form_encode(scope);
    url += "&state=" + form_encode(state);
    url += "&code_challenge=" + form_encode(challenge);
    url += "&code_challenge_method=S256";
    url += "&prompt=select_account";
    out = "{\"url\":" + nebula::json_quote(url) + "}";
    return NEBULA_OK;
  }

  int32_t token_exchange(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string client_id = nebula::trim(args.string_or("clientId"));
    const std::string code = args.string_or("code");
    const std::string redirect = nebula::trim(args.string_or("redirectUri"));
    const std::string verifier = nebula::trim(args.string_or("verifier"));
    if (!uuid_text(client_id)) {
      error = "the client id is not an application id: " + client_id;
      return NEBULA_E_ARGUMENT;
    }
    if (code.empty() || redirect.empty() || verifier.empty()) {
      error = "token.exchange needs the code, the redirect and the verifier";
      return NEBULA_E_ARGUMENT;
    }
    std::string scope = nebula::trim(args.string_or("scope"));
    if (scope.empty()) scope = kScope;
    std::string form = "client_id=" + form_encode(client_id);
    form += "&grant_type=authorization_code";
    form += "&code=" + form_encode(code);
    form += "&redirect_uri=" + form_encode(redirect);
    form += "&scope=" + form_encode(scope);
    form += "&code_verifier=" + form_encode(verifier);
    return token_request(client_id, form, out, error);
  }

  int32_t token_refresh(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string client_id = nebula::trim(args.string_or("clientId"));
    const std::string refresh_token = nebula::trim(args.string_or("refreshToken"));
    if (!uuid_text(client_id)) {
      error = "the client id is not an application id: " + client_id;
      return NEBULA_E_ARGUMENT;
    }
    if (refresh_token.empty()) {
      error = "token.refresh needs a refresh token";
      return NEBULA_E_ARGUMENT;
    }
    std::string scope = nebula::trim(args.string_or("scope"));
    if (scope.empty()) scope = kScope;
    std::string form = "client_id=" + form_encode(client_id);
    form += "&grant_type=refresh_token";
    form += "&refresh_token=" + form_encode(refresh_token);
    form += "&scope=" + form_encode(scope);
    const int32_t status = token_request(client_id, form, out, error);
    if (status != NEBULA_OK) return status;
    // Microsoft rotates refresh tokens and does not always answer with a new
    // one: the old token stays valid, so it is kept rather than emptied.
    const auto answer = nebula::parse_json(out, nullptr);
    if (answer && answer->string_or("refreshToken").empty()) {
      out = "{\"accessToken\":" + nebula::json_quote(answer->string_or("accessToken")) +
            ",\"refreshToken\":" + nebula::json_quote(refresh_token) +
            ",\"expiresIn\":" + std::to_string(answer->integer_or("expiresIn", 0)) +
            ",\"clientId\":" + nebula::json_quote(client_id) + "}";
    }
    return NEBULA_OK;
  }

  // -------------------------------------------------------------------------
  // The chain: Microsoft token -> Xbox Live -> XSTS -> Minecraft -> profile
  // -------------------------------------------------------------------------
  int32_t chain(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string microsoft_token = nebula::trim(args.string_or("accessToken"));
    if (microsoft_token.empty()) {
      error = "chain needs the Microsoft access token";
      return NEBULA_E_ARGUMENT;
    }
    const std::string json_headers = "{\"Content-Type\":\"application/json\","
                                     "\"Accept\":\"application/json\"}";

    // Xbox Live: the Microsoft token proves who the player is to Xbox.
    std::string body = "{\"Properties\":{\"AuthMethod\":\"RPS\","
                       "\"SiteName\":\"user.auth.xboxlive.com\",\"RpsTicket\":\"d=" +
                       microsoft_token +
                       "\"},\"RelyingParty\":\"http://auth.xboxlive.com\",\"TokenType\":\"JWT\"}";
    std::string answer;
    int32_t status = call_network("POST", kXBLURL, json_headers, body, answer, error);
    if (status != NEBULA_OK) return status;
    std::string xbl_token;
    std::string user_hash;
    if (!parse_xbl(answer, xbl_token, user_hash, error)) return NEBULA_E_INTEGRITY;

    // XSTS: the Xbox Live token, authorised for Minecraft Services.
    body = "{\"Properties\":{\"SandboxId\":\"RETAIL\",\"UserTokens\":[" +
           nebula::json_quote(xbl_token) +
           "]},\"RelyingParty\":\"rp://api.minecraftservices.com/\",\"TokenType\":\"JWT\"}";
    status = call_network("POST", kXSTSURL, json_headers, body, answer, error);
    if (status != NEBULA_OK) return status;
    std::string xsts_token;
    int64_t xerr = 0;
    if (!parse_xsts(answer, xsts_token, xerr, error)) {
      // The two refusals are different, and the player can act on both: an
      // account with no Xbox profile, and a child account an adult must
      // approve. Neither is a wrong password.
      if (xerr == 2148916233) {
        error = "this Microsoft account has no Xbox profile";
      } else if (xerr == 2148916238) {
        error = "this is a child account, and an adult in its family must approve it";
      }
      return NEBULA_E_ARGUMENT;
    }

    // Minecraft Services: the XSTS token becomes a Minecraft session token.
    body = "{\"identityToken\":" + nebula::json_quote("XBL3.0 x=" + user_hash + ";" + xsts_token) +
           "}";
    status = call_network("POST", kMinecraftURL, json_headers, body, answer, error);
    if (status != NEBULA_OK) return status;
    std::string minecraft_token;
    int64_t expires_in = 0;
    if (!parse_minecraft(answer, minecraft_token, expires_in, error)) {
      if (answer.find("app registration") != std::string::npos) {
        error = "the application is not approved for Minecraft Services";
      }
      return NEBULA_E_INTEGRITY;
    }

    // The entitlement: a successful sign-in proves nothing about ownership.
    const std::string bearer = "{\"Accept\":\"application/json\",\"Authorization\":" +
                               nebula::json_quote("Bearer " + minecraft_token) + "}";
    status = call_network("GET", kEntitlementURL, bearer, "", answer, error);
    if (status != NEBULA_OK) return status;
    bool entitled = false;
    if (!parse_entitlement(answer, entitled, error)) return NEBULA_E_INTEGRITY;
    if (!entitled) {
      error = "this account does not own Minecraft Java Edition";
      return NEBULA_E_ARGUMENT;
    }

    // The profile: the name, the UUID, the skin and the cape Mojang draws for
    // this account, which are the ones a Microsoft-account launch passes on.
    status = call_network("GET", kProfileURL, bearer, "", answer, error);
    if (status != NEBULA_OK) return status;
    std::string uuid;
    std::string name;
    std::string skin;
    std::string cape;
    if (!parse_profile(answer, uuid, name, skin, cape, error)) return NEBULA_E_INTEGRITY;

    out = "{\"profile\":{\"id\":" + nebula::json_quote(uuid) + ",\"name\":" +
          nebula::json_quote(name) + ",\"skin\":" + nebula::json_quote(skin) +
          ",\"cape\":" + nebula::json_quote(cape) +
          "},\"minecraft\":{\"token\":" + nebula::json_quote(minecraft_token) +
          ",\"expiresIn\":" + std::to_string(expires_in) + "},\"xuid\":" +
          nebula::json_quote(user_hash) + ",\"entitled\":true}";
    return NEBULA_OK;
  }

  // -------------------------------------------------------------------------
  // The loopback listener the browser answers on
  // -------------------------------------------------------------------------
  static int32_t loopback_start(const JsonValue& args, std::string& out, std::string& error) {
#ifdef _WIN32
    const int64_t wanted = args.integer_or("port", 0);
    if (wanted < 0 || wanted > 65535) {
      error = "the port is not a port";
      return NEBULA_E_ARGUMENT;
    }
    // One listener at a time: a second attempt replaces the first, and the
    // caller's wait belongs to the attempt it started.
    if (active_server != INVALID_SOCKET) {
      ::closesocket(active_server);
      active_server = INVALID_SOCKET;
      WSACleanup();
    }
    loopback_cancel = false;
    loopback_waiting = false;
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
      error = "Winsock did not start";
      return NEBULA_E_STATE;
    }
    const SOCKET listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET) {
      WSACleanup();
      error = "the loopback listener cannot be created";
      return NEBULA_E_STATE;
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<u_short>(wanted));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
        ::listen(listener, 1) != 0) {
      ::closesocket(listener);
      WSACleanup();
      error = "the loopback listener cannot bind 127.0.0.1:" + std::to_string(wanted);
      return NEBULA_E_STATE;
    }
    sockaddr_in bound{};
    int length = sizeof(bound);
    if (::getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &length) != 0) {
      ::closesocket(listener);
      WSACleanup();
      error = "the loopback listener has no port";
      return NEBULA_E_STATE;
    }
    active_server = listener;
    const int port = ntohs(bound.sin_port);
    out = "{\"port\":" + std::to_string(port) +
          ",\"redirectUri\":" + nebula::json_quote("http://localhost:" + std::to_string(port)) +
          "}";
    return NEBULA_OK;
#else
    (void)args;
    error = "the loopback listener uses Winsock; this build is not Windows";
    return NEBULA_E_UNSUPPORTED;
#endif
  }

  static int32_t loopback_wait(const JsonValue& args, std::string& out, std::string& error) {
    const std::string want = args.string_or("state");
    if (want.empty()) {
      error = "loopback.wait needs the state the answer must carry";
      return NEBULA_E_ARGUMENT;
    }
    int64_t timeout = args.integer_or("timeoutMs", kDefaultTimeoutMs);
    if (timeout < 1000) timeout = 1000;
    if (timeout > kMaxTimeoutMs) timeout = kMaxTimeoutMs;
#ifdef _WIN32
    // The flag is set before the listener is read: a cancel arriving between
    // the two must not close a socket this call is about to select on.
    loopback_waiting = true;
    if (active_server == INVALID_SOCKET) {
      loopback_waiting = false;
      error = "no loopback listener is open";
      return NEBULA_E_STATE;
    }
    // One answer, and the listener is closed whatever happens: a code can
    // never be read twice through it.
    struct Closer {
      ~Closer() {
        loopback_waiting = false;
        if (active_server != INVALID_SOCKET) {
          ::closesocket(active_server);
          active_server = INVALID_SOCKET;
          WSACleanup();
        }
      }
    } closer;
    // The wait is sliced so a cancel from the window is noticed: a single
    // select() for ten minutes kept the worker (and the next sign-in) waiting
    // long after the player had pressed Cancel.
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeout);
    for (;;) {
      if (loopback_cancel) {
        error = "the sign-in was cancelled";
        return NEBULA_E_CANCELLED;
      }
      fd_set set;
      FD_ZERO(&set);
      FD_SET(active_server, &set);
      timeval slice{};
      slice.tv_sec = 0;
      slice.tv_usec = 200 * 1000;
      const int ready = ::select(0, &set, nullptr, nullptr, &slice);
      if (ready > 0) break;
      if (ready < 0) {
        error = "the loopback listener stopped";
        return NEBULA_E_STATE;
      }
      if (GetTickCount64() >= deadline) {
        error = "the browser did not answer within " + std::to_string(timeout) + " ms";
        return NEBULA_E_CANCELLED;
      }
    }
    const SOCKET client = ::accept(active_server, nullptr, nullptr);
    if (client == INVALID_SOCKET) {
      error = "the answer cannot be accepted";
      return NEBULA_E_STATE;
    }
    std::string request;
    char buffer[2048];
    for (;;) {
      const int read = ::recv(client, buffer, sizeof(buffer), 0);
      if (read <= 0) break;
      request.append(buffer, static_cast<size_t>(read));
      if (request.find("\r\n\r\n") != std::string::npos || request.size() > 16 * 1024) break;
    }
    // The request line: GET /?code=...&state=... HTTP/1.1
    std::string target;
    const size_t first = request.find(' ');
    if (first != std::string::npos) {
      const size_t second = request.find(' ', first + 1);
      if (second != std::string::npos) target = request.substr(first + 1, second - first - 1);
    }
    const size_t question = target.find('?');
    std::vector<std::pair<std::string, std::string>> pairs;
    if (question != std::string::npos) parse_query(target.substr(question + 1), pairs);
    const std::string code = query_value(pairs, "code");
    const std::string state = query_value(pairs, "state");
    const std::string problem = query_value(pairs, "error");

    std::string page = "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                       "Content-Length: " +
                       std::to_string(std::strlen(kCallbackPage)) +
                       "\r\nConnection: close\r\n\r\n" + kCallbackPage;
    ::send(client, page.data(), static_cast<int>(page.size()), 0);
    ::closesocket(client);

    if (!problem.empty()) {
      const std::string description = query_value(pairs, "error_description");
      if (problem == "access_denied" || problem == "consent_required" ||
          problem == "interaction_required" || problem == "login_required") {
        error = "the sign-in was cancelled in the browser";
        return NEBULA_E_CANCELLED;
      }
      error = "Microsoft refused the sign-in: " + problem + " " + description;
      return NEBULA_E_ARGUMENT;
    }
    if (!nebula::constant_time_equal(state, want)) {
      error = "the answer carries another state than this attempt";
      return NEBULA_E_INTEGRITY;
    }
    if (code.empty()) {
      error = "the answer carries no code";
      return NEBULA_E_ARGUMENT;
    }
    out = "{\"code\":" + nebula::json_quote(code) + "}";
    return NEBULA_OK;
#else
    (void)args;
    (void)want;
    error = "the loopback listener uses Winsock; this build is not Windows";
    return NEBULA_E_UNSUPPORTED;
#endif
  }

  static int32_t loopback_stop(std::string& out) {
#ifdef _WIN32
    // The wait owns the listener and closes it when it sees this flag; closing
    // it from here would race with the select() that is using it.
    loopback_cancel = true;
#endif
    out = "{\"stopped\":true}";
    return NEBULA_OK;
  }

  // -------------------------------------------------------------------------
  // selftest: the published vector and the parsers, with no network at all
  // -------------------------------------------------------------------------
  static int32_t selftest(std::string& out, std::string& error) {
    std::string failed;
    auto note = [&failed](bool ok, const char* name) {
      if (ok) return;
      if (!failed.empty()) failed += ", ";
      failed += name;
    };

    // RFC 7636 Appendix B: the verifier and the S256 challenge it produces.
    uint8_t digest[32];
    nebula::Sha256 hash;
    const std::string_view verifier = "dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk";
    hash.update(verifier.data(), verifier.size());
    hash.final(digest);
    const std::string challenge =
        base64url_encode(std::string_view(reinterpret_cast<const char*>(digest), sizeof(digest)));
    note(challenge == "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM", "pkce");

    // base64url round trip, with the alphabet's two characters and a value
    // whose length is not a multiple of three.
    const std::string source("\xfb\xff\x01" "nebula?", 10);
    std::string decoded;
    note(base64url_decode(base64url_encode(source), decoded) && decoded == source, "base64url");
    note(base64url_encode(std::string_view("\x00", 1)) == "AA", "base64url-one-byte");

    // The form body: a space and a reserved character are encoded, which is
    // what the token endpoint requires.
    note(form_encode("a b&c=d") == "a+b%26c%3Dd", "form");
    std::string round;
    note(form_decode("a+b%26c%3Dd", round) && round == "a b&c=d", "form-decode");

    // A query, read the way the browser sends it.
    std::vector<std::pair<std::string, std::string>> pairs;
    parse_query("code=abc%2B1&state=s", pairs);
    note(query_value(pairs, "code") == "abc+1" && query_value(pairs, "state") == "s", "query");

    // The answers, with one fixture each.
    std::string token;
    std::string refresh;
    int64_t expires = 0;
    note(parse_token_answer(
             "{\"access_token\":\"a\",\"refresh_token\":\"r\",\"expires_in\":3600}", token, refresh,
             expires, error) &&
             token == "a" && refresh == "r" && expires == 3600,
         "token");
    note(!parse_token_answer("{\"error\":\"invalid_grant\"}", token, refresh, expires, error),
         "token-error");
    // An expired session and a broken network are two answers: the endpoint's
    // own `invalid_grant` says "sign in again", and anything else is retried.
    note(token_refusal("{\"error\":\"invalid_grant\"}") == NEBULA_E_NOT_FOUND &&
             token_refusal("") == NEBULA_E_NETWORK,
         "token-refusal");
    std::string user_hash;
    note(parse_xbl("{\"Token\":\"x\",\"DisplayClaims\":{\"xui\":[{\"uhs\":\"u\"}]}}", token,
                   user_hash, error) &&
             token == "x" && user_hash == "u",
         "xbl");
    note(!parse_xbl("{\"Token\":\"x\"}", token, user_hash, error), "xbl-no-claims");
    int64_t xerr = 0;
    note(parse_xsts("{\"Token\":\"s\"}", token, xerr, error) && token == "s" && xerr == 0, "xsts");
    note(parse_xsts("{\"Token\":\"\",\"XErr\":2148916233}", token, xerr, error) == false &&
             xerr == 2148916233,
         "xsts-error");
    note(parse_minecraft("{\"access_token\":\"m\",\"expires_in\":86400}", token, expires, error) &&
             token == "m" && expires == 86400,
         "minecraft");
    bool entitled = false;
    note(parse_entitlement("{\"items\":[{\"name\":\"product_minecraft\"}]}", entitled, error) &&
             entitled,
         "entitlement");
    note(parse_entitlement("{\"items\":[{\"name\":\"product_other\"}]}", entitled, error) &&
             !entitled,
         "entitlement-none");
    std::string uuid;
    std::string name;
    std::string skin;
    std::string cape;
    note(parse_profile(
             "{\"id\":\"069a79f444e94726a5befca90e38aaf5\",\"name\":\"Notch\","
             "\"skins\":[{\"state\":\"ACTIVE\",\"url\":\"https://textures.minecraft.net/skin\"}],"
             "\"capes\":[{\"state\":\"ACTIVE\",\"url\":\"https://textures.minecraft.net/cape\"},"
             "{\"state\":\"INACTIVE\",\"url\":\"https://textures.minecraft.net/old\"}]}",
             uuid, name, skin, cape, error) &&
             uuid == "069a79f4-44e9-4726-a5be-fca90e38aaf5" && name == "Notch" &&
             nebula::starts_with(skin, "http") &&
             cape == "https://textures.minecraft.net/cape",
         "profile");
    note(parse_profile("{\"id\":\"069a79f444e94726a5befca90e38aaf5\",\"name\":\"Notch\"}",
                       uuid, name, skin, cape, error) &&
             skin.empty() && cape.empty(),
         "profile-no-cosmetics");
    note(!normalise_uuid("not-a-uuid", uuid), "uuid");
    note(uuid_text("ff21113e-815a-4837-bd33-5b32978c4e19"), "uuid-dashed");
    // The redirect is the loopback and nothing else: a lookalike host starts
    // with the same letters and is somebody else's machine.
    note(loopback_redirect("http://localhost:51234") &&
             loopback_redirect("http://127.0.0.1:80") &&
             !loopback_redirect("http://localhost.example:51234/cb") &&
             !loopback_redirect("http://localhost") &&
             !loopback_redirect("https://localhost:51234") &&
             !loopback_redirect("http://localhost:70000"),
         "redirect");

    if (!failed.empty()) {
      error = "failed: " + failed;
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"module\":\"Nebula.Auth\",\"abi\":" + std::to_string(NEBULA_ABI_VERSION) +
          ",\"pkce\":true,\"chain\":true,\"loopback\":true,\"scope\":" +
          nebula::json_quote(kScope) + "}";
    return NEBULA_OK;
  }

#ifdef _WIN32
  // One listener per launcher: the sign-in opens it, waits once and closes it.
  static SOCKET active_server;
  static std::atomic<bool> loopback_cancel;
  static std::atomic<bool> loopback_waiting;
#endif
};

#ifdef _WIN32
SOCKET Auth::active_server = INVALID_SOCKET;
std::atomic<bool> Auth::loopback_cancel{false};
std::atomic<bool> Auth::loopback_waiting{false};
#endif

}  // namespace

NEBULA_EXPORTS(Auth)
