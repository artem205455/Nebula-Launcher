// The CTest suite for the shared layer: the parts of the rewrite that can be
// checked on a machine with no game, no Qt and no Windows.
//
// Every expectation here is a published value — an RFC 3174 SHA-1, an FIPS
// 180-4 SHA-256/SHA-512, an IEEE 802.3 CRC-32 — not a value this repository
// produced and then compared with itself.
#include "hash.hpp"
#include "licence.hpp"
#include "text.hpp"

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <string_view>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const char* what) {
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
  }
}

void check_equal(const std::string& actual, const std::string& expected, const char* what) {
  if (actual != expected) {
    std::fprintf(stderr, "FAIL: %s\n  expected %s\n  actual   %s\n", what, expected.c_str(),
                 actual.c_str());
    ++failures;
  }
}

void test_versions() {
  using namespace nebula;
  const auto a = parse_version("1.2.3");
  const auto b = parse_version("v1.2.10");
  check(a.has_value() && b.has_value(), "a version is parsed");
  check(a && b && compare_versions(*a, *b) < 0, "1.2.3 is older than 1.2.10");
  check(is_newer("1.1.0", "1.0.9"), "1.1.0 is newer than 1.0.9");
  check(!is_newer("1.0.0", "1.0.0"), "the same version is not newer");
  check(is_newer("1.0.1", ""), "any version replaces nothing");
  check(!parse_version("").has_value(), "an empty version is not a version");
  check(version_at_least("1.0.0", "1.0.0"), "a version meets its own floor");
  check(!version_at_least("0.9.0", "1.0.0"), "0.9.0 does not meet 1.0.0");
}

void test_text() {
  using namespace nebula;
  check_equal(trim("  x \t"), "x", "trim");
  check(equal_fold("Nebula.Core", "nebula.core"), "names compare without case");
  const auto fields = split_fields("-XX:+UseG1GC  -Xmx2G ", 8);
  check(fields.size() == 2, "arguments are split on whitespace");
  check(fields.size() == 2 && fields[0] == "-XX:+UseG1GC", "the first argument is exact");
  check_equal(clean_url("https://a.example/\u200Bx"), "https://a.example/x",
              "a zero-width character is removed from a URL");
  std::vector<uint8_t> bytes;
  check(hex_decode("00ff10", bytes) && bytes.size() == 3 && bytes[2] == 0x10, "hex decodes");
  check(!hex_decode("0", bytes), "an odd hex string is refused");
  check(is_hex_digest(std::string(64, 'a')), "64 hex characters are a SHA-256");
  check(!is_hex_digest(std::string(63, 'a')), "63 hex characters are not");
  check(constant_time_equal("abc", "abc") && !constant_time_equal("abc", "abd"),
        "constant-time compare");
}

void test_paths() {
  using namespace nebula;
  const std::string root = "/games/nebula";
  check(safe_join(root, "mods/a.jar").has_value(), "a plain relative path is joined");
  check(!safe_join(root, "../secrets").has_value(), "a traversal is refused");
  check(!safe_join(root, "mods/../../x").has_value(), "a traversal in the middle is refused");
  check(!safe_join(root, "/etc/passwd").has_value(), "an absolute path is refused");
  check(!safe_join(root, "C:\\Windows\\x").has_value(), "a drive letter is refused");
  check(!safe_join(root, "\\\\server\\share").has_value(), "a UNC path is refused");
  check(path_is_inside(root, "/games/nebula/mods/a.jar"), "a file in the folder is inside");
  check(!path_is_inside(root, "/games/nebula2/x"), "a sibling folder is not inside");
  check(path_is_inside("/games/nebula/", "/games/nebula/a/../b"), "a normalised path is inside");
  check_equal(base_name("/a/b/c.jar"), "c.jar", "base name");
  check_equal(file_name_stem("NebulaClient-1.0.0.jar"), "NebulaClient-1.0.0", "stem");
}

void test_json() {
  using namespace nebula;
  std::string error;
  const auto document = parse_json(R"({"a":[1,"x",true],"b":{"c":null},"d":1.5})", &error);
  check(document.has_value(), "a document is parsed");
  if (!document) return;
  const auto* array = document->get("a");
  check(array != nullptr && array->is_array() && array->array.size() == 3, "an array is read");
  check(array != nullptr && array->array[1].is_string() && array->array[1].text == "x",
        "a string element is read");
  check(array != nullptr && array->array[2].boolean, "a boolean element is read");
  check(document->integer_or("missing", 7) == 7, "a missing integer falls back");
  check(document->number_or("d", 0) == 1.5, "a number is read");
  std::string why;
  check(!parse_json("{", &why).has_value() && !why.empty(), "a broken document is refused");
  check_equal(json_quote("a\"b"), "\"a\\\"b\"", "a string is quoted");
}

