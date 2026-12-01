# C++ rewrite — progress

This file is the running record of the migration from Go/Wails to C++20. It is
updated with every stage, and the next session starts by reading it.

The Go and Wails implementation is **no longer in this repository**: it is kept,
unchanged, in `artem205455/Nebula-Launcher-Legacy`, with its own Go CI, its own
frontend, its own docs and its own history. This repository holds only the C++20
project. That Go launcher is the behavioural reference, and
[GO-CPP-PARITY.md](GO-CPP-PARITY.md) is the row-by-row comparison with it.

## The two repositories

| Repository | What it holds |
| --- | --- |
| `artem205455/Nebula-Launcher` (this one) | the C++20 launcher only: `Nebula.exe`, the modules, `cpp/`, the CMake build, `cpp/design`, the contracts and the C++ CI. `main` is this project. |
| `artem205455/Nebula-Launcher-Legacy` (private) | the Go and Wails launcher, unchanged: `app.go`, `internal/`, `cmd/`, `frontend/dist`, the Go CI and its docs, with its own `main`. Read only. |

`main` here became the C++ project at `de96dc6`, when the cleaned branch was
fast-forwarded into it: PR #31 is therefore **merged**, and a merged pull request
cannot be reopened. Further work continues on `feature/cpp20-modular-rewrite` and
is fast-forwarded into `main` at the end of each stage, so the two never
disagree.

The window's design — the HTML, CSS, JavaScript and logo the Qt module has to
reproduce — moved from `frontend/dist` to `cpp/design` instead of being deleted
with the Wails application.

## State at `46ff29b`

`main` and `feature/cpp20-modular-rewrite` are the same commit. The last checks
known green are the ones of `c2edf5c` (test 48 s, build 1 m 37 s); `46ff29b` is
the Minecraft install, and its own checks are the first thing to read. Every
claim below is about committed code, not about a plan.

| Part | State |
| --- | --- |
| Build | Linux: native GCC with `-Werror` and `ctest`. Windows x64: cross-compiled with mingw-w64, the manifest written from those files, every DLL's exports checked with `objdump` and its size checked |
| `Nebula.exe` | bootstrap: manifest, SHA-256 and size of every module, dependency order, restricted DLL search, error dialog, `--selftest` |
| Module ABI | C ABI, one command entry point per module, JSON in and out through the caller's sink, five exports, no C++ symbol leaving a DLL |
| `Nebula.Security.dll` | SHA-1/256/512, Ed25519, DPAPI vault, path containment |
| `Nebula.Network.dll` | ZIP through vendored `puff` (CRC, limits, traversal), `zip.entries` and `zip.read`, extraction with a skip list into the launcher's own folders, HTTPS through WinHTTP, resumed `.part` downloads with SHA-256, Server List Ping |
| `Nebula.Storage.dll` | `launcher.json`, `servers.json`, the client and installation records, confined file commands, atomic writes, cache clear, the vault through Security |
| `Nebula.Auth.dll` | PKCE, the consumers authority, the token endpoints, the Xbox Live / XSTS / Minecraft chain with its entitlement and profile, the 127.0.0.1 loopback |
| `Nebula.Skins.dll` | the whole Nebula Skins API: link start/poll, `/v1/me`, skins, capes, refresh, logout, `nebula.json` for the mod |
| `Nebula.Minecraft.dll` | Java 8 discovery and install, Maven paths, argument templates, the 1.8.9 Forge profile merge, **the whole install** (below), the launch command line, the installed client jar, the client package install |
| `Nebula.Core.dll` | state, settings, the five-step runner, the plan, progress and errors, `state`/`settings.*`, `java.detect`, `client.check`, `servers.*`, `run.*`; the launch command line is now built from what the preparation answered |
| `Nebula.UI.dll` | **not started**: Qt 6 Widgets, the seven pages of `cpp/design`, every control calling Core |
| `NebulaUpdater.exe` | **not started**: release manifest, SHA-256, download, staging, replace, rollback, repair, retired-file sweep |
| Go/Wails removal | **done**: the Go implementation is kept in `Nebula-Launcher-Legacy` |

`cpp/Resources/manifest.src.json` lists only modules that exist, because a
manifest that names a DLL nobody built is a launcher that refuses to start.
Every new module is added to that file in the same commit as its target.

## What `Nebula.Minecraft.dll` does now

| Command | Arguments | What it does |
| --- | --- | --- |
| `selftest` | — | Maven paths, Java version parsing, argument templates, the profile merge, the library rules, the stage shares, the percentage format |
| `java.find` | `{path}` | starts the runtime, reads `java -version`, refuses anything but Java 8 |
| `java.install` | `{dir}` | Adoptium's current Windows x64 Java 8 JRE, SHA-256, unpacked, then started once to prove it |
| `library.path` | `{name}` | `group:artifact:version[:classifier][@ext]` → `libraries/…` |
| `arguments.expand` | `{template,values}` | the game's own argument list |
| `profile.merge` | `{version,install,id}` | the 1.8.9 Forge profile, tweak class added |
| `client.check` | `{gameDir,version,sha256}` | the installed jar, hashed by `Nebula.Security` |
| `client.install` | `{gameDir,url,sha256,version,size}` | the published client package, unpacked into the game folder, then the record |
| `mc.prepare` | `{gameDir}` | **the whole install**: Mojang's version list → `versions/1.8.9/1.8.9.json` and its client jar, the Forge installer's own version profile → `versions/1.8.9-forge/1.8.9-forge.json`, the merged profile, every library (Mojang's repository first, the Forge one when a file is only there), the natives (with `META-INF/` and the library's `extract.exclude` left out), the asset index and every asset object |
| `mc.cancel` | — | stops a preparation between two files |
| `launch.command` | `{java,gameDir,classpath,…}` | the command line, and the same line with the token redacted for the log |

