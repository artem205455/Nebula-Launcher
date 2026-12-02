#include "hash.hpp"

#include "text.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace nebula {
namespace {

inline uint32_t rotl(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
inline uint64_t rotr64(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }
inline uint32_t be32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}
inline uint64_t be64(const uint8_t* p) {
  uint64_t value = 0;
  for (int i = 0; i < 8; ++i) value = (value << 8) | p[i];
  return value;
}

const uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u};

const uint64_t kSha512K[80] = {
    0x428a2f98d728ae22ull, 0x7137449123ef65cdull, 0xb5c0fbcfec4d3b2full, 0xe9b5dba58189dbbcull,
    0x3956c25bf348b538ull, 0x59f111f1b605d019ull, 0x923f82a4af194f9bull, 0xab1c5ed5da6d8118ull,
    0xd807aa98a3030242ull, 0x12835b0145706fbeull, 0x243185be4ee4b28cull, 0x550c7dc3d5ffb4e2ull,
    0x72be5d74f27b896full, 0x80deb1fe3b1696b1ull, 0x9bdc06a725c71235ull, 0xc19bf174cf692694ull,
    0xe49b69c19ef14ad2ull, 0xefbe4786384f25e3ull, 0x0fc19dc68b8cd5b5ull, 0x240ca1cc77ac9c65ull,
    0x2de92c6f592b0275ull, 0x4a7484aa6ea6e483ull, 0x5cb0a9dcbd41fbd4ull, 0x76f988da831153b5ull,
    0x983e5152ee66dfabull, 0xa831c66d2db43210ull, 0xb00327c898fb213full, 0xbf597fc7beef0ee4ull,
    0xc6e00bf33da88fc2ull, 0xd5a79147930aa725ull, 0x06ca6351e003826full, 0x142929670a0e6e70ull,
    0x27b70a8546d22ffcull, 0x2e1b21385c26c926ull, 0x4d2c6dfc5ac42aedull, 0x53380d139d95b3dfull,
    0x650a73548baf63deull, 0x766a0abb3c77b2a8ull, 0x81c2c92e47edaee6ull, 0x92722c851482353bull,
    0xa2bfe8a14cf10364ull, 0xa81a664bbc423001ull, 0xc24b8b70d0f89791ull, 0xc76c51a30654be30ull,
    0xd192e819d6ef5218ull, 0xd69906245565a910ull, 0xf40e35855771202aull, 0x106aa07032bbd1b8ull,
    0x19a4c116b8d2d0c8ull, 0x1e376c085141ab53ull, 0x2748774cdf8eeb99ull, 0x34b0bcb5e19b48a8ull,
    0x391c0cb3c5c95a63ull, 0x4ed8aa4ae3418acbull, 0x5b9cca4f7763e373ull, 0x682e6ff3d6b2b8a3ull,
    0x748f82ee5defb2fcull, 0x78a5636f43172f60ull, 0x84c87814a1f0ab72ull, 0x8cc702081a6439ecull,
    0x90befffa23631e28ull, 0xa4506cebde82bde9ull, 0xbef9a3f7b2c67915ull, 0xc67178f2e372532bull,
    0xca273eceea26619cull, 0xd186b8c721c0c207ull, 0xeada7dd6cde0eb1eull, 0xf57d4f7fee6ed178ull,
    0x06f067aa72176fbaull, 0x0a637dc5a2c898a6ull, 0x113f9804bef90daeull, 0x1b710b35131c471bull,
    0x28db77f523047d84ull, 0x32caab7b40c72493ull, 0x3c9ebe0a15c9bebcull, 0x431d67c49c100d4cull,
    0x4cc5d4becb3e42b6ull, 0x597f299cfc657e2aull, 0x5fcb6fab3ad6faecull, 0x6c44198c4a475817ull};

}  // namespace

// ---------------------------------------------------------------------------
// SHA-256
// ---------------------------------------------------------------------------
Sha256::Sha256() {
  state_[0] = 0x6a09e667u; state_[1] = 0xbb67ae85u; state_[2] = 0x3c6ef372u; state_[3] = 0xa54ff53au;
  state_[4] = 0x510e527fu; state_[5] = 0x9b05688cu; state_[6] = 0x1f83d9abu; state_[7] = 0x5be0cd19u;
}

