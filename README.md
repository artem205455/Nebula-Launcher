# Nebula Launcher

## Supported and tested operating systems

**Supported:** Windows 10 x64, Windows 11 x64.

**Tested:** Windows 11 x64 only.

Windows 10 x86 (32-bit) is **not supported**: the launcher is a Wails v2
application, and Wails v2 has no `windows/386` target. It also downloads an x64
Java 8 runtime and starts the game with a 2048 MB default heap, which a 32-bit
JVM cannot provide. For the full reasoning, see
[docs/PLATFORMS.md](docs/PLATFORMS.md). The launcher itself refuses a hand-built
32-bit binary at startup (`internal/platform`).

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
| Runs the five steps in order | `internal/play` | Java 8, the client, its files, Minecraft and Forge, the game — one progress bar, one stage at a time, one error code |
| Installs the client | `internal/client` | reads the signed client manifest, downloads the package, checks its SHA-256, unpacks it into a staging folder, verifies every file against the package's `nebula-files.json`, then replaces `mods/NebulaClient-*.jar` |
| Skips what is verified | `internal/client` | an installed client that already matches the manifest is not downloaded again |
| Reads the record | `internal/client`, `internal/install` | `.nebula/client.json` in the game directory, and the installer's record in the install folder |
| Updates the launcher | `internal/install/update.go` | the signed launcher manifest, same rules; nothing outside the install folder is touched |
| Finds Java 8 | `internal/java` | a configured path, the managed runtime, `JAVA_HOME`, then `PATH`; a 17 is reported, not used |
| Downloads Java when needed | `internal/java` | Eclipse Temurin 8 JRE from the Adoptium API, verified against the SHA-256 in the same document |
| Prepares Minecraft | `internal/mc` | Mojang's 1.8.9 metadata, Forge's own launch profile, every library, native and asset — each checked against the digest its publisher states |
| Builds the command line | `internal/mc/build.go` | the profile's own argument template, substituted per token so paths with spaces survive |
| Starts the game | `internal/launch` | `javaw.exe`, output copied into the launcher log, exit code reported; the game is never stopped by the launcher — its lifetime is its own |

Everything runs in Go behind the Wails boundary: `Start` returns immediately and
the work reports through events, so the window never freezes.

## One press of Play

`Start` is the one button, and `internal/play` is the whole of what it does:

```
1. java       Java 8, downloaded on Windows when the machine has none
2. client     the Nebula client mod, installed or updated
3. integrity  the installed client hashed against its checksum manifest
4. prepare    Minecraft, Forge, libraries, natives, assets, arguments
5. launch     javaw.exe, then the process is watched in the background
```

| What the player sees | Where it comes from |
| --- | --- |
| the stage — `Java 8`, `Клиент`, `Целостность`, `Minecraft 1.8.9`, `Запуск` | `internal/play`'s stage names, translated by `frontend/dist/app.js` |
| one bar that never goes backwards | each step's share of one hundred percent, not a measurement: Java 20, client 22, integrity 6, Minecraft 46, launch 6 |
| the download speed and the time left | the bytes the steps report, measured by one clock, smoothed; a step that reports no length shows neither |
| the banner, with the step's own sentence | `launcher:error`, with the failed step as the code |

A Cancel stops the run **between** steps, and a step that is cancelled inside a
component leaves a `.part` file that the next run replaces. The second press runs
the same five steps: each component skips what is on disk and verified, so the
second press downloads nothing — `internal/client` compares the record and the jar
digest, `internal/mc` checks every file it wrote, `internal/java` finds the
managed runtime.

The sequence is tested as a sequence, not as five functions: `internal/play`'s
tests assert the order, the one bar, what a failure and a cancel do, and — with
the real `internal/client` over a real HTTP server — that the second press makes
no request at all. A real Minecraft launch is the one thing they cannot cover;
`docs/BUILD.md` lists the manual Windows steps.

## The window

One window, a sidebar and six pages. The sidebar is the navigation
(`Home`, `News`, `Versions`, `Skins`, `Settings`, `About`) and the profile at the
bottom; the pages are the launcher itself.

