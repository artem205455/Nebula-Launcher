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
| `Nebula.Network.dll` | ZIP through a vendored `puff` (per-entry CRC, size limits, no path escapes), HTTPS through WinHTTP, resumed `.part` downloads verified by SHA-256, Minecraft 1.8.9 Server List Ping. |
| `Nebula.Storage.dll` | `launcher.json`, `servers.json`, the client and installation records, file commands confined to the launcher's folders, atomic writes, cache clear, vault forwarded to Security. |
| `Nebula.Minecraft.dll` | Java 8 discovery by starting the runtime, Maven coordinate paths, argument templates, the 1.8.9 Forge profile merge with its tweak class, the launch command line (and the same line with the token redacted for the log), the installed client jar hashed by Security. |

**Not implemented yet**, and answered as an unknown command rather than a false
success: `Nebula.Auth.dll`, `Nebula.Core.dll`, `Nebula.Skins.dll`,
`Nebula.UI.dll`, `NebulaUpdater.exe`, and inside `Nebula.Minecraft` the
downloads and the full 1.8.9 Forge preparation. The exact list, the order and
what each will do are in [cpp/docs/CPP-PROGRESS.md](cpp/docs/CPP-PROGRESS.md),
which is the state of the migration and is updated with every stage.

## Build

The build needs CMake 3.21+, a C++20 compiler, and — for the Windows target —
mingw-w64. Qt 6 is only needed once `Nebula.UI.dll` exists.

```bash
cmake -S cpp -B build/linux -DCMAKE_BUILD_TYPE=Release \
      -DNEBULA_BUILD_TESTS=ON -DNEBULA_WARNINGS_AS_ERRORS=ON
cmake --build build/linux --parallel
ctest --test-dir build/linux --output-on-failure
```

The Windows x64 build is the same tree with the mingw-w64 compiler:

```bash
cmake -S cpp -B build/windows -DCMAKE_SYSTEM_NAME=Windows \
      -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc \
      -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++ \
      -DNEBULA_BUILD_TESTS=OFF -DNEBULA_WARNINGS_AS_ERRORS=ON
cmake --build build/windows --parallel
build/tools/nebula-manifest --src cpp/Resources/manifest.src.json \
      --dir build/windows --out build/windows/manifest.json
```

`manifest.json` is never written by hand: `nebula-manifest` hashes the modules
that were just built, refuses a missing or empty file, an unknown dependency and
a module that needs a newer core than this build, and writes the document the
bootstrap then has to accept.

## What the checks say

`.github/workflows/cpp.yml` runs on the project's own Debian 13 x64 runner, with
no GitHub-hosted runner:

* `test` — the native GCC build with warnings as errors, `ctest` (the shared
  vectors, the manifest fixture, and `Nebula.exe --selftest`, which loads every
  module through the C ABI and runs its own `selftest`);
* `build` — the same tree cross-compiled for Windows x64, the manifest written
  against those files, and `objdump` proving every DLL exports exactly the five
  ABI symbols and is not an empty stub.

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

Apache License 2.0 — see [LICENSE](LICENSE).
