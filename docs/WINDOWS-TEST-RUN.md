# Running Nebula on Windows 11 — what to set, and what to look at

This is the short checklist for the first real run. Nothing in this repository
claims it has been done: every step needs a Windows 11 x64 machine, a Microsoft
account and a network. The complete list, including HUD, ClickGUI, recovery and
update cases, is `cpp/docs/MANUAL-TESTING-WINDOWS.md`.

## 1. What to install, in order

1. `Nebula-Setup.exe` (the installer) → `<install>`, default
   `%LOCALAPPDATA%\Nebula\Client`. It puts `Nebula.exe`, `NebulaUpdater.exe`
   and the modules there and checks each file's SHA-256.
2. Start `Nebula.exe` from that folder. **Do not move the DLLs away from it**:
   the bootstrap loads them with the DLL search restricted to its own folder.

## 2. `launcher.json`

The file lives in `%LOCALAPPDATA%\Nebula\launcher.json` (`host().path("data")`).
The launcher writes it itself and never invents a value in it; the two fields it
cannot know are below. This is the document to start from:

```json
{
  "memoryMB": 2048,
  "windowWidth": 854,
  "windowHeight": 480,
  "language": "en",
  "gameDir": "%APPDATA%\\.nebula",
  "javaPath": "",
  "jvmArgs": "",
  "animations": true,
  "mode": "stein",
  "skipIntegrity": false,
  "skinsBaseUrl": "https://nebula.xyz.ci/api/skins",
  "clientReleaseUrl": "https://installer.nebula.xyz.ci:39079/client/stable/client-manifest.json",
  "clientKey": "<CLIENT_PUBKEY, base64, exactly as the variable holds it>",
  "launcherReleaseUrl": "https://installer.nebula.xyz.ci:39079/launcher/stable/launcher-manifest.json",
  "launcherKey": "",
  "accounts": []
}
```

* `launcherKey` and `clientKey` may be left out or empty: the build embeds the
  same **public** Ed25519 key for both (32 bytes, base64, the one the installer's
  keyring carries as `launcher-release-1`), so a build with no settings verifies
  a release of either component. The value is a constant in
  `cpp/Nebula/Modules/Core/core.cpp`, not repeated here. A build that names
  another key in its settings still trusts that one instead.
* `javaPath` is written by the launcher after **Install Java 25**; leave it empty
  on the first start. The game runs on Java 25, not Java 8.
* `mode` is always `stein`: the launcher prepares Minecraft 1.8.9 on Stein Loader
  and reads an older settings value of `forge-optifine` as the same thing.

### Where `clientKey` came from

It is the value of the Nebula-Client repository's **variable** `CLIENT_PUBKEY`
(Settings → Secrets and variables → Actions → **Variables**). The same key is now
embedded in the launcher and the installer, so it only has to be set here when
the release is signed with a different pair.

`CLIENT_SIGNING_KEY` is the matching private key and **stays in GitHub Secrets**.
It is not needed by the installer, the launcher, the client, a log or an artefact,
and nothing in this repository reads it.

If `clientKey` is empty, the client update refuses with "this build has no client
release address and key, so a release cannot be verified" — that is the honest
answer, not a failed check.

## 3. A run, in the order the launcher does it

| Step | What you should see | What to write down if it differs |
| --- | --- | --- |
| Home, no Java 25 | The Java 25 row says "Not found", with **Install Java 25** and **Choose…** | the sentence, and whether the buttons were there |
| **Install Java 25** | The bar names `java`; Stein's Java 25 runtime is downloaded, its SHA-256 checked and unpacked into `<gamedir>\versions\1.8.9-SteinLoader\runtime`; the row then names the version and path | the stage it stopped at, `launcher.log` |
| Start the launcher again | Java 25 is found without a download; `launcher.json` has `javaPath` | the path in the file |
| **Sign in with Microsoft** | The system browser opens Microsoft's page, then the player's name and "Minecraft Java Edition" | the sentence Core gave |
| **Check for an update** (client) | The window keeps drawing while the manifest is fetched; then either "up to date" or a version | the message, and the URL it used |
| **Install client** | The bar names `client`; the package is validated as a Stein mod and copied to `versions\1.8.9-SteinLoader\nebula\NebulaClient.jar`; `.nebula\client.json` appears; `mods/` does not change | the stage it stopped at |
| **Play** | `java` (only if it was removed), `client`, `integrity`, `prepare`, `launch`; the boot classes appear in `versions\1.8.9-SteinLoader\nebula\boot`; the game starts | the stage, and the command line from `launcher.log` with the token redacted |
| In the game | The Nebula main menu, `RSHIFT` opens the compact menu, **Mods** opens the ClickGUI, `RCONTROL` opens the HUD editor, the HUD draws as plain text by default, settings survive a relaunch | what did not appear |
| Look at `mods/` | No `NebulaClient*` and no `steinloader*`/`steinbridge*`/`steingfx*` jar; the player's own mods are untouched | every file there that looks like ours |
| Quit the game | Home names the last launch, its mode, client, exit code and duration | the values |
| **Update the launcher** | `NebulaUpdater.exe` starts, the launcher exits, the files are replaced, and it starts at the new version | whether it started again, and `.nebula-update.json` |
| Interrupt an update (kill it while `NebulaUpdater.exe` runs) | The next start is the version it had, with `.nebula-backup` still there | the files that were left |
| Settings → Launcher → **Repair the installation** | The launcher closes, `NebulaUpdater.exe --repair` rewrites only mismatched files and starts the launcher again | the confirmation, and which files it reported |
| Settings → Launcher → **Roll back the last update** | The backup is put back and the launcher starts again | whether `.nebula-backup\backup.json` existed |
| Settings → Launcher → **Uninstall the launcher** | Nebula closes, its files and `.nebula-update.json` are removed, the game folder and `mods/` stay, and it does not start again | what was removed and what stayed |
| Skins | Connect, the code, `/v1/me`, set a skin, remove, disconnect | the answer the Skins service gave |
| Servers | Add a favourite, **Check all**, the player count and latency of each | the answer for a server that is offline |

## 4. What is not proved by CI

Everything in the table above. CI compiles the C++ tree for Windows x64, runs
`ctest`, the modules' own vectors, the updater's apply/repair/rollback/uninstall
vectors and the embedded-runtime vectors, and checks the package; it never signs
in, never shows the window, never downloads the Stein installer and never starts
Minecraft. Treat a green run as proof of compilation, the contract checks and
the packaging only; the HUD, ClickGUI and recovery controls stay manual until a
person runs them on Windows.

## 5. Where the secrets are, and where they are not

| Secret | Where it lives | Never in |
| --- | --- | --- |
| `CLIENT_SIGNING_KEY` | GitHub Secrets of `Nebula-Client` | this repository, the launcher, the installer, a log, an artefact |
| `LAUNCHER_SIGNING_KEY` | GitHub Secrets of `Nebula-Launcher` | the same |
| the Microsoft refresh token | the DPAPI vault of one Windows user, `%LOCALAPPDATA%\Nebula\vault\account-<uuid>` | a settings file, a log, an artefact |
| the Skins session | the same vault, its own entry | the same |

The launcher package contains the modules and their manifest, nothing else; a
vault entry is not a file that can be copied to another machine, and a token is
redacted in the launch command line the log records.
