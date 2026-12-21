# Nebula on a clean Windows 11 machine — end-to-end procedure

**Status: prepared, not executed.** No Windows 11 desktop or VM was available
when this file was written, so every step below is **pending** until a person
runs it and records the evidence. Nothing here is a test result.

This procedure closes the gap left by CI: CI builds the Windows executables,
runs the Linux `ctest` vectors and checks the package, but it never opens the
window, downloads Java 25, runs Stein's installer or starts Minecraft. The
short checklist is [WINDOWS-TEST-RUN.md](../../docs/WINDOWS-TEST-RUN.md) and the
full expected outcomes are in
[MANUAL-TESTING-WINDOWS.md](MANUAL-TESTING-WINDOWS.md).

## 1. Reproducible clean environment

Use a virtual machine (Hyper-V on Windows 11 Pro/Enterprise, VMware or
VirtualBox) so the baseline can be restored byte for byte.

| Item | Value |
| --- | --- |
| Guest | Windows 11 x64, 22H2 or later, English (United States), fully updated |
| Hardware | 4 vCPU, 8 GB RAM, 60 GB disk, UEFI, one NAT network adapter |
| User | fresh local **standard** user `e2e` (not administrator), no Microsoft account linked in Windows; the launcher uses its own Microsoft sign-in |
| Display | virtual display at 1920 × 1080; 100 % scaling; no remote desktop session during the graphics checks |
| Shared folders | none; no host folder is mapped into the guest |
| Snapshot | take `win11-clean-baseline` before installing anything; restore it for every repeat run |
| Time | clock synced; record the date, time and time zone in the evidence |
| Software baseline | no Java 25, no `.minecraft`, no Stein Loader, no `%APPDATA%\.nebula`, no `%LOCALAPPDATA%\Nebula`, no OptiFine, no Forge |

In an elevated PowerShell on the clean guest, record the baseline and confirm
the clean state. These commands only read:

```powershell
winver
Get-ComputerInfo | Select-Object WindowsProductName, WindowsVersion, OsBuildNumber, OsArchitecture
whoami
$env:USERNAME
Get-Command java -ErrorAction SilentlyContinue
Test-Path "$env:APPDATA\.nebula"
Test-Path "$env:LOCALAPPDATA\Nebula"
Test-Path "$env:USERPROFILE\.minecraft"
```

Expected: `Get-Command java` finds nothing; the three `Test-Path` calls return
`False`. If a Java 8 or Java 17 happens to be present, that is a separate case
(see the Java refusal row of the manual checklist); the baseline has none.

Check that WebView2 is installed (Windows 11 ships it):

```powershell
Get-ItemProperty 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}' -ErrorAction SilentlyContinue
```

Check the release endpoints the build will use (exact defaults from
`Nebula.Core` and the installer's README):

```powershell
Invoke-WebRequest -Method Head 'https://installer.nebula.xyz.ci:39079/client/stable/client-manifest.json' -UseBasicParsing
Invoke-WebRequest -Method Head 'https://installer.nebula.xyz.ci:39079/launcher/stable/launcher-manifest.json' -UseBasicParsing
Invoke-WebRequest -Method Head 'https://installer.nebula.xyz.ci/installer/stable/NebulaInstaller.exe' -UseBasicParsing
```

Each must answer 200. Record the status code, `Last-Modified`/`ETag` when
present and the date. If an endpoint is unreachable, stop and record that; do
not invent a manifest or edit the signed files.

### What to put on the VM

1. **Launcher package** from the commit under test: the `build/windows` folder
   the `cpp` workflow's `build` job assembles (`Nebula.exe`,
   `NebulaUpdater.exe`, every `Nebula.*.dll` module, the Qt 6.7.3 runtime and
   its import closure, `platforms\qwindows.dll`, `tls\*.dll` if Qt carries them,
   the C++ runtime DLLs, `manifest.json`, `SHA256SUMS`). CI uploads no Actions
   artifacts, so build it with the workflow's steps on a Linux/Debian build
   host or reproduce those steps, then copy the folder to
   `C:\NebulaE2E\launcher-package` on the guest. Do not edit `SHA256SUMS`.
