# C++ rewrite — progress

This file is the running record of the migration from Go/Wails to C++20. It is
updated with every stage, and the next session starts by reading it.

The Go and Wails implementation is **no longer in this repository**: it is kept,
unchanged, in `artem205455/Nebula-Launcher-Legacy`, with its own Go CI, its own
frontend, its own docs and its own history. This repository holds only the C++20
project.

## The two repositories

| Repository | What it holds |
| --- | --- |
| `artem205455/Nebula-Launcher` (this one) | the C++20 launcher only: `Nebula.exe`, the modules, `cpp/`, the CMake build, `cpp/design`, the contracts and the C++ CI. `main` is this project. |
| `artem205455/Nebula-Launcher-Legacy` (private) | the Go and Wails launcher, unchanged: `app.go`, `internal/`, `cmd/`, `frontend/dist`, the Go CI and its docs, with its own `main`. |

`main` here became the C++ project at `de96dc6`, when the cleaned branch was
fast-forwarded into it: PR #31 is therefore **merged**, and a merged pull request
cannot be reopened. Further work continues on `feature/cpp20-modular-rewrite` and
is fast-forwarded into `main` at the end of each stage, so the two never
disagree. Nothing that was implemented is lost: all 27 commits of the rewrite are
in `main`, and the Go implementation is complete in the legacy repository.

The window's design — the HTML, CSS, JavaScript and logo the Qt module has to
reproduce — moved from `frontend/dist` to `cpp/design` instead of being deleted
with the Wails application.

## State at this commit

**Both jobs of the `cpp` workflow are green at `aa7f8ec`**, and each change
below was verified by them rather than assumed:

* Windows x64: the tree cross-compiled to `Nebula.exe` and the five module
  DLLs (`Security`, `Network`, `Storage`, `Minecraft`, `Auth`), the manifest
  written from those files, and `objdump` proved every DLL exports exactly the
  five C ABI symbols.
* Linux: the native build with warnings as errors and `ctest` — the shared
  vectors (FIPS 180-4, RFC 3174, IEEE CRC-32, RFC 8032 TEST 1), the manifest
  fixture, and `Nebula.exe --selftest` running every module's own vectors,
  including `Nebula.Auth`'s RFC 7636 vector.

What that cost, and what to remember:

* The Windows include order is not free-form: `shellapi.h` needs
  `DECLARE_HANDLE` and `EXTERN_C` from `windows.h`, `winsock2.h` must lead
  `windows.h`, and `windows.h` must lead `dpapi.h`.
* The export check runs under `set -o pipefail`: a module that exports exactly
  the five symbols makes the "other symbols" pipeline match nothing, so its
  `|| true` belongs to that pipeline.
* The runner has no root and no sudo: the cross toolchain is fetched as
  ordinary `.deb` files into the job's folder and unpacked there.
* SHA-512 wrote its 128-bit length into bytes 0..7 instead of 8..15; the
  Maven check refused a coordinate without a classifier; `ref` on a
  `std::string` found `std::ref` through ADL; a module object is an opaque
  `void*` across the ABI; `host()` cannot be called from a static member.

Built and verified so far: the bootstrap and engine, the C ABI, and the
modules `Nebula.Security`, `Nebula.Network` (now with `http.request`, a
method, headers and a body), `Nebula.Storage`, `Nebula.Minecraft` and
`Nebula.Auth` (PKCE, the consumers authority, the token endpoints, the whole
Xbox Live / XSTS / Minecraft chain, the entitlement and the profile, and the
127.0.0.1 loopback the browser answers on).

Next, in order: `Nebula.Core` (state, settings, the five-step runner, the
release manifest, the install record), `Nebula.Skins` (the API in
`docs/CONTRACT-SKINS.md`: link start/poll, `/v1/me`, skins, capes, refresh,
logout), `Nebula.UI` (Qt 6 Widgets), the Minecraft downloads and the 1.8.9
Forge/OptiFine preparation, and `NebulaUpdater.exe`.

