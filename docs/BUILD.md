# Build, test and release

## What builds where

| Piece | Built on | Command |
| --- | --- | --- |
| The launcher (`Nebula.exe`) | Windows, or Linux/macOS with GTK/WebKit headers | `wails build -platform windows/amd64` |
| Everything under `internal/` | anywhere with Go 1.22+ | `go build ./internal/...` |
| The tests | anywhere, no network | `go test ./internal/...` |

The root package is the Wails application, which is why CI runs
`go vet ./internal/...` and the tests on Linux and compiles the executable on
Windows.

## First build

```bash
go install github.com/wailsapp/wails/v2/cmd/wails@v2.9.2
go mod tidy
wails build -platform windows/amd64     # -> build/bin/Nebula.exe
```

`go mod tidy` is not optional on a clean clone: the repository ships `go.mod`
without a `go.sum`, and the first tidy writes it.

Both release URLs are baked in at build time. Without them the launcher uses the
defaults in `internal/config`; a release build always passes the real ones:

```bash
wails build -platform windows/amd64 -ldflags "-s -w \
  -X github.com/nebula-client/launcher/internal/config.LauncherManifestURL=https://…/launcher-manifest.json \
  -X github.com/nebula-client/launcher/internal/config.ClientManifestURL=https://…/client-manifest.json"
```

## Tests

```bash
go test ./internal/...                     # everything
go test -race ./internal/...               # as CI runs it
go test ./internal/client -run Install -v   # the client installer
```

| Package | What is proven |
| --- | --- |
| `version` | parsing, ordering, prereleases; an unparsable version is never "newer" |
| `manifest` | the canonical signing bytes, that the component is signed, that a client manifest cannot carry an entrypoint, entrypoint and package validation |
| `release` | a manifest for the other component is refused, a manifest signed with the other component's key id is refused, a tampered document fails |
| `client` | install over a real archive: the jar lands in `mods/`, the record and checksum manifest are written, a second install does not download again, a wrong package digest installs nothing, a tampered jar is reported, other mods and `config/`, `saves/` and `screenshots/` are untouched, a launcher manifest is refused |
| `install` | a real temporary installation: clean, tampered, missing, escape attempt, two client jars, corrupt record |
| `mc` | Maven coordinates, Mojang rules, the Forge universal classifier, the repository fallback order, legacy `clientreq`/`checksums`, native classifiers, substitution, token splitting, profile merging and the full command line |
| `java` | `1.8.0_402` → 8 and `17.0.9` → 17, plus refusals |
| `launch` | the offline UUID is deterministic, version 3 and correctly shaped |
| `config` | `wails.json` agrees with the contract, the frontend files exist, the two manifest URLs are separate and https |

What they cannot cover: a real Minecraft launch.

## The manual launch check

Nothing in CI can start Minecraft. On a Windows machine with the launcher
installed by the installer, the sequence that has to hold is:

1. First start with no client: the window shows `Клиент — не установлен` and the
   progress moves through `client`, `java` (if needed), `libraries`, `assets`,
   `launch`.
2. `%APPDATA%\.nebula\mods\NebulaClient-1.0.0.jar`, `%APPDATA%\.nebula\.nebula\client.json`
   and `…\client-files.json` exist afterwards.
3. The game window appears and the main menu is the Nebula one.
4. `RSHIFT` opens the ClickGUI — the proof the client jar loaded.
5. A second start does not download the client again (the log says "already
   installed and matches the manifest").
6. Publishing a newer `client-manifest.json` makes `Обновить клиент` appear; the
   update replaces only `mods/NebulaClient-*.jar`.
7. `config/nebula/settings.json`, worlds and screenshots are unchanged by it.
8. Closing the launcher while the game runs stops the game.

## Releases

Two independent releases, two workflows, two publications into the public
releases repository:

| Release | Workflow | Tag | Assets |
| --- | --- | --- | --- |
| Launcher | `.github/workflows/release.yml` (this repository) | `launcher-stable` | `nebula-launcher-<v>.zip`, `launcher-manifest.json` |
| Client | `Nebula-Client/.github/workflows/release.yml` | `client-stable` | `nebula-client-<v>.zip`, `client-manifest.json` |
| Installer | `Nebula-Installer/.github/workflows/release.yml` | `installer-stable` | `NebulaInstaller.exe`, `.sha256` |

Cut a launcher release:

```bash
git tag launcher-v1.0.0
git push origin launcher-v1.0.0
```

The tag must equal `LauncherVersion` in `internal/config/config.go`; the workflow
refuses to publish otherwise.

Secrets and variables the owner has to add to the launcher repository:

| Kind | Name | Value |
| --- | --- | --- |
| Secret | `LAUNCHER_SIGNING_KEY` | base64 Ed25519 seed, from `nebula-release keygen -key-id launcher-release-1` |
| Variable | `LAUNCHER_PUBKEY` | the matching public key |
| Secret | `NEBULA_SOURCE_TOKEN` | PAT that can read `Nebula-Installer` (the signing tool) |
| Secret | `RELEASES_TOKEN` | PAT with `contents: write` on `RELEASES_REPO` |
| Variable | `RELEASES_REPO` | the public releases repository |
| Variable | `LAUNCHER_MANIFEST_URL` | public URL of `launcher-manifest.json` |
| Variable | `CLIENT_MANIFEST_URL` | public URL of `client-manifest.json` |

The public keys are then embedded in `internal/keys/keys.go` (both) and in the
installer's `internal/keys/keys.go` (the launcher's, which is what it verifies).
A component whose key is missing is refused with a clear message rather than
trusted.

## Why the signing tool is not in this repository

There is one implementation of the manifest format, in
`Nebula-Installer/cmd/nebula-release`, and the launcher's and client's release
workflows check it out with `NEBULA_SOURCE_TOKEN`. Two implementations of one
signed document is how a manifest and its verifier drift apart; the token is
needed for the public releases repository anyway.