2. **Installer** `NebulaInstaller.exe`, built from the Nebula-Installer commit
   under test (`wails build -platform windows/amd64` per its `docs/BUILD.md`,
   with the icon steps) or the verified release asset whose SHA-256 you record.
   Put it in `C:\NebulaE2E\NebulaInstaller.exe`.
3. **Client release**: the signed client manifest and `NebulaClient.steinmod`
   behind the endpoint above. If the test uses another signed release, set
   `clientReleaseUrl` and `clientKey` in
   `%LOCALAPPDATA%\Nebula\launcher.json` before first use; never set a token.
4. **Test script** `Verify-EmbeddedRuntime.ps1` from
   `cpp/tools/windows-e2e/Verify-EmbeddedRuntime.ps1`, copied to
   `C:\NebulaE2E\verify\Verify-EmbeddedRuntime.ps1`.

Record the SHA-256 of every file copied into `C:\NebulaE2E\Downloads` and the
commit SHA of each repository in the evidence folder.

## 2. Exact test procedure

Create an evidence folder on the guest, for example
`C:\NebulaE2E\evidence\run-01`, and write every screenshot, log and note
there. Use `run-01`, `run-02`, … for repeats after restoring the snapshot.

### A. Install the launcher

1. Run `C:\NebulaE2E\NebulaInstaller.exe`.
2. Install to the default folder `%LOCALAPPDATA%\Nebula\Client`
   (`C:\Users\e2e\AppData\Local\Nebula\Client`); do not add or change anything
   inside the installation folder by hand. Record the installer version and
   its progress screens.
3. Check `%LOCALAPPDATA%\Nebula\Client`: `Nebula.exe`, `NebulaUpdater.exe`,
   the `Nebula.*.dll` modules, `manifest.json`, `SHA256SUMS` and
   `.nebula\install.json` are present; the shortcuts and the Apps & features
   entry exist. Run the file check from the test script section A later.
4. Start `Nebula.exe`. Expected: the window opens, the rail shows Home, News,
   Versions, Servers, Skins, Settings and About, and the log
   `%LOCALAPPDATA%\Nebula\logs\launcher.log` names every loaded module.
   Take a screenshot of the Home page.

### B. Clean Java 25 install through the window

1. Open **Settings → Game**. Under **Java 25**, record what the row says before
   the install (on the clean guest it must say it is not found and offer
   **Install Java 25** and **Choose…**).
2. Press **Install Java 25** (or press Play and let the `java` stage do it) and
   record every stage name and percentage.
3. Expected: Stein's Java 25 runtime is downloaded from the official release,
   its SHA-256 is checked, it is unpacked into
   `<gamedir>\versions\1.8.9-SteinLoader\runtime` and `java.exe -version`
   reports 25. `%LOCALAPPDATA%\Nebula\launcher.json` records `javaPath`.
   Record the progress screenshots and the Java version line.
4. Still in **Settings → Game**, set the **Game folder** to
   `C:\NebulaE2E\game` with **Browse** (create the empty folder first).
   Expected: `launcher.json` records that path and the folder card shows it.
5. Quit and restart the launcher. Expected: Java 25 is still found with no
   download, and the game folder is remembered.

### C. Install the embedded client from the window

1. On Home or Versions, press **Install client**. If nothing was checked yet,
   the launcher starts the signed release check first; press it again when the
   release is listed, as the status bar says.
2. Record the client stage and the `%LOCALAPPDATA%\Nebula\logs\launcher.log`
   lines. Expected: the `.steinmod` is downloaded, its SHA-256 and manifest
   are checked, it is validated as `steinmod.json` with id `nebula` and entry
   `com.nebula.client.Nebula` and carrying the Stein Loader Boot classes, and
   it is copied to
   `C:\NebulaE2E\game\versions\1.8.9-SteinLoader\nebula\NebulaClient.jar`.
3. Check `<gamedir>\.nebula\client.json`: it names
   `versions/1.8.9-SteinLoader/nebula/NebulaClient.jar`, the package SHA-256
   and the installed jar's SHA-256. Check that `mods/` has not been created or
   changed by the install.
4. Expected: `mods/` contains no `NebulaClient*` and no Stein Loader/Bridge/GFX
   jar; the client is inside the runtime folder.

