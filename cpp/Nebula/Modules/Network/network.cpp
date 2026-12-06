// Nebula.Network: the module that talks to the world.
//
// It owns HTTPS requests, resumed downloads with a digest, ZIP extraction and
// the Server List Ping of Minecraft 1.8.9. Nothing else in the launcher opens
// a socket.
//
// The ZIP reader is shared code and runs everywhere, so `selftest` proves the
// extraction path on the Linux runner as well as on Windows. The HTTP and ping
// commands use WinHTTP and Winsock, and a non-Windows build answers
// NEBULA_E_UNSUPPORTED for them rather than pretending to have a network.
//
// Commands:
//   selftest                      a stored ZIP written and read back, CRC checked
//   zip.extract {archive,dest}    safe extraction, limits, per-entry CRC
//   zip.entries {archive}        what the archive holds
//   zip.check   {entries,allow,maxFiles,maxBytes}  the release's own file list,
//                                checked before anything is written
//   http.fetch  {url,maxBytes}    a small document (a manifest, an API answer)
//   http.probe  {url}             whether a file is published there: HEAD, then a
//                                 one-byte GET for a host that has no HEAD
//   http.request{method,url,headers,body,maxBytes}  one request with a body,
//                                 which is what an OAuth token endpoint needs;
//                                 the answer's status is the caller's to read
//   download    {url,dest,sha256,size,resume}  resumed, digest-checked, with
//                                a progress event and a cancel command
//   net.cancel                    stop the download in progress
//   ping        {address,timeoutMs}            Minecraft Server List Ping
#include "abi.hpp"
#include "hash.hpp"
#include "puff.h"
#include "text.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
// winsock2.h must be included before windows.h: mingw says so with a
// #warning, and this build treats a warning as an error.
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
#  include <winhttp.h>
#endif

namespace {

using nebula::JsonValue;

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

struct ZipEntry {
  std::string name;
  uint16_t flags = 0;
  uint16_t method = 0;
  uint32_t crc = 0;
  uint32_t compressed = 0;
  uint32_t uncompressed = 0;
  uint32_t local_offset = 0;
  bool directory = false;
};

struct ZipLimits {
  size_t entries = 20000;
  uint64_t total = 8ull << 30;
  uint64_t single = 512ull << 20;
};

bool read_at(std::ifstream& stream, uint64_t offset, void* buffer, size_t size) {
  stream.clear();
  stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
  if (!stream) return false;
  stream.read(static_cast<char*>(buffer), static_cast<std::streamsize>(size));
  return static_cast<size_t>(stream.gcount()) == size;
}

// Reads the central directory: the one place a ZIP says what it holds. The
// local headers are only used to find where an entry's bytes start.
bool read_zip(const std::string& archive, std::vector<ZipEntry>& entries, std::string& error) {
  std::ifstream stream(nebula::fs_path(archive), std::ios::binary);
  if (!stream) {
    error = "the archive cannot be opened";
    return false;
  }
  stream.seekg(0, std::ios::end);
  const auto size = static_cast<uint64_t>(stream.tellg());
  if (size < 22) {
    error = "the archive is too small to be a ZIP";
    return false;
  }
  const uint64_t window = size < (64 * 1024) ? size : (64 * 1024);
  std::vector<uint8_t> tail(static_cast<size_t>(window));
  if (!read_at(stream, size - window, tail.data(), tail.size())) {
    error = "the end of the archive cannot be read";
    return false;
  }
  int64_t eocd = -1;
  for (size_t i = tail.size() >= 22 ? tail.size() - 22 + 1 : 0; i-- > 0;) {
    if (tail[i] == 0x50 && tail[i + 1] == 0x4b && tail[i + 2] == 0x05 && tail[i + 3] == 0x06) {
      eocd = static_cast<int64_t>(i);
      break;
    }
  }
  if (eocd < 0) {
    error = "the archive has no end-of-central-directory record";
    return false;
  }
  const uint8_t* record = tail.data() + eocd;
  const uint16_t count = le16(record + 10);
  const uint32_t directory_size = le32(record + 12);
  const uint32_t directory_offset = le32(record + 16);
  if (count == 0) {
    error = "the archive is empty";
    return false;
  }
  if (count > 20000) {
    error = "the archive holds too many entries";
    return false;
  }
  if (static_cast<uint64_t>(directory_offset) + directory_size > size) {
    error = "the archive's directory lies outside the file";
    return false;
  }
  std::vector<uint8_t> directory(directory_size);
  if (!read_at(stream, directory_offset, directory.data(), directory.size())) {
    error = "the archive's directory cannot be read";
    return false;
  }

  size_t offset = 0;
  for (uint16_t index = 0; index < count; ++index) {
    if (offset + 46 > directory.size()) {
      error = "the archive's directory is truncated";
      return false;
    }
    const uint8_t* header = directory.data() + offset;
    if (le32(header) != 0x02014b50u) {
      error = "the archive's directory has a bad signature";
      return false;
    }
    const uint16_t name_length = le16(header + 28);
    const uint16_t extra_length = le16(header + 30);
    const uint16_t comment_length = le16(header + 32);
    if (offset + 46 + name_length + extra_length + comment_length > directory.size()) {
      error = "the archive's directory entry is truncated";
      return false;
    }
    ZipEntry entry;
    entry.flags = le16(header + 8);
    entry.method = le16(header + 10);
    entry.crc = le32(header + 16);
    entry.compressed = le32(header + 20);
    entry.uncompressed = le32(header + 24);
    entry.local_offset = le32(header + 42);
    entry.name.assign(reinterpret_cast<const char*>(header + 46), name_length);
    entry.directory = !entry.name.empty() && (entry.name.back() == '/' || entry.name.back() == '\\');
    if ((entry.flags & 1) != 0) {
      error = "the archive is encrypted";
      return false;
    }
    if (entry.method != 0 && entry.method != 8) {
      error = "the archive uses a compression the launcher does not read";
      return false;
    }
    if (entry.uncompressed > 512ull << 20) {
      error = "an entry in the archive is too large";
      return false;
    }
    entries.push_back(std::move(entry));
    offset += 46u + name_length + extra_length + comment_length;
  }
  return true;
}

// The uncompressed bytes of one entry. Extraction and the single-entry read
// share it, so an archive is decompressed in exactly one place.
bool read_entry_bytes(std::ifstream& stream, const ZipEntry& entry, std::vector<uint8_t>& data,
                      std::string& error) {
  uint8_t local[30];
  if (!read_at(stream, entry.local_offset, local, sizeof(local)) || le32(local) != 0x04034b50u) {
    error = "the archive has a bad local header for " + entry.name;
    return false;
  }
  const uint64_t data_offset = static_cast<uint64_t>(entry.local_offset) + 30 + le16(local + 26) +
                               le16(local + 28);
  std::vector<uint8_t> compressed(entry.compressed);
  if (entry.compressed > 0 && !read_at(stream, data_offset, compressed.data(), compressed.size())) {
    error = "the archive's bytes for " + entry.name + " cannot be read";
    return false;
  }
  data.resize(entry.uncompressed);
  if (entry.method == 0) {
    if (data.size() != compressed.size()) {
      error = "a stored entry has the wrong size: " + entry.name;
      return false;
    }
    if (!data.empty()) std::memcpy(data.data(), compressed.data(), data.size());
  } else {
    unsigned long dest_length = static_cast<unsigned long>(data.size());
    unsigned long source_length = static_cast<unsigned long>(compressed.size());
    const int result = puff(data.data(), &dest_length, compressed.data(), &source_length);
    if (result != 0 || dest_length != data.size()) {
      error = "an entry is not a valid deflate stream: " + entry.name;
      return false;
    }
  }
  if (nebula::crc32(data.data(), data.size()) != entry.crc) {
    error = "an entry does not match its CRC: " + entry.name;
    return false;
  }
  return true;
}

// A prefix an extraction leaves out: `META-INF/` of a library jar is a
// signature, not a file the game loads, and a library's own `extract.exclude`
// list is the same kind of name.
bool skipped_entry(std::string_view name, const std::vector<std::string>& prefixes) {
  for (const std::string& prefix : prefixes) {
    if (prefix.empty()) continue;
    if (nebula::starts_with(name, prefix)) return true;
  }
  return false;
}

bool extract_zip(const std::string& archive, const std::string& destination, std::string& error,
                 uint64_t* written_out = nullptr,
                 const std::vector<std::string>& skip = {}) {
  std::vector<ZipEntry> entries;
  if (!read_zip(archive, entries, error)) return false;
  if (entries.size() > static_cast<size_t>(20000)) {
    error = "the archive holds too many entries";
    return false;
  }
  std::ifstream stream(nebula::fs_path(archive), std::ios::binary);
  uint64_t total = 0;
  uint64_t written = 0;
  for (const ZipEntry& entry : entries) {
    if (skipped_entry(entry.name, skip)) continue;
    total += entry.uncompressed;
    if (total > (8ull << 30)) {
      error = "the archive expands beyond the limit";
      return false;
    }
    auto target = nebula::safe_join(destination, entry.name);
    if (!target) {
      error = "the archive names a path outside the folder it was told to unpack into: " + entry.name;
      return false;
    }
    if (entry.directory) {
      std::error_code filesystem_error;
      std::filesystem::create_directories(nebula::fs_path(*target), filesystem_error);
      continue;
    }
    std::vector<uint8_t> data;
    if (!read_entry_bytes(stream, entry, data, error)) return false;
    std::error_code filesystem_error;
    std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(*target)),
                                        filesystem_error);
    std::ofstream out(nebula::fs_path(*target), std::ios::binary | std::ios::trunc);
    if (!out) {
      error = "an entry cannot be written: " + entry.name;
      return false;
    }
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    out.flush();
    if (!out) {
      error = "an entry was not written: " + entry.name;
      return false;
    }
    written += data.size();
  }
  if (written_out != nullptr) *written_out = written;
  return true;
}

