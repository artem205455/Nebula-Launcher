# Build, test and release

## What builds where

| Piece | Built on | Command |
| --- | --- | --- |
| The launcher (`Nebula.exe`) | Windows, or Linux/macOS with GTK/WebKit headers | `wails build -platform windows/amd64` |
| Everything under `internal/` | anywhere with Go 1.22+ | `go build ./internal/...` |
| The tests | anywhere, no network | `go test ./internal/...` |

The root package is the Wails application, which is why CI runs
`go vet ./internal/...` and the tests in one job and compiles the executable in
another. Both jobs run on the project's own runner — Debian 13 x64, labels
`[self-hosted, linux, x64]` — where `wails build -platform windows/amd64`
cross-compiles `Nebula.exe`. Wails skips a `windows/*` preBuildHook when it is
not building natively (`Non native build hook 'windows/*': Skipping.`), so on
that runner the icon comes from a workflow step; a local Windows build gets the
same files from the hook. No icon step depends on the platform:
`cmd/nebula-icon` is pure Go and writes the same bytes everywhere.

## The icon

`build/windows/icon.ico` and `build/appicon.png` are **generated**, never
committed: `.gitignore` keeps them out, and both come from
`frontend/dist/logo.png` by the same command in every place a build happens —
`wails.json`'s `windows/*` preBuildHook, `ci.yml`, `release.yml` and
`release-preflight.yml`:

```bash
go run ./cmd/nebula-icon -src frontend/dist/logo.png -out build/windows/icon.ico -appicon build/appicon.png
go run ./cmd/nebula-icon -verify -src frontend/dist/logo.png -out build/windows/icon.ico
go run ./cmd/nebula-icon -verify-appicon -src frontend/dist/logo.png -out build/appicon.png
go run ./cmd/nebula-icon -verify-pe build/bin/Nebula.exe -ico build/windows/icon.ico
```

The checks compare pixels rather than file existence, because the Wails default
W is a valid ICO with every frame: `-verify` compares every frame of the ICO
with the PNG, `-verify-appicon` compares the 1024×1024 canvas Wails reads with
what the logo produces (a copy of the logo at its own size is refused), and
`-verify-pe` searches the finished executable for those exact frames. A release
build that kept the W stops at the check instead of being packed and signed.


## First build

```bash
go install github.com/wailsapp/wails/v2/cmd/wails@v2.17.1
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
  -X github.com/nebula-client/launcher/internal/config.ClientManifestURL=https://…/client-manifest.json \
  -X github.com/nebula-client/launcher/internal/config.MicrosoftClientID=ff21113e-815a-4837-bd33-5b32978c4e19"
```

The Microsoft client ID is public, not a secret: a local build gets the same
value from `internal/config/config.go`, both workflows pass it with `-X`, and the
`test` and `build` jobs assert that the produced `Nebula.exe` contains it
(`docs/AUTH.md`).

## Tests

```bash
go test ./internal/...                     # everything
go test -race ./internal/...               # as CI runs it
go test ./internal/client -run Install -v   # the client installer
go test ./internal/play -v                  # the one-click sequence
go test ./internal/brandicon -v             # the Windows icon
go test ./internal/config -run Window -v     # the window against the backend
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
| `play` | the sequence as a sequence: Java, client, integrity, Minecraft and the game in that order, the launch handed what the first and the fourth produced, one bar that never goes back and ends at 100 %, a failure reported with its own step, a Cancel that stops between steps, the speed and the time left, and — with the real client installer and verifier behind two of the steps and a real package over `httptest` — a second press that makes no HTTP request at all |
| `brandicon` | the Windows icon by its content: seven frames (16, 24, 32, 48, 64, 128, 256), each a downscale of the PNG, a different square logo refused, a stretched or too small one refused, and the frames found byte for byte inside an executable file |
| `config` | `wails.json` agrees with the contract, the frontend files exist, the two manifest URLs are separate and https, and the window is bound to the launcher: all five pages and the three settings groups exist, every `#id` the script looks up exists once, every icon it draws is in the sprite, and every control calls a method `app.go` binds — the whole lifecycle from `Bootstrap` to `QuitApp` |