### D. Prepare Stein Loader and launch Minecraft 1.8.9

1. Press **Play** and record every stage and percentage
   (`java`, `client`, `integrity`, `prepare`, `launch`). Expected: the launcher
   fetches Mojang's 1.8.9 metadata, libraries, natives and assets; runs Stein's
   official installer (`SteinLoader-Installer.jar --cli --mc <gamedir> --ram 3
   --mods keep --lang en`) with the Java 25 runtime; writes
   `versions\1.8.9-SteinLoader\1.8.9-SteinLoader.json` and its jar; extracts
   `Boot.class` and `Boot$Result.class` into
   `versions\1.8.9-SteinLoader\nebula\boot`; and starts Minecraft 1.8.9.
2. Wait for the main menu. Expected: the **Nebula main menu** (not the vanilla
   menu), and `%LOCALAPPDATA%\Nebula\logs\launcher.log` has the `launch:` line
   with `-Dsteinbridge.gfx.api=opengl`, `dev.xavier.stein.bridge.launch.Main`
   and a `-cp` whose first entry is `versions\1.8.9-SteinLoader\nebula\boot`
   ahead of `steinloader` and the game jar; the session token is `<redacted>`.
   Take a screenshot of the main menu.
3. Leave the game running for the next section.

### E. In-game: RSHIFT, ClickGUI, HUD and OpenGL

1. Press `RSHIFT`. Expected: the compact Nebula menu opens with the mark,
   **Mods**, the HUD editor pencil and the version. Press `RSHIFT` again and
   confirm it closes.
2. Open the menu → **Mods**. Expected: the ClickGUI opens as one panel with the
   category rail, the module card grid and the search field; a card's switch
   toggles its module; Esc closes the panel. Take screenshots of the menu and
   the ClickGUI.
3. Open a world (or create a test world). Expected: the HUD draws over the
   game as plain text by default (no plate behind each element), and the game
   does not crash. Take a screenshot of the HUD.