// The host of an http(s) address, with the port, for the attempt log. The path
// and its query are not logged, since a release URL's query may hold a token.
std::string host_of_url(const std::string& url) {
  const size_t scheme = url.find("://");
  if (scheme == std::string::npos) return {};
  const size_t slash = url.find('/', scheme + 3);
  return slash == std::string::npos ? url.substr(scheme + 3)
                                    : url.substr(scheme + 3, slash - scheme - 3);
}

// A small stored ZIP, built here so the extraction path has a real archive to
// read on every platform and without a fixture file.
std::string sample_zip() {
  const std::string name = "hello.txt";
  const std::string body = "Nebula network selftest\n";
  std::string out;
  auto put16 = [&out](uint16_t value) {
    out += static_cast<char>(value & 0xFF);
    out += static_cast<char>((value >> 8) & 0xFF);
  };
  auto put32 = [&out](uint32_t value) {
    for (int i = 0; i < 4; ++i) out += static_cast<char>((value >> (8 * i)) & 0xFF);
  };
  const uint32_t crc = nebula::crc32(body.data(), body.size());
  // local header
  put32(0x04034b50u); put16(20); put16(0); put16(0); put16(0); put16(0);
  put32(crc); put32(static_cast<uint32_t>(body.size())); put32(static_cast<uint32_t>(body.size()));
  put16(static_cast<uint16_t>(name.size())); put16(0);
  out += name;
  out += body;
  const uint32_t central_offset = static_cast<uint32_t>(out.size());
  // central header
  put32(0x02014b50u); put16(20); put16(20); put16(0); put16(0); put16(0); put16(0);
  put32(crc); put32(static_cast<uint32_t>(body.size())); put32(static_cast<uint32_t>(body.size()));
  put16(static_cast<uint16_t>(name.size())); put16(0); put16(0); put16(0); put16(0); put32(0);
  put32(0);
  out += name;
  const uint32_t central_size = static_cast<uint32_t>(out.size()) - central_offset;
  // end of central directory
  put32(0x06054b50u); put16(0); put16(0); put16(1); put16(1);
  put32(central_size); put32(central_offset); put16(0);
  return out;
}

#ifdef _WIN32
std::wstring widen(const std::string& text) {
  if (text.empty()) return {};
  const int size =
      MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  std::wstring wide(static_cast<size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
  return wide;
}

struct Url {
  bool secure = true;
  std::wstring host;
  uint16_t port = 0;
  std::wstring path;
};

bool split_url(const std::string& raw, Url& out) {
  const std::wstring wide = widen(raw);
  URL_COMPONENTS parts{};
  parts.dwStructSize = sizeof(parts);
  parts.dwSchemeLength = static_cast<DWORD>(-1);
  parts.dwHostNameLength = static_cast<DWORD>(-1);
  parts.dwUrlPathLength = static_cast<DWORD>(-1);
  parts.dwExtraInfoLength = static_cast<DWORD>(-1);
  if (!WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &parts)) return false;
  out.secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
  out.host.assign(parts.lpszHostName, parts.dwHostNameLength);
  out.port = parts.nPort;
  out.path.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
  if (parts.dwExtraInfoLength > 0) out.path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
  return !out.host.empty();
}

struct HttpResult {
  int status = 0;
  std::string body;
  uint64_t total = 0;
  // True when the progress callback asked the transfer to stop (a cancel).
  bool cancelled = false;
};

// The host of an http(s) address, with the port, for the attempt log. The path

// and its query are not logged, since a release URL's query may hold a token.
std::string host_of_url(const std::string& url) {
  const size_t scheme = url.find("://");
  if (scheme == std::string::npos) return {};
  const size_t slash = url.find('/', scheme + 3);
  return slash == std::string::npos ? url.substr(scheme + 3)
                                    : url.substr(scheme + 3, slash - scheme - 3);
}

