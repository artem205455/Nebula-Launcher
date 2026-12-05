// The CTest suite for the shared layer: the parts of the rewrite that can be
// checked on a machine with no game, no Qt and no Windows.
//
// Every expectation here is a published value — an RFC 3174 SHA-1, an FIPS
// 180-4 SHA-256/SHA-512, an IEEE 802.3 CRC-32 — not a value this repository
// produced and then compared with itself.
#include "hash.hpp"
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
  // Go's encoding/json escapes <, > and &, and the release manifests are signed
  // over exactly those bytes: the launcher must produce the same document.
  check_equal(json_quote("a<b&c>d"), "\"a\\u003cb\\u0026c\\u003ed\"",
              "HTML characters are escaped as Go escapes them");
  const auto round_trip = parse_json(json_quote("a<b&c>d"), nullptr);
  check(round_trip && round_trip->is_string() && round_trip->text == "a<b&c>d",
        "an escaped document reads back unchanged");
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

void test_offline_uuid() {
  using namespace nebula;

  // RFC 1321, appendix A.4: the published messages and their digests. Five of
  // them fit one block and two need the second, so both padding paths are used.
  check_equal(md5_hex(""), "d41d8cd98f00b204e9800998ecf8427e", "MD5 of the empty message");
  check_equal(md5_hex("a"), "0cc175b9c0f1b6a831c399e269772661", "MD5 of \"a\"");
  check_equal(md5_hex("abc"), "900150983cd24fb0d6963f7d28e17f72", "MD5 of \"abc\"");
  check_equal(md5_hex("message digest"), "f96b697d7cb7938d525a2f31aaf161d0",
              "MD5 of \"message digest\"");
  check_equal(md5_hex("abcdefghijklmnopqrstuvwxyz"), "c3fcd3d76192e4007dfb496cca67e13b",
              "MD5 of the alphabet");
  check_equal(
      md5_hex("12345678901234567890123456789012345678901234567890123456789012345678901234567890"),
      "57edf4a22be3c955ac49da2e2107b67a", "MD5 of RFC 1321's eighth message");

  // The identity Minecraft gives a player in offline mode is version 3 of
  // "OfflinePlayer:<nick>": every launcher writes the same value for the same
  // nickname, and it is never a Mojang UUID.
  const std::string notch = offline_uuid("Notch");
  check_equal(notch, "b50ad385-829d-3141-a216-7e7d7539ba7f",
              "the offline UUID of a nickname");
  check(notch.size() == 36, "the offline UUID is a dashed UUID");
  check(notch[8] == '-' && notch[13] == '-' && notch[18] == '-' && notch[23] == '-',
        "the offline UUID has its four dashes");
  check(notch[14] == '3', "the offline UUID is version 3");
  check(notch[19] == '8' || notch[19] == '9' || notch[19] == 'a' || notch[19] == 'b',
        "the offline UUID has the RFC 4122 variant");
  check(offline_uuid("Notch") == offline_uuid("Notch"), "one nickname is one identity");
  check(offline_uuid("Notch") != offline_uuid("herobrine"), "two nicknames are two identities");
  check(offline_uuid("notch") != offline_uuid("Notch"), "the nickname is case-sensitive");
}

}  // namespace

int main() {
  test_versions();
  test_text();
  test_paths();
  test_json();
  test_digests();
  test_ed25519();
  test_offline_uuid();
  if (failures == 0) {
    std::printf("nebula-tests: every check passed\n");
    return 0;
  }
  std::printf("nebula-tests: %d check(s) failed\n", failures);
  return 1;
}
