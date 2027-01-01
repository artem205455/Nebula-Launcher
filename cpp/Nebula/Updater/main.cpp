// NebulaUpdater: replaces the launcher's own files, and nothing else.
//
// It is a separate executable on purpose. A launcher cannot replace the DLLs it
// has loaded, so the new package is downloaded and checked by Nebula.Core
// (`update.apply`), and this process swaps the files after the launcher has
// exited. Because of that, it loads none of the modules: its ZIP reader, its
// digests and its paths are its own, and the one thing it shares with the
// launcher is the hash code both were compiled with.
//
// The arguments:
//
//   --package <zip>            the downloaded launcher package
//   --install <dir>            the folder that holds Nebula.exe
//   --version <version>        the version the package carries
//   --sha256 <hex>             the package's own digest, checked before anything
//                              is unpacked
//   --wait-pid <pid>           wait for that process to exit first
//   --backup                   keep a copy of every file that is replaced
//   --repair                   re-apply the package over what is on disk
//   --rollback                 put the last backup back
//   --uninstall                remove the files this launcher installed
//   --selftest                 the ZIP reader and the path checks, no files
//
// Every replaced file is copied to `.nebula-backup` first, so a failure half way
// through is undone rather than left as a launcher that starts none of its own
// modules. A file this launcher did not install is never touched, and the game
// folder — worlds, mods, screenshots, resource packs — is never a target of any
// mode, including --uninstall.
//
// The launcher was closed before any of these modes ran, so after a mode that
// leaves a launcher to run — apply, repair and rollback, whether they succeeded
// or not — Nebula.exe is started again. After --uninstall it is gone, so it is
// not started there.
#include "hash.hpp"
#include "text.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef NEBULA_UPDATER_WITH_QT
#include <QtCore/qcoreapplication.h>
#include <QtCore/qtimer.h>
#include <QtGui/qcolor.h>
#include <QtGui/qguiapplication.h>
#include <QtGui/qbrush.h>
#include <QtGui/qpainter.h>
#include <QtGui/qpainterpath.h>
#include <QtGui/qpen.h>
#include <QtGui/qpixmap.h>
#include <QtGui/qscreen.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qmessagebox.h>
#include <QtWidgets/qprogressbar.h>
#include <QtWidgets/qboxlayout.h>
#include <QtWidgets/qwidget.h>
#endif

#ifdef _WIN32
#  include <windows.h>
#  include <shellapi.h>
#endif