void Sha256::block(const uint8_t* data) {
  uint32_t w[64];
  for (int i = 0; i < 16; ++i) w[i] = be32(data + i * 4);
  for (int i = 16; i < 64; ++i) {
    const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
    const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
  uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
  for (int i = 0; i < 64; ++i) {
    const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
    const uint32_t ch = (e & f) ^ (~e & g);
    const uint32_t t1 = h + s1 + ch + kSha256K[i] + w[i];
    const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
    const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const uint32_t t2 = s0 + maj;
    h = g; g = f; f = e; e = d + t1;
    d = c; c = b; b = a; a = t1 + t2;
  }
  state_[0] += a; state_[1] += b; state_[2] += c; state_[3] += d;
  state_[4] += e; state_[5] += f; state_[6] += g; state_[7] += h;
}

void Sha256::update(const void* data, size_t size) {
  const auto* bytes = static_cast<const uint8_t*>(data);
  length_ += size;
  while (size > 0) {
    const size_t take = size < (64 - buffered_) ? size : (64 - buffered_);
    std::memcpy(buffer_ + buffered_, bytes, take);
    buffered_ += take;
    bytes += take;
    size -= take;
    if (buffered_ == 64) {
      block(buffer_);
      buffered_ = 0;
    }
  }
}

void Sha256::final(uint8_t out[32]) {
  const uint64_t bits = length_ * 8;
  const uint8_t pad = 0x80;
  update(&pad, 1);
  const uint8_t zero = 0;
  while (buffered_ != 56) update(&zero, 1);
  uint8_t tail[8];
  for (int i = 0; i < 8; ++i) tail[i] = static_cast<uint8_t>(bits >> (56 - i * 8));
  update(tail, 8);
  for (int i = 0; i < 8; ++i) {
    out[i * 4] = static_cast<uint8_t>(state_[i] >> 24);
    out[i * 4 + 1] = static_cast<uint8_t>(state_[i] >> 16);
    out[i * 4 + 2] = static_cast<uint8_t>(state_[i] >> 8);
    out[i * 4 + 3] = static_cast<uint8_t>(state_[i]);
  }
}

std::string Sha256::hex(std::string_view data) {
  Sha256 hash;
  hash.update(data.data(), data.size());
  uint8_t digest[32];
  hash.final(digest);
  return hex_encode(digest, sizeof(digest));
}

// ---------------------------------------------------------------------------
// SHA-1
// ---------------------------------------------------------------------------
Sha1::Sha1() {
  state_[0] = 0x67452301u; state_[1] = 0xEFCDAB89u; state_[2] = 0x98BADCFEu;
  state_[3] = 0x10325476u; state_[4] = 0xC3D2E1F0u;
}

void Sha1::block(const uint8_t* data) {
  uint32_t w[80];
  for (int i = 0; i < 16; ++i) w[i] = be32(data + i * 4);
  for (int i = 16; i < 80; ++i) w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3], e = state_[4];
  for (int i = 0; i < 80; ++i) {
    uint32_t f = 0;
    uint32_t k = 0;
    if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
    else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
    else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
    else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
    const uint32_t temp = rotl(a, 5) + f + e + k + w[i];
    e = d; d = c; c = rotl(b, 30); b = a; a = temp;
  }
  state_[0] += a; state_[1] += b; state_[2] += c; state_[3] += d; state_[4] += e;
}

void Sha1::update(const void* data, size_t size) {
  const auto* bytes = static_cast<const uint8_t*>(data);
  length_ += size;
  while (size > 0) {
    const size_t take = size < (64 - buffered_) ? size : (64 - buffered_);
    std::memcpy(buffer_ + buffered_, bytes, take);
    buffered_ += take;
    bytes += take;
    size -= take;
    if (buffered_ == 64) {
      block(buffer_);
      buffered_ = 0;
    }
  }
}

void Sha1::final(uint8_t out[20]) {
  const uint64_t bits = length_ * 8;
  const uint8_t pad = 0x80;
  update(&pad, 1);
  const uint8_t zero = 0;
  while (buffered_ != 56) update(&zero, 1);
  uint8_t tail[8];
  for (int i = 0; i < 8; ++i) tail[i] = static_cast<uint8_t>(bits >> (56 - i * 8));
  update(tail, 8);
  for (int i = 0; i < 5; ++i) {
    out[i * 4] = static_cast<uint8_t>(state_[i] >> 24);
    out[i * 4 + 1] = static_cast<uint8_t>(state_[i] >> 16);
    out[i * 4 + 2] = static_cast<uint8_t>(state_[i] >> 8);
    out[i * 4 + 3] = static_cast<uint8_t>(state_[i]);
  }
}

std::string Sha1::hex(std::string_view data) {
  Sha1 hash;
  hash.update(data.data(), data.size());
  uint8_t digest[20];
  hash.final(digest);
  return hex_encode(digest, sizeof(digest));
}

// ---------------------------------------------------------------------------
// SHA-512
// ---------------------------------------------------------------------------
// SHA-512 streams exactly like the other two: one 128-byte block buffer, no
// heap allocation and no vector. A digest of a 200 MB package therefore needs
// 128 bytes of working memory, and there is no buffer whose lifetime a compiler
// could mistake for something it may not free.
Sha512::Sha512() {
  state_[0] = 0x6a09e667f3bcc908ull; state_[1] = 0xbb67ae8584caa73bull;
  state_[2] = 0x3c6ef372fe94f82bull; state_[3] = 0xa54ff53a5f1d36f1ull;
  state_[4] = 0x510e527fade682d1ull; state_[5] = 0x9b05688c2b3e6c1full;
  state_[6] = 0x1f83d9abfb41bd6bull; state_[7] = 0x5be0cd19137e2179ull;
}

