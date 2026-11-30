# C++ rewrite — progress

This file is the running record of the migration from Go/Wails to C++20. It is
updated with every stage, and the next session starts by reading it.

The Go launcher is **still the shipping implementation**. Nothing in `main.go`,
`app.go` or `internal/` has been removed, and `cpp/` builds on its own so the
two can be compared until the migration is finished.

## State at this commit

| Part | State |
| --- | --- |
| Build | `cpp/` configures and builds with GCC (Linux) and mingw-w64 (Windows x64) |
| `Nebula.exe` | bootstrap: manifest, digests, module loading, error dialog, `--selftest` |
| Module ABI | done: C ABI, command entry point, version/core/dependency checks |
| `Nebula.Security.dll` | **implemented**: SHA-1/256/512, Ed25519, DPAPI vault, path checks |
| `Nebula.Network.dll` | **implemented**: ZIP via `puff` (+CRC, limits, path checks), HTTPS via WinHTTP, resumed `.part` downloads with SHA-256, Server List Ping; `selftest` writes and reads a real ZIP |
| `Nebula.Storage.dll` | not started |
| `Nebula.Minecraft.dll` | not started |
| `Nebula.Auth.dll` | not started |
| `Nebula.Core.dll` | not started |
| `Nebula.Skins.dll` | not started |
| `Nebula.UI.dll` | not started (Qt 6 Widgets; the design is in `frontend/dist`) |
| `NebulaUpdater.exe` | not started (`Nebula-Installer`) |
| Go/Wails removal | not started, on purpose |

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

1. `Nebula.Network.dll`: HTTPS, resumed downloads with digest, ZIP via `puff`,
   server list ping. Windows uses WinHTTP; the Linux build answers
   `NEBULA_E_UNSUPPORTED` for network commands and still runs its ZIP tests.
2. `Nebula.Storage.dll`: `launcher.json`, records, cache, atomic writes, the
   vault through `Nebula.Security` (needs the host `call` command, which is
   the next ABI addition).
3. `Nebula.Minecraft.dll`: Java 8 discovery and download, client install and
   verify, 1.8.9 Forge prepare, launch.
4. `Nebula.Auth.dll`: Microsoft OAuth + XBL/XSTS/Minecraft chain, DPAPI.
5. `Nebula.Core.dll`: state, settings, the five-step runner, release manifest.
6. `Nebula.UI.dll`: Qt 6 Widgets, seven pages, the existing palette.
7. `NebulaUpdater.exe` in `Nebula-Installer`, repair and uninstall.
8. Only then remove Go/Wails.

## Open questions for the owner

* Qt 6 for Windows x64 on the Debian runner: the Linux native build can use
  `qt6-base-dev` from apt, but linking a Windows Qt needs a Windows Qt build
  (for example, through `aqtinstall`). This must be agreed before the UI
  module lands, because it changes the runner's packages.
* Nebula Account panel endpoints. Without them `Nebula.Auth` can only answer
  `not_configured`, and I will not invent the API.