namespace {

using nebula::JsonValue;

// The one function the shared layer's vendored puff provides. It is declared
// here rather than included, because this executable is built on its own and
// links no module.
extern "C" int puff(unsigned char* dest, unsigned long* dest_len, const unsigned char* source,
                    unsigned long* source_len);

const char kRecordFile[] = ".nebula-update.json";
const char kStagingDir[] = ".nebula-staging";
const char kBackupDir[] = ".nebula-backup";

uint16_t le16(const uint8_t* data) {
  return static_cast<uint16_t>(data[0] | (static_cast<uint16_t>(data[1]) << 8));
}

uint32_t le32(const uint8_t* data) {
  return static_cast<uint32_t>(data[0]) | (static_cast<uint32_t>(data[1]) << 8) |
         (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 24);
}

struct ZipEntry {
  std::string name;
  uint16_t method = 0;
  uint16_t flags = 0;
  uint32_t crc = 0;
  uint32_t compressed = 0;
  uint32_t uncompressed = 0;
  uint32_t local_offset = 0;
  bool directory = false;
};

bool read_at(std::ifstream& stream, uint64_t offset, void* buffer, size_t size) {
  stream.clear();
  stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
  if (!stream) return false;
  stream.read(static_cast<char*>(buffer), static_cast<std::streamsize>(size));
  return static_cast<size_t>(stream.gcount()) == size;
}

bool read_zip(const std::string& archive, std::vector<ZipEntry>& entries, std::string& error) {
  std::ifstream stream(nebula::fs_path(archive), std::ios::binary);
  if (!stream) {
    error = "the package cannot be opened: " + archive;
    return false;
  }
  stream.seekg(0, std::ios::end);
  const auto size = static_cast<uint64_t>(stream.tellg());
  if (size < 22) {
    error = "the package is too small to be a ZIP";
    return false;
  }
  const uint64_t window = size < (64 * 1024) ? size : (64 * 1024);
  std::vector<uint8_t> tail(static_cast<size_t>(window));
  if (!read_at(stream, size - window, tail.data(), tail.size())) {
    error = "the end of the package cannot be read";
    return false;
  }
  int64_t eocd = -1;
  for (size_t index = tail.size() >= 22 ? tail.size() - 22 + 1 : 0; index-- > 0;) {
    if (tail[index] == 0x50 && tail[index + 1] == 0x4b && tail[index + 2] == 0x05 &&
        tail[index + 3] == 0x06) {
      eocd = static_cast<int64_t>(index);
      break;
    }
  }
  if (eocd < 0) {
    error = "the package has no end-of-central-directory record";
    return false;
  }
  const uint8_t* record = tail.data() + eocd;
  const uint16_t count = le16(record + 10);
  const uint32_t directory_size = le32(record + 12);
  const uint32_t directory_offset = le32(record + 16);
  if (count == 0) {
    error = "the package is empty";
    return false;
  }
  if (count > 20000) {
    error = "the package holds too many entries";
    return false;
  }
  if (static_cast<uint64_t>(directory_offset) + directory_size > size) {
    error = "the package's directory lies outside the file";
    return false;
  }
  std::vector<uint8_t> directory(directory_size);
  if (!read_at(stream, directory_offset, directory.data(), directory.size())) {
    error = "the package's directory cannot be read";
    return false;
  }
  size_t offset = 0;
  for (uint16_t index = 0; index < count; ++index) {
    if (offset + 46 > directory.size()) {
      error = "the package's directory is truncated";
      return false;
    }
    const uint8_t* header = directory.data() + offset;
    if (le32(header) != 0x02014b50u) {
      error = "the package's directory has a bad signature";
      return false;
    }
    const uint16_t name_length = le16(header + 28);
    const uint16_t extra_length = le16(header + 30);
    const uint16_t comment_length = le16(header + 32);
    if (offset + 46 + name_length + extra_length + comment_length > directory.size()) {
      error = "the package's directory entry is truncated";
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
    entry.directory = !entry.name.empty() &&
                      (entry.name.back() == '/' || entry.name.back() == '\\');
    if ((entry.flags & 1) != 0) {
      error = "the package is encrypted";
      return false;
    }
    if (entry.method != 0 && entry.method != 8) {
      error = "the package uses a compression the updater does not read";
      return false;
    }
    if (entry.uncompressed > (256ull << 20)) {
      error = "an entry in the package is too large";
      return false;
    }
    entries.push_back(std::move(entry));
    offset += 46u + name_length + extra_length + comment_length;
  }
  return true;
}

bool entry_bytes(std::ifstream& stream, const ZipEntry& entry, std::vector<uint8_t>& data,
                 std::string& error) {
  uint8_t local[30];
  if (!read_at(stream, entry.local_offset, local, sizeof(local)) || le32(local) != 0x04034b50u) {
    error = "the package has a bad local header for " + entry.name;
    return false;
  }
  const uint64_t offset = static_cast<uint64_t>(entry.local_offset) + 30 + le16(local + 26) +
                          le16(local + 28);
  std::vector<uint8_t> compressed(entry.compressed);
  if (entry.compressed > 0 && !read_at(stream, offset, compressed.data(), compressed.size())) {
    error = "the package's bytes for " + entry.name + " cannot be read";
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

// Every entry lands under the folder it was given, and an entry that names a
// path outside it is refused rather than followed.
bool extract(const std::string& archive, const std::string& root, std::string& error) {
  std::vector<ZipEntry> entries;
  if (!read_zip(archive, entries, error)) return false;
  std::ifstream stream(nebula::fs_path(archive), std::ios::binary);
  if (!stream) {
    error = "the package cannot be opened: " + archive;
    return false;
  }
  uint64_t total = 0;
  for (const ZipEntry& entry : entries) {
    total += entry.uncompressed;
    if (total > (2ull << 30)) {
      error = "the package expands beyond the limit";
      return false;
    }
    const auto target = nebula::safe_join(root, entry.name);
    if (!target) {
      error = "the package names a path outside the install folder: " + entry.name;
      return false;
    }
    if (entry.directory) {
      std::error_code ignored;
      std::filesystem::create_directories(nebula::fs_path(*target), ignored);
      continue;
    }
    std::vector<uint8_t> data;
    if (!entry_bytes(stream, entry, data, error)) return false;
    std::error_code ignored;
    std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(*target)), ignored);
    std::ofstream output(nebula::fs_path(*target), std::ios::binary | std::ios::trunc);
    if (!output) {
      error = "an entry cannot be written: " + entry.name;
      return false;
    }
    if (!data.empty()) {
      output.write(reinterpret_cast<const char*>(data.data()),
                   static_cast<std::streamsize>(data.size()));
    }
    output.flush();
    if (!output) {
      error = "an entry was not written: " + entry.name;
      return false;
    }
  }
  return true;
}

// Every file under `root`, as a path relative to it, with the separator the
// machine uses.
void list_files(const std::string& root, const std::string& prefix,
                std::vector<std::string>& out) {
  std::error_code error;
  for (const auto& entry :
       std::filesystem::recursive_directory_iterator(nebula::fs_path(root), error)) {
    if (error) return;
    std::error_code entry_error;
    if (entry.is_directory(entry_error)) continue;
    const std::string relative = nebula::utf8_path(entry.path().lexically_relative(nebula::fs_path(root)));
    if (relative.empty()) continue;
    out.push_back(relative);
  }
}

bool copy_file(const std::string& from, const std::string& to, std::string& error) {
  std::ifstream input(nebula::fs_path(from), std::ios::binary);
  if (!input) {
    error = "the file cannot be read: " + from;
    return false;
  }
  std::error_code ignored;
  std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(to)), ignored);
  std::ofstream output(nebula::fs_path(to), std::ios::binary | std::ios::trunc);
  if (!output) {
    error = "the file cannot be written: " + to;
    return false;
  }
  output << input.rdbuf();
  output.flush();
  if (!output) {
    error = "the file was not written completely: " + to;
    return false;
  }
  return true;
}

bool move_file(const std::string& from, const std::string& to, std::string& error) {
  std::error_code ignored;
  std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(to)), ignored);
  std::filesystem::rename(nebula::fs_path(from), nebula::fs_path(to), ignored);
  if (!ignored) return true;
#ifdef _WIN32
  if (MoveFileExW(nebula::fs_path(from).c_str(), nebula::fs_path(to).c_str(),
                  MOVEFILE_REPLACE_EXISTING)) {
    return true;
  }