void Sha512::block(const uint8_t* data) {
  uint64_t w[80];
  for (int i = 0; i < 16; ++i) w[i] = be64(data + i * 8);
  for (int i = 16; i < 80; ++i) {
    const uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
    const uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint64_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
  uint64_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
  for (int i = 0; i < 80; ++i) {
    const uint64_t s1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
    const uint64_t ch = (e & f) ^ (~e & g);
    const uint64_t t1 = h + s1 + ch + kSha512K[i] + w[i];
    const uint64_t s0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
    const uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
    const uint64_t t2 = s0 + maj;
    h = g; g = f; f = e; e = d + t1;
    d = c; c = b; b = a; a = t1 + t2;
  }
  state_[0] += a; state_[1] += b; state_[2] += c; state_[3] += d;
  state_[4] += e; state_[5] += f; state_[6] += g; state_[7] += h;
}

void Sha512::update(const void* data, size_t size) {
  const auto* bytes = static_cast<const uint8_t*>(data);
  length_ += size;
  while (size > 0) {
    const size_t take = size < (128 - buffered_) ? size : (128 - buffered_);
    std::memcpy(buffer_ + buffered_, bytes, take);
    buffered_ += take;
    bytes += take;
    size -= take;
    if (buffered_ == 128) {
      block(buffer_);
      buffered_ = 0;
    }
  }
}

void Sha512::final(uint8_t out[64]) {
  const uint64_t total_bits = length_ * 8;
  const uint8_t pad = 0x80;
  update(&pad, 1);
  const uint8_t zero = 0;
  while (buffered_ != 112) update(&zero, 1);
  // The 128-bit length is the last 16 bytes of the block, and the message
  // length is its low 64 bits: bytes 8..15. Writing it into 0..7 is a digest
  // of the right shape and the wrong value, which is what the FIPS vector in
  // CTest caught.
  uint8_t tail[16] = {0};
  for (int i = 0; i < 8; ++i) tail[8 + i] = static_cast<uint8_t>(total_bits >> (56 - i * 8));
  update(tail, sizeof(tail));
  for (int i = 0; i < 8; ++i) {
    for (int k = 0; k < 8; ++k) out[i * 8 + k] = static_cast<uint8_t>(state_[i] >> (56 - k * 8));
  }
}

void sha512(const void* data, size_t size, uint8_t out[64]) {
  Sha512 hash;
  hash.update(data, size);
  hash.final(out);
}

std::string sha512_hex(std::string_view data) {
  uint8_t digest[64];
  sha512(data.data(), data.size(), digest);
  return hex_encode(digest, sizeof(digest));
}

// ---------------------------------------------------------------------------
// CRC-32
// ---------------------------------------------------------------------------
uint32_t crc32(const void* data, size_t size) {
  static uint32_t table[256];
  static bool ready = false;
  if (!ready) {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t value = i;
      for (int bit = 0; bit < 8; ++bit) {
        value = (value & 1) ? (0xEDB88320u ^ (value >> 1)) : (value >> 1);
      }
      table[i] = value;
    }
    ready = true;
  }
  uint32_t crc = 0xFFFFFFFFu;
  const auto* bytes = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < size; ++i) crc = table[(crc ^ bytes[i]) & 0xFF] ^ (crc >> 8);
  return crc ^ 0xFFFFFFFFu;
}

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------
// A file is hashed by streaming it through one 64 KiB buffer, opened through
// std::filesystem so a folder name outside the ANSI code page still opens.
std::string file_digest(const std::string& path, DigestKind kind, uint64_t* size_out) {
  std::ifstream stream(fs_path(path), std::ios::binary);
  if (!stream) return {};
  Sha1 sha1;
  Sha256 sha256;
  Sha512 sha512_hash;
  std::vector<uint8_t> chunk(64 * 1024);
  uint64_t total = 0;
  for (;;) {
    stream.read(reinterpret_cast<char*>(chunk.data()), static_cast<std::streamsize>(chunk.size()));
    const std::streamsize read = stream.gcount();
    if (read <= 0) break;
    total += static_cast<uint64_t>(read);
    const auto size = static_cast<size_t>(read);
    if (kind == DigestKind::Sha1) sha1.update(chunk.data(), size);
    else if (kind == DigestKind::Sha256) sha256.update(chunk.data(), size);
    else sha512_hash.update(chunk.data(), size);
  }
  if (stream.bad()) return {};
  if (size_out != nullptr) *size_out = total;
  uint8_t digest[64];
  size_t length = 0;
  switch (kind) {
    case DigestKind::Sha1:
      sha1.final(digest);
      length = 20;
      break;
    case DigestKind::Sha256:
      sha256.final(digest);
      length = 32;
      break;
    case DigestKind::Sha512:
      sha512_hash.final(digest);
      length = 64;
      break;
  }
  return hex_encode(digest, length);
}

std::string sha1_hex_file(const std::string& path) {
  return file_digest(path, DigestKind::Sha1);
}

std::string sha256_hex_file(const std::string& path) {
  return file_digest(path, DigestKind::Sha256);
}

// ---------------------------------------------------------------------------
// Ed25519 (RFC 8032) verification.
//
// The field is 2^255 - 19, held as five 51-bit limbs. The curve is the twisted
// Edwards curve -x^2 + y^2 = 1 + d x^2 y^2 with d = -121665/121666. A point is
// held in extended coordinates (X : Y : Z : T) with x = X/Z, y = Y/Z, xy = T/Z.
//
// Verification computes [S]B and R + [h]A and compares them. h is the 512-bit
// SHA-512 digest, not reduced modulo the group order: [h]A is the same point
// whatever representative of h is used, so the reduction step is not needed and
// a whole class of carry bugs is not there either. S is required to be below
// the group order, which is what makes a signature non-malleable.
// ---------------------------------------------------------------------------
#if !defined(__SIZEOF_INT128__)
#  error "Ed25519 verification needs a compiler with unsigned __int128 (GCC, Clang, clang-cl)"
#endif

