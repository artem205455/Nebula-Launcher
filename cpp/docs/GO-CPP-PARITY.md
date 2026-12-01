# Go → C++ parity

The Go and Wails launcher (`artem205455/Nebula-Launcher-Legacy`, read only) is
the behavioural reference for this rewrite. This table is the whole of its
user-facing work, one row per behaviour, with the C++ code that carries it and
what proves it. A row is **done** only when the C++ code does the work — not an
interface, not a stub, not a `TODO`.

Statuses: **done** — implemented and exercised by CI (a module `selftest`, a
CTest vector, or the C ABI check); **partial** — the code exists but a listed
part of the row does not; **not started** — nothing yet, and the module answers
`NEBULA_E_NOT_FOUND` rather than a false success.

## Account (Microsoft)

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| PKCE verifier and challenge (RFC 7636) | `internal/account/oauth.go` | `Nebula.Auth` `pkce` | done | `selftest`, RFC 7636 vector |
| Authorize URL on the consumers authority | `internal/account/oauth.go` | `Nebula.Auth` `authorize.url` | done | `selftest` (URL shape) |
| Loopback listener, state check, `access_denied` | `internal/account/oauth.go` | `Nebula.Auth` `loopback.start/wait/stop` | done | `selftest` |
| Code → tokens, refresh, `invalid_grant` | `internal/account/oauth.go` | `Nebula.Auth` `token.exchange`, `token.refresh` | done | fixtures |
| Xbox Live user token | `internal/account/chain.go` | `Nebula.Auth` `chain` | done | fixtures |
| XSTS (`XErr` 2148916233, 2148916238) | `internal/account/chain.go` | `Nebula.Auth` `chain` | done | fixtures |
| Minecraft login, entitlement, profile | `internal/account/chain.go` | `Nebula.Auth` `chain` | done | fixtures |
| Token vault (DPAPI, atomic, one entry per account) | `internal/account/store.go`, `protect_windows.go` | `Nebula.Security` `vault.*` (DPAPI) | done | `selftest` |
| Sign in / cancel / sign out / switch, avatar | `app.go` (`SignIn`…`SwitchAccount`, `applyAvatar`) | `Nebula.Core` `account.*` | **not started** | — |
| Session renewal before a launch | `app.go` (`ensureSession`) | `Nebula.Core` run step | **not started** | — |

## Nebula Skins

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| Link start and poll | `internal/skins/skins.go`, `callback.go` | `Nebula.Skins` `link.start`, `link.poll` | done | `selftest` |
| `/v1/me`, current skin, history | `internal/skins/client.go` | `Nebula.Skins` `me`, `skins.list` | done | `selftest` |
| Upload (classic/slim), delete | `internal/skins/upload.go`, `client.go` | `Nebula.Skins` `skin.set`, `skin.delete` | done | PNG checks in `selftest` |
| Skin file by digest → data URL | `internal/skins/client.go` | `Nebula.Skins` `skin.image` | done | `selftest` |
| Refresh / logout of the Skins session | `internal/skins/client.go` | `Nebula.Skins` `session.refresh`, `session.logout` | done | `selftest` |
| Capes: catalog, set, remove | `internal/skins/client.go` | `Nebula.Skins` `cape.list/set/delete` | done | `selftest` |
| `nebula.json` the mod reads | `internal/skins/skins.go` | `Nebula.Skins` `client.write/remove` | done | `selftest` |
| Connect / cancel / disconnect / upload from the window | `app.go` (`SkinsConnect`…) | `Nebula.Core` `skins.*` | **not started** | — |