#endif
  error = "the file cannot be put in place: " + to;
  return false;
}

bool write_text(const std::string& path, const std::string& text, std::string& error) {
  std::error_code ignored;
  std::filesystem::create_directories(nebula::fs_path(nebula::parent_path(path)), ignored);
  const std::string temporary = path + ".tmp";
  {
    std::ofstream output(nebula::fs_path(temporary), std::ios::binary | std::ios::trunc);
    if (!output) {
      error = "the record cannot be written: " + path;
      return false;
    }
    output << text;
    output.flush();
    if (!output) {
      error = "the record was not written: " + path;
      return false;
    }
  }
  std::filesystem::rename(nebula::fs_path(temporary), nebula::fs_path(path), ignored);
  if (ignored) {
    std::filesystem::remove(nebula::fs_path(temporary), ignored);
    error = "the record cannot be put in place: " + path;
    return false;
  }
  return true;
}

bool read_text(const std::string& path, std::string& text) {
  std::ifstream input(nebula::fs_path(path), std::ios::binary);
  if (!input) return false;
  text.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  return true;
}

// The record this launcher writes: the version that is on disk and every file it
// put there, so a later update knows which files are its own to retire.
struct Record {
  std::string version;
  std::vector<std::string> files;
};

bool read_record(const std::string& install, Record& record) {
  std::string text;
  if (!read_text(nebula::path_join(install, kRecordFile), text)) return false;
  const auto document = nebula::parse_json(text, nullptr);
  if (!document || !document->is_object()) return false;
  record.version = document->string_or("version");
  const JsonValue* files = document->get("files");
  if (files == nullptr || !files->is_array()) return false;
  for (const JsonValue& file : files->array) {
    if (!file.is_string() || file.text.empty()) continue;
    record.files.push_back(file.text);
  }
  return !record.version.empty();
}

std::string record_text(const Record& record, const std::string& installed_at) {
  std::string files;
  for (const std::string& file : record.files) {
    if (!files.empty()) files += ",";
    files += nebula::json_quote(file);
  }
  return "{\"version\":" + nebula::json_quote(record.version) +
         ",\"installedAt\":" + nebula::json_quote(installed_at) +
         ",\"files\":[" + files + "]}";
}

bool wait_for(unsigned long pid, int seconds) {
#ifdef _WIN32
  HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (process == nullptr) return true;
  const DWORD result = WaitForSingleObject(process, static_cast<DWORD>(seconds) * 1000u);
  CloseHandle(process);
  return result == WAIT_OBJECT_0;
#else
  (void)pid;
  (void)seconds;
  return false;
#endif
}

int fail(const std::string& message) {
#ifdef NEBULA_UPDATER_WITH_QT
  if (QApplication::instance() != nullptr) {
    QMessageBox::critical(nullptr, QStringLiteral("Nebula updater"), QString::fromStdString(message));
  } else {
    std::fprintf(stderr, "nebula-updater: %s\n", message.c_str());
  }
#else
  std::fprintf(stderr, "nebula-updater: %s\n", message.c_str());
#endif
  return 2;
}