namespace {

using u64 = uint64_t;
// 128-bit arithmetic is a compiler extension, not standard C++. It is marked
// with __extension__ where it is introduced, so -Wpedantic stays on for the
// rest of the file and a second, accidental extension still fails the build.
__extension__ typedef unsigned __int128 u128;
__extension__ typedef __int128 i128;

constexpr u64 kMask51 = (1ull << 51) - 1;

struct Fe {
  u64 v[5] = {0, 0, 0, 0, 0};
};

inline void fe_carry(Fe& h) {
  u64 c = h.v[0] >> 51; h.v[0] &= kMask51; h.v[1] += c;
  c = h.v[1] >> 51; h.v[1] &= kMask51; h.v[2] += c;
  c = h.v[2] >> 51; h.v[2] &= kMask51; h.v[3] += c;
  c = h.v[3] >> 51; h.v[3] &= kMask51; h.v[4] += c;
  c = h.v[4] >> 51; h.v[4] &= kMask51; h.v[0] += c * 19;
  c = h.v[0] >> 51; h.v[0] &= kMask51; h.v[1] += c;
}

inline void fe_add(Fe& h, const Fe& f, const Fe& g) {
  for (int i = 0; i < 5; ++i) h.v[i] = f.v[i] + g.v[i];
  fe_carry(h);
}

inline void fe_sub(Fe& h, const Fe& f, const Fe& g) {
  // 2p in 51-bit limbs, so the subtraction never underflows.
  h.v[0] = f.v[0] + 0xFFFFFFFFFFFDAull - g.v[0];
  h.v[1] = f.v[1] + 0xFFFFFFFFFFFFEull - g.v[1];
  h.v[2] = f.v[2] + 0xFFFFFFFFFFFFEull - g.v[2];
  h.v[3] = f.v[3] + 0xFFFFFFFFFFFFEull - g.v[3];
  h.v[4] = f.v[4] + 0xFFFFFFFFFFFFEull - g.v[4];
  fe_carry(h);
}

inline void fe_neg(Fe& h, const Fe& f) {
  Fe zero;
  fe_sub(h, zero, f);
}

inline void fe_mul(Fe& h, const Fe& f, const Fe& g) {
  const u64 f0 = f.v[0], f1 = f.v[1], f2 = f.v[2], f3 = f.v[3], f4 = f.v[4];
  const u64 g0 = g.v[0], g1 = g.v[1], g2 = g.v[2], g3 = g.v[3], g4 = g.v[4];
  const u64 g1_19 = 19 * g1, g2_19 = 19 * g2, g3_19 = 19 * g3, g4_19 = 19 * g4;
  u128 t0 = (u128)f0 * g0 + (u128)f1 * g4_19 + (u128)f2 * g3_19 + (u128)f3 * g2_19 + (u128)f4 * g1_19;
  u128 t1 = (u128)f0 * g1 + (u128)f1 * g0 + (u128)f2 * g4_19 + (u128)f3 * g3_19 + (u128)f4 * g2_19;
  u128 t2 = (u128)f0 * g2 + (u128)f1 * g1 + (u128)f2 * g0 + (u128)f3 * g4_19 + (u128)f4 * g3_19;
  u128 t3 = (u128)f0 * g3 + (u128)f1 * g2 + (u128)f2 * g1 + (u128)f3 * g0 + (u128)f4 * g4_19;
  u128 t4 = (u128)f0 * g4 + (u128)f1 * g3 + (u128)f2 * g2 + (u128)f3 * g1 + (u128)f4 * g0;

  u64 r0 = static_cast<u64>(t0) & kMask51; u128 c = t0 >> 51; t1 += c;
  u64 r1 = static_cast<u64>(t1) & kMask51; c = t1 >> 51; t2 += c;
  u64 r2 = static_cast<u64>(t2) & kMask51; c = t2 >> 51; t3 += c;
  u64 r3 = static_cast<u64>(t3) & kMask51; c = t3 >> 51; t4 += c;
  u64 r4 = static_cast<u64>(t4) & kMask51; c = t4 >> 51;
  r0 += static_cast<u64>(c) * 19;
  r1 += r0 >> 51; r0 &= kMask51;
  r2 += r1 >> 51; r1 &= kMask51;
  r3 += r2 >> 51; r2 &= kMask51;
  r4 += r3 >> 51; r3 &= kMask51;
  r0 += (r4 >> 51) * 19; r4 &= kMask51;
  r1 += r0 >> 51; r0 &= kMask51;

  h.v[0] = r0; h.v[1] = r1; h.v[2] = r2; h.v[3] = r3; h.v[4] = r4;
}

inline void fe_sq(Fe& h, const Fe& f) { fe_mul(h, f, f); }

inline void fe_mul_small(Fe& h, const Fe& f, u64 s) {
  u128 t[5];
  for (int i = 0; i < 5; ++i) t[i] = (u128)f.v[i] * s;
  u64 r0 = static_cast<u64>(t[0]) & kMask51; u128 c = t[0] >> 51; t[1] += c;
  u64 r1 = static_cast<u64>(t[1]) & kMask51; c = t[1] >> 51; t[2] += c;
  u64 r2 = static_cast<u64>(t[2]) & kMask51; c = t[2] >> 51; t[3] += c;
  u64 r3 = static_cast<u64>(t[3]) & kMask51; c = t[3] >> 51; t[4] += c;
  u64 r4 = static_cast<u64>(t[4]) & kMask51; c = t[4] >> 51;
  r0 += static_cast<u64>(c) * 19;
  r1 += r0 >> 51; r0 &= kMask51;
  r2 += r1 >> 51; r1 &= kMask51;
  r3 += r2 >> 51; r2 &= kMask51;
  r4 += r3 >> 51; r3 &= kMask51;
  r0 += (r4 >> 51) * 19; r4 &= kMask51;
  h.v[0] = r0; h.v[1] = r1; h.v[2] = r2; h.v[3] = r3; h.v[4] = r4;
}

inline u64 load64_le(const uint8_t* p) {
  u64 value = 0;
  for (int i = 0; i < 8; ++i) value |= static_cast<u64>(p[i]) << (8 * i);
  return value;
}

void fe_from_bytes(Fe& h, const uint8_t s[32]) {
  // The standard 51-bit unpack: each limb is read from the 8 bytes it starts in.
  h.v[0] = load64_le(s + 0) & kMask51;
  h.v[1] = (load64_le(s + 6) >> 3) & kMask51;
  h.v[2] = (load64_le(s + 12) >> 6) & kMask51;
  h.v[3] = (load64_le(s + 19) >> 1) & kMask51;
  h.v[4] = (load64_le(s + 24) >> 12) & kMask51;
}

void fe_to_bytes(uint8_t out[32], const Fe& in) {
  Fe h = in;
  fe_carry(h);
  // h is below 2p. q is 1 exactly when h >= p, and adding 19*q then carrying
  // subtracts p in the 2^255 - 19 sense, which is what makes the encoding
  // canonical: one value has exactly one representation.
  u64 q = (h.v[0] + 19) >> 51;
  q = (h.v[1] + q) >> 51;
  q = (h.v[2] + q) >> 51;
  q = (h.v[3] + q) >> 51;
  q = (h.v[4] + q) >> 51;
  h.v[0] += 19 * q;
  u64 c = h.v[0] >> 51; h.v[0] &= kMask51; h.v[1] += c;
  c = h.v[1] >> 51; h.v[1] &= kMask51; h.v[2] += c;
  c = h.v[2] >> 51; h.v[2] &= kMask51; h.v[3] += c;
  c = h.v[3] >> 51; h.v[3] &= kMask51; h.v[4] += c;
  h.v[4] &= kMask51;
  out[0] = static_cast<uint8_t>(h.v[0]);
  out[1] = static_cast<uint8_t>(h.v[0] >> 8);
  out[2] = static_cast<uint8_t>(h.v[0] >> 16);
  out[3] = static_cast<uint8_t>(h.v[0] >> 24);
  out[4] = static_cast<uint8_t>(h.v[0] >> 32);
  out[5] = static_cast<uint8_t>(h.v[0] >> 40);
  out[6] = static_cast<uint8_t>((h.v[0] >> 48) | (h.v[1] << 3));
  out[7] = static_cast<uint8_t>(h.v[1] >> 5);
  out[8] = static_cast<uint8_t>(h.v[1] >> 13);
  out[9] = static_cast<uint8_t>(h.v[1] >> 21);
  out[10] = static_cast<uint8_t>(h.v[1] >> 29);
  out[11] = static_cast<uint8_t>(h.v[1] >> 37);
  out[12] = static_cast<uint8_t>((h.v[1] >> 45) | (h.v[2] << 6));
  out[13] = static_cast<uint8_t>(h.v[2] >> 2);
  out[14] = static_cast<uint8_t>(h.v[2] >> 10);
  out[15] = static_cast<uint8_t>(h.v[2] >> 18);
  out[16] = static_cast<uint8_t>(h.v[2] >> 26);
  out[17] = static_cast<uint8_t>(h.v[2] >> 34);
  out[18] = static_cast<uint8_t>(h.v[2] >> 42);
  out[19] = static_cast<uint8_t>((h.v[2] >> 50) | (h.v[3] << 1));
  out[20] = static_cast<uint8_t>(h.v[3] >> 7);
  out[21] = static_cast<uint8_t>(h.v[3] >> 15);
  out[22] = static_cast<uint8_t>(h.v[3] >> 23);
  out[23] = static_cast<uint8_t>(h.v[3] >> 31);
  out[24] = static_cast<uint8_t>(h.v[3] >> 39);
  out[25] = static_cast<uint8_t>((h.v[3] >> 47) | (h.v[4] << 4));
  out[26] = static_cast<uint8_t>(h.v[4] >> 4);
  out[27] = static_cast<uint8_t>(h.v[4] >> 12);
  out[28] = static_cast<uint8_t>(h.v[4] >> 20);
  out[29] = static_cast<uint8_t>(h.v[4] >> 28);
  out[30] = static_cast<uint8_t>(h.v[4] >> 36);
  out[31] = static_cast<uint8_t>(h.v[4] >> 44);
}

// out = base^exponent, exponent little-endian.
void fe_pow(Fe& out, const Fe& base, const uint8_t* exponent, size_t bytes) {
  Fe result;
  result.v[0] = 1;
  for (size_t i = bytes; i-- > 0;) {
    for (int bit = 7; bit >= 0; --bit) {
      fe_sq(result, result);
      if ((exponent[i] >> bit) & 1) fe_mul(result, result, base);
    }
  }
  out = result;
}

bool fe_is_zero(const Fe& f) {
  uint8_t bytes[32];
  fe_to_bytes(bytes, f);
  for (uint8_t byte : bytes) {
    if (byte != 0) return false;
  }
  return true;
}

bool fe_equal(const Fe& a, const Fe& b) {
  uint8_t x[32];
  uint8_t y[32];
  fe_to_bytes(x, a);
  fe_to_bytes(y, b);
  return std::memcmp(x, y, 32) == 0;
}

struct Ge {
  Fe x, y, z, t;
};

void ge_identity(Ge& p) {
  p.x = Fe{};
  p.y = Fe{};
  p.y.v[0] = 1;
  p.z = Fe{};
  p.z.v[0] = 1;
  p.t = Fe{};
}

// The constants of the curve, computed once: d and 2d.
const Fe& curve_d() {
  static Fe d = [] {
    Fe numerator;
    numerator.v[0] = 121665;
    Fe denominator;
    denominator.v[0] = 121666;
    // 1/121666 = 121666^(p-2)
    uint8_t exponent[32];
    std::memset(exponent, 0xFF, sizeof(exponent));
    exponent[0] = 0xEB;  // p - 2 = 2^255 - 21
    exponent[31] = 0x7F;
    Fe inverse;
    fe_pow(inverse, denominator, exponent, sizeof(exponent));
    Fe d;
    fe_mul(d, numerator, inverse);
    fe_neg(d, d);
    return d;
  }();
  return d;
}

const Fe& sqrt_minus_one() {
  static Fe value = [] {
    Fe two;
    two.v[0] = 2;
    uint8_t exponent[32];
    std::memset(exponent, 0xFF, sizeof(exponent));
    exponent[0] = 0xFB;  // (p - 1) / 4 = 2^253 - 5
    exponent[31] = 0x1F;
    Fe out;
    fe_pow(out, two, exponent, sizeof(exponent));
    return out;
  }();
  return value;
}

void ge_add(Ge& r, const Ge& p, const Ge& q) {
  Fe a, b, c, d, e, f, g, h, t;
  fe_sub(a, p.y, p.x);
  fe_sub(t, q.y, q.x);
  fe_mul(a, a, t);                    // A = (Y1-X1)(Y2-X2)
  fe_add(b, p.y, p.x);
  fe_add(t, q.y, q.x);
  fe_mul(b, b, t);                    // B = (Y1+X1)(Y2+X2)
  fe_mul(c, p.t, q.t);
  fe_mul(c, c, curve_d());
  fe_mul_small(c, c, 2);              // C = 2 d T1 T2
  fe_mul(d, p.z, q.z);
  fe_mul_small(d, d, 2);              // D = 2 Z1 Z2
  fe_sub(e, b, a);
  fe_sub(f, d, c);
  fe_add(g, d, c);
  fe_add(h, b, a);
  fe_mul(r.x, e, f);
  fe_mul(r.y, g, h);
  fe_mul(r.t, e, h);
  fe_mul(r.z, f, g);
}

void ge_double(Ge& r, const Ge& p) {
  Fe a, b, c, d, e, g, f, h;
  fe_sq(a, p.x);
  fe_sq(b, p.y);
  fe_sq(c, p.z);
  fe_mul_small(c, c, 2);
  fe_neg(d, a);
  Fe sum;
  fe_add(sum, p.x, p.y);
  Fe sum_sq;
  fe_sq(sum_sq, sum);
  fe_sub(e, sum_sq, a);
  fe_sub(e, e, b);
  fe_add(g, d, b);
  fe_sub(f, g, c);
  fe_sub(h, d, b);
  fe_mul(r.x, e, f);
  fe_mul(r.y, g, h);
  fe_mul(r.t, e, h);
  fe_mul(r.z, f, g);
}

void ge_mul_bits(Ge& out, const Ge& base, const uint8_t* scalar, size_t bytes) {
  Ge result;
  ge_identity(result);
  for (size_t i = bytes; i-- > 0;) {
    for (int bit = 7; bit >= 0; --bit) {
      ge_double(result, result);
      if ((scalar[i] >> bit) & 1) {
        Ge sum;
        ge_add(sum, result, base);
        result = sum;
      }
    }
  }
  out = result;
}

bool ge_from_bytes(Ge& out, const uint8_t s[32]) {
  uint8_t copy[32];
  std::memcpy(copy, s, 32);
  const bool sign = (copy[31] & 0x80) != 0;
  copy[31] &= 0x7F;

  Fe y;
  fe_from_bytes(y, copy);
  // A y that does not re-encode to the same bytes is not a canonical point.
  uint8_t back[32];
  fe_to_bytes(back, y);
  for (int i = 0; i < 32; ++i) {
    if (back[i] != copy[i]) return false;
  }

  Fe y2, u, v;
  fe_sq(y2, y);
  Fe one;
  one.v[0] = 1;
  fe_sub(u, y2, one);
  fe_mul(v, y2, curve_d());
  fe_add(v, v, one);

  // x = u v^3 (u v^7)^((p-5)/8)
  Fe v3, v7, uv7, power, x, x2, vx2;
  fe_sq(v3, v);
  fe_mul(v3, v3, v);
  fe_sq(v7, v3);
  fe_mul(v7, v7, v);
  fe_mul(uv7, u, v7);
  uint8_t exponent[32];
  std::memset(exponent, 0xFF, sizeof(exponent));
  exponent[0] = 0xFD;  // (p - 5) / 8 = 2^252 - 3
  exponent[31] = 0x0F;
  fe_pow(power, uv7, exponent, sizeof(exponent));
  fe_mul(x, u, v3);
  fe_mul(x, x, power);

  fe_sq(x2, x);
  fe_mul(vx2, v, x2);
  if (!fe_equal(vx2, u)) {
    Fe neg_u;
    fe_neg(neg_u, u);
    if (!fe_equal(vx2, neg_u)) return false;
    fe_mul(x, x, sqrt_minus_one());
  }

  if (fe_is_zero(x) && sign) return false;
  uint8_t xbytes[32];
  fe_to_bytes(xbytes, x);
  if (((xbytes[0] & 1) != 0) != sign) fe_neg(x, x);

  out.x = x;
  out.y = y;
  out.z = Fe{};
  out.z.v[0] = 1;
  fe_mul(out.t, x, y);
  return true;
}

bool ge_equal(const Ge& a, const Ge& b) {
  Fe ax, bx, ay, by;
  fe_mul(ax, a.x, b.z);
  fe_mul(bx, b.x, a.z);
  if (!fe_equal(ax, bx)) return false;
  fe_mul(ay, a.y, b.z);
  fe_mul(by, b.y, a.z);
  return fe_equal(ay, by);
}

// L = 2^252 + 27742317777372353535851937790883648493, little-endian.
const uint8_t kOrder[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                            0xa2, 0xde, 0xf9, 0xde, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10};

bool scalar_below_order(const uint8_t s[32]) {
  for (int i = 31; i >= 0; --i) {
    if (s[i] < kOrder[i]) return true;
    if (s[i] > kOrder[i]) return false;
  }
  return false;  // equal is not below
}

// The base point B, in its compressed form: y = 4/5 with x even, which is the
// 0x58 followed by 0x66 that RFC 8032 §5.1 names.
const uint8_t kBasePoint[32] = {0x58, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
                                0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
                                0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66};

}  // namespace

