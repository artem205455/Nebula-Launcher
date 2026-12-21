# Go → C++ parity

The Go and Wails launcher (`artem205455/Nebula-Launcher-Legacy`, read only) is
the behavioural reference for this rewrite. This table is the whole of its
user-facing work, one row per behaviour, with the C++ code that carries it and
what proves it. A row is **done** only when the C++ code does the work — not an
interface, not a stub, not a `TODO` — and the last column says what verifies it:
`CI` is the Debian runner (the native build with `-Werror`, CTest, and
`Nebula.exe --selftest`, which loads every module through the C ABI), `Win` is
the Windows x64 cross-build in the same workflow, and `manual` is
[MANUAL-TESTING-WINDOWS.md](MANUAL-TESTING-WINDOWS.md), which is the list a
person runs on a real Windows 11 machine. No automated test of the window or of
a real sign-in exists, and none is claimed.

Statuses: **done**; **partial** — the code exists but a listed part does not;
**not started** — nothing yet, and the module answers `NEBULA_E_NOT_FOUND`.

## Account (Microsoft)

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| PKCE verifier and challenge (RFC 7636) | `internal/account/oauth.go` | `Nebula.Auth` `pkce` | done | CI (RFC 7636 vector) |
| Authorize URL on the consumers authority | `internal/account/oauth.go` | `Nebula.Auth` `authorize.url` | done | CI |
| Loopback listener, state check, `access_denied` | `internal/account/oauth.go` | `Nebula.Auth` `loopback.start/wait/stop` | done | CI |
| Code → tokens, refresh, `invalid_grant` | `internal/account/oauth.go` | `Nebula.Auth` `token.exchange`, `token.refresh` | done | CI (fixtures) |
| Xbox Live user token | `internal/account/chain.go` | `Nebula.Auth` `chain` | done | CI (fixtures) |
| XSTS (`XErr` 2148916233, 2148916238) | `internal/account/chain.go` | `Nebula.Auth` `chain` | done | CI (fixtures) |
| Minecraft login, entitlement, profile | `internal/account/chain.go` | `Nebula.Auth` `chain` | done | CI (fixtures) |
| Token vault (DPAPI, atomic, one entry per account) | `internal/account/store.go`, `protect_windows.go` | `Nebula.Security` `vault.*`, `Nebula.Core` `account-<uuid>` | done | CI (`selftest`), manual |
| Sign in, cancel, sign out, switch, avatar | `app.go` (`SignIn`…`SwitchAccount`, `applyAvatar`) | `Nebula.Core` `account.*`; the face is drawn from the profile's own skin URL | done | Win, manual |
| Session renewal, including before a launch | `app.go` (`ensureSession`) | `Nebula.Core` `account.refresh` and the renewal `run.start` does first | done | Win, manual |

## Nebula Skins

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| Link start and poll | `internal/skins/skins.go`, `callback.go` | `Nebula.Skins` `link.start`, `link.poll`; `Nebula.Core` `skins.connect` polls every 2 s | done | CI, manual |
| `/v1/me`, current skin, history | `internal/skins/client.go` | `Nebula.Skins` `me`, `skins.list`; `Nebula.Core` `skins.refresh` | done | CI, manual |
| Upload (classic/slim), delete | `internal/skins/upload.go`, `client.go` | `Nebula.Skins` `skin.set`, `skin.delete`; `Nebula.Core` `skins.upload`, `skins.delete` | done | CI (PNG checks), manual |
| Skin file by digest → data URL | `internal/skins/client.go` | `Nebula.Skins` `skin.image` | done | CI |
| Refresh and logout of the Skins session | `internal/skins/client.go` | `Nebula.Skins` `session.refresh`, `session.logout`; `Nebula.Core` `skins.disconnect` | done | CI, manual |
| Capes: catalog, set, remove | `internal/skins/client.go` | `Nebula.Skins` `cape.list/set/delete` | done | CI |
| `nebula.json` the mod reads | `internal/skins/skins.go` | `Nebula.Skins` `client.write/remove`; `Nebula.Core` `sync_skins` | done | CI, manual |
| Connect, cancel, disconnect, upload from the window | `app.go` (`SkinsConnect`…) | `Nebula.Core` `skins.*`, the Skins page of `Nebula.UI` | done | Win, manual |