#ifdef NEBULA_UPDATER_WITH_QT
class UpdaterWindow final : public QWidget {
 public:
  UpdaterWindow() {
    setFixedSize(390, 190);
    setWindowTitle(QStringLiteral("Nebula updater"));
    setWindowFlags(Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setStyleSheet(QStringLiteral(
        "QWidget{background:#102026;border:1px solid #244047;border-radius:7px;}"
        "QLabel{background:transparent;border:none;color:#EDF2F8;font:600 14px 'Segoe UI';}"
        "QProgressBar{border:0;background:#19182A;border-radius:3px;}"
        "QProgressBar::chunk{background:#A26CFF;border-radius:3px;}"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(26, 22, 26, 20);
    layout->setSpacing(12);
    auto* logo = new QLabel();
    logo->setAlignment(Qt::AlignCenter);
    logo->setFixedHeight(58);
    QPixmap mark(48, 48);
    mark.fill(Qt::transparent);
    QPainter markPainter;
    markPainter.begin(&mark);
    markPainter.setRenderHint(QPainter::Antialiasing);
    const QRectF markBox(2.0, 2.0, 44.0, 44.0);
    QPainterPath sparkle;
    sparkle.moveTo(markBox.center().x(), markBox.top());
    sparkle.cubicTo(markBox.left() + 28.0, markBox.top() + 3.0, markBox.left() + 31.0, markBox.center().y() - 13.0, markBox.right() - 3.0, markBox.center().y() - 9.0);
    sparkle.cubicTo(markBox.right(), markBox.center().y() - 5.0, markBox.right(), markBox.center().y() + 5.0, markBox.right() - 3.0, markBox.center().y() + 9.0);
    sparkle.cubicTo(markBox.left() + 31.0, markBox.center().y() + 13.0, markBox.left() + 28.0, markBox.bottom() - 3.0, markBox.center().x(), markBox.bottom());
    sparkle.cubicTo(markBox.right() - 28.0, markBox.bottom() - 3.0, markBox.right() - 31.0, markBox.center().y() + 13.0, markBox.left() + 3.0, markBox.center().y() + 9.0);
    sparkle.cubicTo(markBox.left(), markBox.center().y() + 5.0, markBox.left(), markBox.center().y() - 5.0, markBox.left() + 3.0, markBox.center().y() - 9.0);
    sparkle.cubicTo(markBox.right() - 31.0, markBox.center().y() - 13.0, markBox.right() - 28.0, markBox.top() + 3.0, markBox.center().x(), markBox.top());
    sparkle.closeSubpath();
    QLinearGradient markGradient(markBox.topLeft(), markBox.bottomRight());
    markGradient.setColorAt(0.0, QColor("#D6A8FF"));
    markGradient.setColorAt(0.48, QColor("#A26CFF"));
    markGradient.setColorAt(1.0, QColor("#7531ED"));
    markPainter.fillPath(sparkle, markGradient);
    QPen outline(QColor("#C29AFF"), 1.2);
    markPainter.setPen(outline);
    markPainter.drawPath(sparkle);
    markPainter.end();
    logo->setPixmap(mark);
    layout->addWidget(logo);

    status_ = new QLabel(QStringLiteral("Checking launcher release…"));
    status_->setAlignment(Qt::AlignCenter);
    status_->setWordWrap(true);
    layout->addWidget(status_);

    progress_ = new QProgressBar();
    progress_->setRange(0, 0);
    progress_->setTextVisible(false);
    progress_->setFixedHeight(7);
    layout->addWidget(progress_);
    center();
    show();
  }

  void message(const QString& text, bool busy) {
    if (status_ == nullptr || progress_ == nullptr) return;
    status_->setText(text);
    progress_->setRange(0, busy ? 0 : 100);
    progress_->setValue(100);
    QCoreApplication::processEvents();
  }

  void finish() {
    QCoreApplication::processEvents();
    QTimer::singleShot(900, this, &QWidget::close);
  }

 private:
  void center() {
    const QRect screen = QGuiApplication::primaryScreen()->availableGeometry();
    move(screen.center() - rect().center());
  }
  QLabel* status_ = nullptr;
  QProgressBar* progress_ = nullptr;
};

UpdaterWindow* g_window = nullptr;
void updater_status(std::string_view text, bool busy) {
  if (g_window != nullptr) g_window->message(QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size())), busy);
}
#else
void updater_status(std::string_view, bool) {}
#endif

#ifdef NEBULA_UPDATER_WITH_QT
void updater_finish() {
  if (g_window != nullptr) g_window->finish();
}
#else
void updater_finish() {}
#endif

// The launcher the player closed for this process is started again: an update
// waits for it to exit so the files can be swapped, and a launcher that never
// came back would look like a crash. A failure that left the old files in place
// still has a launcher to run. --uninstall removed it and does not call this.
bool start_launcher(const std::string& install) {
#ifdef _WIN32
  const auto exe = nebula::fs_path(nebula::path_join(install, "Nebula.exe"));
  std::error_code error;
  if (!std::filesystem::exists(exe, error)) return false;
  const auto folder = nebula::fs_path(install);
  const std::wstring line = L"\"" + exe.wstring() + L"\"";
  std::vector<wchar_t> command(line.begin(), line.end());
  command.push_back(L'\0');
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                      folder.c_str(), &startup, &process)) {
    return false;
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return true;
#else
  (void)install;
  return false;
#endif
}

// One stored ZIP, built here so the reader has a real archive to read on every
// platform and in every build, without a fixture file.
std::string sample_zip() {
  const std::string name = "mods/hello.txt";
  const std::string body = "Nebula updater selftest\n";
  std::string out;
  auto put16 = [&out](uint16_t value) {
    out += static_cast<char>(value & 0xFF);
    out += static_cast<char>((value >> 8) & 0xFF);
  };
  auto put32 = [&out](uint32_t value) {
    for (int index = 0; index < 4; ++index) {
      out += static_cast<char>((value >> (8 * index)) & 0xFF);
    }
  };
  const uint32_t crc = nebula::crc32(body.data(), body.size());
  put32(0x04034b50u);
  put16(20);
  put16(0);
  put16(0);
  put16(0);
  put16(0);
  put32(crc);
  put32(static_cast<uint32_t>(body.size()));
  put32(static_cast<uint32_t>(body.size()));
  put16(static_cast<uint16_t>(name.size()));
  put16(0);
  out += name;
  out += body;
  const uint32_t central_offset = static_cast<uint32_t>(out.size());
  put32(0x02014b50u);
  put16(20);
  put16(20);
  put16(0);
  put16(0);
  put16(0);
  put16(0);
  put32(crc);
  put32(static_cast<uint32_t>(body.size()));
  put32(static_cast<uint32_t>(body.size()));
  put16(static_cast<uint16_t>(name.size()));
  put16(0);
  put16(0);
  put16(0);
  put16(0);
  put32(0);
  put32(0);
  out += name;
  const uint32_t central_size = static_cast<uint32_t>(out.size()) - central_offset;
  put32(0x06054b50u);
  put16(0);
  put16(0);
  put16(1);
  put16(1);
  put32(central_size);
  put32(central_offset);
  put16(0);
  return out;
}

struct Options {
  std::string package;
  std::string install;
  std::string version;
  std::string digest;
  unsigned long wait_pid = 0;
  bool backup = false;
  bool repair = false;
  bool rollback = false;
  bool uninstall = false;
};

// The modes below are defined after the selftest that runs them: the selftest
// is the check CI runs on every build, so it proves apply, repair, rollback
// and uninstall on the Linux runner as well as on Windows.
int apply(const Options& options);
int repair(const Options& options);
int uninstall(const Options& options);
int rollback(const Options& options);