bool ed25519_verify(const uint8_t signature[64], const uint8_t public_key[32], const uint8_t* message,
                    size_t message_size) {
  if (signature == nullptr || public_key == nullptr) return false;
  if (!scalar_below_order(signature + 32)) return false;

  Ge a;
  Ge r;
  if (!ge_from_bytes(a, public_key)) return false;
  if (!ge_from_bytes(r, signature)) return false;

  // h = SHA-512(R || A || M)
  std::vector<uint8_t> input;
  input.reserve(64 + message_size);
  input.insert(input.end(), signature, signature + 32);
  input.insert(input.end(), public_key, public_key + 32);
  if (message_size > 0) input.insert(input.end(), message, message + message_size);
  uint8_t h[64];
  sha512(input.data(), input.size(), h);

  // The base point, in its compressed form.
  Ge base;
  if (!ge_from_bytes(base, kBasePoint)) return false;

  Ge left;
  Ge h_a;
  Ge right;
  ge_mul_bits(left, base, signature + 32, 32);
  ge_mul_bits(h_a, a, h, sizeof(h));
  ge_add(right, r, h_a);
  return ge_equal(left, right);
}

bool ed25519_verify_hex(std::string_view signature_hex, std::string_view public_key_hex,
                        std::string_view message) {
  std::vector<uint8_t> signature;
  std::vector<uint8_t> key;
  if (!hex_decode(trim(signature_hex), signature) || signature.size() != 64) return false;
  if (!hex_decode(trim(public_key_hex), key) || key.size() != 32) return false;
  return ed25519_verify(signature.data(), key.data(), reinterpret_cast<const uint8_t*>(message.data()),
                        message.size());
}

