# Manual tests on Windows 11

These are the checks a person runs on a real Windows 11 x64 machine. Nothing in
this repository claims they passed: CI builds the tree, runs the modules' own
vectors and checks the C ABI, and everything below needs a Microsoft account, a
real network and a window on a screen.

## 0. The package to test

The `build` job assembles the package in `build/windows` — both EXEs, the
modules, the Qt runtime and everything it imports, its platform and TLS plugins,
the C++ runtime, `manifest.json` and `SHA256SUMS` — and proves it complete in
place. It uploads nothing to Actions Artifacts, so the run page shows the
checks and the file list, not a download.

To test on Windows, build the same folder with the commands in the README's
Build section and the `build` job's steps in `.github/workflows/cpp.yml`:
cross-compile the tree with mingw-w64 against Qt 6, copy the Qt runtime and the
import closure next to the launcher, write `manifest.json` and `SHA256SUMS`.
Copy that folder into **one folder with no spaces in its path**, for example
`C:\NebulaTest`, and check that it holds:

| File | What it is |
| --- | --- |
| `Nebula.exe` | the launcher, with the installer's Nebula mark embedded as a Windows icon resource |
| `Nebula.Security.dll`, `Nebula.Network.dll`, `Nebula.Storage.dll` | digests, HTTPS and ZIP, the records |
| `Nebula.Auth.dll`, `Nebula.Skins.dll`, `Nebula.Minecraft.dll` | the Microsoft chain, the Skins API, the game |
| `Nebula.Core.dll`, `Nebula.UI.dll` | the coordinator, the window |
| `NebulaUpdater.exe` | the replacement the launcher cannot do to itself, carrying the same icon resource |
| `Qt6Core.dll`, `Qt6Gui.dll`, `Qt6Widgets.dll`, `Qt6Network.dll` | the Qt the window is built against |
| the DLLs those four import (`zlib1.dll`, `libpcre2-16-0.dll`, `libssl-3-x64.dll`, `libcrypto-3-x64.dll`, …) | Qt's own dependencies, from the same Qt tree: the workflow copies the whole closure, so the list depends on the Qt build and is whatever `SHA256SUMS` names |
| `platforms\qwindows.dll` | the Qt platform plugin, in a `platforms` folder **beside** `Nebula.exe` |
| `tls\*.dll` | the Qt TLS backends, in a `tls` folder beside `Nebula.exe`: without one the window cannot fetch a skin over https |
| `libstdc++-6.dll`, `libgcc_s_seh-1.dll`, `libwinpthread-1.dll` | the C++ runtime every module was compiled with |
| `manifest.json`, `SHA256SUMS` | what the bootstrap verifies, and the digests of the files above |

