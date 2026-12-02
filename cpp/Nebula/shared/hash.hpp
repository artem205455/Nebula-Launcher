// Digests and signatures. Everything here is implemented in this repository:
// SHA-1, SHA-256 and SHA-512 are the three the launcher's publishers state,
// and Ed25519 is the one that signs a release manifest and this executable's
// own update. Every check can be reproduced with sha1sum/sha256sum and with
// the signature bytes, which is why nothing here is a "trust me" helper.
#ifndef NEBULA_HASH_HPP
#define NEBULA_HASH_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nebula {

class Sha256 {
 public:
  Sha256();
  void update(const void* data, size_t size);
  void final(uint8_t out[32]);
  static std::string hex(std::string_view data);

 private:
  void block(const uint8_t* data);
  uint32_t state_[8];
  uint64_t length_ = 0;
  uint8_t buffer_[64];
  size_t buffered_ = 0;
};

class Sha1 {
 public:
  Sha1();
  void update(const void* data, size_t size);
  void final(uint8_t out[20]);
  static std::string hex(std::string_view data);

 private:
  void block(const uint8_t* data);
  uint32_t state_[5];
  uint64_t length_ = 0;
  uint8_t buffer_[64];
  size_t buffered_ = 0;
};

class Sha512 {
 public:
  Sha512();
  void update(const void* data, size_t size);
  void final(uint8_t out[64]);

 private:
  void block(const uint8_t* data);
  uint64_t state_[8];
  uint64_t length_ = 0;
  uint8_t buffer_[128];
  size_t buffered_ = 0;
};

void sha512(const void* data, size_t size, uint8_t out[64]);
std::string sha512_hex(std::string_view data);

// CRC-32, the IEEE polynomial a ZIP entry stores.
uint32_t crc32(const void* data, size_t size);

// File digests: the file is streamed, so a 200 MB jar is never held in memory.
enum class DigestKind { Sha1, Sha256, Sha512 };
// The hexadecimal digest, or an empty string when the file cannot be read.
std::string file_digest(const std::string& path, DigestKind kind, uint64_t* size_out = nullptr);
std::string sha1_hex_file(const std::string& path);
std::string sha256_hex_file(const std::string& path);

// Ed25519 verification, RFC 8032. `signature` is 64 bytes, `public_key` 32.
// The public key is the one a build embeds; nothing is fetched over the
// network to decide whether a signature is good.
bool ed25519_verify(const uint8_t signature[64], const uint8_t public_key[32], const uint8_t* message,
                    size_t message_size);

// The hexadecimal forms the keyring uses.
bool ed25519_verify_hex(std::string_view signature_hex, std::string_view public_key_hex,
                        std::string_view message);
// A manifest's canonical signing bytes are signed as UTF-8; a keyring entry is
// 64 hex characters. A keyring that carries nothing refuses every release.
bool keyring_configured(std::string_view public_key_hex);

#if defined(NEBULA_TESTS)
// Ed25519 signing (RFC 8032), in test builds only: CMake defines
// NEBULA_TESTS when NEBULA_BUILD_TESTS is on, so a shipping launcher can
// verify a ticket and has no code that could mint one. It is here so that the
// suite can sign a ticket with a test key and push it through the same
// verification the product uses, instead of a stand-in for that verification.
bool ed25519_sign(const uint8_t seed[32], const uint8_t* message, size_t message_size,
                  uint8_t signature[64]);
bool ed25519_public_key(const uint8_t seed[32], uint8_t public_key[32]);
// The seed is 32 bytes in hex; the public key and the signature come back in
// hex.
std::string ed25519_public_key_hex(std::string_view seed_hex);
bool ed25519_sign_hex(std::string_view seed_hex, std::string_view message,
                      std::string& signature_hex);
#endif  // NEBULA_TESTS

}  // namespace nebula

#endif  // NEBULA_HASH_HPP
