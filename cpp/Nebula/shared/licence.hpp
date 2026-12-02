// The licence: one ticket, verified here, and the states the window shows.
//
// A ticket is two base64url segments without padding, `<payload>.<signature>`,
// and the payload is the document the licence service signed:
//
//   {"schema":1,"subject":"<account>","device":"<sha256 hex>","expiresAt":<unix>}
//
// The key is pinned in the build: a ticket is believed because this product's
// key signed it, never because it arrived. The verification takes the key as an
// argument so that a test can verify with a test key through the same code a
// build uses; a build always passes the pinned one, and never one an answer
// named.
#ifndef NEBULA_LICENCE_HPP
#define NEBULA_LICENCE_HPP

#include <string>
#include <string_view>

namespace nebula {

// The Ed25519 public key of the licence service, in hexadecimal: the key every
// build pins. An empty value is a build whose operator has not generated the
// service's key yet: the licence then reports `no_key`, and the launcher says
// so rather than pretending a licence is active. A public key is not a secret.
inline constexpr std::string_view kLicencePublicKey =
    "840364d57eb3a21113611eef461c91aca4aee8dc0a741eaacd1294a36e800668";

// True when `key_hex` is the 64 hex characters of a public key: the shape
// itself, never a value that arrived over the network.
bool licence_key_shape(std::string_view key_hex);

// A ticket's two segments are base64url, which is what the service signs and
// what the game's own decoder reads. The two base64 alphabets differ in two
// characters, and both are read here: a ticket is signed over its own text, so
// what decides a ticket is the signature and never the decoder.
bool licence_base64_decode(std::string_view text, std::string& out);
std::string licence_hex(std::string_view bytes);

// The public key a service publishes at GET /v1/licence/key, said in the hex a
// build pins: 64 characters, or an empty string when the value is not a
// 32-byte key. A public key is not a secret and it is not signed, so this is
// what lets a build compare the key it pins with the key a deployment signs
// tickets with.
std::string licence_key_hex(std::string_view base64);

// One ticket, verified here: the signature with `key_hex`, the schema, the
// account, the device and the expiry. `device_hex` is the SHA-256 the ticket
// names — the value licence.json carries — and `why` says which check refused
// it.
bool licence_ticket_verify(std::string_view ticket, std::string_view key_hex,
                           const std::string& account, const std::string& device,
                           std::string& device_hex, std::string& why);

// The service's own error code, said as one state of the licence, and the
// sentence the window shows for it.
std::string licence_state_for(std::string_view code);
std::string licence_sentence_for(std::string_view code);

}  // namespace nebula

#endif  // NEBULA_LICENCE_HPP