bool keyring_configured(std::string_view public_key_hex) {
  const std::string key = trim(public_key_hex);
  return key.size() == 64 && is_hex_digest(key, 32);
}

#if defined(NEBULA_TESTS)
// ---------------------------------------------------------------------------
// Ed25519 (RFC 8032) signing — test builds only.
//
// NEBULA_TESTS is defined when NEBULA_BUILD_TESTS is on, so a shipping
// launcher can verify a ticket and has no code with which to mint one. This
// exists so that the CTest suite can sign a ticket with a test key and push it
// through the same verification the product uses.
// ---------------------------------------------------------------------------
namespace {

// y = Y/Z as the low 255 bits, and the low bit of x = X/Z in the top one.
void ge_encode_point(uint8_t out[32], const Ge& p) {
  uint8_t exponent[32];
  std::memset(exponent, 0xFF, sizeof(exponent));
  exponent[0] = 0xEB;  // p - 2 = 2^255 - 21
  exponent[31] = 0x7F;
  Fe inverse;
  fe_pow(inverse, p.z, exponent, sizeof(exponent));
  Fe x;
  Fe y;
  fe_mul(x, p.x, inverse);
  fe_mul(y, p.y, inverse);
  fe_to_bytes(out, y);
  uint8_t x_bytes[32];
  fe_to_bytes(x_bytes, x);
  out[31] = static_cast<uint8_t>((out[31] & 0x7F) | ((x_bytes[0] & 0x01) << 7));
}

// A scalar reduced modulo the group order. The limbs are base 256, and one
// pass leaves the scalar canonical: what makes a signature non-malleable.
void scalar_reduce(uint8_t out[32], int64_t x[64]) {
  for (int i = 63; i >= 32; --i) {
    int64_t carry = 0;
    int j = i - 32;
    for (; j < i - 12; ++j) {
      x[j] += carry - 16 * x[i] * static_cast<int64_t>(kOrder[j - (i - 32)]);
      carry = (x[j] + 128) >> 8;
      x[j] -= carry * 256;
    }
    x[j] += carry;
    x[i] = 0;
  }
  int64_t carry = 0;
  for (int j = 0; j < 32; ++j) {
    x[j] += carry - (x[31] >> 4) * static_cast<int64_t>(kOrder[j]);
    carry = x[j] >> 8;
    x[j] &= 255;
  }
  for (int j = 0; j < 32; ++j) x[j] -= carry * static_cast<int64_t>(kOrder[j]);
  for (int i = 0; i < 32; ++i) {
    x[i + 1] += x[i] >> 8;
    out[i] = static_cast<uint8_t>(x[i] & 255);
  }
}

void scalar_from_bytes(uint8_t out[32], const uint8_t bytes[64]) {
  int64_t x[64];
  for (int i = 0; i < 64; ++i) x[i] = static_cast<int64_t>(bytes[i]);
  scalar_reduce(out, x);
}

// S = (r + k a) mod L, the last line of RFC 8032 §5.1.6.
void scalar_mul_add(uint8_t out[32], const uint8_t r[32], const uint8_t k[32],
                    const uint8_t a[32]) {
  int64_t x[64];
  for (int i = 0; i < 64; ++i) x[i] = 0;
  for (int i = 0; i < 32; ++i) x[i] = static_cast<int64_t>(r[i]);
  for (int i = 0; i < 32; ++i) {
    for (int j = 0; j < 32; ++j) {
      x[i + j] += static_cast<int64_t>(k[i]) * static_cast<int64_t>(a[j]);
    }
  }
  scalar_reduce(out, x);
}

// The clamped private scalar of a seed, and the prefix the nonce is made from:
// a = SHA-512(seed)[0..31] clamped, prefix = the other half.
void seeded_scalar(const uint8_t seed[32], uint8_t scalar[32], uint8_t prefix[32]) {
  uint8_t digest[64];
  sha512(seed, 32, digest);
  std::memcpy(scalar, digest, 32);
  scalar[0] = static_cast<uint8_t>(scalar[0] & 248);
  scalar[31] = static_cast<uint8_t>((scalar[31] & 127) | 64);
  std::memcpy(prefix, digest + 32, 32);
}

}  // namespace

