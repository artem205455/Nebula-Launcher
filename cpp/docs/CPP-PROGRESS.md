# C++ rewrite — progress

This file is the running record of the migration from Go/Wails to C++20. It is
updated with every stage, and the next session starts by reading it.

The Go and Wails implementation is **no longer in this repository**: it is kept,
unchanged, in `artem205455/Nebula-Launcher-Legacy`. This repository holds only
the C++20 project, and that Go launcher is its behavioural reference:
[GO-CPP-PARITY.md](GO-CPP-PARITY.md) is the row-by-row comparison — 61 rows,
61 done, 0 partial.

## The two repositories

| Repository | What it holds |
| --- | --- |
| `artem205455/Nebula-Launcher` (this one) | the C++20 launcher: `Nebula.exe`, `NebulaUpdater.exe`, the modules, `cpp/`, the CMake build, `cpp/design`, the contracts and the C++ CI |
| `artem205455/Nebula-Launcher-Legacy` (private) | the Go and Wails launcher, unchanged, with its own CI, frontend, docs and history. Read only |

`main` became the C++ project at `de96dc6`, when the cleaned branch was
fast-forwarded into it: PR #31 is **merged** and cannot be reopened. Further
work continues on `feature/cpp20-modular-rewrite` and is fast-forwarded into
`main` at the end of each stage.

## Final state at `b499239`