| Page | What it shows | Where it comes from |
| --- | --- | --- |
| Home | the launch block: the mark, the client version, Minecraft and Forge, Java, one button, the progress with its stage, speed and time left, and the error banner with its action | `launcher:state`, `launcher:progress`, `launcher:error` |
| Home | four cards: client, integrity, Java, game folder, each with its value, its detail and the one action it has | the same state |
| News | the notes, version and date of the two published releases | `CheckClientUpdates`, `CheckLauncherUpdates` — the signed manifests |
| Versions | launcher, client, Minecraft, Forge and Java with what is installed | the same state |
| Skins | the connection to Nebula Skins with its code, the model, a real 3D preview on a canvas and the last twenty skins | `launcher:skins`, `SkinsConnect`, `SkinsRefresh`, `UploadSkin`, `DeleteSkin` |
| Settings | three groups: Game (name, memory, folder, Minecraft), Launcher (language, launcher updates, startup facts), Advanced (Java, logs, diagnostics) | `Set*`, `Refresh`, `OpenFolder`, `CheckIntegrity` |
| About | the mark, the version table and the folders | the same state |

Every control in that table calls a method that exists. There is no button that
opens nothing, no table of technical messages, and no page that invents data:
`News` is the signed manifests' own notes, and `Versions` is what the state
already reports. `Settings → Launcher → Language` is a real preference — it is
written into `launcher.json` next to the game folder and the player name, so the
window opens in it next time.

The window is hand-written HTML, CSS and JS with no build step and no framework.
It loads nothing from the network: no CDN, no font, no Bootstrap. The animations
— page entry, section switch, the launch button's four states, the progress and
the toasts — are short CSS transitions, and `prefers-reduced-motion` turns them
off. Below 1020px the sidebar collapses to icons, the cards fall to two columns,
and nothing scrolls sideways.

## Nebula Skins

The Skins page is the launcher's own connection to the Nebula Skins service,
which is a **second, separate session**: the Microsoft sign-in stays the one the
game launches with, and no Microsoft token is ever sent to it.

| Step | Where | What happens |
| --- | --- | --- |
| Connect | `SkinsConnect` | `POST /v1/link/start` with the Minecraft UUID and name the launcher's own chain proved, and its loopback `return` address; the page shows the code and that address |
| Wait | the poll | `GET /v1/link/{state}` every two seconds, until the site confirms, the code expires or the player cancels |
| Confirmed | `internal/skins` | the pair is kept in `skins.dat` under the same protector as `accounts.dat`, and the profile and the last skins follow |
| Set a skin | `UploadSkin` | the window reads the PNG itself and hands its bytes over as a data URL; Go checks 64×64 or 64×32 and 64 KiB, then `POST /v1/me/skin` |
| Delete | `DeleteSkin` | `DELETE /v1/me/skin`; the file stays in the history |
| Refresh | `SkinsRefresh` | `GET /v1/me` and `GET /v1/me/skins` |

The preview is a real box model drawn on a canvas: every face of every box is
the texture's own rectangle, mapped with the UV layout of a 64×64 skin (head,
hat, body, jacket, two arms, two legs and their second layers) or the legacy
64×32 one, and turned by the pointer. A skin reaches the page as a `data:` URL
from Go, so the page loads nothing and
`internal/config`'s `TestTheWindowWorksOffline` still holds.

No token reaches the window and the page holds none. One operation runs at a
time, because two rotations of the same refresh token would end the session: an
upload, a refresh and the poll are serialised, and the poll skips a tick rather
than waiting behind the player's own button.

## The mark, in the executable and on the shortcuts

The launcher ships the original `frontend/dist/logo.png` — not a redrawn one —
and the Windows icon is generated from it by `cmd/nebula-icon` through
`wails.json`'s `preBuildHooks`. The hook is not optional decoration: Wails
itself writes `build/windows/icon.ico` only when the file is absent, and when it
is absent it draws its own mark, which is how `Nebula.exe` kept showing the
Wails W.