bool ed25519_public_key(const uint8_t seed[32], uint8_t public_key[32]) {
  if (seed == nullptr || public_key == nullptr) return false;
  uint8_t scalar[32];
  uint8_t prefix[32];
  seeded_scalar(seed, scalar, prefix);
  Ge base;
  if (!ge_from_bytes(base, kBasePoint)) return false;
  Ge point;
  ge_mul_bits(point, base, scalar, 32);
  ge_encode_point(public_key, point);
  return true;
}

bool ed25519_sign(const uint8_t seed[32], const uint8_t* message, size_t message_size,
                  uint8_t signature[64]) {
  if (seed == nullptr || signature == nullptr) return false;
  if (message == nullptr && message_size != 0) return false;
  uint8_t scalar[32];
  uint8_t prefix[32];
  seeded_scalar(seed, scalar, prefix);
  Ge base;
  if (!ge_from_bytes(base, kBasePoint)) return false;
  uint8_t public_key[32];
  if (!ed25519_public_key(seed, public_key)) return false;

  // r = SHA-512(prefix || M) mod L, and R = [r]B.
  std::vector<uint8_t> input;
  input.reserve(32 + message_size);
  input.insert(input.end(), prefix, prefix + 32);
  if (message_size > 0) input.insert(input.end(), message, message + message_size);
  uint8_t digest[64];
  sha512(input.data(), input.size(), digest);
  uint8_t r[32];
  scalar_from_bytes(r, digest);
  Ge r_point;
  ge_mul_bits(r_point, base, r, 32);
  ge_encode_point(signature, r_point);

  // k = SHA-512(R || A || M) mod L, and S = (r + k a) mod L.
  std::vector<uint8_t> second;
  second.reserve(64 + message_size);
  second.insert(second.end(), signature, signature + 32);
  second.insert(second.end(), public_key, public_key + 32);
  if (message_size > 0) second.insert(second.end(), message, message + message_size);
  sha512(second.data(), second.size(), digest);
  uint8_t k[32];
  scalar_from_bytes(k, digest);
  scalar_mul_add(signature + 32, r, k, scalar);
  return true;
}

std::string ed25519_public_key_hex(std::string_view seed_hex) {
  std::vector<uint8_t> seed;
  if (!hex_decode(trim(seed_hex), seed) || seed.size() != 32) return std::string();
  uint8_t public_key[32];
  if (!ed25519_public_key(seed.data(), public_key)) return std::string();
  return hex_encode(public_key, 32);
}

bool ed25519_sign_hex(std::string_view seed_hex, std::string_view message,
                      std::string& signature_hex) {
  signature_hex.clear();
  std::vector<uint8_t> seed;
  if (!hex_decode(trim(seed_hex), seed) || seed.size() != 32) return false;
  uint8_t signature[64];
  if (!ed25519_sign(seed.data(), reinterpret_cast<const uint8_t*>(message.data()),
                    message.size(), signature)) {
    return false;
  }
  signature_hex = hex_encode(signature, 64);
  return true;
}
#endif  // NEBULA_TESTS

}  // namespace nebula
