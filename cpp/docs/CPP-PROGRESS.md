# C++ rewrite — progress

This file is the running record of the migration from Go/Wails to C++20. It is
updated with every stage, and the next session starts by reading it.

The Go and Wails implementation is **no longer in this repository**: it is kept,
unchanged, in `artem205455/Nebula-Launcher-Legacy`. This repository holds only
the C++20 project, and that Go launcher is its behavioural reference:
[GO-CPP-PARITY.md](GO-CPP-PARITY.md) is the row-by-row comparison — 61 rows,
60 done, 1 partial.

## The two repositories

| Repository | What it holds |
| --- | --- |
| `artem205455/Nebula-Launcher` (this one) | the C++20 launcher: `Nebula.exe`, `NebulaUpdater.exe`, the modules, `cpp/`, the CMake build, `cpp/design`, the contracts and the C++ CI |
| `artem205455/Nebula-Launcher-Legacy` (private) | the Go and Wails launcher, unchanged, with its own CI, frontend, docs and history. Read only |

`main` became the C++ project at `de96dc6`, when the cleaned branch was
fast-forwarded into it: PR #31 is **merged** and cannot be reopened. Further
work continues on `feature/cpp20-modular-rewrite` and is fast-forwarded into
`main` at the end of each stage.

## State at `57fbba7`

Every part is implemented; `main` and `feature/cpp20-modular-rewrite` carry the
same C++ code. The Linux job is the one that has been green on this code
(`7383a02`: `test` 1 m 6 s, `actionlint`, `gitleaks`); the Windows job has not
completed yet, and each of its attempts so far stopped before compiling.

| Attempt | What happened |
| --- | --- |
| `0d69aea` | `build` failed at **Ensure Qt 6 for Windows**: the runner's `python3` is a conda interpreter with no pip (`No module named pip`) |
| `7d5bca9` | the step finds a Python with pip, ensurepip or get-pip; **aqtinstall names the tree `6.7.3/mingw_64` for `win64_mingw`**, so the old hard-coded `win64_mingw` path could never match |
| `57fbba7` | the tree root is found by `lib/cmake/Qt6Widgets/Qt6WidgetsConfig.cmake`, with a fallback to `include/QtWidgets/QApplication`; the Qt headers are included as `SYSTEM`, so a warning inside Qt is not this project's failure |

The manifest, the C ABI check and the artefact assembly in that job are
unchanged: once the tree is found, the build compiles `Nebula.UI` against it,
writes the manifest, checks the exports, ships the Qt DLLs, the platform plugin
and the C++ runtime next to `Nebula.exe`, and uploads `nebula-cpp-windows`.

The Go and Wails launcher is kept, unchanged, in `Nebula-Launcher-Legacy`.

| Part | State |
| --- | --- |
| Build | Linux: native GCC with `-Werror`, `ctest`, and every module's own vectors through the C ABI. Windows x64: cross-compiled with mingw-w64 against Qt 6, the manifest written from those files, every DLL's exports and the window's imports checked |
| `Nebula.exe` | bootstrap: manifest, SHA-256 and size of every module, dependency order, restricted DLL search, error dialog, `--selftest` |
| `Nebula.Security.dll` | SHA-1/256/512, Ed25519, DPAPI vault, path containment |
| `Nebula.Network.dll` | ZIP through vendored `puff`, `zip.entries`/`zip.read`, extraction with a skip list into the launcher's own folders, HTTPS through WinHTTP, resumed downloads with SHA-256, Server List Ping |
| `Nebula.Storage.dll` | `launcher.json`, `servers.json`, the client and installation records, confined file commands, atomic writes, cache clear, the vault through Security |
| `Nebula.Auth.dll` | PKCE, the consumers authority, the token endpoints, the Xbox Live / XSTS / Minecraft chain, entitlement, profile, the loopback |
| `Nebula.Skins.dll` | the Nebula Skins API: link start/poll, `/v1/me`, skins, capes, refresh, logout, `nebula.json` for the mod |
| `Nebula.Minecraft.dll` | Java 8 discovery and install, Maven paths, argument templates, the 1.8.9 Forge install (Mojang's metadata, client jar, every library from two repositories, natives, assets, the Forge installer's own profile), OptiFine install/remove, `client.check`/`client.install`, `profile.remove`, the launch command line |
| `Nebula.Core.dll` | `state`, `refresh`, `settings.*`, `account.*`, `skins.*`, `servers.*`, `profile.*`, `client.*`, `optifine.*`, `shell.open`, `update.check`/`update.apply`, `run.*`, the launch history with the game's own exit code and uptime, and the session renewal a launch needs |
| `Nebula.UI.dll` | **Qt 6 Widgets**: Home, Versions, Servers, Skins, Settings; the graphite palette and blue/cyan accents of `cpp/design`; every control calls a `Nebula.Core` command; a build with no Qt carries the module as a refusal |
| `NebulaUpdater.exe` | SHA-256 of the package, staging that is never the installation, a copy of every replaced file, a restore when a write fails, the retired-file sweep, `--repair`, `--rollback`, `--uninstall`, `--selftest` |