What they cannot cover: a real Minecraft launch, and therefore a real Java
runtime, a real Forge profile and a real game window.

## The manual one-click play check

Nothing in CI can start Minecraft. On a Windows machine with the launcher
installed by the installer, one press of Играть has to do all of this, in this
order, with one bar:

1. `Java 8` first. On a machine without a Java 8 the runtime is downloaded
   (about 40 MB) with the speed and the time left shown; on a machine with only
   a Java 17 the same download happens, and the Java row reports the 17 that was
   refused instead of using it.
2. `Клиент`. With no client installed the package is downloaded exactly once;
   with the current one installed the stage says it is up to date.
3. `Целостность` says `файлы совпадают`.
4. `Minecraft 1.8.9` counts libraries and then assets.
5. `Запуск`. The game window appears and the main menu is the Nebula one.
6. `<gamedir>\mods\NebulaClient-1.0.0.jar` exists, and so do
   `<gamedir>\.nebula\client.json` and `…\client-files.json`.
7. `RSHIFT` opens the ClickGUI — the proof the client jar loaded.
8. A second press goes through the same five stages and downloads nothing: the
   bar reaches 100 % within a second or two, `launcher.log` says "up to date",
   and no `*.part` file is left anywhere.
9. Cancel during a download stops the run between two stages, the window stays
   responsive, the banner says `Запуск отменён`, and the next press downloads
   only what the cancelled run had not finished.
10. Closing the launcher while the game runs leaves the game running, and no
    Minecraft process is left behind once the game itself is closed.
11. Publishing a newer `client-manifest.json` makes `Обновить клиент` appear; the
    update replaces only `mods/NebulaClient-*.jar`.
12. `config/nebula/settings.json`, worlds and screenshots are unchanged by all
    of it.

## The manual window and icon check

Nothing in CI can see the window or a Windows shortcut, so these are the steps
that prove the redesign and the mark on a real machine:

1. `wails build -platform windows/amd64` prints `nebula-icon: wrote
   build/windows/icon.ico` and `wrote build/appicon.png` from the preBuildHook;
   the three checks of "The icon" above then pass, and `-verify-pe` is what
   proves the frames reached `build/bin/Nebula.exe`.
2. `Nebula.exe` shows the Nebula mark — not the Wails W — in Explorer
   (large icons), in the taskbar while it runs, in Alt+Tab, and in the
   executable's Properties → Details window.
3. A shortcut the installer created (desktop and Start menu) shows the same
   mark, because it points at `Nebula.exe` itself.
4. Every page renders: the sidebar switches Home, News, Versions, Settings and
   About, the active item is marked, and the window is dragged by its title bar.
5. Home: the launch block, the four cards and the play button. Pressing Play
   with nothing installed walks Java 8, the client, integrity, Minecraft and the
   launch with the stage, the speed and the time left, and a Cancel stops it.
6. Settings: the three groups apply at once — a name, memory, a folder, the
   language (the window switches to English and stays English after a restart),
   a launcher update check, Java, the log folder and the diagnostics.
7. News: `Проверить выпуски` shows the notes and dates of the two signed
   manifests, or that this build cannot verify them, which is what it is.
8. The window at 980×620 and at full screen: no horizontal scroll bar, the
   sidebar collapses to icons below 1020px, and the cards fall to two columns.
9. With Windows' "Show animations in Windows" turned off, the pages and the
   progress still appear — only the motion is gone.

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

## Release preflight

`.github/workflows/release-preflight.yml` runs everything `release.yml` does
except the publication: the version agreement between `internal/config.go` and
`wails.json`, the two embedded public keys, the two https manifest addresses,
`wails build` with those addresses and the Microsoft application ID baked in,
both icon checks, the pack step, the signed manifest and its verification. The
signature comes from a key generated for that run only; the production key is
never read, nothing is uploaded, and the run has read-only permissions. Its last
step prints what it skipped.

## Why the signing tool is not in this repository

There is one implementation of the manifest format, in
`Nebula-Installer/cmd/nebula-release`, and the launcher's and client's release
workflows check it out with `NEBULA_SOURCE_TOKEN`. Two implementations of one
signed document is how a manifest and its verifier drift apart; the token is
needed for the public releases repository anyway.