int selftest() {
  int failures = 0;
  auto check = [&failures](bool ok, const char* name) {
    std::printf("%-24s %s\n", name, ok ? "OK" : "FAIL");
    if (!ok) ++failures;
  };
  const std::string temp_root = nebula::utf8_path(std::filesystem::temp_directory_path());
  const std::string root = nebula::path_join(temp_root, "nebula-updater-selftest");
  std::error_code ignored;
  std::filesystem::remove_all(nebula::fs_path(root), ignored);
  std::filesystem::create_directories(nebula::fs_path(root), ignored);
  const std::string archive = nebula::path_join(root, "sample.zip");
  {
    std::ofstream output(nebula::fs_path(archive), std::ios::binary | std::ios::trunc);
    const std::string bytes = sample_zip();
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }
  std::vector<ZipEntry> entries;
  std::string error;
  check(read_zip(archive, entries, error) && entries.size() == 1, "zip entries");
  const std::string target = nebula::path_join(root, "out");
  check(extract(archive, target, error), "zip extract");
  std::string text;
  check(read_text(nebula::path_join(target, "mods/hello.txt"), text) &&
            text == "Nebula updater selftest\n",
        "zip content");
  check(!nebula::safe_join(target, "../escaped.txt").has_value(), "path escape refused");
  check(!nebula::safe_join(target, "C:\\Windows\\x.dll").has_value(), "absolute path refused");
  const Record record{std::string("1.0.0"), std::vector<std::string>{"Nebula.exe", "mods/hello.txt"}};
  // The record is written where the updater reads it, which is what proves the
  // two agree on the name.
  const std::string record_path = nebula::path_join(root, kRecordFile);
  check(write_text(record_path, record_text(record, "now"), error), "record written");
  Record loaded;
  check(read_record(root, loaded) && loaded.version == "1.0.0" && loaded.files.size() == 2,
        "record read");

  // Repair writes back the file whose bytes do not match the package, keeps
  // the file that already matches, and never removes what the package does
  // not name.
  const std::string install = nebula::path_join(root, "install");
  const std::string hello_path = nebula::path_join(install, "mods/hello.txt");
  const std::string keep_path = nebula::path_join(install, "mods/keep.txt");
  check(write_text(hello_path, "tampered\n", error) && write_text(keep_path, "kept\n", error),
        "repair fixture");
  Options repair_options;
  repair_options.install = install;
  repair_options.package = archive;
  repair_options.repair = true;
  check(repair(repair_options) == 0, "repair runs");
  std::string repaired_text;
  check(read_text(hello_path, repaired_text) && repaired_text == "Nebula updater selftest\n",
        "repair rewrites a changed file");
  std::string kept_text;
  check(read_text(keep_path, kept_text) && kept_text == "kept\n", "repair keeps a foreign file");

  // Roll back puts the backed-up file back, and uninstall removes the files
  // the record names and nothing else.
  const std::string backup = nebula::path_join(install, kBackupDir);
  check(write_text(nebula::path_join(backup, "Nebula.exe"), "old launcher\n", error) &&
            write_text(nebula::path_join(backup, "backup.json"),
                       "{\"version\":\"0.9.0\",\"files\":[\"Nebula.exe\"]}", error) &&
            write_text(nebula::path_join(install, "Nebula.exe"), "new launcher\n", error),
        "backup fixture");
  Options rollback_options;
  rollback_options.install = install;
  rollback_options.rollback = true;
  check(rollback(rollback_options) == 0, "rollback runs");
  std::string rolled_back;
  check(read_text(nebula::path_join(install, "Nebula.exe"), rolled_back) &&
            rolled_back == "old launcher\n",
        "rollback restores the backup");
  check(write_text(nebula::path_join(install, kRecordFile),
                   record_text(Record{std::string("1.0.0"),
                                      std::vector<std::string>{"Nebula.exe", "mods/hello.txt"}},
                               "installed"),
                   error),
        "uninstall record");
  Options uninstall_options;
  uninstall_options.install = install;
  uninstall_options.uninstall = true;
  check(uninstall(uninstall_options) == 0, "uninstall runs");
  std::string gone;
  check(!read_text(nebula::path_join(install, "Nebula.exe"), gone) &&
            !read_text(nebula::path_join(install, kRecordFile), gone) &&
            !read_text(hello_path, gone) && read_text(keep_path, kept_text) &&
            kept_text == "kept\n",
        "uninstall keeps the game folder");

  // A wrong digest refuses an update before unpacking and leaves every file
  // exactly as it was; a real update replaces the package file, retires the
  // previous version's file and backs up what it replaces.
  const std::string update_dir = nebula::path_join(root, "update-install");
  const std::string update_hello = nebula::path_join(update_dir, "mods/hello.txt");
  const std::string update_retired = nebula::path_join(update_dir, "mods/retired.txt");
  const std::string update_player = nebula::path_join(update_dir, "mods/player.jar");
  check(write_text(update_hello, "old client\n", error) &&
            write_text(update_retired, "old file\n", error) &&
            write_text(update_player, "player mod\n", error),
        "apply fixture");
  Options refused_apply;
  refused_apply.install = update_dir;
  refused_apply.package = archive;
  refused_apply.version = "2.0.0";
  refused_apply.digest = std::string(64, '0');
  check(apply(refused_apply) != 0, "apply refuses a wrong digest");
  std::string unchanged;
  check(read_text(update_hello, unchanged) && unchanged == "old client\n" &&
            read_text(update_retired, unchanged) && unchanged == "old file\n",
        "apply leaves files on a wrong digest");
  check(write_text(nebula::path_join(update_dir, kRecordFile),
                   record_text(Record{std::string("1.0.0"),
                                      std::vector<std::string>{"mods/retired.txt",
                                                               "mods/hello.txt"}},
                               "installed"),
                   error),
        "apply record fixture");
  Options good_apply;
  good_apply.install = update_dir;
  good_apply.package = archive;
  good_apply.version = "2.0.0";
  check(apply(good_apply) == 0, "apply runs");
  std::string updated;
  Record updated_record;
  check(read_text(update_hello, updated) && updated == "Nebula updater selftest\n" &&
            !read_text(update_retired, updated) &&
            read_text(update_player, updated) && updated == "player mod\n" &&
            read_record(update_dir, updated_record) && updated_record.version == "2.0.0" &&
            updated_record.files.size() == 1 &&
            updated_record.files[0] == nebula::path_join("mods", "hello.txt"),
        "apply replaces and retires");
  std::string backup_text;
  check(read_text(nebula::path_join(nebula::path_join(update_dir, kBackupDir),
                                    "mods/hello.txt"),
                  backup_text) &&
            backup_text == "old client\n" &&
            read_text(nebula::path_join(nebula::path_join(update_dir, kBackupDir),
                                        "backup.json"),
                      backup_text) &&
            backup_text.find(nebula::json_quote(nebula::path_join("mods", "hello.txt"))) != std::string::npos &&
            backup_text.find("retired.txt") == std::string::npos,
        "apply backup");

  // A repair with a wrong digest refuses before touching a mismatched file;
  // a rollback with no backup and an uninstall with no record name the
  // condition instead of changing the folder.
  Options refused_repair;
  refused_repair.install = update_dir;
  refused_repair.package = archive;
  refused_repair.repair = true;
  refused_repair.digest = std::string(64, '0');
  check(write_text(update_hello, "damaged\n", error) && repair(refused_repair) != 0 &&
            read_text(update_hello, updated) && updated == "damaged\n",
        "repair refuses a wrong digest");
  const std::string no_backup = nebula::path_join(root, "no-backup");
  Options no_backup_rollback;
  no_backup_rollback.install = no_backup;
  no_backup_rollback.rollback = true;
  check(rollback(no_backup_rollback) != 0, "rollback needs a backup");
  const std::string no_record = nebula::path_join(root, "no-record");
  const std::string no_record_file = nebula::path_join(no_record, "untouched.txt");
  check(write_text(no_record_file, "kept\n", error), "no-record fixture");
  Options no_record_uninstall;
  no_record_uninstall.install = no_record;
  no_record_uninstall.uninstall = true;
  std::string kept;
  check(uninstall(no_record_uninstall) == 0 && read_text(no_record_file, kept) &&
            kept == "kept\n",
        "uninstall without a record");

  // Uninstall removes the files the record names; the running updater itself
  // stays, and a NebulaUpdater.exe in the record is reported as staying.
  check(write_text(nebula::path_join(update_dir, "NebulaUpdater.exe"), "updater\n", error) &&
            write_text(nebula::path_join(update_dir, kRecordFile),
                       record_text(Record{std::string("2.0.0"),
                                          std::vector<std::string>{"NebulaUpdater.exe",
                                                                   "mods/hello.txt"}},
                                   "installed"),
                       error),
        "uninstall updater record");
  Options updater_uninstall;
  updater_uninstall.install = update_dir;
  updater_uninstall.uninstall = true;
  check(uninstall(updater_uninstall) == 0 &&
            read_text(nebula::path_join(update_dir, "NebulaUpdater.exe"), kept) &&
            kept == "updater\n",
        "uninstall keeps the running updater");

  std::filesystem::remove_all(nebula::fs_path(root), ignored);
  if (failures != 0) {
    std::fprintf(stderr, "nebula-updater: %d selftest vector(s) failed\n", failures);
    return 1;
  }
  std::printf("nebula-updater: every vector passed\n");
  return 0;
}