// One HTTP request, GET or POST. The OAuth token endpoints are POSTs with a
// form body, and a second function would duplicate the WinHTTP sequence that
// is already here; `body` is empty for a GET. `progress` is called while the
// bytes arrive and returns false to stop the transfer.
bool http_request(const std::string& method, const std::string& url,
                  const std::vector<std::wstring>& headers, const std::string& body,
                  uint64_t max_bytes, uint64_t skip, std::ofstream* sink, HttpResult& result,
                  std::string& error,
                  const std::function<bool(uint64_t, uint64_t)>& progress = {}) {
  Url parts;
  if (!split_url(url, parts)) {
    error = "the address cannot be parsed";
    return false;
  }
  HINTERNET session = WinHttpOpen(L"Nebula/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (session == nullptr) {
    error = "WinHTTP did not start";
    return false;
  }
  HINTERNET connection = WinHttpConnect(session, parts.host.c_str(), parts.port, 0);
  if (connection == nullptr) {
    error = "the host cannot be reached";
    WinHttpCloseHandle(session);
    return false;
  }
  const DWORD flags = parts.secure ? WINHTTP_FLAG_SECURE : 0;
  const std::wstring verb = widen(method.empty() ? "GET" : method);
  HINTERNET request = WinHttpOpenRequest(connection, verb.c_str(), parts.path.c_str(), nullptr,
                                         WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
  if (request == nullptr) {
    error = "the request cannot be built";
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return false;
  }
  // No receive timeout was ever set here, which means a server that accepts and
  // then hangs stalls the installation until the player kills it. The bounds are
  // per operation rather than a whole download: the file runs at whatever speed
  // the line actually gives, but no single read waits longer than sixty seconds.
  WinHttpSetTimeouts(request, 15000, 15000, 15000, 60000);
  std::wstring all;
  for (const std::wstring& header : headers) all += header + L"\r\n";
  // A body is the request's optional data, and its length is the total length
  // too: without that WinHTTP sends a chunked request, which the token
  // endpoints reject.
  const bool sent = WinHttpSendRequest(
      request, all.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : all.c_str(),
      all.empty() ? 0 : static_cast<DWORD>(all.size()),
      body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()),
      static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0);
  const bool received = sent && WinHttpReceiveResponse(request, nullptr);
  if (!received) {
    error = "the request failed (error " + std::to_string(GetLastError()) + ")";
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return false;
  }
  DWORD status = 0;
  DWORD length = sizeof(status);
  WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                      WINHTTP_HEADER_NAME_BY_INDEX, &status, &length, WINHTTP_NO_HEADER_INDEX);
  result.status = static_cast<int>(status);
  wchar_t total_text[32] = {0};
  DWORD total_size = sizeof(total_text);
  if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                          total_text, &total_size, WINHTTP_NO_HEADER_INDEX)) {
    result.total = _wcstoui64(total_text, nullptr, 10);
    // A resumed transfer is sent the remaining bytes, while `done` below counts
    // from the start of the file: the length is the whole file's, or the bar
    // would reach 100% with the last 10% still to come.
    if (result.total > 0) result.total += skip;
  }
  uint64_t done = skip;
  ULONGLONG last_report = 0;
  std::string buffer(64 * 1024, '\0');
  for (;;) {
    DWORD read = 0;
    if (!WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
      // The reason is the error number, not one generic sentence: a reset
      // connection, a dropped proxy and a server that closed mid-file arrive as
      // different codes, and a player who cannot see them cannot report which.
      const DWORD failure = GetLastError();
      error = "the answer stopped early (error " + std::to_string(failure) + " after " +
              std::to_string(done) + (result.total > 0 ? " of " + std::to_string(result.total)
                                                       : "") +
              " bytes, HTTP " + std::to_string(result.status) + ")";
      break;
    }
    if (read == 0) break;
    done += read;
    if (done > max_bytes) {
      error = "the answer is larger than the limit";
      break;
    }
    if (sink != nullptr) sink->write(buffer.data(), static_cast<std::streamsize>(read));
    else result.body.append(buffer.data(), read);
    if (progress) {
      const ULONGLONG now = GetTickCount64();
      if (now - last_report >= 150 || (result.total > 0 && done >= result.total)) {
        last_report = now;
        if (!progress(done, result.total)) {
          result.cancelled = true;
          error = "the download was cancelled";
          break;
        }
      }
    }
  }
  if (progress && !result.cancelled && error.empty()) progress(done, result.total);
  WinHttpCloseHandle(request);
  WinHttpCloseHandle(connection);
  WinHttpCloseHandle(session);
  return error.empty();
}

bool ping_server(const std::string& address, int timeout_ms, std::string& out, std::string& error) {
  WSADATA data{};
  if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
    error = "Winsock did not start";
    return false;
  }
  std::string host = address;
  uint16_t port = 25565;
  const size_t colon = address.rfind(':');
  if (colon != std::string::npos) {
    host = address.substr(0, colon);
    port = static_cast<uint16_t>(std::atoi(address.substr(colon + 1).c_str()));
  }
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* found = nullptr;
  const std::string port_text = std::to_string(port);
  if (getaddrinfo(host.c_str(), port_text.c_str(), &hints, &found) != 0 || found == nullptr) {
    WSACleanup();
    error = "the server's name cannot be resolved";
    return false;
  }
  SOCKET socket = INVALID_SOCKET;
  for (addrinfo* item = found; item != nullptr; item = item->ai_next) {
    socket = ::socket(item->ai_family, item->ai_socktype, item->ai_protocol);
    if (socket == INVALID_SOCKET) continue;
    DWORD timeout = static_cast<DWORD>(timeout_ms);
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    if (::connect(socket, item->ai_addr, static_cast<int>(item->ai_addrlen)) == 0) break;
    closesocket(socket);
    socket = INVALID_SOCKET;
  }
  freeaddrinfo(found);
  if (socket == INVALID_SOCKET) {
    WSACleanup();
    error = "the server did not accept a connection";
    return false;
  }
  const auto started = GetTickCount64();
  std::string packet;
  auto varint = [](int32_t value) {
    std::string bytes;
    uint32_t v = static_cast<uint32_t>(value);
    do {
      uint8_t byte = v & 0x7F;
      v >>= 7;
      if (v != 0) byte |= 0x80;
      bytes += static_cast<char>(byte);
    } while (v != 0);
    return bytes;
  };
  std::string body;
  body += varint(0);           // packet id 0: handshake
  body += varint(47);          // protocol 47 = 1.8.9
  body += varint(static_cast<int32_t>(host.size()));
  body += host;
  body += static_cast<char>((port >> 8) & 0xFF);
  body += static_cast<char>(port & 0xFF);
  body += varint(1);           // next state: status
  packet += varint(static_cast<int32_t>(body.size()));
  packet += body;
  packet += static_cast<char>(1);  // request packet length 1
  packet += static_cast<char>(0);  // packet id 0
  if (::send(socket, packet.data(), static_cast<int>(packet.size()), 0) <= 0) {
    closesocket(socket);
    WSACleanup();
    error = "the server did not accept the request";
    return false;
  }
  uint32_t packet_length = 0;
  int shift = 0;
  for (;;) {
    char byte = 0;
    if (::recv(socket, &byte, 1, 0) != 1) {
      closesocket(socket);
      WSACleanup();
      error = "the server did not answer";
      return false;
    }
    packet_length |= static_cast<uint32_t>(byte & 0x7F) << shift;
    shift += 7;
    if ((byte & 0x80) == 0 || shift > 28) break;
  }
  // A status answer is a few kilobytes. A length the server names is data, and
  // a huge one used to be allocated before a single byte arrived.
  if (packet_length > (4u << 20)) {
    closesocket(socket);
    WSACleanup();
    error = "the server's answer is larger than a status document";
    return false;
  }
  std::string answer(packet_length, '\0');
  size_t got = 0;
  while (got < answer.size()) {
    const int read = ::recv(socket, answer.data() + got, static_cast<int>(answer.size() - got), 0);
    if (read <= 0) break;
    got += static_cast<size_t>(read);
  }
  closesocket(socket);
  WSACleanup();
  if (got < 3) {
    error = "the server's answer is too short";
    return false;
  }
  const auto latency = static_cast<int64_t>(GetTickCount64() - started);
  // The answer is a varint packet id, a varint length and the JSON document.
  size_t offset = 0;
  auto read_varint = [&answer, &offset]() {
    uint32_t value = 0;
    int bits = 0;
    while (offset < answer.size() && bits < 32) {
      const uint8_t byte = static_cast<uint8_t>(answer[offset++]);
      value |= static_cast<uint32_t>(byte & 0x7F) << bits;
      if ((byte & 0x80) == 0) break;
      bits += 7;
    }
    return value;
  };
  read_varint();
  const uint32_t json_length = read_varint();
  if (offset + json_length > answer.size()) {
    error = "the server's answer is not a status document";
    return false;
  }
  const std::string json = answer.substr(offset, json_length);
  std::string parse_error;
  const auto document = nebula::parse_json(json, &parse_error);
  if (!document || !document->is_object()) {
    error = "the server's status is not JSON: " + parse_error;
    return false;
  }
  const JsonValue* players = document->get("players");
  const JsonValue* version = document->get("version");
  const JsonValue* description = document->get("description");
  std::string motd;
  if (description != nullptr) {
    if (description->is_string()) motd = description->text;
    else motd = description->string_or("text");
  }
  out = "{\"online\":true,\"players\":" +
        std::to_string(players != nullptr ? players->integer_or("online", 0) : 0) + ",\"max\":" +
        std::to_string(players != nullptr ? players->integer_or("max", 0) : 0) + ",\"version\":" +
        nebula::json_quote(version != nullptr ? version->string_or("name") : "") + ",\"motd\":" +
        nebula::json_quote(motd) + ",\"latencyMs\":" + std::to_string(latency) + "}";
  return true;
}
#endif

