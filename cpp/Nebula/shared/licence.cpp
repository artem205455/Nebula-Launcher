// The licence ticket and the states the licence reports, implemented once for
// every part of the launcher: Nebula.Core asks for them, and so does the test
// suite, with a test key.
#include "licence.hpp"

#include "hash.hpp"
#include "text.hpp"

#include <ctime>
#include <string>
#include <string_view>

namespace nebula {
namespace {

int base64_value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '-' || c == '+') return 62;
  if (c == '_' || c == '/') return 63;
  return -1;
}

}  // namespace

bool licence_key_shape(std::string_view key_hex) {
  const std::string key = trim(key_hex);
  return key.size() == 64 && is_hex_digest(key, 32);
}

bool licence_base64_decode(std::string_view text, std::string& out) {
  out.clear();
  uint32_t buffer = 0;
  int bits = 0;
  for (char c : text) {
    if (c == '=') continue;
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

std::string licence_hex(std::string_view bytes) {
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

std::string licence_key_hex(std::string_view base64) {
  std::string bytes;
  if (!licence_base64_decode(trim(base64), bytes) || bytes.size() != 32) return std::string();
  return licence_hex(bytes);
}

bool licence_ticket_verify(std::string_view ticket, std::string_view key_hex,
                           const std::string& account, const std::string& device,
                           std::string& device_hex, std::string& why) {  device_hex.clear();
  why.clear();
  const std::string raw = trim(ticket);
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
  const std::string key = trim(key_hex);
  if (!licence_key_shape(key)) {
    why = "this build carries no licence key";
    return false;
  }
  if (!ed25519_verify_hex(licence_hex(signature), key, encoded)) {
    why = "the ticket is not signed by this product's licence key";
    return false;
  }
  const auto parsed = parse_json(payload, nullptr);
  if (!parsed || !parsed->is_object()) {
    why = "the ticket's payload is not an object";
    return false;
  }
  if (parsed->integer_or("schema", 0) != 1) {
    why = "the ticket's schema is not one this build reads";
    return false;
  }
  if (lower(trim(parsed->string_or("subject"))) != lower(trim(account))) {
    why = "the ticket is for another Nebula account";
    return false;
  }
  const std::string named = lower(trim(parsed->string_or("device")));
  if (named.size() != 64) {
    why = "the ticket names no device";
    return false;
  }
  if (named != Sha256::hex(device)) {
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

std::string licence_state_for(std::string_view code) {
  const std::string value = lower(trim(code));
  if (value == "licence_not_found" || value == "device_not_found") return "not_activated";
  if (value == "licence_revoked") return "revoked";
  if (value == "seat_limit") return "seat_limit";
  if (value == "licence_unavailable") return "no_key";
  if (value == "unauthorized" || value == "unauthorized_request") return "not_signed_in";
  return "offline";
}

std::string licence_sentence_for(std::string_view code) {
  const std::string state = licence_state_for(code);
  if (state == "not_activated") return "this account holds no Nebula licence";
  if (state == "revoked") return "this licence is revoked";
  if (state == "seat_limit") return "every seat of this licence is taken; revoke a device first";
  if (state == "no_key") return "the licence service does not issue tickets";
  if (state == "not_signed_in") return "the Nebula session is not valid any more";
  if (state == "offline") return "the licence service could not be reached";
  return "the licence could not be read";
}

}  // namespace nebula
