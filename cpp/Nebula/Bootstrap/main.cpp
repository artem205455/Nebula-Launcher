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
// Every path and every sentence is UTF-8 inside this process. The conversion to
// UTF-16 happens at the Windows API boundary only, and the ANSI code page is
// never used: a player whose Windows account name is Cyrillic or Japanese has a
// folder and a message box that still work.
#include "engine.hpp"

#include <cstdio>
#include <cstring>
#include <string>

#ifdef _WIN32
#  include <cwchar>
#  include <shellapi.h>
#  include <windows.h>
#endif

namespace {

#ifdef _WIN32
// UTF-8 -> UTF-16. The only place a string becomes wide.
std::wstring to_wide(std::string_view utf8) {
  if (utf8.empty()) return {};
  const int size =
      MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  if (size <= 0) return {};
  std::wstring wide(static_cast<size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), size);
  return wide;
}

// UTF-16 -> UTF-8, for the one message Windows itself produces.
std::string to_utf8(std::wstring_view wide) {
  if (wide.empty()) return {};
  const int size =
      WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr,
                          nullptr);
  if (size <= 0) return {};
  std::string utf8(static_cast<size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), size,
                      nullptr, nullptr);
  return utf8;
}
#endif

void show_failure(const std::string& install_dir, const std::string& log_path,
                  const std::string& component, const std::string& message) {
  const std::string text =
      "Nebula could not start.\n\nComponent: " + component + "\nReason: " + message +
      "\n\nThe launcher refuses to start without this component, because a launcher that\n"
      "runs with a damaged piece of itself is worse than one that says so.\n\n"
      "Restore the installation with Nebula Installer?\n\nLog: " + log_path;
#ifdef _WIN32
  const int answer = MessageBoxW(nullptr, to_wide(text).c_str(), L"Nebula",
                                 MB_ICONERROR | MB_YESNO | MB_DEFBUTTON1);
  if (answer != IDYES) return;
  const std::wstring folder = to_wide(install_dir);
  // The installer is the only thing that may repair this folder. It is looked
  // for next to the launcher, under the two names it ships as.
  for (const wchar_t* name : {L"Nebula-Setup.exe", L"Nebula-Installer.exe"}) {
    const std::wstring candidate = folder + L"\\" + name;
    if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
      ShellExecuteW(nullptr, L"open", candidate.c_str(), nullptr, folder.c_str(), SW_SHOWNORMAL);
      return;
    }
  }
  // No installer next to the launcher: show the folder so the player can run
  // the one they downloaded.
  ShellExecuteW(nullptr, L"open", L"explorer.exe", folder.c_str(), nullptr, SW_SHOWNORMAL);
#else
  std::fprintf(stderr, "Nebula could not start: %s: %s\nlog: %s\ninstall: %s\n", component.c_str(),
               message.c_str(), log_path.c_str(), install_dir.c_str());
#endif
}

// `Nebula.exe --selftest` starts the engine, runs every loaded module's own
// `selftest` command and prints what each said. It is the check CI runs: it
// proves that the executable exports and imports, that the manifest matches the
// built DLLs, and that every module can actually answer.
int selftest(nebula::Engine& engine) {
  int failures = 0;
  for (const nebula::ModuleEntry& entry : engine.modules()) {
    std::string answer;
    std::string error;
    if (!entry.loaded) {
      std::printf("module %-18s SKIP  %s\n", entry.name.c_str(), entry.problem.c_str());
      if (entry.required) ++failures;
      continue;
    }
    if (!engine.run_module(entry.name, "selftest", "{}", answer, error)) {
      std::printf("module %-18s FAIL  %s\n", entry.name.c_str(), error.c_str());
      ++failures;
      continue;
    }
    std::printf("module %-18s OK    %s\n", entry.name.c_str(), answer.c_str());
  }
  return failures == 0 ? 0 : 1;
}

int run(const std::string& install_dir, bool self_test) {
  nebula::Engine engine;
  std::string failure;
  if (!engine.start(install_dir, failure)) {
    const std::string component =
        engine.problems().empty() ? std::string("manifest") : engine.problems().front().component;
    if (self_test) {
      std::fprintf(stderr, "engine: %s: %s\n", component.c_str(), failure.c_str());
    } else {
      show_failure(install_dir, engine.log_file(), component, failure);
    }
    return 1;
  }
  if (self_test) {
    const int status = selftest(engine);
    engine.stop();
    return status;
  }

  // The window is a module. It is the last thing loaded because it is the only
  // one that needs a desktop, and it owns the message loop from here on.
  if (!engine.available("Nebula.UI")) {
    show_failure(install_dir, engine.log_file(), "Nebula.UI",
                 "the launcher's window module is missing or damaged");
    engine.stop();
    return 1;
  }
  std::string answer;
  std::string error;
  const bool ran = engine.run_module("Nebula.UI", "ui.run", "{}", answer, error);
  engine.stop();
  if (!ran) {
    show_failure(install_dir, engine.log_file(), "Nebula.UI", error);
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
    MessageBoxW(nullptr, L"Nebula is already running.", L"Nebula", MB_ICONINFORMATION | MB_OK);
    CloseHandle(mutex);
    return 0;
  }

  // The arguments are read wide and converted once, so `--selftest` works from
  // a shortcut whose folder has a name outside the ANSI code page.
  bool self_test = false;
  int argc = 0;
  if (wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc); argv != nullptr) {
    for (int i = 1; i < argc; ++i) {
      if (std::wcscmp(argv[i], L"--selftest") == 0) self_test = true;
    }
    LocalFree(argv);
  }

  const int status = run(nebula::executable_dir(), self_test);
  if (mutex != nullptr) {
    ReleaseMutex(mutex);
    CloseHandle(mutex);
  }
  return status;
}
#else
int main(int argc, char** argv) {
  bool self_test = false;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--selftest") == 0) self_test = true;
  }
  const std::string dir = argc > 1 && argv[1][0] != '-' ? argv[1] : nebula::executable_dir();
  return run(dir, self_test);
}
#endif
