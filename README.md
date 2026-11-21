# Nebula Launcher

The launcher for **Nebula Client**: a small Wails desktop application that
checks an installed Nebula, prepares Minecraft **1.8.9 Forge 11.15.1.2318**,
downloads a Java 8 runtime when the machine has none, and starts the game with
the client mod loaded.

It is one of three independent repositories. The launcher runs the game; it does
not install it and it does not draw the client's interface.

```
+--------------------------- Nebula 1.0.0 ---------------------------------+
|                          NEBULA                                          |
|               Minecraft 1.8.9 · Forge 11.15.1.2318 · Nebula 1.0.0        |
|                                                                          |
|  Установка      Nebula Client 1.0.0 · stable · установлено …              |
|  Целостность    файлы совпадают            проверить                     |
|  Java           Java 1.8.0_402                                           |
|  Игровая папка  C:\Users\you\AppData\Local\Nebula\Client                 |
|                                                       [ Играть ]         |
|                                            Настройки · логи · папки      |
+--------------------------------------------------------------------------+
```

## What it actually does

| Step | Where | What happens |
| --- | --- | --- |
| Reads the installation | `internal/install` | `.nebula/install.json` and `nebula-files.json`, the installer's own documents |
| Checks the files | `internal/install/integrity.go` | SHA-256 of every listed file, off the UI thread, with progress |
| Finds Java 8 | `internal/java` | a configured path, the managed runtime, `JAVA_HOME`, then `PATH`; a 17 is reported, not used |
| Downloads Java when needed | `internal/java` | Eclipse Temurin 8 JRE from the Adoptium API, verified against the SHA-256 in the same document |
| Prepares Minecraft | `internal/mc` | Mojang's 1.8.9 metadata, the Forge profile from the official installer, every library, native and asset — each checked against the SHA-1 its publisher states |
| Builds the command line | `internal/mc/build.go` | the profile's own argument template, substituted per token so paths with spaces survive |
| Starts the game | `internal/launch` | `javaw.exe`, output copied into the launcher log, exit code reported, stopped when the launcher closes |
| Checks updates | `internal/release` | the signed release manifest, Ed25519 verified, then SHA-256 over the package |
| Applies an update | `internal/install/update.go` | replaces only the files the package carries; `config/`, worlds and options are never touched |

Everything runs in Go behind the Wails boundary: `Start` returns immediately and
the work reports through events, so the window never freezes.

## Build

Requirements: Go 1.22+, the Wails v2 CLI, WebView2 on the target machine. No
Node.js: the frontend is plain files in `frontend/dist`, embedded as they are.

```bash
go install github.com/wailsapp/wails/v2/cmd/wails@v2.9.2
go mod tidy

go test ./internal/... ./cmd/...    # unit tests, no network needed
wails build -platform windows/amd64 # -> build/bin/Nebula.exe
go run ./cmd/nebula-payload         # -> build/payload (launcher + Forge profile)
```

The root package is the Wails GUI, so it is compiled on Windows (or on
Linux/macOS with GTK/WebKit development headers). Everything under `internal/`
and `cmd/` builds and tests anywhere, which is what CI does.

## Layout

```
.
├── main.go                 Wails bootstrap, window, embedded frontend
├── app.go                  the UI boundary: bound methods, events, state machine
├── frontend/dist/          hand written HTML/CSS/JS, no build step
├── cmd/nebula-payload/     assembles the launcher half of the release payload
├── internal/
│   ├── archive/            safe zip extraction (traversal, bombs, symlinks)
│   ├── config/             versions, URLs, file names — the contract's constants
│   ├── download/           HTTPS download, retries, digest checks, progress
│   ├── install/            install record, integrity pass, update application
│   ├── java/               runtime discovery, validation and download
│   ├── keys/               embedded Ed25519 release keyring (empty by design)
│   ├── launch/             the game process, and the offline UUID
│   ├── logx/               rotated launcher.log
│   ├── manifest/           the signed release manifest, canonical payload
│   ├── mc/                 version profiles, Maven resolution, libraries, assets, arguments
│   ├── paths/              folders, safe joins, environment expansion
│   ├── release/            manifest fetch + verification, package download
│   ├── settings/           launcher.json (game folder, player, memory)
│   ├── shell/              open a folder with the desktop's handler
│   └── verify/             SHA-256, SHA-1, Ed25519
└── docs/
    ├── ARCHITECTURE.md     the subsystems and why they are split this way
    ├── BUILD.md            building, testing, releasing
    └── CONTRACT.md         the agreed contract with the installer and the client
```

## What the launcher will not do

* No Microsoft password is ever stored, and there is no token cache. The launcher
  starts Minecraft with an **offline profile** (the UUID the vanilla launcher
  derives for an offline name) until a Microsoft OAuth application is registered
  for the project — that needs an Azure application id only the owner can create,
  and `docs/CONTRACT.md` lists it as an external requirement.
* No random system Java. 1.8.9 does not run on 17, so a runtime that is not Java
  8 is refused, with the version it found in the message.
* No file of the player's is deleted by an update. The package replaces the files
  it carries and nothing else.
* No download from an unverified source. Mojang and Forge artefacts are checked
  against the SHA-1 their metadata states, the Adoptium package against the
  SHA-256 the API states, and a Nebula release against the signed manifest.

## What still needs the project owner

| Requirement | Why it is not in the repository |
| --- | --- |
| Ed25519 release public key in `internal/keys/keys.go` | it exists only after `nebula-release keygen`; the keyring ships empty and the launcher then refuses updates instead of trusting an unsigned manifest |
| `internal/config/config.go` `ManifestURL` | points at the installer's newest GitHub release; repoint it at your CDN with `-ldflags` if you publish elsewhere |
| Microsoft OAuth application | an Azure app registration; until then the offline profile is used |
| Code signing certificate | the EXE is unsigned, so SmartScreen warns on first run |

## Tests

```bash
go test ./internal/...            # everything
go test -race ./internal/...      # as CI runs it
```

They cover the parts that can be wrong without a game: the manifest's canonical
signing bytes and signature verification, digest checks, the downloader's
refusals, safe extraction, Maven coordinate and native resolution, argument
substitution with paths that contain spaces, the integrity pass over a real
temporary installation, Java version parsing, and the offline UUID.

What they do not cover is a real Minecraft launch: that needs Windows, a GPU and
a working network, so it is a manual step and `docs/BUILD.md` says what to look
at.

## License

Apache License 2.0 — see [LICENSE](LICENSE).