## How the window talks to the launcher

`Nebula.UI` calls only `Nebula.Core` and renders one document (`state`): the
settings, the Java, the client, the integrity, the profile, the OptiFine, the
account and the switcher, the sign-in, the Skins page with its history, the
favourites with their own status, the updates, the last launch, the run bar and
the modules that are not loaded. The window polls `state` every 500 ms — which
Core answers from memory, so a poll costs no disk — and calls `refresh` after an
action that changed the disk. The events are `core:state`, `core:progress`,
`core:error`, `core:exit`, `core:launched` and `core:quit`.

## How the updater is started

`Nebula.Core` `update.apply {url, sha256, size, version}` downloads the package
through `Nebula.Network` (which checks the SHA-256), finds
`NebulaUpdater.exe` in the install folder, and starts it with `--package
<cache>\nebula-launcher-<version>.zip --install <install> --version <version>
--sha256 <sha256> --wait-pid <launcher pid>`. The updater waits for the launcher
to exit, verifies the package again, unpacks it into `<install>\.nebula-staging`,
copies every file it will replace into `<install>\.nebula-backup`, moves each
staged file into place, removes the files the previous version had and this one
does not, and writes `<install>\.nebula-update.json`. On the first failed move it
puts the backup back, and the launcher starts at the version it had.

## What is left

1. **One partial parity row**: the integrity pass over a client package's own
   file list — the installed jar is hashed against the record's digest, and the
   package's `nebula-files.json` is not read. Closing it is a change to
   `Nebula.Minecraft` `client.check`.
2. **The manual checks on Windows 11** in
   [MANUAL-TESTING-WINDOWS.md](MANUAL-TESTING-WINDOWS.md). Everything there
   needs a Microsoft account, a real network and a screen: no automated test of a
   real sign-in, of a real launch or of the window exists, and none is claimed.

## What cost the most, and what to remember

* **Qt for Windows on the runner**: the runner has no root, so `aqtinstall`
  writes Qt into the job's folder (`--archives qtbase` — Core, Gui, Widgets,
  Network). CMake links that tree by naming its headers and import libraries
  instead of asking Qt's CMake package: that package wants a host Qt whenever the
  target is not the host, while the tree itself is complete.
  `NEBULA_WITH_QT=ON` with no tree is a configuration error, never a silent
  fallback.
* **The window is written without `Q_OBJECT`**: no `moc`, `uic` or `.qrc`, so no
  Qt tool runs on the runner; the signals are connected to lambdas and the
  stylesheet is one string.
* **The runtime DLLs next to `Nebula.exe` come from the cross toolchain**, never
  from the Qt package: a mixture of two libstdc++ builds is a launcher that
  starts none of its modules.
* **A module that replaces files must not load them**: `NebulaUpdater.exe` has
  its own ZIP reader (over the shared `puff`), its own digests and its own paths.
* **The Windows include order is not free-form**: `winsock2.h` leads
  `windows.h`, and `windows.h` leads `dpapi.h` and `shellapi.h`.
* **The export check runs under `set -o pipefail`**: a module that exports
  exactly the five symbols makes the "other symbols" pipeline match nothing, so
  its `|| true` belongs to that pipeline.
* **The runner has no root and no sudo**: the cross toolchain is fetched as
  ordinary `.deb` files into the job's folder and unpacked there.
* **A module reaches its own host only from a non-static member**.
* **No module may answer with an invented success**: where a facility is absent
  (DPAPI, WinHTTP, Winsock, `CreateProcessW`, Qt) the command returns
  `NEBULA_E_UNSUPPORTED` with a sentence.
* **Nebula Account stays `not_configured`** until the panel endpoints exist.
