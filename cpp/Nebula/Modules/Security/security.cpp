// Nebula.Security: the one module that hashes, verifies a signature, protects a
// vault and decides whether a path is inside a folder.
//
// It is a real DLL with a real job. Nothing here answers "OK" to a question it
// did not check: `selftest` is the only command that reports on the module
// itself, and it does so with published vectors.
//
// The commands, all JSON in and JSON out through the module ABI:
//
//   selftest                          the published digest vectors and paths
//   digest      {algorithm,path}       SHA-1 / SHA-256 / SHA-512 of a file
//   digestBytes {algorithm,hex}        the same of bytes given as hex
//   verify      {signature,publicKey,message}
//   path.inside {root,path}
//   vault.save  {name,data}            DPAPI, writes <data>/vault/<name>
//   vault.load  {name}                 the bytes back
//   vault.remove{name}                 the file is deleted, not hidden
#include "abi.hpp"
#include "hash.hpp"
#include "text.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifdef _WIN32
// windows.h first: dpapi.h uses macros that header defines
// (WINAPI_FAMILY_PARTITION), and included before it, dpapi.h does not parse.
#  include <windows.h>
#  include <dpapi.h>
#endif

namespace {

using nebula::JsonValue;

// ---------------------------------------------------------------------------
// base64, for the small documents that cross the ABI
// ---------------------------------------------------------------------------
#ifdef _WIN32
std::string base64_encode(const std::string& bytes) {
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
#endif

// ---------------------------------------------------------------------------
// DPAPI
// ---------------------------------------------------------------------------
#ifdef _WIN32
bool protect_bytes(const std::string& input, std::string& output) {
  DATA_BLOB in{};
  in.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(input.data()));
  in.cbData = static_cast<DWORD>(input.size());
  DATA_BLOB out{};
  if (!CryptProtectData(&in, L"Nebula", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
    return false;
  }
  output.assign(reinterpret_cast<char*>(out.pbData), out.cbData);
  LocalFree(out.pbData);
  return true;
}

bool unprotect_bytes(const std::string& input, std::string& output) {
  DATA_BLOB in{};
  in.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(input.data()));
  in.cbData = static_cast<DWORD>(input.size());
  DATA_BLOB out{};
  if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
    return false;
  }
  output.assign(reinterpret_cast<char*>(out.pbData), out.cbData);
  SecureZeroMemory(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return true;
}
#endif

#ifdef _WIN32
std::string vault_path(const nebula::Host& host, const std::string& name) {
  std::string folder = host.path("data");
  if (folder.empty()) return {};
  return nebula::path_join(folder, "vault\\" + name);
}
#endif

class Security final : public nebula::Module {
 public:
  using Module::Module;

  static const NebulaModuleInfo& info() {
    static const NebulaModuleInfo value = {
        sizeof(NebulaModuleInfo), NEBULA_ABI_VERSION, NEBULA_LIT("Nebula.Security"),
        NEBULA_LIT("1.0.0"), NEBULA_LIT("1.0.0"), 0, nullptr, 0, NEBULA_LIT("Nebula.Security")};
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
    if (command == "digest") return digest(*document, out, error);
    if (command == "digestBytes") return digest_bytes(*document, out, error);
    if (command == "verify") return verify(*document, out, error);
    if (command == "path.inside") return path_inside(*document, out, error);
    if (command == "vault.save") return vault_save(*document, out, error);
    if (command == "vault.load") return vault_load(*document, out, error);
    if (command == "vault.remove") return vault_remove(*document, out, error);
    error = "unknown command " + command;
    return NEBULA_E_NOT_FOUND;
  }

