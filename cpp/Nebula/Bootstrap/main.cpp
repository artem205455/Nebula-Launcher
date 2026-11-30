// Nebula.exe: the bootstrap.
//
// It does five things and nothing else, because everything it needs to do has to
// work when no module does:
//
//   1. find the folder it was started from,
//   2. start the engine: manifest, digests, log, settings,
//   3. load and validate every required module,
//   4. hand the window to Nebula.UI.dll,
//   5. say plainly which component is missing when one is.
//
// It never shows a window of its own. A failure is a message box naming the
// component and offering the installer; a success is another module's window.
#include "engine.hpp"

#include <cstdio>
#include <string>

#ifdef _WIN32
#  include <shellapi.h>
#  include <windows.h>
#endif

namespace {

std::string native_error(int code) {
#ifdef _WIN32
  wchar_t* buffer = nullptr;
  const DWORD length = FormatMessageW(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, static_cast<DWORD>(code), 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
  if (length == 0 || buffer == nullptr) return "error " + std::to_string(code);
  std::wstring wide(buffer, length);
  LocalFree(buffer);
  while (!wide.empty() && (wide.back() == L'\n' || wide.back() == L'\r' || wide.back() == L' ')) {
    wide.pop_back();
  }
  const int size = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), nullptr,
                                      0, nullptr, nullptr);
  std::string narrow(static_cast<size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), narrow.data(), size,
                      nullptr, nullptr);
  return narrow;
#else
  return "error " + std::to_string(code);
#endif
}

void show_failure(const std::string& install_dir, const std::string& log_path,
                  const std::string& component, const std::string& message) {
#ifdef _WIN32
  std::string text =
      "Nebula could not start.\n\nComponent: " + component + "\nReason: " + message +
      "\n\nThe launcher refuses to start without this component, because a launcher that\n"
      "runs with a damaged piece of itself is worse than one that says so.\n\n"
      "Restore the installation with Nebula Installer?\n\nLog: " + log_path;
  const int answer = MessageBoxW(nullptr, widen_utf8(text).c_str(), L"Nebula",
                                 MB_ICONERROR | MB_YESNO | MB_DEFBUTTON1);
  if (answer == IDYES) {
    // The installer is the only thing that may repair this folder. It is looked
    // for next to the launcher, under the two names it ships as, and opened
    // with the folder the player is looking at; no download starts here.
    for (const wchar_t* name : {L"Nebula-Setup.exe", L"Nebula-Installer.exe"}) {
      const std::wstring candidate = widen_utf8(install_dir) + L"\\" + name;
      if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
        ShellExecuteW(nullptr, L"open", candidate.c_str(), nullptr,
                      widen_utf8(install_dir).c_str(), SW_SHOWNORMAL);
        return;
      }
    }
    // No installer next to the launcher: show the folder so the player can run
    // the one they downloaded, rather than being told nothing can be done.
    ShellExecuteW(nullptr, L"open", L"explorer.exe", widen_utf8(install_dir).c_str(), nullptr,
                  SW_SHOWNORMAL);
  }
#else
  std::fprintf(stderr, "Nebula could not start: %s: %s\nlog: %s\ninstall: %s\n", component.c_str(),
               message.c_str(), log_path.c_str(), install_dir.c_str());
#endif
}

std::string widen_utf8(const std::string& text) { return text; }

#ifdef _WIN32
std::wstring widen_utf8_wide(const std::string& text) {
  if (text.empty()) return {};
  const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
  std::wstring wide(static_cast<size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), wide.data(), size);
  return wide;
}
#endif

int run(const std::string& install_dir) {
  using namespace nebula;
  Engine engine;
  std::string failure;
  if (!engine.start(install_dir, failure)) {
    const std::string component =
        engine.problems().empty() ? std::string("manifest") : engine.problems().front().component;
    show_failure(install_dir, engine.log_file(), component, failure);
    return 1;
  }

  // The window is a module. It is the last thing loaded because it is the only
  // one that needs a desktop, and it owns the message loop from here on.
  void* ui = engine.query("Nebula.UI", "Nebula.UI", 1);
  if (ui == nullptr) {
    show_failure(install_dir, engine.log_file(), "Nebula.UI",
                 "the launcher's window module is missing or damaged");
    engine.stop();
    return 1;
  }
  auto* api = static_cast<NebulaModule*>(ui);
  (void)api;
  std::string answer;
  std::string error;
  const bool ran = engine.run_module("Nebula.UI", "ui.run", "{}", answer, error);
  engine.stop();
  if (!ran) {
    show_failure(install_dir, "", "Nebula.UI", error);
    return 1;
  }
  return 0;
}

}  // namespace

#ifdef _WIN32
int APIENTRY wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  // One launcher per installation. A second one would fight over the same
  // manifest, the same log and the same game folder.
  HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\NebulaLauncher");
  if (mutex != nullptr && GetLastError() == ERROR_ALREADY_EXISTS) {
    // Another window is already running: bring it forward is the shell's job,
    // and the honest thing here is to say so and stop.
    MessageBoxW(nullptr, L"Nebula is already running.", L"Nebula", MB_ICONINFORMATION | MB_OK);
    if (mutex != nullptr) CloseHandle(mutex);
    return 0;
  }
  const std::string dir = nebula::executable_dir();
  const int status = run(dir);
  if (mutex != nullptr) {
    ReleaseMutex(mutex);
    CloseHandle(mutex);
  }
  return status;
}
#else
int main(int argc, char** argv) {
  const std::string dir = argc > 1 ? argv[1] : nebula::executable_dir();
  return run(dir);
}
#endif