```bash
go run ./cmd/nebula-icon -src frontend/dist/logo.png -out build/windows/icon.ico   # 16…256
go run ./cmd/nebula-icon -verify -src frontend/dist/logo.png -out build/windows/icon.ico
go run ./cmd/nebula-icon -verify-pe build/bin/Nebula.exe -ico build/windows/icon.ico
```

`-verify` compares every frame's pixels with the PNG, so a valid icon with the
wrong picture is refused; `-verify-pe` then proves that those exact frames
reached the executable, which is what the taskbar, the file list and the
shortcut draw — the installer points each shortcut at `Nebula.exe` itself, so
fixing the executable's icon fixes the shortcuts too. The build job runs both,
after `wails build`.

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

Both manifest URLs and the Microsoft application are baked in at build time:

```bash
wails build -ldflags "-X github.com/nebula-client/launcher/internal/config.LauncherManifestURL=… \
                      -X github.com/nebula-client/launcher/internal/config.ClientManifestURL=… \
                      -X github.com/nebula-client/launcher/internal/config.MicrosoftClientID=ff21113e-815a-4837-bd33-5b32978c4e19"
```

## Layout

```
.
├── main.go                 Wails bootstrap, window, embedded frontend
├── app.go                  the UI boundary: bound methods, events, state machine
├── frontend/dist/          hand written HTML/CSS/JS, no build step
├── cmd/nebula-icon/        the PNG → ICO tool the build runs, and its checks
├── internal/
│   ├── archive/            safe zip extraction (traversal, bombs, symlinks)
│   ├── brandicon/          the Windows icon: every frame, and the check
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
│   ├── play/               the one-click sequence: its order, one bar, its speed
│   ├── release/            manifest fetch + verification, package download
│   ├── settings/           launcher.json (game folder, player, memory)
│   ├── shell/              open a folder with the desktop's handler
│   └── verify/             SHA-256, SHA-1, Ed25519
└── docs/
    ├── ARCHITECTURE.md     the subsystems and why they are split this way
    ├── AUTH.md             the Microsoft sign-in, the registration and DPAPI
    ├── BUILD.md            building, testing, releasing
    ├── CONTRACT.md         the agreement with the installer and the client
    └── CONTRACT-SKINS.md   the agreement for Nebula Skins: identity, API, limits
```

## What the launcher will not do

* No Microsoft password is ever stored, and no token leaves the process except
  into Minecraft's own command line: the refresh token is encrypted with Windows
  DPAPI, and the window only ever sees the name, the UUID and the face. The
  game is launched as a real Microsoft account that owns Minecraft Java
  Edition; there is no offline profile.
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
| Microsoft OAuth application | registered: `Nebula-Client`, client ID `ff21113e-815a-4837-bd33-5b32978c4e19`, public client, redirect `http://localhost`, no secret. The launcher signs in with it; the separate Minecraft Services approval (docs/AUTH.md) is not in the repository |
| Nebula Skins: the service, its MySQL, its storage | the service is built (`skins/` in the installer repository) and this launcher is its client; `SkinsBaseURL` is the distribution server's own address and gateway port plus `/api/skins`, so the API is a path on the product's existing address and needs no host or DNS record of its own. The site session that confirms a code does not exist yet (below) |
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
(install → skip → tamper), the offline UUID, and the whole sequence in
`internal/play` — the five steps in order, one bar, a failure and a cancel, and a
second press with the real client installer that makes no HTTP request at all.

The Skins client is tested the same way: one attempt from the code to a
confirmed pair, the pair in the vault and not in its readable bytes, a renewal
after a refusal, upload and delete with the history's own two answers, a
sign-out that removes the file, an unreachable service that is not a success, an
address that is not https, and the file the window hands over — a data URL that
is not a PNG, a file above 64 KiB, an image that is not 64×64 or 64×32, and the
loopback callback's own page, which carries no session.

What they do not cover is a real Minecraft launch: that needs Windows and a GPU,
so it is a manual step and `docs/BUILD.md` says what to look at.

## License

Apache License 2.0 — see [LICENSE](LICENSE).