| Part | State |
| --- | --- |
| Build | Linux: built and tested in CI. Windows x64: built in CI, exports and manifest checked |
| `Nebula.exe` | bootstrap: manifest, digests, module loading, error dialog, `--selftest` |
| Module ABI | done: C ABI, command entry point, version/core/dependency checks |
| `Nebula.Security.dll` | **implemented**: SHA-1/256/512, Ed25519, DPAPI vault, path checks |
| `Nebula.Network.dll` | **implemented**: ZIP via `puff` (+CRC, limits, path checks), HTTPS via WinHTTP, resumed `.part` downloads with SHA-256, Server List Ping; `selftest` writes and reads a real ZIP |
| `Nebula.Storage.dll` | **implemented**: `launcher.json`, `servers.json`, both records, confined file commands, atomic `.tmp`+rename, cache clear, vault through Security |
| `Nebula.Minecraft.dll` | **implemented**: Java 8 discovery, Maven paths, argument templates, the 1.8.9 Forge profile merge, the launch command line, the installed client jar; the download/prepare steps are listed under "Next stages" |
| `Nebula.Auth.dll` | not started |
| `Nebula.Core.dll` | not started |
| `Nebula.Skins.dll` | not started |
| `Nebula.UI.dll` | not started (Qt 6 Widgets; the design is in `cpp/design`) |
| `NebulaUpdater.exe` | not started (`Nebula-Installer`) |
| Go/Wails removal | **done**: the Go implementation is kept in `Nebula-Launcher-Legacy` |

`cpp/Resources/manifest.src.json` lists only modules that exist, because a
manifest that names a DLL nobody built is a launcher that refuses to start.
Every new module is added to that file in the same commit as its target.

## What this commit fixes

The previous CI run failed on the build. The causes were real, and each is
fixed at the source rather than by relaxing a warning:

1. **`puff.c` had no `puff.h`.** The header is part of the same zlib
   distribution and is now vendored beside it (`third_party/puff.h`).
2. **`unsigned __int128` under `-Wpedantic -Werror`.** The type is a compiler
   extension, so it is introduced with `__extension__` where it is declared.
   `-Wpedantic` stays on for the rest of the file, and a second accidental
   extension still fails the build.
3. **`-Wfree-nonheap-object` in SHA-512.** The one-shot hash built its padded
   message in a `std::vector`; GCC 14 could not prove that buffer was heap
   allocated and warned at its destruction. `Sha512` is now a streaming class
   with one 128-byte block buffer and no allocation at all, which is also what
   a 200 MB package needs.
4. **`Bootstrap/main.cpp` used `widen_utf8()` before declaring it, and it
   returned `std::string` while `MessageBoxW`/`ShellExecuteW` want wide text.**
   There is now exactly one conversion, `to_wide()` (UTF-8 -> UTF-16) and one
   `to_utf8()`, both declared before use and used only at the API boundary.
   The ANSI code page is no longer used for any path: `executable_dir()`,
   `default_data_dir()`, the log file and the module loader all keep UTF-8 and
   convert through `std::filesystem` (`fs_path()`), so a folder named `Игры`
   opens correctly.

Ed25519 was also corrected while it was being reviewed: the field decoder and
encoder were not the standard 51-bit unpack/pack, which is what the new
RFC 8032 vector test now covers.

## What `Nebula.Security.dll` does

Real commands, JSON in and JSON out through the ABI:

| Command | Arguments | Answer |
| --- | --- | --- |
| `selftest` | — | the published digest vectors, the path rules, DPAPI |
| `digest` | `{algorithm, path}` | `{hex, bytes}` of a file |
| `digestBytes` | `{algorithm, hex}` | `{hex, bytes}` of bytes |
| `verify` | `{signature, publicKey, message}` | `{valid, configured}` |
| `path.inside` | `{root, path}` | `{inside}` |
| `vault.save` | `{name, data}` | `{path, bytes}` — DPAPI, atomic replace |
| `vault.load` | `{name}` | `{data}` (base64) |
| `vault.remove` | `{name}` | `{removed}` |