Nothing is installed by these tests: the folder is the launcher. A missing
`platforms\qwindows.dll` is a window that cannot open ("This application failed
to start because no Qt platform plugin could be initialized"), which is itself
worth writing down. Run the launcher as the same Windows user every time: the
vault is protected by DPAPI for that user, and another account cannot read it.

CI compares every frame embedded in both EXEs with the ICO rasterised from the
product's `cpp/design/logo.svg`, byte for byte. On Windows, also look at both files in
Explorer's large-icon view, in Properties → General and on the taskbar while
the launcher runs: all three must show the purple-and-blue Nebula sparkle, not a default
Windows icon. The window title bar and the sidebar use the same mark.

The log's folder opens from Settings → Launcher → Logs, and the file itself is
`%LOCALAPPDATA%\Nebula\logs\launcher.log`: it is what makes a failure
explainable, so keep it with any report.

## 1. The launcher starts

| Step | Expected |
| --- | --- |
| Double-click `Nebula.exe` | The window opens in a second: graphite surface, blue accents, a narrow rail on the left with seven drawn icons (Home, News, Versions, Servers, Skins, Settings, About) and the account at its foot |
| Look at the rail | The page that is open has the cyan bar on the left of its icon and a rounded highlight; hovering another icon lights it |
| Click each icon | The page changes with a short fade; the icon that is now current is the only one with the bar |
| Drag the window narrower than about 1060 px | The rail becomes 84 px and its labels and the account card disappear, leaving the icons; the page keeps its padding and nothing is clipped |
| Drag it wider than about 1340 px | The four Home tiles are in one row; between about 1050 and 1340 px they are two by two, and below that one under another |
| Drag it to the smallest size it allows (940 × 600) | No horizontal scrollbar, no half a card, no text cut in the middle of a word |
| Turn **Smooth transitions** off in Settings → Launcher → Interface, change page | The page appears at once, without the fade |
| Look at the log | `%LOCALAPPDATA%\Nebula\logs\launcher.log` names the install folder, the manifest version and every module it loaded |
| Start it a second time | "Nebula is already running." and nothing else happens |
| Rename `Nebula.Core.dll`, start again | A dialog names the missing module and offers `Nebula-Setup.exe`; the launcher does **not** open half a window |
| Put the file back, start again | The window opens normally |

## 2. Microsoft sign-in and the game folder

| Step | Expected |
| --- | --- |
| Home → **Sign in with Microsoft** | The system browser opens Microsoft's own page; the launcher says it is waiting |
| Sign in with an account that owns Minecraft Java Edition | The window shows the player's name, the face drawn from the skin, and "Minecraft Java Edition" |
| Sign in with an account that does **not** own the game | The account row says the account does not own Minecraft Java Edition, and Play refuses with that sentence |
| Sign in, then **Cancel** while the browser is open | The attempt ends with "the sign-in was cancelled"; no account is stored |
| Close the launcher and start it again | The account is still there (the refresh token renews the chain without a browser) |
| **Sign out** | The account is gone from the window, and `%LOCALAPPDATA%\Nebula\vault\account-<uuid>` is gone |
| Sign in with two accounts, use the switcher | The game launches as the account that is active; the switcher is still filled after a restart because the names are saved in `launcher.json` and the sessions are in the vault |
| A licence service that issues tickets: **Play** | The game starts: the product is free, and no ticket and no `<gamedir>\.nebula\licence.json` stand between the button and the game |
| Revoke anything in a service, then **Play** | The game starts, because no service decides whether a launch happens |
| Take every seat of an account with other devices, then **Play** | The game starts, because no seat limits a launch |
| Stop every Nebula service, then **Play** | The game starts: a catalogue that cannot be reached leaves the game's own skins |
| Rename `Nebula.Skins.dll`, then **Play** | The launch is refused and the missing module is named |
| **Sign out** | The account is gone; the game's own cosmetics are drawn, and nothing else changes |
| Use the switcher to another account | The account changes and the next launch is that account's |
| A Nebula Account: its nickname and its password | The account line names that nickname, and `%LOCALAPPDATA%\Nebula\vault\account-<offline uuid>` exists |
| A wrong password, and a nickname no account holds | One refusal under the form: the service's own sentence, and no session |
| A Nebula Account and a Microsoft account with one nickname | Two entries in the switcher and two sessions, and the type of the active one decides the cosmetics |
| Switch from the Nebula Account to the Microsoft one, and back | Each launch starts as its own identity, and `<gamedir>\.nebula\nebula.json` names that account's type |
| **Play** as a Nebula Account | The game starts in Minecraft's own offline mode, as the nickname's UUID, and no Microsoft sign-in is asked |
| Restart the launcher with a Nebula Account signed in | The account is still there, and **Play** starts without asking for the password again |
| **Sign out** with a Nebula Account, then start the game | `<gamedir>\.nebula\nebula.json` is gone, and the game draws its own skin |

## 3. Java 25, Minecraft 1.8.9 and Stein Loader

| Step | Expected |
| --- | --- |
| A machine with no Java 25: Settings → Game → Java 25 | The row says "Not found" with the sentence Core gave, and both **Install Java 25** and **Choose…** are offered |
| **Install Java 25** | The bar names the java step while Stein's official Windows x64 Java 25 runtime is downloaded, its SHA-256 checked and unpacked into `<gamedir>\versions\1.8.9-SteinLoader\runtime`; the row then names the runtime and its path |
| Look at `launcher.json` after that | `javaPath` names the `java.exe` of that runtime, and starting the launcher again finds Java 25 without a download |
| **Choose…**, pick a Java 25 `java.exe` | The path is checked by starting it, saved, and the row shows its version; picking a Java 17 or Java 8 says Minecraft 1.8.9 on Stein Loader needs Java 25, names the version it found, and saves nothing |
| Settings → Game → Java 25 → **Find again** | The state is recomputed without a download |
| Watch the bar during a run | Stage names and a percentage that never moves backwards; **Cancel** stops it between two files |
| After the first run, press **Play** again | Nothing is downloaded twice: the files are checked, not fetched |
| Home with no Java 25 installed → **Play** | The run installs Java 25 first (stage `java`), then the client and the profile, and the game starts; the same button and the same bar are used, and **Cancel** stops it |
| Look at the game folder | `versions/1.8.9/1.8.9.json`, `versions/1.8.9/1.8.9.jar` (the player's own vanilla files), `versions/1.8.9-SteinLoader/1.8.9-SteinLoader.json`, `versions/1.8.9-SteinLoader/1.8.9-SteinLoader.jar`, `versions/1.8.9-SteinLoader/runtime/`, `versions/1.8.9-SteinLoader/natives/`, `libraries/dev/xavier/stein/…` (Stein Bridge and Stein Loader), `libraries/…` (Mojang, LWJGL), `assets/` |
| Look at `mods/` after the first Play | Nothing the launcher installed: no `NebulaClient*`, and no `steinloader*`, `steinbridge*` or `steingfx*` jar — the embedded client and Stein live in the runtime, see section 5 |
| Corrupt one library file (append a byte) and press **Play** | The file is replaced, and the launch still works |
| Corrupt `versions/1.8.9/1.8.9.json` and press **Play** | The metadata is fetched again from Mojang and the launch continues |
| Delete `versions/1.8.9-SteinLoader/` and press **Play** | Stein's official installer runs again and writes the profile and the runtime; the launch continues |
| Disconnect the network and press **Play** on a prepared installation | The game starts from what is on disk |

## 4. Launching the game, the HUD and the ClickGUI

| Step | Expected |
| --- | --- |
| The game starts | Minecraft 1.8.9 on Stein Loader (Bridge 0.1.38, Loader 0.2.4) with the Nebula main menu, and with no separate client jar in `mods/` |
| Look at the command line in `launcher.log` (the access token is redacted) | Java 25, main class `dev.xavier.stein.bridge.launch.Main`, `-Dsteinbridge.gfx.api=opengl`, `--enable-native-access=ALL-UNNAMED`, the ZGC heap flags, and a `-cp` whose first entry is `versions\1.8.9-SteinLoader\nebula\boot`, followed by Stein Loader, the libraries and the game jar; no `mods\NebulaClient*` and no `mods\Stein*` entry |
| Look at `versions\1.8.9-SteinLoader\nebula\boot\dev\xavier\stein\loader\` | `Boot.class` and `Boot$Result.class` are there, extracted from `NebulaClient.jar` |
| In a world | The HUD is drawn over the game as plain text by default (no plate behind each element), the interface is drawn through Stein GFX over OpenGL, and the game does not switch to Vulkan |
| Press `RSHIFT` | The compact Nebula menu opens: the mark, Mods, the HUD editor pencil and the version; `RSHIFT` again closes it |
| Open the menu → **Mods** | The ClickGUI opens: one panel, the category rail on the left, a grid of module cards and the search field; a card's switch toggles its module, and Esc closes the panel |
| Open the HUD editor (`RCONTROL` or the menu's pencil) | The editor opens: the rail lists every HUD element with its switch, clicking selects it, dragging moves it, the corner handle resizes it and the arrow keys nudge it; RESET/DEFAULTS work and Esc saves; no editor frame stays once the editor is closed |
| Settings → Launcher → Interface → **Smooth transitions** off/on | ClickGUI cards, page changes and HUD editor transitions follow the setting and do not freeze at a low frame rate |
| Toggle **HUD background** in the client settings | One graphite surface appears behind every enabled HUD element at once; turning it off returns every element to text only |
| Toggle FPS in the ClickGUI, move a HUD element, quit and relaunch | The module states, HUD positions, scales and settings persisted |
| Close the launcher while the game runs | Minecraft keeps running |
| Quit the game, look at Home | "Last launch" shows the time, the mode, the client version, the exit code and the duration |
| Set the game window to 1280 × 720 in Settings → Game and launch | The game's window is that size |
| Set the memory to 4 GB and launch | The game receives `-Xmx4096M` (the log shows the command line with the token redacted) |
| Add `-XX:+UseG1GC` to the JVM arguments and launch | The switch is passed after the launcher's own flags, and the launch still names `-Dsteinbridge.gfx.api=opengl` |
| Add `-Dsteinbridge.gfx.api=vulkan` to the JVM arguments and launch | The launcher replaces it: the command line carries exactly one `-Dsteinbridge.gfx.api=opengl`, no Vulkan flag, and the game renders through OpenGL and Stein GFX |
| Type `-cp something.jar` in the JVM arguments | The launcher refuses it and says the class path is its own |
| Press **Play**, then **Cancel** while the bar is moving | The preparation stops between two files, the state says it was cancelled, Play is available again; while the game itself runs there is no Cancel, because the game is the player's own process |

## 5. The embedded runtime and `mods/`

| Step | Expected |
| --- | --- |
| Home → Client → **Install client** before any Play | `versions\1.8.9-SteinLoader\nebula\NebulaClient.jar` and `<gamedir>\.nebula\client.json` are written; the install does not create or change anything in `mods/` |
| Look at `.nebula\client.json` | It names `versions/1.8.9-SteinLoader/nebula/NebulaClient.jar`, the package SHA-256 and the installed jar's SHA-256; with a healthy jar the client tile says it is installed |
| Put an old `NebulaClient.steinmod`, an old `NebulaClient-1.0.0.jar`, `SteinBridge-0.1.38.jar` and your own `othermod-1.0.jar` in `mods/`, then press **Install client** (or Play) | The three launcher-owned files are removed from `mods/`; `othermod-1.0.jar` stays untouched |
| Put `NebulaClient.steinmod` or `SteinBridge-0.1.38.jar` back in `mods/` and press **Check the files** | The client check reports `0 changed, 0 missing and 1 extra in the client package`, and the integrity row names `mods/<file> is a separate Nebula/Stein file in mods/`; **Install client** or the next Play's client step removes it |
| Delete `versions\1.8.9-SteinLoader\nebula\boot` and press **Play** | The boot classes are extracted again from `NebulaClient.jar` before the game starts, and the class path still puts `boot` first |
| Delete `NebulaClient.jar` and press **Play** | The client is downloaded again into the runtime by the client stage; nothing is written into `mods/` |
| Versions → **Remove profile** | `versions\1.8.9-SteinLoader/` and `libraries\dev\xavier\stein\` are gone; `mods/`, worlds, screenshots and the client settings are untouched |

## 6. The client

| Step | Expected |
| --- | --- |
| Home → Client → **Install client** with no release configured | The status bar says no client release is configured; nothing is downloaded and nothing is invented |
| With a client manifest and key configured (a release build) | The package is downloaded, its SHA-256 checked, validated as a Stein mod (`steinmod.json`, `com/nebula/client/Nebula.class`, the Stein Loader Boot classes, no game classes), and copied to `versions\1.8.9-SteinLoader\nebula\NebulaClient.jar`; `<gamedir>\.nebula\client.json` is written and `mods/` is not changed |
| Corrupt the installed `NebulaClient.jar` by hand, then **Check the files** | The client tile says the client is broken, the integrity row shows the mismatch, and it names the embedded client SHA-256 |
| Press **Play** after that | The client stage checks the signed release, sees the jar is not healthy, downloads the package again and reinstalls it before the game starts |
| Delete `NebulaClient.jar` and press **Check the files** | The client tile says it is not installed and the integrity row says the embedded client is not in the Stein runtime |

## 7. Servers

| Step | Expected |
| --- | --- |
| Servers → add `play.example.com` | The favourite appears; the file `%LOCALAPPDATA%\Nebula\servers.json` holds it |
| **Check all** | Every favourite is queried; a server that answers shows players/max, version and latency; one that does not shows the reason |
| Add the same address twice | "already in the favourites" |
| Remove a favourite | It disappears and its last status with it |
| Close and restart the launcher | The list is there, and the statuses are re-checked when you ask again |
| Restart the launcher, look at the list before checking | Every favourite says "not checked", not "offline with 0 players" |

## 8. Nebula Skins

| Step | Expected |
| --- | --- |
| Skins → **Connect** without a Microsoft account | The launcher refuses with "sign in with Microsoft first" |
| **Connect** with an account signed in | A code and an address are shown; the linking page is opened in the browser |
| Confirm the code on the site | The page switches to connected by itself (the poll runs every two seconds), and the current skin is drawn from the service |
| **Cancel** while the code is waiting | The attempt stops and the page offers Connect again |
| **Choose a PNG** (64×64 classic) and **Set the skin** | The skin is uploaded, the preview and the history show it, and the game draws it after a restart |
| Choose a 32×32 PNG | The launcher refuses it: a skin is 64×64 or 64×32 |
| Choose Slim, and upload a slim skin | The model is sent as `slim`, and the service's answer is what the page shows |
| **Remove the skin** | The current skin is cleared on the service; the history keeps every earlier file |
| Click an entry in the history | Its preview is drawn in the page |
| `<gamedir>/.nebula/nebula.json` | It names the Nebula UUID and the API base after a connection |
| **Disconnect** | The pair is removed from the vault, the file in the game folder is removed, and the Microsoft account is untouched |
| Restart the launcher while connected | The page shows the current skin without asking anything: the pair is read from the vault |

## 9. Settings and the records

| Step | Expected |
| --- | --- |
| Change the game folder, restart | The new folder is used, and `%LOCALAPPDATA%\Nebula\launcher.json` holds it |
| Language | English only in this build; the saved value survives a restart but no Russian strings are shipped yet |
| Turn animations off, restart | The setting survives |
| Look at `%LOCALAPPDATA%\Nebula\launcher.json` | It holds the memory, the window, the game folder, the language, the last launch and the account UUID — and **no token** |
| Look at `%LOCALAPPDATA%\Nebula\vault\` | One DPAPI file per account and one for the Skins pair; none of them readable as JSON in a text editor |
| Open the log from Settings → Launcher | Explorer opens the folder with `launcher.log` in it |
| Open the launcher folder from Settings → Launcher | Explorer opens the folder holding `Nebula.exe` |
| Settings → Launcher → **Check for an update** with no release configured | "this build has no launcher release address and key", and nothing is downloaded |

## 10. The launcher's own update, repair, rollback and uninstall

| Step | Expected |
| --- | --- |
| Settings → Launcher → **Check for an update** with no release configured | "this build has no launcher release address and key", and nothing is downloaded |
| With a manifest and key configured, and a newer version published | The card names the new version, and **Update the launcher** becomes visible |
| Press **Update the launcher** | The package is downloaded and its SHA-256 checked; `NebulaUpdater.exe` starts, the launcher closes, the files are replaced and the launcher starts again at the new version |
| Interrupt the replacement (make one target file read-only) | The updater restores every file it had replaced from `.nebula-backup`, and the launcher starts at the version it had |
| Settings → Launcher → **Repair the installation** after a release check | The confirmation says the launcher closes and the game folder is not touched; on Yes the package is downloaded and checked, `NebulaUpdater.exe --repair` runs, and the launcher starts again with every mismatched file rewritten |
| **Repair the installation** before any release check | The status bar says the launcher release is being checked and to press Repair again when it is listed; nothing closes |
| **Roll back the last update** with a backup present | The confirmation says the backup is restored and the launcher starts again; on Yes the backup is put back and the launcher starts again |
| **Roll back the last update** with no backup | The status bar says "there is no backup to roll back to…", and the window stays open |
| **Uninstall the launcher** | The confirmation says the game folder, worlds, mods, screenshots and the client's settings are kept; on Yes Nebula closes, its own files and update record are removed, and it does not start again |
| `NebulaUpdater.exe --rollback --install <install>` | The backup is put back |
| `NebulaUpdater.exe --repair --package <zip> --install <install>` | Every file that does not match the package is written again; the ones that match are untouched |
| `NebulaUpdater.exe --uninstall --install <install>` | `Nebula.exe`, the modules, `NebulaUpdater.exe` (after it exits) and the record are removed; the game folder, its worlds, `mods/`, `screenshots/` and `resourcepacks/` are untouched |
| `NebulaUpdater.exe --selftest` | Every vector passes: the ZIP reader, the extraction, the path refusals, the record, apply over an existing installation, a wrong digest refused by apply and repair, rollback with and without a backup, and uninstall with and without a record against temporary folders |

## 11. What must never happen

* A password form drawn by the launcher: the password is typed on Microsoft's
  page, in the browser.
* A token in the window, in a log, in an event or in `launcher.json`.
* A file taken from a third-party mirror: Mojang's metadata, the libraries,
  the assets and the Stein installer and Java 25 runtime come from their own
  official hosts.
* A separate Nebula Client jar or `.steinmod`, or a Stein Loader, Bridge or GFX
  jar, put into `mods/` by the launcher: the runtime provides all of them and
  `mods/` belongs to the player.
* A Forge, OptiFine or Vulkan launch: the game runs on Stein Loader with Stein
  GFX on OpenGL.
* "Offline, 0/0 players" for a server that did not answer.
* A launch that skips a step it could not do and starts the game anyway.
* An uninstall that touches the game folder.