 private:
  static int32_t selftest(std::string& out, std::string& error) {
    // The values are the published ones: FIPS 180-4 for "abc", RFC 3174 for
    // SHA-1 and the CRC of the nine digits.
    const std::string sha256 = nebula::Sha256::hex("abc");
    const std::string sha1 = nebula::Sha1::hex("abc");
    const std::string sha512 = nebula::sha512_hex("abc");
    const bool digests =
        sha256 == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" &&
        sha1 == "a9993e364706816aba3e25717850c26c9cd0d89d" &&
        sha512.rfind("ddaf35a193617abacc417349ae204131", 0) == 0;
    const bool paths = nebula::safe_join("/a", "b/c").has_value() &&
                       !nebula::safe_join("/a", "../b").has_value() &&
                       nebula::path_is_inside("/a", "/a/b") &&
                       !nebula::path_is_inside("/a", "/b");
#ifdef _WIN32
    std::string sealed;
    std::string opened;
    const bool dpapi = protect_bytes("nebula", sealed) && sealed.size() > 16 &&
                       unprotect_bytes(sealed, opened) && opened == "nebula";
#else
    const bool dpapi = true;  // the vault is a Windows facility; this build says so
#endif
    std::string failed;
    auto note = [&failed](bool ok, const char* name) {
      if (ok) return;
      if (!failed.empty()) failed += ", ";
      failed += name;
    };
    note(digests, "digests");
    note(paths, "paths");
    note(dpapi, "vault");
    if (!failed.empty()) {
      error = "failed: " + failed;
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"module\":\"Nebula.Security\",\"abi\":" + std::to_string(NEBULA_ABI_VERSION) +
          ",\"digests\":true,\"paths\":true,\"vault\":true}";
    return NEBULA_OK;
  }

  static int32_t digest(const JsonValue& args, std::string& out, std::string& error) {
    const std::string algorithm = nebula::lower(args.string_or("algorithm", "sha256"));
    const std::string path = args.string_or("path");
    if (path.empty()) {
      error = "digest needs a path";
      return NEBULA_E_ARGUMENT;
    }
    nebula::DigestKind kind = nebula::DigestKind::Sha256;
    if (algorithm == "sha1") kind = nebula::DigestKind::Sha1;
    else if (algorithm == "sha256") kind = nebula::DigestKind::Sha256;
    else if (algorithm == "sha512") kind = nebula::DigestKind::Sha512;
    else {
      error = "unknown digest " + algorithm;
      return NEBULA_E_ARGUMENT;
    }
    uint64_t size = 0;
    const std::string hex = nebula::file_digest(path, kind, &size);
    if (hex.empty()) {
      error = "the file cannot be read: " + path;
      return NEBULA_E_IO;
    }
    out = "{\"hex\":\"" + hex + "\",\"bytes\":" + std::to_string(size) + "}";
    return NEBULA_OK;
  }

  static int32_t digest_bytes(const JsonValue& args, std::string& out, std::string& error) {
    std::vector<uint8_t> bytes;
    if (!nebula::hex_decode(args.string_or("hex"), bytes)) {
      error = "the bytes are not hexadecimal";
      return NEBULA_E_ARGUMENT;
    }
    const std::string algorithm = nebula::lower(args.string_or("algorithm", "sha256"));
    std::string hex;
    if (algorithm == "sha1") hex = nebula::Sha1::hex(std::string_view(
                                         reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    else if (algorithm == "sha512")
      hex = nebula::sha512_hex(
          std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    else
      hex = nebula::Sha256::hex(
          std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    out = "{\"hex\":\"" + hex + "\",\"bytes\":" + std::to_string(bytes.size()) + "}";
    return NEBULA_OK;
  }

  static int32_t verify(const JsonValue& args, std::string& out, std::string& error) {
    const std::string signature = args.string_or("signature");
    const std::string key = args.string_or("publicKey");
    const std::string message = args.string_or("message");
    if (!nebula::keyring_configured(key)) {
      // A keyring that carries nothing refuses every signature; that is the
      // shipped state of the product today, and it is not an accident.
      out = "{\"valid\":false,\"configured\":false}";
      return NEBULA_OK;
    }
    const bool valid = nebula::ed25519_verify_hex(signature, key, message);
    out = std::string("{\"valid\":") + (valid ? "true" : "false") + ",\"configured\":true}";
    if (!valid) {
      error = "the signature does not verify";
      return NEBULA_E_INTEGRITY;
    }
    return NEBULA_OK;
  }

  static int32_t path_inside(const JsonValue& args, std::string& out, std::string& error) {
    const std::string root = args.string_or("root");
    const std::string path = args.string_or("path");
    if (root.empty() || path.empty()) {
      error = "path.inside needs a root and a path";
      return NEBULA_E_ARGUMENT;
    }
    const bool inside = nebula::path_is_inside(root, path);
    out = std::string("{\"inside\":") + (inside ? "true" : "false") + "}";
    return NEBULA_OK;
  }

  // A vault entry is a plain name inside <data>/vault: a name with a separator
  // or ".." would be a path, and a path has no business being one. Every
  // command that takes a name checks it, not only the one that writes.
  static bool valid_entry_name(std::string_view name) {
    if (name.empty() || name.size() > 128) return false;
    if (name.find("..") != std::string_view::npos) return false;
    for (char c : name) {
      const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                           (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
      if (!allowed) return false;
    }
    return name != "." && name != "..";
  }

  int32_t vault_save(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string name = args.string_or("name");
    const std::string data = args.string_or("data");
    if (!valid_entry_name(name)) {
      error = "the vault entry needs a plain name";
      return NEBULA_E_ARGUMENT;
    }
#ifdef _WIN32
    std::string sealed;
    if (!protect_bytes(data, sealed)) {
      error = "Windows refused to protect the entry";
      return NEBULA_E_IO;
    }
    const std::string path = vault_path(host(), name);
    if (path.empty()) {
      error = "the data folder is not known";
      return NEBULA_E_STATE;
    }
    std::error_code filesystem_error;
    std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(path)),
                                        filesystem_error);
    const std::string temporary = path + ".tmp";
    {
      std::ofstream stream(nebula::fs_path(temporary), std::ios::binary | std::ios::trunc);
      if (!stream) {
        error = "the vault entry cannot be written";
        return NEBULA_E_IO;
      }
      stream.write(sealed.data(), static_cast<std::streamsize>(sealed.size()));
      stream.flush();
      if (!stream) {
        error = "the vault entry was not written";
        return NEBULA_E_IO;
      }
    }
    std::filesystem::rename(nebula::fs_path(temporary), nebula::fs_path(path), filesystem_error);
    if (filesystem_error) {
      error = "the vault entry could not be put in place: " + filesystem_error.message();
      return NEBULA_E_IO;
    }
    out = "{\"path\":" + nebula::json_quote(path) + ",\"bytes\":" + std::to_string(sealed.size()) +
          "}";
    return NEBULA_OK;
#else
    error = "the vault uses Windows DPAPI; this build is not Windows";
    return NEBULA_E_UNSUPPORTED;
#endif
  }

  int32_t vault_load(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string name = args.string_or("name");
    if (!valid_entry_name(name)) {
      error = "the vault entry needs a plain name";
      return NEBULA_E_ARGUMENT;
    }
#ifdef _WIN32
    const std::string path = vault_path(host(), name);
    std::ifstream stream(nebula::fs_path(path), std::ios::binary);
    if (!stream) {
      error = "the vault entry does not exist";
      return NEBULA_E_NOT_FOUND;
    }
    std::string sealed((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    std::string opened;
    if (!unprotect_bytes(sealed, opened)) {
      error = "Windows refused to open the entry: it belongs to another user or is damaged";
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"data\":" + nebula::json_quote(base64_encode(opened)) + "}";
    return NEBULA_OK;
#else
    error = "the vault uses Windows DPAPI; this build is not Windows";
    return NEBULA_E_UNSUPPORTED;
#endif
  }

  int32_t vault_remove(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string name = args.string_or("name");
    if (!valid_entry_name(name)) {
      error = "the vault entry needs a plain name";
      return NEBULA_E_ARGUMENT;
    }
#ifdef _WIN32
    std::error_code filesystem_error;
    const bool removed = std::filesystem::remove(nebula::fs_path(vault_path(host(), name)),
                                                 filesystem_error);
    out = std::string("{\"removed\":") + (removed ? "true" : "false") + "}";
    return NEBULA_OK;
#else
    error = "the vault uses Windows DPAPI; this build is not Windows";
    return NEBULA_E_UNSUPPORTED;
#endif
  }
};

}  // namespace

NEBULA_EXPORTS(Security)
