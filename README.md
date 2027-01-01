# Nebula Launcher

The launcher for Nebula, written in **C++20**: one executable and a set of real
DLL modules, loaded only after their manifest, size and SHA-256 have been checked.

**Supported:** Windows 10 x64, Windows 11 x64. **Tested:** Windows 11 x64 only.
See [docs/PLATFORMS.md](docs/PLATFORMS.md).

The Go and Wails v2 implementation this project replaces is kept, unchanged, in
[Nebula-Launcher-Legacy](https://github.com/artem205455/Nebula-Launcher-Legacy).
That repository is the launcher as it shipped before the rewrite; this one is the
rewrite. The two are independent: no file is shared and neither builds the other.

## What is here now

| Part | State |
| --- | --- |
| `Nebula.exe` | the bootstrap: reads `manifest.json`, checks size and SHA-256 of every module, resolves dependencies in order, loads them with `LoadLibraryExW` and the DLL search restricted to the install folder, and reports a missing or damaged component in a dialog instead of starting half a launcher. `--selftest` runs every module's own vectors. |
| Module ABI | a C ABI: one command entry point per module, JSON in and JSON out through the caller's sink, so no C++ object, allocator or exception crosses a DLL boundary. Version, minimum core version and dependencies are declared by the module and checked by the host. |
| `Nebula.Security.dll` | SHA-1/SHA-256/SHA-512, Ed25519 verification (RFC 8032 vector in the tests), DPAPI vault, path containment. |
| `Nebula.Network.dll` | ZIP through a vendored `puff` (per-entry CRC, size limits, no path escapes), single-entry reads, extraction with a skip list into the launcher's own folders, HTTPS through WinHTTP, resumed `.part` downloads verified by SHA-256, Minecraft 1.8.9 Server List Ping. |
| `Nebula.Storage.dll` | `launcher.json`, `servers.json`, the client and installation records, file commands confined to the launcher's folders, atomic writes, cache clear, vault forwarded to Security. |
| `Nebula.Auth.dll` | PKCE, the consumers authority, the token endpoints, the Xbox Live / XSTS / Minecraft chain with the entitlement and the profile, the 127.0.0.1 loopback. |
| `Nebula.Skins.dll` | the Nebula Skins API (`docs/CONTRACT-SKINS.md`): a Nebula Account's sign-in, link start and poll, `/v1/me`, skins, capes, refresh, logout, and the `nebula.json` the mod reads. |
| `Nebula.Minecraft.dll` | Java 25 discovery and install, Maven coordinate paths, argument templates, the whole Minecraft 1.8.9 + Stein Loader installation through Stein's official installer (`SteinLoader-Installer.jar`, SHA-256 pinned, run with `--cli` on its own Java 25 runtime), the 1.8.9-SteinLoader profile, `client.check`/`client.install` for the embedded `versions/1.8.9-SteinLoader/nebula/NebulaClient.jar`, its extracted Stein Loader boot ahead of `steinloader.jar`, `profile.remove`, the launch command line with `dev.xavier.stein.bridge.launch.Main` and Stein GFX over OpenGL. |
| `Nebula.Core.dll` | the coordinator: one state document for the window, the settings, the Microsoft and Nebula accounts with their sessions in the vault, Nebula Skins, the favourites, the five-step run with its progress and cancellation, the launch history, and the handover to the updater for apply, repair, rollback and uninstall. |
| `Nebula.UI.dll` | the window, on **Qt 6 Widgets**: a painted rail, Home, News, Versions, Servers, Skins, Settings and About, the graphite palette and blue/cyan accents of `cpp/design`, grids that reflow with the window, every control calling a `Nebula.Core` command — Java 25 has its own install button, the Launcher page carries repair, roll back and uninstall, and the window closes when Core hands over to `NebulaUpdater.exe` (which starts the launcher again afterwards). |
| `NebulaUpdater.exe` | the launcher's own replacement: SHA-256 of the package, staging, a copy of every replaced file, a restore when a write fails, the retired-file sweep, restarting `Nebula.exe` after apply, repair and rollback, and `--repair`, `--rollback`, `--uninstall`, `--selftest`. |

The Go and Wails launcher this project replaces is kept, unchanged, in
`Nebula-Launcher-Legacy`. The row-by-row comparison with it is
[cpp/docs/GO-CPP-PARITY.md](cpp/docs/GO-CPP-PARITY.md), and what a person
checks on a real machine is
[cpp/docs/MANUAL-TESTING-WINDOWS.md](cpp/docs/MANUAL-TESTING-WINDOWS.md).

## Stein Loader, not Forge

The launcher prepares Minecraft 1.8.9 on **Stein Loader**, not Forge. There is no
Forge profile, no FML tweaker, no Forge Maven library and no `launchwrapper`
main class. `mc.prepare` fetches Stein's official installer and Java 25 runtime
(both pinned by SHA-256 from the `stein-project/installer` release), runs
`SteinLoader-Installer.jar --cli --mc <gamedir> --mods keep`, and then reads the
version profile the installer wrote:

```
<gamedir>/versions/1.8.9-SteinLoader/    the patched game jar, its profile and Java 25
<gamedir>/libraries/dev/xavier/stein/    Stein Bridge and Stein Loader (core + API)
<gamedir>/libraries/                     LWJGL 3 and the game's own libraries
```

The game starts on `dev.xavier.stein.bridge.launch.Main` with
`-Dsteinbridge.gfx.api=opengl`, `--enable-native-access=ALL-UNNAMED` and the
launcher profile's ZGC heap policy. Nebula Client is **embedded in the Stein
runtime**, not installed in `mods/`:
`versions/1.8.9-SteinLoader/nebula/NebulaClient.jar`, with its Stein
Loader `Boot` extracted to `versions/1.8.9-SteinLoader/nebula/boot` and placed
first on the class path, ahead of `steinloader.jar`. That Boot implements Stein
Loader's built-in `ModSource` and adds the client as a built-in mod. Stein
Bridge, Stein Loader and Stein GFX are never placed in `mods/`, and no
`.steinmod` of Nebula is: every file there belongs to the player.

## Build

The build needs CMake 3.21+, a C++20 compiler, and — for the Windows target —
mingw-w64. Qt 6 is needed for the window every Windows build of the product
gets; the CI job takes the official Qt tree through `aqtinstall` and hands CMake
the tree it wrote.

```bash
cmake -S cpp -B build/linux -DCMAKE_BUILD_TYPE=Release \
      -DNEBULA_BUILD_TESTS=ON -DNEBULA_WARNINGS_AS_ERRORS=ON
cmake --build build/linux --parallel
ctest --test-dir build/linux --output-on-failure
```

The Windows x64 build is the same tree with the mingw-w64 compiler:

```bash
python3 -m aqt install-qt windows desktop 6.7.3 win64_mingw \
      --archives qtbase --outputdir "$HOME/qt"
# aqt writes the tree into `mingw_64` for `win64_mingw`: it is the folder with
# `lib/cmake/Qt6Widgets/Qt6WidgetsConfig.cmake`, and it is what CMake is given.
export CROSS_QT="$HOME/qt/6.7.3/mingw_64"
cmake -S cpp -B build/windows -DCMAKE_SYSTEM_NAME=Windows \
      -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc \
      -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++ \
      -DNEBULA_BUILD_TESTS=OFF -DNEBULA_WARNINGS_AS_ERRORS=ON \
      -DNEBULA_WITH_QT=ON -DNEBULA_QT_ROOT="$CROSS_QT"
cmake --build build/windows --parallel
build/tools/nebula-manifest --src cpp/Resources/manifest.src.json \
      --dir build/windows --out build/windows/manifest.json
```

A build without Qt still carries `Nebula.UI.dll`, and it refuses to open a
window rather than pretending to: the manifest names one file on every build,
and `-DNEBULA_WITH_QT=ON` with no Qt tree stops the configure instead of
producing that refusal by accident.

`manifest.json` is never written by hand: `nebula-manifest` hashes the modules
that were just built, refuses a missing or empty file, an unknown dependency and
a module that needs a newer core than this build, and writes the document the
bootstrap then has to accept.

## What the checks say

`.github/workflows/cpp.yml` runs on GitHub-hosted `ubuntu-latest` runners; no
self-hosted runner is required, and the jobs install the toolchain they need:

* `test` — the native GCC build with warnings as errors, `ctest` (the shared
  vectors, the manifest fixture, and `Nebula.exe --selftest`, which loads every
  module through the C ABI and runs its own `selftest`);
* `build` — the same tree cross-compiled for Windows x64 against Qt 6, the
  manifest written against those files, `objdump` proving every DLL exports
  exactly the five ABI symbols and is not an empty stub, and the package
  assembled from the import closure: the Qt runtime, everything those DLLs
  import in turn, the platform and TLS plugins and the C++ runtime the modules
  were compiled with. A file the Qt tree carries and the package does not is a
  failing step, not a warning.

A failing build reports its errors as check annotations, because the job log is not
always reachable.

## Layout

```
.
├── cpp/
│   ├── CMakeLists.txt          C++20, shared/engine/modules, tests
│   ├── Nebula/
│   │   ├── Bootstrap/          Nebula.exe: verify, load, hand over
│   │   ├── Engine/             the host: manifest, digests, log, events, tasks
│   │   ├── Modules/            Security, Network, Storage, Minecraft
│   │   ├── shared/             the C ABI, versions, JSON, hashes, paths
│   │   ├── Tests/              the CTest suite for the shared layer
│   │   └── third_party/        puff (zlib), for the ZIP reader
│   ├── Resources/              manifest.src.json, the template a release hashes
│   ├── design/                 the window's design: HTML, CSS, JS and the logo
│   ├── docs/CPP-PROGRESS.md    the state of the migration, and the next stages
│   └── tools/nebula-manifest/  writes manifest.json from the built modules
├── docs/                       the contracts: installer, client, Skins, account
└── .github/workflows/          cpp.yml, security.yml, workflow validation
```

## The contracts with the other repositories

This launcher is the middle link of four independent repositories, and the
agreements between them are documents, not Go or C++ code:

| Document | Agreement |
| --- | --- |
| [docs/CONTRACT.md](docs/CONTRACT.md) | installer, launcher and client: what each owns on disk |
| [docs/CONTRACT-SKINS.md](docs/CONTRACT-SKINS.md) | the Nebula Skins API the launcher calls |
| [docs/NEBULA-ACCOUNT-INTEGRATION.md](docs/NEBULA-ACCOUNT-INTEGRATION.md) | the panel adapter, which no build has yet |
| [docs/AUTH.md](docs/AUTH.md) | the Microsoft chain and where the tokens live |
| [docs/PLATFORMS.md](docs/PLATFORMS.md) | the Windows versions this launcher supports |

The records the launcher writes — `launcher.json`, `servers.json`,
`accounts.dat`, `skins.dat`, the client record and the installation record —
are the same files the legacy launcher reads, so a machine that ran the Go
launcher keeps its settings, its accounts and its installed client.

## License

Proprietary, source-available — the code may be viewed and reviewed only; it
may not be copied, forked, modified or used in any project. See
[LICENSE](LICENSE).