4. Press `RCONTROL` (or the menu's pencil). Expected: the HUD editor opens
   with the element rail and switches; select an element, drag it, resize it
   with the corner handle, nudge it with the arrow keys, use RESET and
   DEFAULTS; Esc saves and closes it with no editor frame left. Take
   before/after screenshots.
5. Toggle the global **HUD background** in the client settings, then turn it
   off. Expected: one graphite surface behind every enabled HUD element when
   on, text only when off.
6. Confirm the backend: `launcher.log` names `-Dsteinbridge.gfx.api=opengl`,
   there is no Vulkan flag (`-Dsteinbridge.gfx.api=vulkan` absent) and no
   Vulkan renderer line in `latest.log`; record the renderer line from
   `latest.log` (it should name OpenGL / Stein GFX, not Vulkan).
7. Quit the game normally. Expected: Home shows the last launch time, mode,
   client version, exit code and duration. Restart the launcher and confirm
   HUD placement, module state and settings persisted.

### F. Automation after the first successful launch

With the game closed, run the read-only verifier from the test script folder:

```powershell
powershell -ExecutionPolicy Bypass -File C:\NebulaE2E\verify\Verify-EmbeddedRuntime.ps1 `
  -InstallDir "$env:LOCALAPPDATA\Nebula\Client" `
  -GameDir 'C:\NebulaE2E\game' `
  -EvidenceDir 'C:\NebulaE2E\evidence\run-01\verify'
```

Every check must print `PASS`. It verifies the launcher files and
`SHA256SUMS`, the Stein profile, Java 25, the embedded client jar and its
entries (no `net/minecraft/` classes), the boot classes, `.nebula\client.json`,
`mods/` containing no separate Nebula or Stein jar, `launcher.json`, and the
OpenGL line in `launcher.log`, then copies the logs and listings into
`EvidenceDir`. A `FAIL` is a finding: save the whole evidence folder.

### G. Settings save and offline prepared launch

1. **Settings save**: change Memory to 4 GB, the game window to 1280 × 720 and
   a JVM argument (`-XX:+UseG1GC`), press **Apply** for each; restart the
   launcher and confirm the values survived in the window and in `launcher.json`.
   Add `-Dsteinbridge.gfx.api=vulkan` to the JVM arguments and launch: the
   `launch:` line must carry exactly one `-Dsteinbridge.gfx.api=opengl` and no
   Vulkan flag. Remove that test argument afterwards.
2. **Offline prepared launch**: with a prepared installation and a healthy
   client, disable the VM's network adapter, start `Nebula.exe` and press
   **Play**. Expected: the run does not stop at the client stage; it proceeds
   through `integrity`, `prepare` and `launch` from what is on disk and the
   game starts. Record the stages. Re-enable the network afterwards.

### H. Launcher update, repair, rollback and uninstall

Use the Settings → Launcher tab for the recovery controls; every dialog is
part of the evidence (take a screenshot before choosing Yes).

1. **Update**: with a newer launcher release published and a newer version
   than the installed build, press **Check for an update**, then **Update the
   launcher**. Expected: the confirmation/state names the package; the package
   downloads, its SHA-256 is checked, `NebulaUpdater.exe` starts, the launcher
   closes, the files are replaced, `.nebula-update.json` names the new version
   and `.nebula-backup\backup.json` holds the replaced files, and the launcher
   restarts by itself at the new version. If no newer release is published,
   record the check's sentence and mark this step blocked, not passed.
2. **Repair**: press **Repair the installation** after a release check (if no
   check was run, the status bar asks for one first; record that sentence and
   press it again after the check). Read the confirmation; on Yes confirm the
   launcher closes, `NebulaUpdater.exe --repair` runs and the launcher starts
   again. To prove a repair really rewrites only a mismatched file, first back
   up and modify a copy of one launcher file that is not running, e.g. append a
   byte to `Nebula.Skins.dll`, record its SHA-256, then repair and verify it
   matches `SHA256SUMS` again while `mods/`, worlds and screenshots are
   unchanged.
3. **Rollback**: after an update that left a backup, press **Roll back the
   last update**, read the confirmation and confirm: the backup is put back and
   the launcher starts again at the previous version. With no backup, press
   it and confirm the status bar says there is no backup and the window stays
   open.
4. **Uninstall**: place `C:\NebulaE2E\game\mods\KeepMe.jar`, a test file under
   `saves\KeepWorld\` and `screenshots\KeepShot.png`, and record the SHA-256 of
   `config\nebula\settings.json`; press **Uninstall the launcher**, read the
   confirmation and confirm. Expected: Nebula closes and does not start again;
   its own files and `.nebula-update.json` are removed (record whether
   `NebulaUpdater.exe` was still reported as staying, and why); the game
   folder, `mods\KeepMe.jar`, the world, the screenshot and
   `config\nebula\settings.json` are untouched.
5. If the test also covers the installer's own maintenance screen (Repair /
   Remove), record it separately; it is not a substitute for the launcher's
   recovery controls.

### I. Result record

Copy this table into the evidence folder and fill it only after running the
steps. Leave `PENDING` where a step was not run.

| Check | Result | Evidence |
| --- | --- | --- |
| Clean baseline and endpoints | PENDING | baseline.txt, endpoint headers |
| Installer installs the launcher | PENDING | installer screenshots, `SHA256SUMS` |
| Java 25 installed and verified | PENDING | java row, `javaPath`, `java -version` |
| Client installed inside the runtime | PENDING | `NebulaClient.jar`, `client.json`, verify output |
| Stein Loader installed, Minecraft 1.8.9 starts | PENDING | progress screens, main-menu screenshot |
| No Nebula/Stein jars in `mods/` | PENDING | `mods.txt`, verify output |
| RSHIFT compact menu and Mods → ClickGUI | PENDING | screenshots |
| HUD rendered and editor works | PENDING | screenshots, `latest.log` |
| OpenGL backend, no Vulkan flag | PENDING | `launcher.log`, `latest.log` |
| Settings save and Vulkan argument override | PENDING | screenshots, `launcher.json`, `launch:` line |
| Offline prepared launch | PENDING | progress screens, `launcher.log` |
| Update, repair, rollback, uninstall | PENDING | confirmation screenshots, `.nebula-backup`, `.nebula-update.json`, preserved files |

Any manual test row not run on a real Windows 11 desktop stays `PENDING`.