// What a download does with one answer from the host.
//
// It is a free function outside the WinHTTP block on purpose: the status
// handling is the part a test can prove without a server, and it runs on every
// platform in `selftest`. A 404 or a 403 is an answer and is not asked again; a
// 429 or a 5xx is worth another attempt, within the fixed count; a full answer
// to a ranged request means the bytes on disk are not the tail of the file and
// the download restarts from zero; and a 416 means the partial file no longer
// matches the file at all, so it is dropped and asked for again.
enum class DownloadStep { Done, Restart, Retry, Fail };

DownloadStep download_step(int status, bool ranged, int attempt, int attempts) {
  const bool more = attempt + 1 < attempts;
  if (status == 206) return DownloadStep::Done;
  if (status == 200) return ranged ? DownloadStep::Restart : DownloadStep::Done;
  if (status == 416) return ranged && more ? DownloadStep::Restart : DownloadStep::Fail;
  if (status == 429 || (status >= 500 && status <= 599)) {
    return more ? DownloadStep::Retry : DownloadStep::Fail;
  }
  return DownloadStep::Fail;
}

class Network final : public nebula::Module {
 public:
  using Module::Module;

  static const NebulaModuleInfo& info() {
    static const NebulaModuleInfo value = {
        sizeof(NebulaModuleInfo), NEBULA_ABI_VERSION, NEBULA_LIT("Nebula.Network"),
        NEBULA_LIT("1.0.0"), NEBULA_LIT("1.0.0"), 0, nullptr, 0, NEBULA_LIT("Nebula.Network")};
    return value;
  }

  int32_t handle(const std::string& command, const std::string& args, std::string& out,
                 std::string& error) override {
    if (command == "selftest") return selftest(out, error);
    if (command == "net.cancel") return net_cancel(out);
    std::string parse_error;
    const auto document = nebula::parse_json(args, &parse_error);
    if (!document || !document->is_object()) {
      error = "the arguments are not a JSON object: " + parse_error;
      return NEBULA_E_ARGUMENT;
    }
    if (command == "zip.extract") return zip_extract(*document, out, error);
    if (command == "zip.entries") return zip_entries(*document, out, error);
    if (command == "zip.check") return zip_check(*document, out, error);
    if (command == "zip.read") return zip_read(*document, out, error);
    if (command == "http.fetch") return http_fetch(*document, out, error);
    if (command == "http.probe") return http_probe(*document, out, error);
    if (command == "http.request") return http_request_command(*document, out, error);
    if (command == "download") return download(*document, out, error);
    if (command == "ping") return ping(*document, out, error);
    error = "unknown command " + command;
    return NEBULA_E_NOT_FOUND;
  }