`main` and `feature/cpp20-modular-rewrite` are both at `b499239`. The four
jobs of [run 46645472557](https://github.com/artem205455/Nebula-Launcher/actions/runs/46645472557)
passed:

| Job | Time | What it proved |
| --- | --- | --- |
| `test` | 1 m 4 s | native GCC `-Werror` build and all four CTest suites |
| `build` | 2 m 38 s | Windows x64 build with Qt 6.7.3, icon resources, manifest, imports, package |
| `actionlint` | 11 s | the workflows parse |
| `gitleaks` | 16 s | no key, token or password in any commit |

The artefact is [nebula-cpp-windows (zip, 22 744 760 bytes)](https://github.com/artem205455/Nebula-Launcher/actions/runs/46645472557/artifacts/15487927735),
23 files: both EXEs, the eight modules, Qt6Core/Gui/Widgets/Network,
`platforms/qwindows.dll`, three TLS backends, the three mingw runtime DLLs,
`manifest.json` and `SHA256SUMS`. `SHA256SUMS` names exactly the 22 shipped
files besides itself, and the build verifies that before upload.

The icon is the installer's own 1024×1024 `logo.png`, resampled into seven
ICO frames (16–256 px) by `nebula-icon` with the vendored puff inflate. Both
EXEs compile it as a real `RT_GROUP_ICON`/`RT_ICON` resource;
`nebula-ico-check` reads each PE's resource directory and compares every
frame with the ICO's bytes, so a default Windows icon or a stub cannot pass.
The window uses the same icon from its own EXE resource, and its sidebar
shows it too. A rebuild regenerates the ICO before either EXE is linked,
so the resource cannot silently disappear.

### What was fixed in the functional audit

* `act()` was applying partial command answers (from `run.start`, `run.cancel`,
  `update.check`) as the whole window state, wiping the account and pages.
  The window now always takes authoritative state from `state` and treats a
  command's answer only as a message.
* `normalized_settings` silently dropped `mode`, `skipIntegrity`,
  `accountUUID` and the release URLs/keys. Those are now kept, with a
  selftest vector for the round trip.
* The account switcher was empty after a restart: the remembered names and
  `active` flag are now loaded from `launcher.json`, saved on sign-in/out and
  only rebuilt when they actually change.
* "Install client" claimed nothing was configured before a signed release
  had been checked. It now checks the release first and shows Core's own
  sentence when no trusted package exists.
* A `Stop` button was drawn over the game process that the launcher cannot
  stop. It is now an honest `Play` state plus `Cancel` during preparation.
* The language selector no longer offers Russian strings this build does not
  contain; the setting itself is still saved.
* QSS is one token set for all five pages with hover, pressed, checked and
  disabled states, and a 160 ms fade on page change when animations are on.

No sign-in, game, OptiFine, skins or updater result is claimed by CI: those
remain the owner's Windows 11 checks in
[MANUAL-TESTING-WINDOWS.md](MANUAL-TESTING-WINDOWS.md). The shared layer is the
one exception: `ctest` checks RFC 8032's published vectors, the manifest
fixture and every `--selftest` vector of the modules, and it needs no Windows
machine.

## Earlier history

Work began on top of `08e5854` (green CI and artefact):
the installer's original `logo.png` is now compiled into a seven-frame ICO and
embedded as an `RT_GROUP_ICON`/`RT_ICON` resource in both `Nebula.exe` and
`NebulaUpdater.exe`; the PE resource frames are checked byte for byte in CI.
`cpp/design/logo.png` is the installer's mark (same 1024x1024 PNG), and the
window reads the EXE's own icon resource so Explorer, Properties, taskbar and
title bar agree.

The UI stylesheet is one token set for all five pages (graphite, blue, cyan),
with hover/pressed/checked/disabled states and a short page fade. The functional
audit found and fixed: `act()` applying a partial answer as the whole window
state (Play/Cancel wiped the window); `normalized_settings` silently dropping
`mode`, `skipIntegrity`, `accountUUID` and the release keys; the account switcher
being empty after a restart; a false "install client" claim when no signed
release had been checked; a Stop button that could not stop the game; and a
language selector offering Russian strings that do not exist. All remain
honest: no sign-in, game, OptiFine, skins or update result is claimed by CI.

Every part is implemented, the parity table has no partial row left, and the
Windows job builds the whole tree — `Nebula.UI` against Qt 6 included — and
publishes `nebula-cpp-windows`. `main` and `feature/cpp20-modular-rewrite` carry
the same commits: the feature branch is fast-forwarded from `main` after every
stage.

The four jobs of the run for `f42e59a`
([run 46631777338](https://github.com/artem205455/Nebula-Launcher/actions/runs/46631777338)):

| Job | What it did | Time |
| --- | --- | --- |
| `test` | native GCC build with `-Werror`, then `ctest`: the shared vectors, the manifest fixture, `nebula-updater --selftest` and `Nebula.exe --selftest` (every module through the C ABI) | 57 s |
| `build` | cross-compiled the whole tree for Windows x64 against Qt 6.7.3 `mingw_64`, wrote `manifest.json` from those files, checked every DLL's exports and the window's imports, assembled the package and uploaded it | 2 m 2 s |
| `actionlint` | the workflows themselves | 10 s |
| `gitleaks` | no commit carries a key, a token or a password | 17 s |

The artefact is `nebula-cpp-windows` of that run
([zip, 22 626 437 bytes](https://github.com/artem205455/Nebula-Launcher/actions/runs/46631777338/artifacts/15480200461)),
23 files:

```
Nebula.exe                    NebulaUpdater.exe
Nebula.Security.dll           Nebula.Network.dll
Nebula.Storage.dll            Nebula.Auth.dll
Nebula.Skins.dll              Nebula.Minecraft.dll
Nebula.Core.dll               Nebula.UI.dll
Qt6Core.dll                   Qt6Gui.dll
Qt6Widgets.dll                Qt6Network.dll
libstdc++-6.dll               libgcc_s_seh-1.dll
libwinpthread-1.dll           platforms/qwindows.dll
tls/qopensslbackend.dll       tls/qschannelbackend.dll
tls/qcertonlybackend.dll      manifest.json
SHA256SUMS
```

The same run's log, where each of those was checked:

* `libstdc++-6.dll` and `libgcc_s_seh-1.dll` came from
  `…/mingw/usr/lib/gcc/x86_64-w64-mingw32/14-posix/`, `libwinpthread-1.dll`
  from `…/mingw/usr/x86_64-w64-mingw32/lib/` — Debian's own mingw packages,
  the same GCC that compiled the modules;
* the import closure of the package came out complete: no file the Qt tree
  carries is missing from it, which is what the last loop of the packaging step
  asserts instead of warning;
* `Nebula.UI.dll` imports `Qt6Widgets`, `Qt6Gui`, `Qt6Core` and `Qt6Network`,
  and `NebulaUpdater.exe` is 552 741 bytes;
* every module exported the five C ABI symbols and nothing else;
* `SHA256SUMS` carries a digest for each of the 23 files, and the artefact
  holds exactly them.

| Attempt | What happened |
| --- | --- |
| `0d69aea` | `build` failed at **Ensure Qt 6 for Windows**: the runner's `python3` is a conda interpreter with no pip (`No module named pip`) |
| `7d5bca9` | the step finds a Python with pip, ensurepip or get-pip; **aqtinstall names the tree `6.7.3/mingw_64` for `win64_mingw`**, so the old hard-coded `win64_mingw` path could never match |
| `57fbba7` | the tree root is found by `lib/cmake/Qt6Widgets/Qt6WidgetsConfig.cmake`, with a fallback to `include/QtWidgets/QApplication`; the Qt headers are included as `SYSTEM`, so a warning inside Qt is not this project's failure |
| `7706d1d` | `Nebula.UI` was compiled against Qt for the first time and had never been compiled at all on Linux, where the job builds the no-Qt stub: an incomplete `QStatusBar`, a `hero_mode_` member that was never declared, one leftover `mode_label_value_` and an unused `update` node |
| `a9d7ea5` | the window compiles and links; `libstdc++-6.dll` is missing from the cross toolchain |
| `0332e3d` | everything compiles, links, passes the export check and the manifest is written from those files; the step that ships the Qt runtime copies the closure of the imports rather than four Qt DLLs, and stops at `libstdc++-6.dll` |
| `f42e59a` | `libstdc++-6.dll` and `libgcc_s_seh-1.dll` are a Debian package of their own (`gcc-mingw-w64-x86-64-posix-runtime`), and `apt-get download` resolves no dependency, so the unpacked toolchain had a compiler and no Windows runtime: the step downloads that package and looks for each runtime DLL where Debian puts it |

What the Windows job checks, and why:

* every DLL exports the five C ABI symbols and nothing else — a module that
  exports a C++ symbol ties the launcher to one compiler;
* `Nebula.UI.dll` imports `Qt6Widgets`, `Qt6Gui`, `Qt6Core` and `Qt6Network`,
  so the window is a real DLL against the real Qt and not a stub;
* the package carries every file those DLLs import, transitively: `Qt6Core`
  imports zlib, pcre2 and ICU, `Qt6Network` imports OpenSSL, and a package
  without them starts on the runner and nowhere else;
* the four runtime DLLs come from Debian's mingw packages, and the three C++
  ones from the same GCC that compiled the modules;
* `SHA256SUMS` names every file in the package, and the artefact
  `nebula-cpp-windows` is the folder those checks passed on.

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

## The window and Java 8, at `dd35122`

The window is no longer a form with a style sheet over it. The rail paints its
own navigation — one geometric glyph per page, a cyan bar and a rounded
highlight on the current one, a focus ring — so it reads at 84 px and at
244 px, and the window can change width without re-laying it out by hand. Every
page is one header and the same card system, and the grids reflow from four
columns to two to one: the old Home grid was built once and never rearranged,
which is why four cards were squeezed until their text was clipped.

| Page | What it does |
| --- | --- |
| Home | the account; the installation (Forge or Forge + OptiFine); one Play button that says what it will do; the run bar with a Cancel that exists only while a preparation can be cancelled; the client, integrity, Java and game-folder tiles; the last launch; the "the run stopped" banner |
| Versions | the 1.8.9-forge profile with `prepare`, `client.install`, `refresh` and `remove`; OptiFine install from the player's own file, remove, the official page; what is on disk |
| Servers | add, remove and one Server List Ping for every favourite, with each server's own players, version and latency |
| Skins | link start and poll, cancel, disconnect, refresh, a PNG chosen from disk, upload classic or slim, delete, the texture history |
| Settings | the game folder, Java 8 (install, choose, find again), the client check, memory, the game window, the JVM arguments (refused when they carry a class path), animations, the launcher's own update, the logs, the installation record, start anyway, and the versions |

Java 8 was the one facility that existed and was never used. `Nebula.Minecraft`
`java.install` downloads Adoptium's Windows x64 JRE, checks the SHA-256 Adoptium
publishes and starts it once to prove it is Java 8; nothing ever called it, so
a machine that never had a runtime stopped at the run's java step with "no Java
8 runtime is configured", which the window showed on every page. Core now owns
one install path — used by a new `java.install` command and by the run's java
step — the runtime lands in the launcher's own **data** folder, which is
`%LOCALAPPDATA%\Nebula\runtime` on Windows, and never in the install folder the
installer owns and later removes. Each install is its own versioned folder,
`runtime\jdk8u412-b08-jre`, named after the Adoptium archive, so an update never
overwrites the runtime a running game is using; once the new one is in use Core
removes the older managed folders that hold a `bin\java.exe` and leaves a locked
one behind with a warning. The path it answers with is saved as `javaPath`, so a
restart and the next launch find it. `java.find` searches every versioned folder
under `runtime`, newest name first, so a recorded `javaPath` that no longer exists
is not the end of discovery; it looks one level down inside a runtime folder too,
because the Adoptium archive unpacks into a folder of its own.

The four jobs of the run for `dd35122`
([run 46658671118](https://github.com/artem205455/Nebula-Launcher/actions/runs/46658671118)):
`test` 1 m 9 s, `build` 2 m 26 s, `actionlint` 11 s, `gitleaks` 17 s. The
artefact `nebula-cpp-windows` of that run is 22 766 143 bytes in 22 files, and
`SHA256SUMS` names exactly those.

## The contract with the installer's release tool

The three repositories meet at two documents, and both were checked against the
code that produces them rather than against their descriptions.

**The release manifest.** `Nebula-Installer`'s `nebula-release` signs one
canonical document — fixed field order, the component and `package.sha256`
normalised, an empty optional field left out — and writes the signature and the
public key in base64. The launcher verified the manifest *as it arrived*,
including `key_id` and in the document's own order, and handed a base64
signature to `Nebula.Security`, which decodes hex. A genuine release could
never verify, so the client update and the launcher's own update were dead
ends. `Nebula.Core` now builds the installer's canonical bytes, converts a key
or a signature written in base64 to hex before the module sees it, reads
`released_at` as well as `releasedAt`, and defaults the two release addresses
to the gateway the Skins API is published on. The launcher's own key — the
public half of `launcher-release-1` from the installer's keyring — ships as
`launcherKey`, because a public key is not a secret; the client's key belongs
to its release and stays a setting. `Nebula.Core --selftest` proves both with
two vectors: the exact bytes the installer's tool signs for one sample
manifest, and a base64 key converted to the bytes it carries.

**The client record.** `Nebula-Client`'s `integrity/InstallRecord` reads
`jarSha256` — the digest of the installed jar, which is what it hashes its own
file against — and treats `sha256` as the package's digest. The launcher wrote
the jar's digest into `sha256` and no `jarSha256` at all, so the client
reported an installation that had a record and no checksum manifest as having
no recorded digest either. `Nebula.Minecraft` now writes `product`, `channel`,
both digests and the jar's size, and `Nebula.Core` checks the jar against
`jarSha256`, falling back to `sha256` for a record an earlier build wrote.

What is still open in this contract:

1. `client.install` unpacks the package into the game folder without listing
   the archive's entries first. The package digest is checked, so the files are
   the publisher's, but a package that carried a path outside
   `mods/NebulaClient-*.jar` and `nebula-files.json` would write it; the
   client's own preflight requires exactly those two, and the launcher does not
   yet.
2. The release check is posted to Core's own worker now, so the window keeps
   drawing while the manifest is fetched; what the check answered arrives in the
   state the window polls. The manifest is still verified on that worker and not
   in a separate process, so a manifest that took minutes would keep the run bar
   busy for that time.
3. The installer's `docs/RELEASE.md` still publishes the release addresses as
   `http://151.115.98.31:39080` and `…:39081`, while this launcher defaults
   to the gateway host (`https://installer.nebula.xyz.ci:39079`). One of the two
   is the address the product answers on, and only the owner can say which; the
   launcher keeps the gateway because that is the host the Skins API already
   answers on.

## What is left

1. **The manual checks on Windows 11** in
   [MANUAL-TESTING-WINDOWS.md](MANUAL-TESTING-WINDOWS.md). Everything there
   needs a Microsoft account, a real network and a screen: no automated test of a
   real sign-in, of a real launch, of the window or of a Java 8 download exists,
   and none is claimed. That now includes the layout at every window size, the
   rail, the fade, the Java 8 tile's Install and Choose buttons, and a Play on a
   machine with no Java at all. The artefact `nebula-cpp-windows` of the run for
   `dd35122` is what those checks start from.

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
* **The runtime DLLs next to `Nebula.exe` are Debian's mingw ones**, from the
  same GCC that compiled the modules, and they arrive in a package of their own:
  `gcc-mingw-w64-x86-64-posix-runtime` carries `libstdc++-6.dll` and
  `libgcc_s_seh-1.dll`, `mingw-w64-x86-64-dev` carries `libwinpthread-1.dll`,
  and `apt-get download` fetches neither unless it is named. The version segment
  of their path is the GCC major, so the step asks the compiler where they are
  instead of writing a path down.
* **A Qt package is four DLLs and their dependencies**: `Qt6Core` imports zlib,
  pcre2 and ICU and `Qt6Network` imports OpenSSL, and the platform and TLS
  plugins are separate folders. The build job copies the closure of every import
  and then checks it is complete, because a package that carries only the four
  Qt DLLs is one that starts on the runner and nowhere else.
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


## The client a run installs

The first real Windows launch stopped at 20% with "the client's version and
digest are not known", on a machine where the client tile said **Not installed**
while the published `client-manifest.json` answered normally. Three defects met
in that one step.

* **The step only checked.** `run_step("client")` took the version and the digest
  from the installed record and stopped when they were empty — which is exactly
  the state a machine with no client is in. It had nothing to check and nothing
  to install. The Go launcher's second step was "install or update the Nebula
  client mod" (`internal/play/play.go`), and the window's own tile sends
  `client.install`; the run now does the same: it verifies the release when the
  session has not read it, installs the package, re-reads the record and checks
  what it installed. The step downloads, so its share of the bar moves with the
  bytes actually transferred (`net:progress` → `apply_progress`).
* **The digest was the package's.** A client record holds two: `sha256` of the
  zip the manifest signs and `jarSha256` of the file on disk. The step compared
  the jar against the zip's digest, so a machine that *did* have the client
  installed would have refused it as "does not match its digest" — the next
  failure waiting behind the first. `installed_client_of` reads `jarSha256` and
  falls back to `sha256` only for a record an older build wrote, which is what
  `discover_client` does too.
* **The sentence was about the wrong thing.** "Version and digest are not known"
  described the launcher's bookkeeping, not the player's machine, and **Start
  anyway** cannot help with an installation that does not exist: the override
  still covers only a file that does not match.

The selftest pins the record side of it: `client-record` (the jar's digest wins
over the package's), `client-record-legacy` (a one-digest record is read as the
jar's) and `client-record-missing` (a machine with no record has no client,
which is the state a first Play starts from).


## The key a client release is verified with

The run reached the release check and stopped with "the release manifest's
signature does not verify". The cause was the constant, not the document: an
earlier fix in this branch had "corrected" `kClientReleaseKey` from the launcher's
public key to `vsrlW7…`, on the reading that `docs/RELEASE.md` generates two key
pairs and `.gitleaks.toml` lists both. The Client repository's own `CLIENT_PUBKEY`
variable holds `QRLwl4…` — the same 32 bytes as the launcher's key — and that is
what its release workflow verifies every published manifest with before upload
(`Nebula-Client/.github/workflows/release.yml`, "Verify what we produced"). The
product signs both components with one pair; `key_id` is a label and `component`
is the field inside the signed bytes that tells the documents apart. The constant
is back to the published value, and the comment now says why the two constants are
equal instead of claiming they must differ.

Two things keep it from happening again:

* **`release-live` / `release-live-tampered`** in the Core selftest pin the
  manifest the server answers today — its bytes, its signature and the embedded
  key — and require that one changed character in `notes` fails. The vector runs
  in the `test` job, so a wrong key or a changed canonical form fails the build.
* **A diagnostic on the failure path**: `release_diagnostic` writes one line to
  the log (and to the state as `update.<component>.diagnostic`) with the schema,
  component and version the document names, the length and SHA-256 of the
  canonical bytes this launcher built, the signature's length and the public key
  in use. Every field is public, and the four together say whether the key is
  wrong, the document is not the one expected, or the canonicalisation drifted —
  without a debugger and without printing anything secret.


## The release document the state never held

With the key fixed, the run stopped one step later with "the Nebula Client
release names no package to install", while the manifest answered and its
signature verified. The manifest was never the problem: the **container** was.

`update_` is a `JsonValue`, and a default one is `Kind::Null`. `set_field` only
fills `.object`; it never sets the kind. So every check wrote its answer into a
value that stayed `null`: `JsonValue::get` returns nullptr unless the value
`is_object()` (`text.cpp`), and `json_write` prints `null`. The release check had
therefore never been readable — not by `Nebula.Core` itself, and not by the
window, which is why no release notes or versions ever appeared. The new client
step is simply the first code that read it and said so.

`put_update` makes the document an object before the first write, and `set_field`
is no longer called on a bare member; `release_package_of` is the one place that
reads a version and a package out of it, and `client_release` uses it. The
selftest says the same three things: `release-state` (a store that starts as a
default value is readable after the write), `release-format` (the published
manifest's own `package` yields `1.0.0`, `163919`,
`74935c1e…b9891`, `https://installer.nebula.xyz.ci:39079/client/stable/nebula-client-1.0.0.zip`)
and `release-no-package` (an answer without one is refused rather than guessed).


## OptiFine, from its own site

OptiFine used to be a manual step: a Forge + OptiFine launch refused with "open the
official page, download the file and choose it on the Versions page". The site does
serve the file to a program, through two pages of its own, and the launcher now
walks them.

* **What exists** is decided by `optifine.net/downloads` and nothing else.
  `optifine_builds` reads every row — the `adloadx?f=<file>` link and the Forge
  build the row names — and the name parser rejects `preview_` files, so a preview
  is never offered as the version to install. `optifine_choose` takes the newest
  release for 1.8.9 whose Forge is not *newer* than the installed one: the last
  1.8.9 release names #1902 and Forge went on to #2318, which is the pair this
  launcher installs. A release naming a newer Forge than this installation has is
  skipped rather than guessed at.
* **The file** comes from `adloadx?f=<file>`, whose only link is
  `downloadx?f=<file>&x=<token>` on the same host; `optifine_download_link` reads
  it and `Nebula.Network` downloads it with the progress and the cancel a run
  already has.
* **The check** is what the site allows. It publishes no checksum, so the bytes
  have to prove themselves: the exact name the page gave, a non-empty file, and
  `looks_like_optifine` (OptiFine's own classes, none of Minecraft's). The SHA-256
  computed from those bytes is written to `.nebula/optifine.json`, so every later
  launch verifies the installation exactly.
* **The install** is the manual path: `optifine.install` checks the name, the
  Minecraft version and the jar again, copies it into `mods/` and writes the
  record; `optifine.ensure` then re-reads the record and refuses if the file does
  not verify.
* **A verified installation is not fetched again**: `optifine.ensure` answers from
  the record without a single request, so a Forge + OptiFine launch works offline
  and the file is downloaded once.
* **A refusal names the reason** — a page that cannot be read, no build for 1.8.9,
  every build naming a newer Forge, an ad page without a link, a download that is
  not an OptiFine jar — and the manual **Choose the file** path is unchanged.

Selftest: `optifine-builds`, `optifine-select`, `optifine-order`,
`optifine-forge`, `optifine-vanilla`, `optifine-missing`, `optifine-link`,
`optifine-no-link`, `optifine-installed`, `optifine-record-mismatch` and
`optifine-other-game`.


## The client is a jar, and the digest length a file really has

Nebula Client is a mod, so it is published as the mod jar the game loads, not as a
tree packed around it. The signed manifest says which shape it is with
`package.format`, and the launcher installs by that statement:

* **`jar`** — `client_install_jar` compares the installed file's SHA-256 and size
  with the manifest first (`installed_jar_matches`), downloads only when they
  differ, then checks the download's *shape* before a byte is copied
  (`client_jar_shape`): `com/nebula/client/Nebula.class`, `mcmod.info` that names
  Nebula, no `net/minecraft/` classes — and no `nebula-files.json` and no `mods/`
  entry, because that is the older package and not a jar. The jar is installed as
  `.nebula/client/1.8.9.jar`, hashed again after the copy, and the record and the
  checksum manifest an integrity pass reads are written from the file that is on
  disk. The same install removes `mods/NebulaClient-*.jar` (the older package's
  layout) and any other `.nebula/client/*.jar` (the first jar layout).
* **`zip`** — `client_install_package` keeps the path an older release published:
  the package's own entries are checked as a list, it is unpacked, and its
  `nebula-files.json` is kept beside the record. A machine that has not updated yet
  installs exactly as before.

A format the build does not know is refused, and neither shape is ever taken for
the other: a jar that carries a package inside it is refused with that sentence.

The two "Nebula.Security answered without a digest" lines had one cause, and it was
not the client format: `digest_file` checked every answer against the SHA-256
length, so a SHA-1 — which is what Mojang's metadata and the client jar of 1.8.9 are
hashed with — was reported as no digest at all. `digest_is_valid_for` uses the
length of the algorithm that was asked for (20 bytes for SHA-1, 32 for SHA-256, 64
for SHA-512), and `digest-length` in the selftest pins it in both directions.


## The client on the class path, and the vanilla jar under its own name

`mods/` was the wrong place for the client, and `clientJar` was the wrong name
for two different files. Both are fixed:

* `mc.prepare` names the game's own jar `gameJar`
  (`versions/1.8.9/1.8.9.jar`, also the last entry of the class path it
  assembles). The launch step used to copy a `clientJar` field, so a launch
  handed Forge the vanilla jar as the client and attached no mod at all.
* `Nebula.Core` now reads the client's own record and sets `clientJar` to
  `<gamedir>/.nebula/client/1.8.9.jar` (`attach_client_jar`), which
  `launch.command` appends to the class path after the profile's own entries. A
  record whose `jar` is in `mods/` adds nothing: Forge discovers that file by
  itself, and one mod on two entries is a game that stops on the duplicate.
* `launch.command` refuses a client jar that is absent, empty, inside `mods/` or
  already listed in the profile's class path.
* The window's **Install client** sends the signed `format`, so a jar release is
  installed as a jar rather than through the package path.

Selftest: `client-relative`, `launch-clientjar` and `client-relative-mods`
(`Nebula.Core`), `client-reinstall`, `client-stale-folder`, `launch-client-jar`
and `launch-client-jar-refusal` (`Nebula.Minecraft`).

What none of that proves: that a real game starts with it. The mechanism is
FML 1.8.9's own, read in its source at the `1.8.9` branch of
`MinecraftForge/MinecraftForge`:

* `Loader.identifyMods()` calls `ModDiscoverer.findClasspathMods(modClassLoader)`
  ("Attempting to load mods contained in the minecraft jar file and associated
  classes") and then `findModDirMods(mods/)`, so `mods/` is one place it looks
  and the class path is the other.
* `findClasspathMods` takes `modClassLoader.getParentSources()` — every class
  path entry — and adds each jar it does not know as a library or a coremod as a
  mod candidate; `identifyMods` then explores each candidate for `@Mod`. A jar
  on `-cp` is therefore discovered exactly like a jar in `mods/`.
* `Loader.identifyDuplicates` throws `DuplicateModsFoundException` when one mod
  id comes from two files, which is why the client is attached only from its own
  folder and never also from `mods/`.

That is a reading of the loader, not a run of it. `MANUAL-TESTING-WINDOWS.md` §6
is the run: a Windows machine, a real 1.8.9 Forge client, the main menu,
`RSHIFT` for the ClickGUI, and a `mods/` folder that holds none of the client.
No run of it is claimed here.


## The published jar, from the manifest to the class path

The release server now publishes `1.8.9.jar` beside the ZIP and the signed
manifest, and the launcher's whole path was traced and pinned:

* `Nebula.Core` `client_release` is the only place the release is read: the
  document is fetched from `settings.url.clientReleaseUrl` (default
  `https://installer.nebula.xyz.ci:39079/client/stable/client-manifest.json`),
  its Ed25519 signature is verified by `Nebula.Security` with
  `kClientReleaseKey`, and its own `package` object is kept in the state.
* `release_package_of` reads the version, the address, the digest, the size and
  the format out of that object, so the address a run downloads from is the
  signed one and never a hard-coded link.
* `client_install_request` builds the `client.install` request from exactly those
  five values — a bug that dropped `format` here was what installed a jar
  release through the package path.
* `Nebula.Minecraft` `client_shape_of` decides the installer: `jar` is the mod
  itself, `zip` is the older package, an empty format is a package, and any other
  value is refused.
* `client_install_jar` downloads through `client_download_request` — the address,
  the destination in the cache, the SHA-256 and the size of the manifest — then
  `Nebula.Network` `download` checks the size and the digest of the bytes it
  received, removes a file that does not match, and puts the file in place.
* the jar is copied to `.nebula/client/1.8.9.jar`, hashed again from disk, and
  the record is written from that file; `client.check` hashes the same file, and
  `launch.command` appends it to the class path.
* a reinstall of the same release compares the installed file's size and SHA-256
  with the manifest first, so nothing is downloaded when it already matches.

Selftest, all in the `test` job: `release-format-jar` (the published manifest's
`package` gives `1.0.0`, `180489`, `b7b72fae…b4e0`, `1.8.9.jar` and `jar`),
`client-install-jar` (the request `client.install` is sent carries those same
five values), `client-install-zip` (the older package keeps `zip`, `163919` and
its own digest), `client-format-jar`, `client-format-zip`,
`client-format-refused` and `client-jar-download` (the downloader is given the
published address, size and digest, and the destination is
`.nebula/client/1.8.9.jar`, not a path in `mods/`).

What none of that proves: the transfer itself. `Nebula.Network` `download` uses
WinHTTP and is compiled out on Linux, so no CI run fetches a byte; the release
job downloaded the published asset and measured `180489` bytes and
`b7b72fae…b4e0`, and the file on a player's disk is the one that job verified.