## Minecraft, Forge, Java, OptiFine

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| Java 8 discovery by starting the runtime | `internal/java/java.go` | `Nebula.Minecraft` `java.find`, `Nebula.Core` `discover_java` | done | CI (`selftest`) |
| Java 8 download from Adoptium, SHA-256, unpack | `internal/java/java.go` | `Nebula.Minecraft` `java.install` | done | CI, manual |
| Maven coordinate → path | `internal/mc/version.go` | `Nebula.Minecraft` `library.path` | done | CI |
| Argument template expansion | `internal/mc/build.go` | `Nebula.Minecraft` `arguments.expand` | done | CI |
| Mojang version list, `1.8.9` metadata, SHA-1 | `internal/mc/prepare.go` | `Nebula.Minecraft` `mc.prepare` | done | CI, manual |
| Client jar | `internal/mc/prepare.go` | `Nebula.Minecraft` `mc.prepare` | done | CI, manual |
| Forge installer's own version profile | `internal/mc/prepare.go` | `Nebula.Minecraft` `mc.prepare`, `profile.merge` | done | CI (merge), manual |
| Libraries: rules, classifier, two repositories, SHA-1 | `internal/mc/prepare.go`, `version.go` | `Nebula.Minecraft` `mc.prepare` | done | CI (rules), manual |
| Natives: `META-INF/` and `extract.exclude` left out | `internal/mc/prepare.go` | `Nebula.Minecraft` `mc.prepare`, `Nebula.Network` `zip.extract` `skip` | done | CI, manual |
| Assets: index, objects, size then SHA-1 | `internal/mc/assets.go`, `prepare.go` | `Nebula.Minecraft` `mc.prepare` | done | CI, manual |
| Progress shares 2/3/40/5/50, one monotonic bar | `internal/mc/prepare.go` | `Nebula.Minecraft` `mc.prepare` → `mc:progress`; Core publishes the bar | done | CI (shares) |
| Cancel between two files | `internal/play/play.go` | `Nebula.Minecraft` `mc.cancel`, `Nebula.Core` `run.cancel` | done | CI |
| Launch command line, token redacted in the log | `internal/mc/build.go` | `Nebula.Minecraft` `launch.command` | done | CI |
| Start the game as the signed-in account | `internal/launch/launch.go`, `process_windows.go` | `Nebula.Core` run step (`CreateProcessW`) | done | Win, manual |
| Mode: Forge, or Forge + OptiFine | `internal/mc/mode.go` | `Nebula.Core` settings `mode`, `sync_optifine` before every run | done | Win, manual |
| OptiFine install from the file the player saved | `internal/optifine/optifine.go` | `Nebula.Minecraft` `optifine.install` | done | CI (name and jar checks), manual |
| OptiFine removal in plain Forge mode | `internal/optifine/optifine.go` | `Nebula.Minecraft` `optifine.remove`, `Nebula.Core` `sync_optifine` | done | CI, manual |
| Profile remove (`versions/` folder only) | `internal/mc/prepare.go` (`RemovableProfile`) | `Nebula.Minecraft` `profile.remove` | done | CI, manual |

## The client package

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| Installed client status and jar | `internal/client/client.go` | `Nebula.Minecraft` `client.check`, `Nebula.Core` `discover_client` | done | CI |
| Install a published package, record it | `internal/client/client.go` | `Nebula.Minecraft` `client.install`, `Nebula.Storage` `record.save` | done | CI (Win build), manual |
| Integrity pass over the package's files | `internal/install/integrity.go`, `client.Verify` | `Nebula.Minecraft` `check_files`: every file of `nebula-files.json` hashed, with missing, changed, extra, an unreadable manifest and a path outside the game folder told apart; `Nebula.Core` carries the counts and the sentence | done | CI (six vectors in `selftest`), manual |
| "Start anyway" after a mismatch | `app.go` (`ForceStart`) | `Nebula.Core` settings `skipIntegrity`, the window's banner | done | Win, manual |
| Install record (`<gamedir>/.nebula/client.json`) | `internal/install/state.go` | `Nebula.Storage` `record.load/save`, `Nebula.Minecraft` `client.install` | done | CI |

## Window, state and settings

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| One state document for the window | `app.go` (`State`, `Bootstrap`, `Refresh`) | `Nebula.Core` `state`, `refresh`; `Nebula.UI` renders it | done | Win, manual |
| Settings: memory, window, JVM, language, animations, game folder, mode, skipIntegrity | `internal/settings/settings.go`, `app.go` setters | `Nebula.Storage` `settings.*`, `Nebula.Core` `settings.get/set` | done | CI (clamps, refusal), manual |
| Favourites: add, remove, list, ping every one | `internal/servers/servers.go`, `ping.go` | `Nebula.Storage` `servers.*`, `Nebula.Network` `ping`, `Nebula.Core` `servers.*` | done | CI (`selftest`), manual |
| Launch history (last run, exit code, uptime) | `app.go` (`recordLaunch`, `recordExit`) | `Nebula.Core` `record_launch`, `run_watch`, state `lastLaunch` | done | Win, manual |
| Open a folder, open the OptiFine page | `internal/shell`, `app.go` | `Nebula.Core` `shell.open` (game, mods, logs, install, page, url) | done | Win, manual |
| Notifications and readable errors | `app.go` (`emit`, `fail`) | `Nebula.Core` `core:progress`, `core:state`, `core:error`, `core:exit`, `core:quit`; the banner, the status bar and the per-page hints of `Nebula.UI` | done | Win, manual |
| The five pages and every control | `frontend/dist` (3490 + 2680 + 916 lines) | `Nebula.UI` (Qt 6 Widgets), the design in `cpp/design` | done | Win, manual |