 private:
  int32_t selftest(std::string& out, std::string& error) const {
    // A stored ZIP is written and read back: local header, central directory,
    // CRC, and the extracted bytes compared with what was put in. It is a real
    // archive, produced here so the test needs no fixture file.
    std::string archive_path = nebula::path_join(host().path("cache"), "selftest.zip");
    std::string folder = nebula::path_join(host().path("cache"), "selftest");
    if (archive_path.empty()) {
      error = "the cache folder is not known";
      return NEBULA_E_STATE;
    }
    const std::string archive = sample_zip();
    {
      std::ofstream stream(nebula::fs_path(archive_path), std::ios::binary | std::ios::trunc);
      if (!stream) {
        error = "the selftest archive cannot be written";
        return NEBULA_E_IO;
      }
      stream.write(archive.data(), static_cast<std::streamsize>(archive.size()));
    }
    std::error_code filesystem_error;
    std::filesystem::remove_all(nebula::fs_path(folder), filesystem_error);
    uint64_t written = 0;
    if (!extract_zip(archive_path, folder, error, &written)) return NEBULA_E_INTEGRITY;
    std::ifstream check(nebula::fs_path(nebula::path_join(folder, "hello.txt")), std::ios::binary);
    std::string content((std::istreambuf_iterator<char>(check)), std::istreambuf_iterator<char>());
    std::filesystem::remove_all(nebula::fs_path(folder), filesystem_error);
    std::filesystem::remove(nebula::fs_path(archive_path), filesystem_error);
    if (content != "Nebula network selftest\n") {
      error = "the extracted file does not match what was put in the archive";
      return NEBULA_E_INTEGRITY;
    }
    if (!check_contract(error)) return NEBULA_E_INTEGRITY;
    // The status rule a download follows, proved without a server: 404 and 403
    // are answers and are not asked again; 429 and 5xx are worth another attempt
    // within the fixed count; a full answer to a ranged request restarts from
    // zero; a 416 drops the partial file and starts again. It runs on the Linux
    // runner as well, because it is not inside the WinHTTP block.
    const bool steps =
        download_step(404, false, 0, 3) == DownloadStep::Fail &&
        download_step(403, true, 0, 3) == DownloadStep::Fail &&
        download_step(429, false, 0, 3) == DownloadStep::Retry &&
        download_step(429, true, 1, 3) == DownloadStep::Retry &&
        download_step(429, false, 2, 3) == DownloadStep::Fail &&
        download_step(500, false, 0, 3) == DownloadStep::Retry &&
        download_step(503, true, 0, 3) == DownloadStep::Retry &&
        download_step(503, false, 2, 3) == DownloadStep::Fail &&
        download_step(200, false, 0, 3) == DownloadStep::Done &&
        download_step(200, true, 0, 3) == DownloadStep::Restart &&
        download_step(206, true, 0, 3) == DownloadStep::Done &&
        download_step(416, true, 0, 3) == DownloadStep::Restart &&
        download_step(416, true, 2, 3) == DownloadStep::Fail;
    if (!steps) {
      error =
          "the download status rule is wrong: 404/403 must fail, 429/5xx must retry within the "
          "limit, a full answer to a ranged request must restart, and a 416 must restart or fail";
      return NEBULA_E_INTEGRITY;
    }
    // The log sentence's source is the URL alone: a query on a signed storage
    // link carries credentials, and must never reach a file the player uploads.
    const bool host = host_of_url("https://installer.nebula.xyz.ci:39079/client/stable/1.8.9.jar")
                              .compare("installer.nebula.xyz.ci:39079") == 0 &&
                      host_of_url("https://example.com/x?token=abc").compare("example.com") == 0 &&
                      host_of_url("not-a-url").empty();
    if (!host) {
      error = "the attempt log's host extraction is wrong";
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"module\":\"Nebula.Network\",\"abi\":" + std::to_string(NEBULA_ABI_VERSION) +
          ",\"zip\":true,\"contract\":true,\"download\":true,\"bytes\":" + std::to_string(written) +
          "}";
    return NEBULA_OK;
  }

  // The folders an extraction may land in: the launcher's own data and cache,
  // its installation, and the game folder the player chose. Every one of them is
  // the launcher's to write, and a destination outside all of them is refused
  // rather than believed.
  std::vector<std::string> writable_roots() const {
    std::vector<std::string> roots;
    for (const char* which : {"data", "cache", "install"}) {
      const std::string path = host().path(which);
      if (!path.empty()) roots.push_back(path);
    }
    if (host().available("Nebula.Storage")) {
      std::string answer;
      if (host().call("Nebula.Storage", "path", "{\"which\":\"game\"}", answer) == NEBULA_OK) {
        const auto document = nebula::parse_json(answer, nullptr);
        if (document && document->is_object()) {
          const std::string game = document->string_or("path");
          if (!game.empty()) roots.push_back(game);
        }
      }
    }
    return roots;
  }

  int32_t zip_extract(const JsonValue& args, std::string& out, std::string& error) const {
    const std::string archive = args.string_or("archive");
    const std::string destination = args.string_or("dest");
    if (archive.empty() || destination.empty()) {
      error = "zip.extract needs an archive and a destination";
      return NEBULA_E_ARGUMENT;
    }
    // The destination must be inside a folder the launcher owns, which is what
    // keeps an archive from naming `..\..\Windows` and being believed.
    bool allowed = false;
    for (const std::string& root : writable_roots()) {
      if (nebula::path_is_inside(root, destination)) {
        allowed = true;
        break;
      }
    }
    if (!allowed) {
      error = "the destination is outside the launcher's folders";
      return NEBULA_E_ARGUMENT;
    }
    std::vector<std::string> skip;
    const JsonValue* given = args.get("skip");
    if (given != nullptr) {
      if (!given->is_array()) {
        error = "`skip` is an array of entry prefixes";
        return NEBULA_E_ARGUMENT;
      }
      for (const JsonValue& prefix : given->array) {
        if (!prefix.is_string()) {
          error = "a skipped entry prefix is not a string";
          return NEBULA_E_ARGUMENT;
        }
        skip.push_back(prefix.text);
      }
    }
    uint64_t written = 0;
    if (!extract_zip(archive, destination, error, &written, skip)) return NEBULA_E_INTEGRITY;
    out = "{\"bytes\":" + std::to_string(written) + "}";
    return NEBULA_OK;
  }

  // One release's own file list, checked before a single byte is written to the
  // game folder. A client package is two files and nothing else, so a name that
  // is absolute, carries a `..`, uses a backslash, differs from another only in
  // case, or is outside the contract is refused with its own sentence. A record
  // for a folder is not a file and is skipped: `zip -r` writes one per folder.
  // Reading the list first is what makes an installation safe: after extraction
  // the file is already on disk, and that is too late.
  static int32_t zip_check(const JsonValue& args, std::string& out, std::string& error) {
    const JsonValue* entries = args.get("entries");
    if (entries == nullptr || !entries->is_array()) {
      error = "zip.check needs the archive's entries as a list";
      return NEBULA_E_ARGUMENT;
    }
    std::vector<std::string> allowed;
    const JsonValue* allow = args.get("allow");
    if (allow != nullptr && allow->is_array()) {
      for (const JsonValue& entry : allow->array) {
        if (entry.is_string()) allowed.push_back(entry.text);
      }
    }
    const int64_t max_files = args.integer_or("maxFiles", 0);
    const int64_t max_bytes = args.integer_or("maxBytes", 0);
    std::vector<std::string> accepted;
    int64_t total = 0;
    std::string problem;
    int64_t count = 0;
    for (const JsonValue& entry : entries->array) {
      if (!entry.is_object()) {
        problem = "an entry of the archive is not an object";
        break;
      }
      const std::string name = entry.string_or("name");
      const int64_t bytes = entry.integer_or("bytes", 0);
      const bool directory = entry.bool_or("dir", false);
      if (name.empty()) {
        problem = "an entry of the archive has no name";
        break;
      }
      if (name.find('\\') != std::string::npos) {
        problem = "an entry names a Windows separator: " + name;
        break;
      }
      if (name.front() == '/' || (name.size() > 1 && name[1] == ':')) {
        problem = "an entry is an absolute path: " + name;
        break;
      }
      bool escape = false;
      size_t start = 0;
      while (start <= name.size()) {
        const size_t end = name.find('/', start);
        const std::string part =
            name.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (part == ".." || part == ".") {
          escape = true;
          break;
        }
        if (end == std::string::npos) break;
        start = end + 1;
      }
      if (escape) {
        problem = "an entry names something outside the folder it unpacks into: " + name;
        break;
      }
      // A folder record is not a file. `zip -r`, which the client's own release
      // workflow runs, writes one record per folder, and an extraction recreates
      // the folders a file needs anyway — so a release that carries them is still
      // a release of its files, and refusing them made a package that was built
      // exactly as the workflow builds it impossible to install. It has already
      // been checked for the escapes above, and it is not counted as one of the
      // files the contract allows.
      if (directory) continue;
      if (!allowed.empty() && std::find(allowed.begin(), allowed.end(), name) == allowed.end()) {
        problem = "an entry is outside the release contract: " + name;
        break;
      }
      const std::string folded = nebula::lower(name);
      bool duplicate = false;
      for (const std::string& kept : accepted) {
        if (nebula::lower(kept) != folded) continue;
        duplicate = true;
        problem = kept == name ? "an entry is named twice: " + name
                               : "two entries differ only in case: " + kept + " and " + name;
        break;
      }
      if (duplicate) break;
      if (bytes < 0) {
        problem = "an entry names a size below zero: " + name;
        break;
      }
      accepted.push_back(name);
      total += bytes;
      ++count;
    }
    if (problem.empty() && max_files > 0 && count > max_files) {
      problem = "the archive names " + std::to_string(count) + " files, the contract allows " +
                std::to_string(max_files);
    }
    if (problem.empty() && max_bytes > 0 && total > max_bytes) {
      problem = "the archive holds " + std::to_string(total) + " bytes, the contract allows " +
                std::to_string(max_bytes);
    }
    if (!problem.empty()) {
      error = problem;
      return NEBULA_E_INTEGRITY;
    }
    out = "{\"ok\":true,\"files\":" + std::to_string(accepted.size()) +
          ",\"bytes\":" + std::to_string(total) + "}";
    return NEBULA_OK;
  }

  // The release check, run as its own vector: the two entries of a client
  // package pass, and every way a package can leave the contract is refused.
  bool check_contract(std::string& error) const {
    auto check = [&error](const std::string& entries, const std::string& allow, int64_t max_files,
                          int64_t max_bytes, bool expect_ok) {
      const std::string text = "{\"entries\":" + entries + ",\"allow\":" + allow +
                              ",\"maxFiles\":" + std::to_string(max_files) +
                              ",\"maxBytes\":" + std::to_string(max_bytes) + "}";
      const auto document = nebula::parse_json(text, nullptr);
      if (!document) {
        error = "a zip.check vector is not a JSON object";
        return false;
      }
      std::string answer;
      std::string refusal;
      const int32_t status = zip_check(*document, answer, refusal);
      if (expect_ok != (status == NEBULA_OK)) {
        error = expect_ok ? "a release the contract allows was refused: " + refusal
                          : "a release outside the contract was accepted";
        return false;
      }
      return true;
    };
    // What each release shape carries. The jar release is one file, so the ZIP
    // the release publishes beside it carries the jar the manifest names, at its
    // own path, next to the checksum manifest — and never the older mods/
    // layout, which is exactly the entry the launcher refuses as "an entry is
    // outside the release contract".
    const char* allow = "[\".nebula/client/1.8.9.jar\",\"nebula-files.json\"]";
    const std::string plain =
        "[{\"name\":\"nebula-files.json\",\"bytes\":120},"
        "{\"name\":\".nebula/client/1.8.9.jar\",\"bytes\":4096}]";
    if (!check(plain, allow, 2, 8192, true)) return false;
    if (!check("[{\"name\":\"saves/world/level.dat\",\"bytes\":1}]", allow, 0, 0, false)) {
      return false;
    }
    if (!check("[{\"name\":\"../Nebula.exe\",\"bytes\":1}]", allow, 0, 0, false)) return false;
    // The older layout installed mods/NebulaClient-<version>.jar: a release that
    // still carries it is refused, so a stale package cannot be installed over
    // this one.
    if (!check("[{\"name\":\"mods/NebulaClient-1.0.0.jar\",\"bytes\":1}]", allow, 0, 0, false)) {
      return false;
    }
    if (!check("[{\"name\":\"mods\\\\NebulaClient-1.0.0.jar\",\"bytes\":1}]", allow, 0, 0, false)) {
      return false;
    }
    if (!check("[{\"name\":\"/mods/NebulaClient-1.0.0.jar\",\"bytes\":1}]", allow, 0, 0, false)) {
      return false;
    }
    // A ZIP built by `zip -r`, which the client's release workflow runs,
    // carries a record for every folder beside its files. It is not a file: it
    // passes beside the two entries the contract allows, and it is still refused
    // when it names a path outside the folder it unpacks into.
    if (!check("[{\"name\":\".nebula/\",\"bytes\":0,\"dir\":true},"
               "{\"name\":\".nebula/client/\",\"bytes\":0,\"dir\":true},"
               "{\"name\":\"nebula-files.json\",\"bytes\":120},"
               "{\"name\":\".nebula/client/1.8.9.jar\",\"bytes\":4096}]",
               allow, 2, 8192, true)) {
      return false;
    }
    if (!check("[{\"name\":\"../escape\",\"bytes\":0,\"dir\":true}]", allow, 0, 0, false)) {
      return false;
    }
    if (!check("[{\"name\":\"nebula-files.json\",\"bytes\":1},"
                "{\"name\":\"NEBULA-FILES.JSON\",\"bytes\":1}]",
                allow, 0, 0, false)) {
      return false;
    }
    if (!check(plain, allow, 1, 0, false)) return false;
    if (!check(plain, allow, 0, 100, false)) return false;
    return true;
  }

  // What an archive holds: the names the launcher can then read one at a time,
  // which is how a Forge installer's own version profile is found.
  static int32_t zip_entries(const JsonValue& args, std::string& out, std::string& error) {
    const std::string archive = args.string_or("archive");
    if (archive.empty()) {
      error = "zip.entries needs an archive";
      return NEBULA_E_ARGUMENT;
    }
    std::vector<ZipEntry> entries;
    if (!read_zip(archive, entries, error)) return NEBULA_E_INTEGRITY;
    std::string list;
    for (const ZipEntry& entry : entries) {
      if (!list.empty()) list += ",";
      list += "{\"name\":" + nebula::json_quote(entry.name) +
              ",\"bytes\":" + std::to_string(entry.uncompressed) +
              ",\"dir\":" + (entry.directory ? "true" : "false") + "}";
    }
    out = "{\"entries\":[" + list + "]}";
    return NEBULA_OK;
  }

  // One entry's bytes as text. It is bounded by the same single-entry limit as
  // the extraction, so an archive cannot make the launcher read 512 MB into a
  // string.
  static int32_t zip_read(const JsonValue& args, std::string& out, std::string& error) {
    const std::string archive = args.string_or("archive");
    std::string name = args.string_or("name");
    while (!name.empty() && (name.front() == '/' || name.front() == '\\')) name.erase(0, 1);
    if (archive.empty() || name.empty()) {
      error = "zip.read needs an archive and the name of an entry";
      return NEBULA_E_ARGUMENT;
    }
    std::vector<ZipEntry> entries;
    if (!read_zip(archive, entries, error)) return NEBULA_E_INTEGRITY;
    for (const ZipEntry& entry : entries) {
      if (entry.directory || entry.name != name) continue;
      std::ifstream stream(nebula::fs_path(archive), std::ios::binary);
      if (!stream) {
        error = "the archive cannot be opened";
        return NEBULA_E_IO;
      }
      std::vector<uint8_t> data;
      if (!read_entry_bytes(stream, entry, data, error)) return NEBULA_E_INTEGRITY;
      out = "{\"name\":" + nebula::json_quote(entry.name) +
            ",\"bytes\":" + std::to_string(data.size()) +
            ",\"data\":" + nebula::json_quote(std::string(data.begin(), data.end())) + "}";
      return NEBULA_OK;
    }
    error = "the archive holds no " + name;
    return NEBULA_E_NOT_FOUND;
  }

  // Whether a file is published at an address, without downloading it.
  //
  // A HEAD is the cheap answer and the polite one. A host that refuses the
  // method answers 405 or 501 — some CDNs do — and is asked again with a
  // one-byte GET, which is what keeps "HEAD unsupported" from being read as "no
  // such file". The answer names the method that answered, so a report can say
  // which one proved the file.
  static int32_t http_probe(const JsonValue& args, std::string& out, std::string& error) {
    const std::string url = args.string_or("url");
    if (url.empty()) {
      error = "http.probe needs a URL";
      return NEBULA_E_ARGUMENT;
    }
#ifdef _WIN32
    HttpResult head;
    if (http_request("HEAD", url, {}, "", 0, 0, nullptr, head, error)) {
      const int status = head.status;
      // 405 and 501 are the two ways a host says it has no HEAD; anything else
      // is the answer to the question and is returned as it is.
      if (status != 405 && status != 501) {
        out = "{\"status\":" + std::to_string(status) + ",\"method\":\"HEAD\"}";
        return NEBULA_OK;
      }
    }
    error.clear();
    HttpResult ranged;
    std::vector<std::wstring> headers{L"Range: bytes=0-0"};
    // One byte is enough, and a host that ignores the range and answers 200 is
    // read as "the file is there": the status is known from the headers, and the
    // transfer stops at the first byte rather than downloading the file a
    // second time.
    const bool received = http_request("GET", url, headers, "", 1, 0, nullptr, ranged, error);
    if (ranged.status == 200 || ranged.status == 206) {
      error.clear();
      out = "{\"status\":" + std::to_string(ranged.status) + ",\"method\":\"GET\"}";
      return NEBULA_OK;
    }
    if (!received) return NEBULA_E_NETWORK;
    out = "{\"status\":" + std::to_string(ranged.status) + ",\"method\":\"GET\"}";
    return NEBULA_OK;
#else
    error = "HTTPS uses WinHTTP; this build is not Windows";
    return NEBULA_E_UNSUPPORTED;
#endif
  }

  static int32_t http_fetch(const JsonValue& args, std::string& out, std::string& error) {
    const std::string url = args.string_or("url");
    if (url.empty()) {
      error = "http.fetch needs a URL";
      return NEBULA_E_ARGUMENT;
    }
#ifdef _WIN32
    const int64_t max_bytes = args.integer_or("maxBytes", 1 << 20);
    HttpResult result;
    if (!http_request("GET", url, {}, "", static_cast<uint64_t>(max_bytes), 0, nullptr, result,
                      error)) {
      return NEBULA_E_NETWORK;
    }
    if (result.status != 200) {
      error = "the host answered " + std::to_string(result.status);
      return NEBULA_E_NETWORK;
    }
    out = "{\"status\":200,\"body\":" + nebula::json_quote(result.body) + "}";
    return NEBULA_OK;
#else
    error = "HTTPS uses WinHTTP; this build is not Windows";
    return NEBULA_E_UNSUPPORTED;
#endif
  }

  // One request with a method, headers and a body: the Microsoft token
  // endpoints take a form body and answer JSON, and a GET cannot carry either.
  // The same limits apply as for every other answer. A status the host answered
  // is an answer, a 4xx included: its body carries the service's own sentence,
  // and only a transport failure is a refusal here.
  static int32_t http_request_command(const JsonValue& args, std::string& out,
                                      std::string& error) {
    constexpr size_t kMaxBodyBytes = 1u << 20;
    const std::string url = args.string_or("url");
    if (url.empty()) {
      error = "http.request needs a URL";
      return NEBULA_E_ARGUMENT;
    }
    const std::string method = nebula::lower(args.string_or("method", "GET"));
    if (method != "get" && method != "post" && method != "put" && method != "delete" &&
        method != "patch") {
      error = "http.request supports GET, POST, PUT, DELETE and PATCH, not " + method;
      return NEBULA_E_ARGUMENT;
    }
    const std::string body = args.string_or("body");
    if (body.size() > kMaxBodyBytes) {
      error = "the request body is larger than " + std::to_string(kMaxBodyBytes) + " bytes";
      return NEBULA_E_ARGUMENT;
    }
#ifdef _WIN32
    std::vector<std::wstring> headers;
    const JsonValue* given = args.get("headers");
    if (given != nullptr) {
      if (!given->is_object()) {
        error = "`headers` is an object of strings";
        return NEBULA_E_ARGUMENT;
      }
      for (const auto& field : given->object) {
        if (!field.second.is_string()) {
          error = "the header " + field.first + " is not a string";
          return NEBULA_E_ARGUMENT;
        }
        // A header name and value are one line each: a value carrying CR or LF
        // would add a header of somebody else's choosing to the request.
        if (field.first.empty() || field.first.find_first_of(" \t:") != std::string::npos ||
            field.first.find('\r') != std::string::npos ||
            field.first.find('\n') != std::string::npos) {
          error = "the header name " + field.first + " is not a header name";
          return NEBULA_E_ARGUMENT;
        }
        if (field.second.text.find('\r') != std::string::npos ||
            field.second.text.find('\n') != std::string::npos) {
          error = "the header " + field.first + " carries a line break";
          return NEBULA_E_ARGUMENT;
        }
        headers.push_back(widen(field.first + ": " + field.second.text));
      }
    }
    const int64_t max_bytes = args.integer_or("maxBytes", 1 << 20);
    HttpResult result;
    if (!http_request(method, url, headers, body, static_cast<uint64_t>(max_bytes), 0, nullptr,
                      result, error)) {
      return NEBULA_E_NETWORK;
    }
    out = "{\"status\":" + std::to_string(result.status) +
          ",\"body\":" + nebula::json_quote(result.body) + "}";
    return NEBULA_OK;
#else
    error = "HTTPS uses WinHTTP; this build is not Windows";
    return NEBULA_E_UNSUPPORTED;
#endif
  }

  // Not static: the flag is this instance's, and Core runs one download at a
  // time, so one flag per instance is enough.
  int32_t net_cancel(std::string& out) {
    // The flag is read by the transfer loop; the partial file is left where it
    // is, so starting the same download again resumes instead of starting over.
    cancel_requested_ = true;
    out = "{\"cancelled\":true}";
    return NEBULA_OK;
  }

  int32_t download(const JsonValue& args, std::string& out, std::string& error) {
    const std::string url = args.string_or("url");
    const std::string destination = args.string_or("dest");
    const std::string expected = nebula::lower(args.string_or("sha256"));
    if (url.empty() || destination.empty()) {
      error = "download needs a URL and a destination";
      return NEBULA_E_ARGUMENT;
    }
    cancel_requested_ = false;
#ifdef _WIN32
    const int64_t size = args.integer_or("size", 0);
    const std::string partial = destination + ".part";
    // The progress the window draws: the bytes that have actually arrived, not
    // a stage label. http_request throttles the callback, and the flag makes a
    // cancel stop the transfer instead of waiting for the file to finish.
    auto progress = [this, &destination, size](uint64_t done, uint64_t total) -> bool {
      if (cancel_requested_) return false;
      const uint64_t denominator =
          total > 0 ? total : (size > 0 ? static_cast<uint64_t>(size) : 0);
      int percent = 0;
      if (denominator > 0) {
        percent = static_cast<int>((done * 100) / denominator);
        if (percent > 100) percent = 100;
      }
      host().emit("net:progress",
                  "{\"destination\":" + nebula::json_quote(destination) +
                      ",\"done\":" + std::to_string(done) +
                      ",\"total\":" + std::to_string(denominator) +
                      ",\"percent\":" + std::to_string(percent) + "}");
      return true;
    };
    // A transfer that stops (a reset socket, a server that closes early, a
    // timeout) is resumed from the bytes already on disk. The server may also
    // ignore the Range header and send the whole file: that answer is detected
    // and the download starts over rather than appending a second copy to the
    // first, which produced a corrupt package that was then kept.
    const int attempts = 3;
    for (int attempt = 0; attempt < attempts; ++attempt) {
      // A retry waits before it asks again: a server that answered 503 or a line
      // that dropped is given a moment to recover, and a host that is down is
      // three attempts with a growing pause rather than a burst. Nothing here
      // can loop forever — the count is fixed.
      if (attempt > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250 * attempt));
      }
      uint64_t already = 0;
      {
        std::error_code filesystem_error;
        const auto existing = std::filesystem::file_size(nebula::fs_path(partial), filesystem_error);
        if (!filesystem_error && existing > 0) already = existing;
      }
      std::vector<std::wstring> headers;
      if (already > 0) headers.push_back(L"Range: bytes=" + std::to_wstring(already) + L"-");
      std::ofstream sink(nebula::fs_path(partial),
                         std::ios::binary | (already > 0 ? std::ios::app : std::ios::trunc));
      if (!sink) {
        error = "the download cannot be written";
        return NEBULA_E_IO;
      }
      HttpResult result;
      // Each attempt starts with a clean sentence: http_request decides
      // success by whether it wrote one, so a message left by the previous
      // attempt would mark a successful retry as a failure.
      error.clear();
      const bool transported = http_request(
          "GET", url, headers, "", static_cast<uint64_t>(size > 0 ? size : (2ll << 30)), already,
          &sink, result, error, progress);
      sink.flush();
      sink.close();
      // One line per attempt, regardless of the outcome: HTTP status, where it
      // resumed, how many bytes arrived, and how it ended. The host is the
      // address already being used, not anything parsed out of a session.
      host().warn("download: attempt " + std::to_string(attempt + 1) + " of " +
                  std::to_string(attempts) + " on " + host_of_url(url) + ", HTTP " +
                  std::to_string(result.status) + ", resumed at " + std::to_string(already) +
                  " bytes: " + (transported ? "complete" : error));
      if (!transported) {
        if (result.cancelled) return NEBULA_E_CANCELLED;
        // The partial file is what the next attempt resumes from; a proxy that
        // answered and closed is the same case as a dropped connection.
        if (attempt + 1 < attempts) continue;
        return NEBULA_E_NETWORK;
      }
      if (already > 0 && result.status == 200) {
        // A full answer to a ranged request: the file on disk is the whole file,
        // not the tail of it. Drop what was resumed and ask again from zero.
        std::error_code filesystem_error;
        std::filesystem::remove(nebula::fs_path(partial), filesystem_error);
        continue;
      }
      if (result.status != 200 && result.status != 206) {
        // A refusal (404, 403, 416) is not going to change on a retry, and the
        // bytes of its error page must not be resumed onto later.
        std::error_code filesystem_error;
        std::filesystem::remove(nebula::fs_path(partial), filesystem_error);
        const DownloadStep step = download_step(result.status, already > 0, attempt, attempts);
        if (step == DownloadStep::Retry || step == DownloadStep::Restart) continue;
        error = "the host answered " + std::to_string(result.status);
        return NEBULA_E_NETWORK;
      }
      if (size > 0) {
        std::error_code filesystem_error;
        const auto written = std::filesystem::file_size(nebula::fs_path(partial), filesystem_error);
        if (filesystem_error || written != static_cast<uint64_t>(size)) {
          std::filesystem::remove(nebula::fs_path(partial), filesystem_error);
          if (attempt + 1 < attempts) continue;
          error = "the download is not the size the manifest states";
          return NEBULA_E_INTEGRITY;
        }
      }
      if (!expected.empty()) {
        const std::string digest = nebula::file_digest(partial, nebula::DigestKind::Sha256);
        if (!nebula::constant_time_equal(digest, expected)) {
          std::error_code filesystem_error;
          std::filesystem::remove(nebula::fs_path(partial), filesystem_error);
          error = "the download does not match its SHA-256";
          return NEBULA_E_INTEGRITY;
        }
      }
      std::error_code filesystem_error;
      std::filesystem::remove(nebula::fs_path(destination), filesystem_error);
      std::filesystem::rename(nebula::fs_path(partial), nebula::fs_path(destination),
                              filesystem_error);
      if (filesystem_error) {
        error = "the download could not be put in place: " + filesystem_error.message();
        return NEBULA_E_IO;
      }
      out = "{\"path\":" + nebula::json_quote(destination) + ",\"bytes\":" +
            std::to_string(size > 0 ? size : 0) + "}";
      return NEBULA_OK;
    }
    error = "the download could not be completed";
    return NEBULA_E_NETWORK;
#else
    error = "downloads use WinHTTP; this build is not Windows";
    return NEBULA_E_UNSUPPORTED;
#endif
  }

  static int32_t ping(const JsonValue& args, std::string& out, std::string& error) {
    const std::string address = args.string_or("address");
    if (address.empty()) {
      error = "ping needs an address";
      return NEBULA_E_ARGUMENT;
    }
#ifdef _WIN32
    const int64_t timeout = args.integer_or("timeoutMs", 3000);
    if (!ping_server(address, static_cast<int>(timeout), out, error)) return NEBULA_E_NETWORK;
    return NEBULA_OK;
#else
    error = "the Server List Ping uses Winsock; this build is not Windows";
    return NEBULA_E_UNSUPPORTED;
#endif
  }

  // Set by net.cancel and read by the transfer loop. Core runs one download at
  // a time, so one flag is enough; it is cleared when a new download starts.
  std::atomic<bool> cancel_requested_{false};
};

}  // namespace

NEBULA_EXPORTS(Network)