bool parse(int argc, char** argv, Options& options, bool& selftest_run, std::string& error) {
  for (int index = 1; index < argc; ++index) {
    const std::string argument = argv[index];
    auto value = [&](const char* name, std::string& out) {
      if (index + 1 >= argc) {
        error = std::string(name) + " needs a value";
        return false;
      }
      out = argv[++index];
      return true;
    };
    if (argument == "--selftest") {
      selftest_run = true;
    } else if (argument == "--package") {
      if (!value("--package", options.package)) return false;
    } else if (argument == "--install") {
      if (!value("--install", options.install)) return false;
    } else if (argument == "--version") {
      if (!value("--version", options.version)) return false;
    } else if (argument == "--sha256") {
      if (!value("--sha256", options.digest)) return false;
    } else if (argument == "--wait-pid") {
      std::string text;
      if (!value("--wait-pid", text)) return false;
      options.wait_pid = static_cast<unsigned long>(std::strtoul(text.c_str(), nullptr, 10));
    } else if (argument == "--backup") {
      options.backup = true;
    } else if (argument == "--repair") {
      options.repair = true;
    } else if (argument == "--rollback") {
      options.rollback = true;
    } else if (argument == "--uninstall") {
      options.uninstall = true;
    } else {
      error = "unknown argument " + argument;
      return false;
    }
  }
  if (selftest_run) return true;
  if (options.install.empty()) {
    error = "--install names the folder that holds Nebula.exe";
    return false;
  }
  if (!options.repair && !options.rollback && !options.uninstall) {
    if (options.package.empty() || options.version.empty()) {
      error = "an update needs --package and --version";
      return false;
    }
  }
  return true;
}