## Minecraft, Forge, Java

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| Java 8 discovery by starting the runtime | `internal/java/java.go` | `Nebula.Minecraft` `java.find` | done | CTest `nebula-selftest` |
| Java 8 download from Adoptium, SHA-256, unpack | `internal/java/java.go` | `Nebula.Minecraft` `java.install` | done | `selftest` vectors, CI build |
| Maven coordinate → path | `internal/mc/version.go` | `Nebula.Minecraft` `library.path` | done | `selftest` |
| Argument template expansion | `internal/mc/build.go` | `Nebula.Minecraft` `arguments.expand` | done | `selftest` |
| Mojang version list, `1.8.9` metadata, SHA-1 | `internal/mc/prepare.go` | `Nebula.Minecraft` `mc.prepare` | done | `selftest` (stages, rules), CI build |
| Client jar | `internal/mc/prepare.go` | `Nebula.Minecraft` `mc.prepare` | done | as above |
| Forge installer's own version profile | `internal/mc/prepare.go` | `Nebula.Minecraft` `mc.prepare`, `profile.merge` | done | `selftest` (merge) |
| Libraries: rules, classifier, two repositories, SHA-1 | `internal/mc/prepare.go`, `version.go` | `Nebula.Minecraft` `mc.prepare` | done | `selftest` (rules) |
| Natives: unpack with `META-INF` and `extract.exclude` left out | `internal/mc/prepare.go` | `Nebula.Minecraft` `mc.prepare` | done | `selftest` (stages) |
| Assets: index, objects, size then SHA-1 | `internal/mc/assets.go`, `prepare.go` | `Nebula.Minecraft` `mc.prepare` | done | `selftest` (stages) |
| Progress shares 2/3/40/5/50, one monotonic bar | `internal/mc/prepare.go` | `Nebula.Minecraft` `mc.prepare` + `mc:progress` | done | `selftest` (shares) |
| Cancel between two files | `internal/play/play.go` | `Nebula.Minecraft` `mc.cancel` | done | `selftest` (status) |
| Launch command line, token redacted in the log | `internal/mc/build.go` | `Nebula.Minecraft` `launch.command` | done | `selftest` |
| Start the game as the signed-in account | `internal/launch/launch.go`, `process_windows.go` | `Nebula.Core` run step (`CreateProcessW`) | done | `selftest` (plan) |
| Mode: Forge or Forge + OptiFine | `internal/mc/mode.go` | `Nebula.Core` settings `mode` | **not started** | — |
| OptiFine install from the file the player chose | `internal/optifine/optifine.go` | `Nebula.Minecraft` `optifine.*` | **not started** | — |
| OptiFine removal in plain Forge mode | `internal/optifine/optifine.go` | `Nebula.Minecraft` `optifine.*` | **not started** | — |
| Profile remove (`versions/` folder only) | `internal/mc/prepare.go` (`RemovableProfile`) | `Nebula.Core` `profile.remove` | **not started** | — |

## The client package

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| Installed client status and jar | `internal/client/client.go` | `Nebula.Minecraft` `client.check` | done | `selftest` |
| Install a published package, record it | `internal/client/client.go` | `Nebula.Minecraft` `client.install` | done | `selftest`, CI build |
| Integrity pass over the package's files | `internal/install/integrity.go`, `client.Verify` | `Nebula.Minecraft` `client.check`, `Nebula.Core` run step | partial: the jar is hashed; a package's whole file list is not | `selftest` |
| "Start anyway" after a mismatch | `app.go` (`ForceStart`) | `Nebula.Core` settings `skipIntegrity` | **not started** | — |
| Install record (`<gamedir>/.nebula/client.json`) | `internal/install/state.go` | `Nebula.Storage` `record.load/save` + `client.install` | done | `selftest` |

## Window, state and settings

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| One state document for the window | `app.go` (`State`, `Bootstrap`, `Refresh`) | `Nebula.Core` `state`, `refresh` (partial) | partial | `selftest` |
| Settings: memory, window, JVM, language, animations, game folder | `internal/settings/settings.go`, `app.go` setters | `Nebula.Storage` `settings.*`, `Nebula.Core` `settings.get/set` | partial: mode, skipIntegrity, client digest fields | `selftest` (clamps, refusal) |
| Favourites: add, remove, list, ping every one | `internal/servers/servers.go`, `ping.go` | `Nebula.Storage` `servers.*`, `Nebula.Network` `ping`, `Nebula.Core` `servers.*` | partial: add/remove/refresh in Core | `selftest` |
| Launch history (last run, exit code, uptime) | `app.go` (`recordLaunch`, `recordExit`) | `Nebula.Core` state `lastLaunch` | **not started** | — |
| Open a folder, open the OptiFine page | `internal/shell`, `app.go` (`OpenFolder`, `OpenOptiFinePage`) | `Nebula.Core` `shell.open` | **not started** | — |
| Notifications and readable errors | `app.go` (`emit`, `fail`) | `Nebula.Core` `core:progress`, `core:error` | partial: events emitted, window not built | `selftest` |
| The seven pages, every control | `frontend/dist` (3490 + 2680 + 916 lines) | `Nebula.UI` (Qt 6 Widgets), the design in `cpp/design` | **not started** | — |