On a non-Windows build the vault answers `NEBULA_E_UNSUPPORTED` with a
sentence; it never pretends to have protected anything.

## How it is checked

`ctest` runs three tests on the Debian 13 x64 runner:

* `nebula-tests` — version ordering, JSON, every path-escape refusal, FIPS
  180-4 SHA-256/SHA-512, RFC 3174 SHA-1, IEEE CRC-32, streamed vs one-shot
  digests, and RFC 8032 TEST 1 for Ed25519 (plus three refusals);
* `nebula-manifest` — writes `manifest.json` from the built files with the
  same tool a release uses;
* `nebula-selftest` — runs `Nebula.exe --selftest`, which reads the manifest,
  checks the SHA-256 and size of `Nebula.Security.dll`, loads it through
  `LoadLibraryExW`/`dlopen`, and runs the module's own vectors through the
  C ABI.

The Windows job then cross-compiles the same tree, writes the manifest against
the Windows files, and checks with `objdump` that each DLL exports exactly the
five ABI symbols and no C++ symbol, and that no DLL is a stub.

## Next stages, in order

1. `Nebula.Auth.dll` — Microsoft OAuth (loopback + PKCE), XBL/XSTS/Minecraft
   chain, session renewal, vault through Storage. It needs one more command in
   `Nebula.Network`: the OAuth token endpoints are POSTs with a form body and
   Network only speaks GET, so `http.request {method,url,headers,body,maxBytes}`
   comes with this stage.
2. `Nebula.Core.dll` — state, settings, the five-step runner (java, client,
   integrity, prepare, launch; shares 20/22/6/46/6), release manifest
   (Ed25519), install record, launcher self-update.
3. `Nebula.Skins.dll` — link start/poll, `/v1/me`, history, upload/delete,
   `nebula.json` for the mod.
4. `Nebula.UI.dll` — Qt 6 Widgets, the seven pages, the existing palette.
5. `NebulaUpdater.exe` in `Nebula-Installer`, repair and uninstall.
6. Nothing else moves to `Nebula-Launcher-Legacy`, and nothing is removed from it.

### What `Nebula.Minecraft.dll` does not do yet

The module answers exactly the commands listed at the top of
`Nebula/Modules/Minecraft/minecraft.cpp`; nothing else, and an unknown command
is `NEBULA_E_NOT_FOUND` rather than a false success. Still to be built, in this
order:

* downloading and unpacking a Java 8 runtime (Adoptium asset list + SHA-256)
  through `Nebula.Network`;
* installing the client package from a signed release manifest (staging,
  `nebula-files.json`, `mods/NebulaClient-<version>.jar`, the record) and the
  integrity pass over it;
* preparing 1.8.9 Forge: Mojang version manifest, the version json, the Forge
  installer jar, `install_profile.json`, the libraries, the natives, the asset
  index and its objects, and writing `versions/1.8.9-forge/1.8.9-forge.json`;
* installing and removing OptiFine from a jar the player picks.

Each of those is a command to add, not a change to the ones that exist.

## Open questions for the owner

* Qt 6 for Windows x64 on the Debian runner: the Linux native build can use
  `qt6-base-dev` from apt, but linking a Windows Qt needs a Windows Qt build
  (for example, through `aqtinstall`). This must be agreed before the UI
  module lands, because it changes the runner's packages.
* Nebula Account panel endpoints. Without them `Nebula.Auth` can only answer
  `not_configured`, and I will not invent the API.


## Handoff (read this first)

Branch `feature/cpp20-modular-rewrite`, PR #31. Last pushed commit: `46d23dc`.