## Updates, repair, uninstall

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| Release manifest fetch and Ed25519 check | `internal/release/release.go`, `verify/verify.go` | `Nebula.Core` `update.check` over `Nebula.Security` `verify` | done | CI (`selftest`), manual |
| Client update check and install | `app.go` (`checkClientUpdates`, `runClientInstall`) | `Nebula.Core` `update.check`/`client.install`, `Nebula.Minecraft` `client.install` | done | CI, manual |
| Launcher update: download, verify, staging, replace, rollback | `internal/install/update.go`, `selfupdate/selfupdate.go` | `Nebula.Core` `update.apply` → `NebulaUpdater.exe` | done | CI (`--selftest`), manual |
| Retired-file sweep after an update | `internal/install/update.go` (`SweepRetired`) | `NebulaUpdater.exe` (the record's own file list) | done | CI, manual |
| Repair (re-apply what does not match) | `Nebula-Installer/internal/installer/health.go` | `Nebula.Core` `update.repair` → `NebulaUpdater.exe --repair` (checked by `--selftest`) | done | CI (`--selftest`), manual |
| Rollback to the last backup | `selfupdate/selfupdate.go` | `Nebula.Core` `update.rollback` → `NebulaUpdater.exe --rollback` (checked by `--selftest`) | done | CI (`--selftest`), manual |
| Uninstall that keeps worlds, mods and screenshots | `Nebula-Installer/internal/uninstall` | `Nebula.Core` `update.uninstall` → `NebulaUpdater.exe --uninstall` (checked by `--selftest`; the installer owns the folder) | done | CI (`--selftest`), manual |
| The window closes for the updater and the launcher comes back | `app.go` (`emit`, `QuitApp`), Wails restart | `Nebula.UI` `core:quit` subscription; `NebulaUpdater.exe` starts `Nebula.exe` after apply, repair and rollback | done | CI compile, manual |

## Shared plumbing

| Behaviour | Go source | C++ code | Status | Verified by |
| --- | --- | --- | --- | --- |
| Version comparison | `internal/version/version.go` | `shared/text.cpp` (`compare_versions`, `is_newer`) | done | CI |
| SHA-1, SHA-256, SHA-512, CRC-32 | `internal/*` digests | `shared/hash.cpp` | done | CI (FIPS 180-4, RFC 3174, IEEE CRC-32) |
| Ed25519 verification | `internal/verify/verify.go` | `shared/hash.cpp` | done | CI (RFC 8032 TEST 1) |
| Base64 (vault bytes, skin PNG) | `internal/skins` helpers | `shared/text.cpp` | done | CI (`selftest`) |
| HTTPS, resumed downloads, ZIP | `internal/download`, `internal/archive` | `Nebula.Network` `http.*`, `download`, `zip.*` | done | CI (`selftest`) |
| Log to `logs/launcher.log`, rotated | `internal/logx/logx.go` | `Engine` log (4 MB rotation) | done | CI |
| Paths: install, data, config, cache, logs, game | `internal/paths/paths.go` | `Engine` `host.path`, `Nebula.Storage` `path` | done | CI |
| Settings JSON (`launcher.json`) | `internal/settings/settings.go` | `Nebula.Storage` `settings.*` | done | CI |

## Counts

| Area | Rows | Done | Partial | Not started |
| --- | --- | --- | --- | --- |
| Account | 10 | 10 | 0 | 0 |
| Nebula Skins | 8 | 8 | 0 | 0 |
| Minecraft, Forge, Java, OptiFine | 17 | 17 | 0 | 0 |
| Client package | 5 | 5 | 0 | 0 |
| Window, state and settings | 7 | 7 | 0 | 0 |
| Updates, repair, uninstall | 6 | 6 | 0 | 0 |
| Shared plumbing | 8 | 8 | 0 | 0 |
| **Total** | **61** | **61** | **0** | **0** |

Every row is implemented. What verifies them is named in the last column, and
none of it is a claim that the product was run against Microsoft, Mojang or the
Skins service: those are the checks in
[MANUAL-TESTING-WINDOWS.md](MANUAL-TESTING-WINDOWS.md), and they are the
owner's.

What no row above covers, because no repository has it: the **Nebula Account
panel**. `Nebula.Core` answers `not_configured` for it, exactly as the Go
launcher did, because the panel's adapter (`docs/NEBULA-
ACCOUNT-INTEGRATION.md`) does not exist in any build.