## Updates, repair, uninstall

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| Release manifest fetch and Ed25519 check | `internal/release/release.go`, `verify/verify.go` | `Nebula.Security` `verify` (done), `Nebula.Core` `update.check` | partial: verification exists, the manifests do not | `selftest` |
| Client update check and install | `app.go` (`checkClientUpdates`, `runClientInstall`) | `Nebula.Core` `client.install` + `Nebula.Minecraft` | partial | `selftest` |
| Launcher self-update: download, verify, stage, replace, rollback | `internal/install/update.go`, `selfupdate/selfupdate.go` | `NebulaUpdater.exe` | **not started** | — |
| Retired-file sweep after an update | `internal/install/update.go` (`SweepRetired`) | `NebulaUpdater.exe` | **not started** | — |
| Repair (re-install what does not match) | `Nebula-Installer/internal/installer/health.go` | `NebulaUpdater.exe --repair` | **not started** | — |
| Uninstall that keeps worlds, mods, screenshots | `Nebula-Installer/internal/uninstall` | `NebulaInstaller.exe` (installer's own) | out of scope here | — |

## Shared plumbing

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| Version comparison | `internal/version/version.go` | `shared/text.cpp` (`compare_versions`, `is_newer`) | done | CTest |
| SHA-1, SHA-256, SHA-512, CRC-32 | `internal/*` digests | `shared/hash.cpp` | done | CTest (FIPS 180-4, RFC 3174, IEEE CRC-32) |
| Ed25519 verification | `internal/verify/verify.go` | `shared/hash.cpp` | done | CTest (RFC 8032 TEST 1) |
| HTTPS, resumed downloads, ZIP | `internal/download`, `internal/archive` | `Nebula.Network` `http.*`, `download`, `zip.*` | done | `selftest` |
| Log to `logs/launcher.log`, rotated | `internal/logx/logx.go` | `Engine` log (4 MB rotation) | done | CTest `nebula-selftest` |
| Paths: install, data, config, cache, logs, game | `internal/paths/paths.go` | `Engine` `host.path`, `Nebula.Storage` `path` | done | CTest |
| Settings JSON (`launcher.json`) | `internal/settings/settings.go` | `Nebula.Storage` `settings.*` | done | `selftest` |
| Seed of the client's own configuration | `internal/client/client.go` | `Nebula.Skins` `client.write` | done | `selftest` |

## Counts

| Area | Rows | Done | Partial | Not started |
| --- | --- | --- | --- | --- |
| Account | 9 | 7 | 0 | 2 |
| Nebula Skins | 8 | 7 | 0 | 1 |
| Minecraft, Forge, Java | 16 | 12 | 0 | 4 |
| Client package | 5 | 4 | 1 | 0 |
| Window, state and settings | 7 | 0 | 4 | 3 |
| Updates, repair, uninstall | 6 | 0 | 2 | 3 |
| Shared plumbing | 8 | 8 | 0 | 0 |
| **Total** | **59** | **38** | **7** | **13** |

What the remaining 20 rows need, in the order they block the product:

1. `Nebula.Core` `account.*` and `skins.*` — the window's sign-in, the switcher
   and the Skins page, over commands that already exist in `Nebula.Auth` and
   `Nebula.Skins`.
2. `Nebula.UI` — the Qt 6 Widgets window over `cpp/design`, the seven pages,
   every control calling a `Nebula.Core` command.
3. `Nebula.Core` `refresh`, `servers.add/remove/refresh`, `profile.*`,
   `update.check`, the launch history and `shell.open`.
4. `Nebula.Minecraft` `optifine.*` and the mode that removes it.
5. `NebulaUpdater.exe` — manifest, SHA-256, staging, replace, rollback,
   repair, and the retired-file sweep.