**Read this first:** commit `46d23dc` is green on the Linux job — the native
build with `-Werror`, the shared vectors, the manifest the release tool writes,
and `Nebula.exe --selftest`, which loads Nebula.Security, Nebula.Network,
Nebula.Storage and Nebula.Minecraft through the C ABI and runs each module's own
`selftest`. The Windows cross-build job (mingw-w64 build, the objdump export
check, the manifest against the Windows files, the size checks) had not reported
when this note was written: **read its result first**, fix what it reports, and
keep the annotations the workflow now emits (`::error title=compile::…`) as the
way to see a build failure whose log cannot be fetched.

Built and committed:

* `Nebula.exe` — bootstrap, manifest + digest + dependency checks, secure load,
  `--selftest`, UTF-8 paths.
* `Nebula.Security.dll` — digests, Ed25519 (RFC 8032 vector in CTest), DPAPI
  vault, path checks.
* `Nebula.Network.dll` — ZIP via `puff` (CRC, limits, traversal), WinHTTP
  HTTPS, resumed `.part` downloads with SHA-256, Server List Ping 1.8.9.
* `Nebula.Storage.dll` — `launcher.json`, `servers.json`, both records, the
  confined file commands, atomic writes, cache clear, the vault forwarded to
  Security through `host->call`.
* `Nebula.Minecraft.dll` — Java 8 discovery (starts the runtime and reads
  `java -version`), Maven coordinate paths, argument templates, the 1.8.9 Forge
  profile merge with the tweak class, the launch command line with the token
  redacted for the log, and the installed client jar hashed by Security. The
  commands it does not have yet are listed above under "What
  `Nebula.Minecraft.dll` does not do yet".

Not built yet, in this order:

1. `Nebula.Auth.dll` — Microsoft OAuth (loopback + PKCE), XBL/XSTS/Minecraft
   chain, session renewal, vault through Storage. Needs `http.request` in
   Network for the POST token endpoints.
2. `Nebula.Core.dll` — state, settings, the five-step runner (java, client,
   integrity, prepare, launch; shares 20/22/6/46/6), release manifest
   (Ed25519), install record, launcher self-update.
3. `Nebula.Skins.dll` — link start/poll, `/v1/me`, history, upload/delete,
   `nebula.json` for the mod.
4. `Nebula.UI.dll` — Qt 6 Widgets, QSS, the seven pages of
   `cpp/design/index.html` and its palette; every control calls Core.
5. `NebulaUpdater.exe` in `Nebula-Installer` — version/manifest check,
   download with progress, SHA-256 + signature before replacing, backup and
   rollback, repair, uninstall confirmation.

Notes for the next session:

* The build treats warnings as errors on both platforms, so an unused helper in
  a `#ifdef _WIN32` branch is a Linux-runner problem and an unused helper in the
  Linux branch is a Windows-build problem. `::error title=compile::` annotations
  are the fastest way to see a failure; the job log may not be fetchable.
* A module reaches its own host only from a non-static member. `host()` in a
  `static` member function does not compile, which is what `Network::selftest`
  and `Minecraft::client_check` had to be turned into const members for.
* Add each module to `cpp/CMakeLists.txt` as a SHARED target with hidden
  visibility and no import library, copy the Linux build to the `.dll` name the
  manifest uses, and add its entry to `Resources/manifest.src.json` in the same
  commit. A dependency entry is `{ "name": …, "minVersion": … }`, not a bare
  string. CI refuses a DLL that does not export the five ABI symbols or that is
  smaller than 10 KB, and `nebula-selftest` runs every module's `selftest`.
* No module may answer with an invented success: on a platform where a facility
  is absent (DPAPI, WinHTTP, Winsock) the command returns
  `NEBULA_E_UNSUPPORTED` with a sentence.
* Qt for Windows on the Debian runner is unresolved. The Linux build can use
  `qt6-base-dev`; linking a Windows Qt needs a Windows Qt tree (aqtinstall).
  The Go launcher is archived in `Nebula-Launcher-Legacy`, so nothing depends on
  keeping it here while this is decided.
* Nebula Account stays `not_configured` until the panel endpoints exist. Do not
  invent them; the documents in `docs/` are the only source of truth.