void test_digests() {
  using namespace nebula;
  check_equal(Sha256::hex("abc"),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
              "SHA-256 of abc");
  check_equal(Sha256::hex(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
              "SHA-256 of the empty input");
  check_equal(Sha1::hex("abc"), "a9993e364706816aba3e25717850c26c9cd0d89d", "SHA-1 of abc");
  check_equal(sha512_hex("abc"),
              "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a8"
              "36ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
              "SHA-512 of abc");
  const char* nine = "123456789";
  char crc[16];
  std::snprintf(crc, sizeof(crc), "%08x", crc32(nine, 9));
  check_equal(crc, "cbf43926", "CRC-32 of 123456789");

  // A streamed digest is the same as a one-shot digest: a 100 000-byte file is
  // hashed in chunks by every downloader the launcher has.
  std::string big;
  for (int i = 0; i < 100000; ++i) big += static_cast<char>('a' + (i % 26));
  Sha256 streamed;
  for (size_t offset = 0; offset < big.size(); offset += 4096) {
    streamed.update(big.data() + offset, std::min<size_t>(4096, big.size() - offset));
  }
  uint8_t digest[32];
  streamed.final(digest);
  check_equal(hex_encode(digest, 32), Sha256::hex(big), "a streamed SHA-256 matches a one-shot one");
}

void test_ed25519() {
  using namespace nebula;
  // RFC 8032, section 7.1, TEST 1: the empty message. The values are the
  // published ones, not a value this repository produced and compared with
  // itself, so a broken field or group operation fails here.
  const std::string public_key =
      "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a";
  const std::string signature =
      "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e397"
      "01cf9b46bd25bf5f0595bbe24655141438e7a100b";
  check(ed25519_verify_hex(signature, public_key, ""), "RFC 8032 TEST 1 verifies");

  std::string tampered = signature;
  tampered[0] = tampered[0] == 'e' ? 'f' : 'e';
  check(!ed25519_verify_hex(tampered, public_key, ""), "a changed signature is refused");
  check(!ed25519_verify_hex(signature, public_key, "x"), "a changed message is refused");
  check(!ed25519_verify_hex("00", public_key, ""), "a short signature is refused");
  check(!keyring_configured(""), "an empty keyring is not configured");
}

void test_licence() {
  using namespace nebula;

  // RFC 8032, section 7.1, TEST 1: the seed, its public key and the signature
  // of the empty message. The signer exists only in a test build, and it is
  // checked against the published values before it signs a ticket, so a broken
  // field or group operation fails here rather than in a ticket check.
  const std::string rfc_seed =
      "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60";
  check_equal(ed25519_public_key_hex(rfc_seed),
              "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
              "RFC 8032 TEST 1's public key is derived from its seed");
  std::string rfc_signature;
  check(ed25519_sign_hex(rfc_seed, "", rfc_signature), "the empty message is signed");
  check_equal(rfc_signature,
              "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc"
              "61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
              "RFC 8032 TEST 1's signature is reproduced");

  // The test key: this repository's own, named for what it is, pinned by no
  // build and used to sign these tickets and nothing else. The production key
  // never signs anything here.
  const std::string seed_text = "nebula licence test key 00000001";
  check(seed_text.size() == 32, "the test seed is 32 bytes");
  const std::string seed = hex_encode(seed_text);
  const std::string key = ed25519_public_key_hex(seed);
  check(licence_key_shape(key), "the test key has the shape a build pins");
  check(key != kLicencePublicKey, "the test key is not the pinned one");
  check(licence_key_shape(kLicencePublicKey), "the pinned key has the shape it is read with");
  // The two pinned forms are one key: the base64 the mod compiles into its
  // build, and the hex this build pins, are the same 32 bytes. A pair that
  // drifted apart is a launcher and a mod that never agree on a ticket.
  check_equal(licence_key_hex("hANk1X6zohETYR7vRhyRrKSu6NwKdB6qzRKUo26ABmg="),
              std::string(kLicencePublicKey),
              "the base64 key and the hex key are one key");
  check(licence_key_hex("not a key").empty(), "a value that is not a key is refused");

  // A ticket is `<payload base64url>.<signature base64url>`, signed over the
  // encoded payload — the bytes the verification hashes.
  const auto base64url = [](std::string_view bytes) {
    static const char* digits =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    uint32_t buffer = 0;
    int bits = 0;
    for (char c : bytes) {
      buffer = (buffer << 8) | static_cast<uint32_t>(static_cast<unsigned char>(c));
      bits += 8;
      while (bits >= 6) {
        bits -= 6;
        out += digits[(buffer >> bits) & 0x3F];
      }
    }
    if (bits > 0) out += digits[(buffer << (6 - bits)) & 0x3F];
    return out;
  };
  const auto document = [](const std::string& account, const std::string& device_hex,
                            long long expires) {
    return std::string("{\"schema\":1,\"subject\":\"") + account + "\",\"device\":\"" +
           device_hex + "\",\"expiresAt\":" + std::to_string(expires) + "}";
  };
  const auto ticket_for = [&](const std::string& signing_seed,
                               const std::string& payload) {
    const std::string encoded = base64url(payload);
    std::string signature_hex;
    if (!ed25519_sign_hex(signing_seed, encoded, signature_hex)) return std::string();
    std::vector<uint8_t> bytes;
    if (!hex_decode(signature_hex, bytes)) return std::string();
    return encoded + "." + base64url(std::string(bytes.begin(), bytes.end()));
  };

  const std::string account = "7c9e6679-7425-40de-944b-e07b7a56f9d2";
  const std::string device = "device-one";
  const std::string device_hex = Sha256::hex(device);
  const auto now = static_cast<long long>(std::time(nullptr));
  std::string seen;
  std::string why;

  // A valid ticket, signed by the test key for this account, this device and a
  // time five minutes ahead.
  const std::string ticket = ticket_for(seed, document(account, device_hex, now + 300));
  check(!ticket.empty(), "a ticket is signed");
  seen.clear();
  why.clear();
  check(licence_ticket_verify(ticket, key, account, device, seen, why),
        "a valid ticket verifies");
  check_equal(seen, device_hex, "the ticket's device is the SHA-256 it names");
  check(why.empty(), "a valid ticket says nothing");

  // A signature that was changed: one character of the first signature byte,
  // which is not a padding bit.
  {
    std::string tampered = ticket;
    const size_t dot = tampered.find('.');
    check(dot != std::string::npos, "the ticket has two segments");
    if (dot != std::string::npos && dot + 1 < tampered.size()) {
      tampered[dot + 1] = tampered[dot + 1] == 'A' ? 'B' : 'A';
      check(!licence_ticket_verify(tampered, key, account, device, seen, why) && !why.empty(),
            "a changed signature is refused");
    }
  }

  // A ticket signed by another key: a test key the launcher does not pin, and
  // a signature that is well formed but wrong.
  {
    const std::string other_seed_text = "nebula licence test key 00000002";
    const std::string other_seed = hex_encode(other_seed_text);
    const std::string other_ticket = ticket_for(other_seed, document(account, device_hex, now + 300));
    check(!licence_ticket_verify(other_ticket, key, account, device, seen, why),
          "a ticket signed by another key is refused");
  }

  // Another account, another device.
  check(!licence_ticket_verify(ticket, key, "another-account", device, seen, why),
        "a ticket for another account is refused");
  check(!licence_ticket_verify(ticket, key, account, "device-two", seen, why),
        "a ticket for another device is refused");

  // An expiry that has passed, and expiries that are not a time at all.
  {
    const std::string expired = ticket_for(seed, document(account, device_hex, now - 60));
    seen.clear();
    why.clear();
    check(!licence_ticket_verify(expired, key, account, device, seen, why) &&
              why.find("expired") != std::string::npos,
          "an expired ticket is refused as expired");
    const std::string zero = ticket_for(seed, document(account, device_hex, 0));
    check(!licence_ticket_verify(zero, key, account, device, seen, why),
          "a zero expiry is refused");
    const std::string negative = ticket_for(seed, document(account, device_hex, -1));
    check(!licence_ticket_verify(negative, key, account, device, seen, why),
          "a negative expiry is refused");
  }

  // A schema this build does not read, and a payload that is not an object.
  {
    const std::string other_schema = ticket_for(
        seed, "{\"schema\":2,\"subject\":\"" + account + "\",\"device\":\"" + device_hex +
                  "\",\"expiresAt\":" + std::to_string(now + 300) + "}");
    check(!licence_ticket_verify(other_schema, key, account, device, seen, why),
          "another schema is refused");
    const std::string garbage = ticket_for(seed, "not a ticket document");
    check(!licence_ticket_verify(garbage, key, account, device, seen, why),
          "a payload that is not an object is refused");
  }

  // No pinned key, an empty ticket, and a ticket whose shape is wrong.
  check(!licence_ticket_verify(ticket, "", account, device, seen, why) &&
            !why.empty(),
        "a build with no key refuses every ticket");
  check(!licence_ticket_verify("", key, account, device, seen, why), "an empty ticket is refused");
  check(!licence_ticket_verify("not a ticket", key, account, device, seen, why),
        "a ticket that is not two segments is refused");
  check(!licence_ticket_verify("cGF5bG9hZA.Zm9v", key, account, device, seen, why),
        "a signature that is not 64 bytes is refused");

  // The service's answers, said as the licence states the window shows. A
  // revoked licence is one of them: no ticket verifies against it, and the
  // state it maps to is the one a launch refuses on.
  check_equal(licence_state_for("licence_revoked"), "revoked", "a revoked licence");
  check_equal(licence_state_for("licence_not_found"), "not_activated",
              "an account with no licence");
  check_equal(licence_state_for("seat_limit"), "seat_limit", "every seat taken");
  check_equal(licence_state_for("licence_unavailable"), "no_key", "a service with no key");
  check(!licence_sentence_for("licence_revoked").empty(), "a revoked licence is explained");
}

}  // namespace

int main() {
  test_versions();
  test_text();
  test_paths();
  test_json();
  test_digests();
  test_ed25519();
  test_licence();
  if (failures == 0) {
    std::printf("nebula-tests: every check passed\n");
    return 0;
  }
  std::printf("nebula-tests: %d check(s) failed\n", failures);
  return 1;
}