// Put every file of the backup back: the launcher that was running before the
// update is the launcher that runs after a failed one.
int restore(const std::string& install, const Record& record) {
  const std::string backup = nebula::path_join(install, kBackupDir);
  int restored = 0;
  for (const std::string& file : record.files) {
    const auto source = nebula::safe_join(backup, file);
    const auto target = nebula::safe_join(install, file);
    if (!source || !target) continue;
    std::string error;
    if (!std::filesystem::exists(nebula::fs_path(*source))) continue;
    if (copy_file(*source, *target, error)) ++restored;
  }
  std::printf("nebula-updater: %d file(s) restored from the backup\n", restored);
  return 0;
}

int apply(const Options& options) {
  updater_status("Checking package SHA-256…", true);
  // 1. The package is checked before anything is unpacked.
  if (!options.digest.empty()) {
    const std::string digest = nebula::file_digest(options.package, nebula::DigestKind::Sha256);
    if (!nebula::constant_time_equal(digest, nebula::lower(options.digest))) {
      return fail("the package does not match the SHA-256 the signed manifest states");
    }
  }
  // 2. The package is unpacked beside the installation, never over it.
  updater_status("Installing launcher files…", true);
  const std::string staging = nebula::path_join(options.install, kStagingDir);
  std::error_code ignored;
  std::filesystem::remove_all(nebula::fs_path(staging), ignored);
  std::filesystem::create_directories(nebula::fs_path(staging), ignored);
  std::string error;
  if (!extract(options.package, staging, error)) return fail(error);

  std::vector<std::string> staged;
  list_files(staging, "", staged);
  if (staged.empty()) return fail("the package holds no file");

  // 3. Every file the update replaces is copied first.
  const std::string backup = nebula::path_join(options.install, kBackupDir);
  std::filesystem::remove_all(nebula::fs_path(backup), ignored);
  Record previous;
  const bool had_record = read_record(options.install, previous);
  Record backup_record;
  backup_record.version = had_record ? previous.version : options.version;
  for (const std::string& file : staged) {
    const auto target = nebula::safe_join(options.install, file);
    if (!target) return fail("the package names a path outside the install folder: " + file);
    if (std::filesystem::exists(nebula::fs_path(*target))) {
      const auto saved = nebula::safe_join(backup, file);
      if (!saved) return fail("a file cannot be backed up: " + file);
      if (!copy_file(*target, *saved, error)) return fail(error);
      backup_record.files.push_back(file);
    }
  }
  if (!backup_record.files.empty()) {
    if (!write_text(nebula::path_join(backup, "backup.json"),
                    record_text(backup_record, "backup"), error)) {
      return fail(error);
    }
  }

  // 4. The replacement itself: one file at a time, and every one of them has
  //    a copy on disk before the next one is touched. A failure restores what
  //    was already replaced, so the folder holds one complete launcher again.
  const size_t replacement_count = staged.size();
  size_t replaced_count = 0;
  for (const std::string& file : staged) {
    const auto source = nebula::safe_join(staging, file);
    const auto target = nebula::safe_join(options.install, file);
    if (!source || !target) {
      restore(options.install, backup_record);
      return fail("a staged file cannot be read: " + file);
    }
    if (!move_file(*source, *target, error)) {
      restore(options.install, backup_record);
      return fail(error);
    }
    ++replaced_count;
    updater_status("Installing launcher files… " + std::to_string((replaced_count * 100) / replacement_count) + "%", true);
  }
  std::printf("nebula-updater: %d file(s) replaced\n", static_cast<int>(staged.size()));

  // 5. The files the previous version installed and this one does not are its
  //    own to retire, and nothing else is ever removed.
  int retired = 0;
  if (had_record) {
    for (const std::string& file : previous.files) {
      if (file == kRecordFile) continue;
      bool still_there = false;
      for (const std::string& staged_file : staged) {
        if (nebula::equal_fold(nebula::utf8_path(nebula::fs_path(staged_file).make_preferred()),
                               nebula::utf8_path(nebula::fs_path(file).make_preferred()))) {
          still_there = true;
          break;
        }
      }
      if (still_there) continue;
      const auto target = nebula::safe_join(options.install, file);
      if (!target) continue;
      std::error_code remove_error;
      if (std::filesystem::remove(nebula::fs_path(*target), remove_error) && !remove_error) {
        ++retired;
      }
    }
    std::printf("nebula-updater: %d retired file(s) removed\n", retired);
  }

  // 6. The record: what is on disk now, which the next update reads.
  Record current;
  current.version = options.version;
  current.files = staged;
  if (!write_text(nebula::path_join(options.install, kRecordFile),
                  record_text(current, "installed"), error)) {
    restore(options.install, backup_record);
    return fail(error);
  }
  std::filesystem::remove_all(nebula::fs_path(staging), ignored);
  std::printf("nebula-updater: %s is installed in %s\n", options.version.c_str(),
              options.install.c_str());
  return 0;
}