Rules the install follows, all taken from `internal/mc/prepare.go`:

* the bar has five stages with the Go shares 2/3/40/5/50 and never moves
  backwards; `mc:progress` carries `{stage,percent,detail}`;
* a file that is on disk, the right size and the right SHA-1 is not downloaded
  again; a file that does not match is deleted and fetched again, then refused;
* the library rules are evaluated for `windows`/`x64`, and the last matching
  rule decides;
* a preparation is idempotent: the second press of Play checks what is there.

## What the next stages are, in order

1. **`Nebula.Core` — the rest of the coordinator.** `refresh`, the account
   commands (`account.signin/cancel/signout/refresh/switch`, over the `Nebula.Auth`
   commands that already exist, with the pair in the `Nebula.Security` vault),
   the Skins commands (`skins.connect/cancel/disconnect/refresh/upload/delete`,
   over `Nebula.Skins`), `servers.add/remove/refresh`, `profile.prepare`,
   `profile.remove`, `client.install`, `update.check`, the launch history,
   `shell.open`, and the settings the window edits (`mode`, `windowWidth/Height`,
   `jvmArgs`, `animations`, `skipIntegrity`).
2. **`Nebula.UI.dll` — Qt 6 Widgets.** The seven pages of `cpp/design` (Home,
   Versions, Servers, Skins, Settings, What's new, About), the graphite palette
   with blue and cyan accents, the design's layout and typography, and every
   control calling a `Nebula.Core` command.
3. **`Nebula.Minecraft` OptiFine.** `optifine.install {source}` (the file the
   player saved from the official page: name, version, that it is an OptiFine jar
   and not a patched game, its digest), `optifine.remove`, and the mode that
   decides whether it is in `mods/` before the game starts
   (`internal/optifine`).
4. **`NebulaUpdater.exe`** — the release manifest and its Ed25519 signature,
   SHA-256 of the package, resumed download, staging, atomic replace with a
   backup, rollback when the replacement fails, `--repair`, `--uninstall` that
   removes only Nebula's files and keeps `saves/`, `screenshots/`, `mods/`,
   `resourcepacks/`, and the retired-file sweep (`internal/install/update.go`,
   `internal/selfupdate`).
5. **Manual verification on Windows** (the owner): a real Microsoft sign-in, a
   real launch of 1.8.9 Forge, and the Skins page against the real service.

## Notes for the next session

* **Qt 6 for Windows on the Debian runner.** The runner has no root, so nothing
  is installed system-wide. The plan that keeps one C++ runtime: `pip install
  --user aqtinstall`, then `python3 -m aqt install-qt windows desktop 6.7.3
  win64_mingw -O "$RUNNER_TEMP/qt"`. Qt's `win64_mingw` build is made with GCC
  11.2 while the cross compiler here is Debian's mingw-w64 GCC 14; the C++ ABI is
  the same across the two (Itanium, `_GLIBCXX_USE_CXX11_ABI=1`) and a newer
  libstdc++ runs objects built against an older one — but the runtime DLLs
  shipped next to `Nebula.exe` must be the newest ones, taken from the cross
  toolchain (`libstdc++-6.dll`, `libgcc_s_seh-1.dll`, `libwinpthread-1.dll`),
  never a mixture of two. The UI is written without `Q_OBJECT`, `moc`, `uic` or a
  `.qrc`: one C++ source, `QApplication` plus `QMainWindow`, and the stylesheet
  in a string, so no Qt tool has to run on the runner.
* **An extraction root.** `Nebula.Network` `zip.extract` writes only inside the
  launcher's own folders: `install`, `data`, `cache`, and the game folder it asks
  `Nebula.Storage` for. A destination outside all of them is refused. The `skip`
  array leaves entry prefixes out — a native jar's `META-INF/` is a signature,
  not a native file.
* **Cancellation.** `mc.cancel` sets one atomic flag that `mc.prepare` reads
  between two files; `run.cancel` in Core forwards it. A cancelled preparation
  stops with `NEBULA_E_CANCELLED` and leaves what it already wrote, which the
  next run checks instead of downloading again.
* **The Windows include order is not free-form**: `winsock2.h` must lead
  `windows.h`, and `windows.h` must lead `dpapi.h` and `shellapi.h`.
* **The export check runs under `set -o pipefail`**: a module that exports
  exactly the five symbols makes the "other symbols" pipeline match nothing, so
  its `|| true` belongs to that pipeline.
* **The runner has no root and no sudo**: the cross toolchain is fetched as
  ordinary `.deb` files into the job's folder and unpacked there.
* **A module reaches its own host only from a non-static member**; `host()` in a
  `static` member function does not compile. Every command that emits progress
  is therefore a const or a non-static member.
* **No module may answer with an invented success**: on a platform where a
  facility is absent (DPAPI, WinHTTP, Winsock, `CreateProcessW`) the command
  returns `NEBULA_E_UNSUPPORTED` with a sentence.
* **Nebula Account stays `not_configured`** until the panel endpoints exist. Do
  not invent them; the documents in `docs/` are the only source of truth.
