# Build, test and release

## What builds where

| Piece | Built on | Command |
| --- | --- | --- |
| The launcher (`Nebula.exe`) | Windows, or Linux/macOS with GTK/WebKit headers | `wails build -platform windows/amd64` |
| Everything under `internal/` and `cmd/` | anywhere with Go 1.22+ | `go build ./internal/... ./cmd/...` |
| The tests | anywhere, no network | `go test ./internal/...` |

The root package is the Wails application, which is why `go vet ./internal/...`
is what CI runs on Linux and the Windows job compiles the executable.

## First build

```bash
go install github.com/wailsapp/wails/v2/cmd/wails@v2.9.2
go mod tidy
wails build -platform windows/amd64     # -> build/bin/Nebula.exe
```

`go mod tidy` is not optional on a clean clone: the repository ships `go.mod`
without a `go.sum`, exactly like the installer, and the first tidy writes it.

WebView2 is required at runtime on Windows 10 and older; Windows 11 has it.

## Tests

```bash
go test ./internal/...                    # everything
go test -race ./internal/...              # as CI runs it
go test ./internal/install -run Verify -v  # one area
```

What the tests cover:

| Package | What is proven |
| --- | --- |
| `version` | parsing, ordering, prereleases, and that an unparsable version never counts as newer |
| `manifest` | the canonical signing bytes, that signature fields are excluded, that the digest is lowercased, entrypoint and package validation |
| `download` | digest checked before the file is kept, size mismatch refused before copying, plain http refused, retries, response caps |
| `archive` | traversal, absolute and drive paths, symlinks, entry-count and size limits |
| `install` | a real temporary installation: ok, tampered, missing, escape attempt, two client jars, a corrupt record |
| `mc` | Maven coordinates, Mojang rules, native classifiers, substitution, token splitting, profile merging, and the full command line |
| `java` | `1.8.0_402` → 8 and `17.0.9` → 17, plus refusals |
| `launch` | the offline UUID is deterministic, version 3 and correctly shaped |
| `config` | `wails.json` agrees with the install contract, the frontend files exist, every URL is https |

What they cannot cover: a real Minecraft launch.

## The manual launch check

Nothing in CI can start Minecraft. On a Windows machine with an installation
produced by the installer, the sequence that has to hold is:

1. The window shows the client version and `файлы совпадают` after `проверить`.
2. `Играть` moves through `check`, `java` (only on the first run), `libraries`,
   `assets`, `launch` — and every percentage comes from the backend.
3. `%LOCALAPPDATA%\Nebula\logs\launcher.log` ends with `launch: pid=…` and then
   Minecraft's own log lines prefixed `minecraft[out]`.
4. The game window appears; the main menu is the Nebula one, not vanilla.
5. `RSHIFT` opens the ClickGUI. That is the proof the client jar loaded.
6. Closing the game returns the window to `Играть` and logs `game exited:`.
7. Closing the launcher while the game runs stops the game.

If step 4 shows vanilla Minecraft, the client jar did not load: check the
`--tweakClass` line in the log and that `mods/NebulaClient-*.jar` is the only
Nebula jar in the game directory.

## The release payload

`cmd/nebula-payload` assembles the launcher's half:

```bash
go run ./cmd/nebula-payload -exe build/bin/Nebula.exe -out build/payload
```

It writes `Nebula.exe` under the name the install record and the manifest use, and
`versions/1.8.9-forge/1.8.9-forge.json` taken from the official Forge installer.
The client's `mods/NebulaClient-<version>.jar` is added by the client's build, and
`nebula-files.json` is written **last**, over the whole payload, by
`nebula-release file-manifest` in the installer repository. That order is the
point: a manifest written before the launcher's files are in place would describe
an installation that never existed.

## Release

The launcher is published by the installer's release workflow, not by this
repository: one release publishes one `manifest.json` and one package, and both
the installer and the launcher read that same document. This repository's CI
uploads `nebula-launcher-payload` as an artifact, which the installer's workflow
downloads with a cross-repository token (`docs/CONTRACT.md`, external
requirement 3).

Bumping the launcher version is two edits that CI checks agree:

```
internal/config/config.go   LauncherVersion = "1.1.0"
wails.json                  "productVersion": "1.1.0"
```

`internal/config/config_test.go` fails when they disagree, so the executable can
never claim a version its metadata does not.

## Signing and updates

The launcher verifies release manifests with the Ed25519 key embedded in
`internal/keys/keys.go`. That keyring is **empty in the repository** and must stay
that way until the owner generates the pair:

```bash
go run ./cmd/... # no: the tool lives in the installer repository
cd ../Nebula-Installer && go run ./cmd/nebula-release keygen -out keys -key-id nebula-release-1
```

Then paste the printed public key into `internal/keys/keys.go`, and keep the
private key in the GitHub secret `NEBULA_SIGNING_KEY`. Until that is done, the
launcher's update panel says updates cannot be verified and offers nothing else —
which is the correct behaviour, not a bug.