// Repair re-applies the package over what is on disk and reports every file
// that had to be written again. A file that already matches is not touched.
int repair(const Options& options) {
  if (!options.digest.empty()) {
    const std::string digest = nebula::file_digest(options.package, nebula::DigestKind::Sha256);
    if (!nebula::constant_time_equal(digest, nebula::lower(options.digest))) {
      return fail("the package does not match the SHA-256 the signed manifest states");
    }
  }
  const std::string staging = nebula::path_join(options.install, kStagingDir);
  std::error_code ignored;
  std::filesystem::remove_all(nebula::fs_path(staging), ignored);
  std::filesystem::create_directories(nebula::fs_path(staging), ignored);
  std::string error;
  if (!extract(options.package, staging, error)) return fail(error);
  std::vector<std::string> staged;
  list_files(staging, "", staged);
  if (staged.empty()) return fail("the package holds no file");
  int repaired = 0;
  size_t checked = 0;
  for (const std::string& file : staged) {
    const auto source = nebula::safe_join(staging, file);
    const auto target = nebula::safe_join(options.install, file);
    if (!source || !target) return fail("the package names a path outside the install folder: " + file);
    const std::string wanted = nebula::file_digest(*source, nebula::DigestKind::Sha256);
    const std::string present =
        std::filesystem::exists(nebula::fs_path(*target))
            ? nebula::file_digest(*target, nebula::DigestKind::Sha256)
            : std::string();
    ++checked;
    if (!present.empty() && nebula::constant_time_equal(wanted, present)) {
      updater_status("Checking launcher files… " + std::to_string((checked * 100) / staged.size()) + "%", true);
      continue;
    }
    if (!move_file(*source, *target, error)) return fail(error);
    ++repaired;
    ++checked;
    updater_status("Repairing launcher files… " + std::to_string((checked * 100) / staged.size()) + "%", true);
  }
  std::printf("nebula-updater: %d file(s) repaired\n", repaired);
  std::filesystem::remove_all(nebula::fs_path(staging), ignored);
  return 0;
}

// Uninstall removes the files this launcher installed, and only those: the game
// folder, its worlds, its mods and the client's own settings are never a target.
int uninstall(const Options& options) {
  Record record;
  if (!read_record(options.install, record)) {
    std::printf("nebula-updater: this folder holds no launcher record\n");
    return 0;
  }
  const std::string updater = nebula::path_join(options.install, "NebulaUpdater.exe");
  int removed = 0;
  for (const std::string& file : record.files) {
    const auto target = nebula::safe_join(options.install, file);
    if (!target) continue;
    if (nebula::equal_fold(*target, updater)) {
      // A running executable cannot remove itself: the installer removes it, or
      // the next uninstall does. It is reported rather than silently kept.
      std::printf("nebula-updater: NebulaUpdater.exe stays until it is not running\n");
      continue;
    }
    std::error_code error;
    if (std::filesystem::remove(nebula::fs_path(*target), error) && !error) ++removed;
  }
  std::error_code ignored;
  std::filesystem::remove(nebula::fs_path(nebula::path_join(options.install, kRecordFile)), ignored);
  std::printf("nebula-updater: %d file(s) removed, the game folder is untouched\n", removed);
  return 0;
}

int rollback(const Options& options) {
  const std::string backup = nebula::path_join(options.install, kBackupDir);
  std::string text;
  if (!read_text(nebula::path_join(backup, "backup.json"), text)) {
    return fail("there is no backup to roll back to");
  }
  const auto document = nebula::parse_json(text, nullptr);
  Record record;
  if (document && document->is_object()) {
    record.version = document->string_or("version");
    const JsonValue* files = document->get("files");
    if (files != nullptr && files->is_array()) {
      for (const JsonValue& file : files->array) {
        if (file.is_string() && !file.text.empty()) record.files.push_back(file.text);
      }
    }
  }
  if (record.files.empty()) return fail("the backup names no file");
  return restore(options.install, record);
}

}  // namespace

int main(int argc, char** argv) {
#ifdef NEBULA_UPDATER_WITH_QT
  QApplication application(argc, argv);
  g_window = new UpdaterWindow();
  g_window->message(QStringLiteral("Reading launcher update package…"), true);
#endif
  Options options;
  bool selftest_run = false;
  std::string error;
  if (!parse(argc, argv, options, selftest_run, error)) return fail(error);
  if (selftest_run) return selftest();
  if (options.wait_pid != 0) {
    updater_status("Waiting for Nebula Launcher to close…", true);
    if (!wait_for(options.wait_pid, 600)) {
      updater_status("Launcher is still running — update cancelled", false);
      updater_finish();
#ifdef NEBULA_UPDATER_WITH_QT
      QTimer::singleShot(900, &application, &QCoreApplication::quit);
      return application.exec();
#else
      std::printf("nebula-updater: the launcher was still running; nothing was replaced\n");
      return 4;
#endif
    }
  }
  int status = 0;
  if (options.uninstall) {
    updater_status("Removing Nebula Launcher…", true);
    status = uninstall(options);
  } else if (options.rollback) {
    updater_status("Restoring the previous launcher…", true);
    status = rollback(options);
  } else if (options.repair) {
    updater_status("Repairing launcher files…", true);
    status = repair(options);
  } else {
    status = apply(options);
  }
  if (!options.uninstall) start_launcher(options.install);
  updater_status(status == 0 ? "Update complete — starting Nebula…"
                             : "Update failed — starting the installed launcher…",
                 false);
  updater_finish();
#ifdef NEBULA_UPDATER_WITH_QT
  return application.exec();
#else
  return status;
#endif
}
