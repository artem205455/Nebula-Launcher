# Nebula Launcher

The desktop application that **installs and updates Nebula Client**, prepares
Minecraft **1.8.9 Forge 11.15.1.2318**, provides a **Java 8** runtime when the
machine has none, and starts the game with the mod loaded.

It is the middle link of three independent repositories:

```
Nebula Installer  ──installs──►  Nebula Launcher  ──installs──►  Nebula Client
```

The installer only puts `Nebula.exe` on disk. Everything after that — the client,
Java, Minecraft, Forge, the libraries and the assets — is this application's job.
`docs/CONTRACT.md` is the full agreement between the three.

```
+--------------------------- Nebula 1.0.0 --------------------------------+
|                          NEBULA                                          |
|               Minecraft 1.8.9 · Forge 11.15.1.2318                       |
|                                                                          |
|  Лаунчер    1.0.0 · установлен 2026-11-21                                |
|  Клиент     Nebula Client 1.0.0 · установлен            обновить клиент   |
|  Целостность  файлы совпадают                  проверить                  |
|  Java       Java 1.8.0_402                                               |
|  Игровая папка  C:\Users\you\AppData\Roaming\.nebula                     |
|                                                       [ Играть ]         |
|                                            Настройки · логи · папки      |
+--------------------------------------------------------------------------+
```

## What it actually does

| Step | Where | What happens |
| --- | --- | --- |
| Installs the client | `internal/client` | reads the signed client manifest, downloads the package, checks its SHA-256, unpacks it into a staging folder, verifies every file against the package's `nebula-files.json`, then replaces `mods/NebulaClient-*.jar` |
| Skips what is verified | `internal/client` | an installed client that already matches the manifest is not downloaded again |
| Reads the record | `internal/client`, `internal/install` | `.nebula/client.json` in the game directory, and the installer's record in the install folder |
| Updates the launcher | `internal/install/update.go` | the signed launcher manifest, same rules; nothing outside the install folder is touched |
| Finds Java 8 | `internal/java` | a configured path, the managed runtime, `JAVA_HOME`, then `PATH`; a 17 is reported, not used |
| Downloads Java when needed | `internal/java` | Eclipse Temurin 8 JRE from the Adoptium API, verified against the SHA-256 in the same document |
| Prepares Minecraft | `internal/mc` | Mojang's 1.8.9 metadata, Forge's own launch profile, every library, native and asset — each checked against the digest its publisher states |
| Builds the command line | `internal/mc/build.go` | the profile's own argument template, substituted per token so paths with spaces survive |
| Starts the game | `internal/launch` | `javaw.exe`, output copied into the launcher log, exit code reported, stopped when the launcher closes |

Everything runs in Go behind the Wails boundary: `Start` returns immediately and
the work reports through events, so the window never freezes.

## Two manifests, two keys

| Document | Component | Key id | Read by |
| --- | --- | --- | --- |
| `launcher-manifest.json` | `launcher` | `launcher-release-1` | the installer, and this launcher for its own updates |
| `client-manifest.json` | `client` | `client-release-1` | this launcher only |

Both are Ed25519-signed, both name their component inside the signed bytes, and
`internal/release` refuses a manifest for the other component or signed with the
other component's key. The launcher therefore cannot apply a client release to
itself, and cannot install a launcher release as a mod.

## Build

Requirements: Go 1.22+, the Wails v2 CLI, WebView2 on the target machine. No
Node.js: the frontend is plain files in `frontend/dist`, embedded as they are.

```bash
go install github.com/wailsapp/wails/v2/cmd/wails@v2.9.2
go mod tidy

go test ./internal/...              # unit tests, no network needed
wails build -platform windows/amd64 # -> build/bin/Nebula.exe
```

Both manifest URLs are baked in at build time:

```bash
wails build -ldflags "-X github.com/nebula-client/launcher/internal/config.LauncherManifestURL=… \
                      -X github.com/nebula-client/launcher/internal/config.ClientManifestURL=…"
```

## Layout

```
.
├── main.go                 Wails bootstrap, window, embedded frontend
├── app.go                  the UI boundary: bound methods, events, state machine
├── frontend/dist/          hand written HTML/CSS/JS, no build step
├── internal/
│   ├── archive/            safe zip extraction (traversal, bombs, symlinks)
│   ├── client/             the client: status, install, update, verify
│   ├── config/             versions, URLs, file names — the contract's constants
│   ├── download/           HTTPS download, retries, digest checks, progress
│   ├── install/            launcher record, checksum manifests, update application
│   ├── java/               runtime discovery, validation and download
│   ├── keys/               embedded Ed25519 keyring, one id per component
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
    └── CONTRACT.md         the agreement with the installer and the client
```

## What the launcher will not do

* No Microsoft password is ever stored, and there is no token cache. It starts
  Minecraft with an **offline profile** until a Microsoft OAuth application is
  registered for the project.
* No random system Java: a runtime that is not Java 8 is refused, with the version
  it found in the message.
* No file of the player's is deleted. A client update replaces `NebulaClient-*.jar`
  and two documents in `.nebula/`; a launcher update replaces files it installed.
* No download from an unverified source: Mojang and Forge artefacts against the
  SHA-1 their metadata states, the Adoptium package against the SHA-256 the API
  states, a Nebula release against the signed manifest and the package digest.
* No GitHub token, account or secret. The launcher only reads public HTTPS URLs.

## What still needs the project owner

| Requirement | Why it is not in the repository |
| --- | --- |
| `launcher-release-1` and `client-release-1` public keys | they exist only after `nebula-release keygen`; both keyrings ship empty, and a component without a key refuses its releases with a clear message |
| `LauncherManifestURL`, `ClientManifestURL` | they point at the public releases host, not at the private repositories |
| A public releases repository | the packages must be downloadable without a GitHub account |
| Microsoft OAuth application | an Azure app registration; until then the offline profile is used |
| Code signing certificate | otherwise SmartScreen warns |

## Tests

```bash
go test ./internal/...           # everything
go test -race ./internal/...     # as CI runs it
```

They cover the parts that can be wrong without a game: the manifest's canonical
signing bytes, component and key separation, digest checks, the downloader's
refusals, safe extraction, Maven coordinate and native resolution, argument
substitution with paths that contain spaces, a client install over a real archive
(install → skip → tamper), and the offline UUID.

What they do not cover is a real Minecraft launch: that needs Windows and a GPU,
so it is a manual step and `docs/BUILD.md` says what to look at.

## License

Apache License 2.0 — see [LICENSE](LICENSE).
