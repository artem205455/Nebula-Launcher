# Manual tests on Windows 11

These are the checks a person runs on a real Windows 11 x64 machine. Nothing in
this repository claims they passed: CI builds the tree, runs the modules' own
vectors and checks the C ABI, and everything below needs a Microsoft account, a
real network and a window on a screen.

## 0. The package to test

The workflow's `build` job uploads one artefact, `nebula-cpp-windows`, on the
run's own page (Actions → the run → Artifacts). Unzip it into **one folder with
no spaces in its path**, for example `C:\NebulaTest`, and check that it holds:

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

CI compares every frame embedded in both EXEs with the ICO made from the
installer's `logo.png`, byte for byte. On Windows, also look at both files in
Explorer's large-icon view, in Properties → General and on the taskbar while
the launcher runs: all three must show the blue Nebula mark, not a default
Windows icon. The window title bar and the sidebar use the same mark.

The log's folder opens from Settings → Logs, and the file itself is
`%LOCALAPPDATA%\Nebula\logs\launcher.log`: it is what makes a failure
explainable, so keep it with any report.

## 1. The launcher starts

| Step | Expected |
| --- | --- |
| Double-click `Nebula.exe` | The window opens in a second: graphite surface, blue accents, a narrow rail on the left with five drawn icons (Home, Versions, Servers, Skins, Settings) and the account at its foot |
| Look at the rail | The page that is open has the cyan bar on the left of its icon and a rounded highlight; hovering another icon lights it |
| Click each icon | The page changes with a short fade; the icon that is now current is the only one with the bar |
| Drag the window narrower than about 1060 px | The rail becomes 84 px and its labels and the account card disappear, leaving the icons; the page keeps its padding and nothing is clipped |
| Drag it wider than about 1340 px | The four Home tiles are in one row; between about 1050 and 1340 px they are two by two, and below that one under another |
| Drag it to the smallest size it allows (940 × 600) | No horizontal scrollbar, no half a card, no text cut in the middle of a word |
| Turn **Smooth transitions** off in Settings, change page | The page appears at once, without the fade |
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

## 3. Java, Minecraft 1.8.9 and Forge

| Step | Expected |
| --- | --- |
| A machine with no Java at all: Home | The Java 8 tile says "Java 8 is not installed" with the sentence Core gave, and both **Install Java 8** and **Choose…** are offered |
| Home → **Install Java 8** | The bar names the java step and moves with the bytes actually transferred while Adoptium's Windows x64 JRE is downloaded; its SHA-256 is checked and the archive is unpacked into its own versioned folder under `%LOCALAPPDATA%\Nebula\runtime` (for example `jdk8u412-b08-jre`, named after the package); the tile then names the runtime and its path |
| Look at `launcher.json` after that | `javaPath` names the `java.exe` of that runtime, and starting the launcher again finds Java without a download |
| Press **Cancel** while Adoptium's JRE is being downloaded | The transfer stops within a moment rather than when the archive finishes; the partial `%LOCALAPPDATA%\Nebula\cache\<package>` stays on disk and the state says the run was cancelled |
| Press **Install Java 8** again after that cancel | The download resumes from the bytes already on disk, and the bar does not start again from 0 |
| Install Java 8 again once a newer Adoptium package exists | The new runtime lands in its own versioned folder, and the older `runtime\<package>` folder is removed unless a game is still using it |
| Home → Java 8 → **Choose…**, pick a Java 8 `java.exe` | The path is checked by starting it, saved, and the tile shows its version; picking a Java 17 says "Minecraft 1.8.9 needs Java 8, this is Java 17 (…)" and saves nothing |
| Settings → Java 8 → **Find again** | The state is recomputed without a download |
| Watch the bar during a run | Stage names and a per-cent that never moves backwards; **Cancel** stops it between two files |
| After the first run, press **Play** again | Nothing is downloaded twice: the files are checked, not fetched |
| Home with no Java installed → **Play** | The run installs Java 8 first (stage `java`), then the client and the profile, and the game starts; the same button and the same bar are used, and **Cancel** stops it |
| Look at the game folder | `versions/1.8.9/1.8.9.json`, `versions/1.8.9/1.8.9.jar`, `versions/1.8.9-forge/1.8.9-forge.json`, `libraries/`, `assets/`, `versions/1.8.9-forge/natives/` |
| Corrupt one library file (append a byte) and press **Play** | The file is replaced, and the launch still works |
| Corrupt `versions/1.8.9/1.8.9.json` and press **Play** | The metadata is fetched again from Mojang and the launch continues |
| Delete `versions/1.8.9-forge/` and press **Play** | The Forge profile is written again from the official installer's own `version.json` |
| Disconnect the network and press **Play** on a prepared installation | The game starts from what is on disk |

## 4. The game itself

| Step | Expected |
| --- | --- |
| The game starts | Minecraft 1.8.9 with Forge 11.15.1.2318, the Nebula main menu, and the mod's own file at `.nebula/client/1.8.9.jar` — with nothing of it in `mods/` |
| Close the launcher while the game runs | Minecraft keeps running |
| Quit the game, look at Home | "Last launch" shows the time, the mode, the client version, the exit code and the duration |
| Set the game window to 1280 × 720 in Settings and launch | The game's window is that size |
| Set the memory to 4 GB and launch | The game receives `-Xmx4096M` (the log shows the command line with the token redacted) |
| Add `-XX:+UseG1GC` to the JVM arguments and launch | The switch is passed after the launcher's own |
| Type `-cp something.jar` in the JVM arguments | The launcher refuses it and says the class path is its own |
| Press **Play**, then **Cancel** while the bar is moving | The preparation stops between two files, the state says it was cancelled, Play is available again; while the game itself runs there is no Cancel, because the game is the player's own process |

## 5. OptiFine

| Step | Expected |
| --- | --- |
| Settings nothing; Versions → installation **Forge + OptiFine** | The OptiFine card says it is not installed yet, and that the launcher downloads it from optifine.net when a Forge + OptiFine launch starts |
| Press **Play** in Forge + OptiFine mode with no OptiFine installed | The launcher reads optifine.net's own downloads page, takes the newest 1.8.9 release whose Forge is not newer than the installed one, opens that file's own download page, downloads the jar (the bar moves with the bytes) and installs it; the game starts with it in `mods/` |
| Press **Cancel** while that download runs | The transfer stops within a moment, the run says it was cancelled, and nothing half-written is left in `mods/` |
| Press **Play** again with OptiFine installed | Nothing is downloaded: the record and the jar are checked, and the game starts |
| Delete `mods/OptiFine_*.jar` and press **Play** | The jar is installed again from optifine.net before the launch |
| Stop optifine.net (or run offline) with no OptiFine installed, then **Play** | The run stops at the reason it could not install ("the official OptiFine page cannot be read: …"), Play is available again, and the manual path below still works |
| **Official page** | The browser opens `optifine.net/downloads` |
| Download `OptiFine_1.8.9_HD_U_M5.jar` from that page, then **Choose the file** | The file is checked (it is an OptiFine jar, not a patched game, and it is for 1.8.9), copied into `mods/` and the card says "installed and verified" |
| Choose a patched Minecraft jar instead | The launcher refuses it with a sentence about Minecraft's own classes |
| Choose an OptiFine file for 1.12.2 | The launcher refuses it and names the version it is for |
| Switch back to plain **Forge** and press **Play** | The OptiFine jar **this launcher installed** is removed before the game starts; a jar put there by hand is left alone |
| **Remove OptiFine** | The jar and its record are gone; the mode is unchanged |

## 5a. When a repository does not answer

The installation reads Mojang's repository first, the official Forge Maven
second, and Maven Central last — and only for a file whose digest the profile
states, so a mirror can never substitute another build. These rows are what that
looks like on a machine.

| Step | Expected |
| --- | --- |
| A fresh game folder, Forge only, press **Play** | The run reaches the launch; `launcher.log` has no request for `jinput-platform-2.0.5.jar` or `twitch-platform-6.5-natives-windows-${arch}.jar`, and `versions/1.8.9-forge/natives/` holds `lwjgl64.dll`, `jinput-raw_64.dll` and the Twitch natives |
| The same with OptiFine | The same installation, plus the OptiFine jar in `mods/` |
| Press **Play** again with nothing changed | The answer reports `"downloaded":0`: nothing is fetched a second time |
| Block `maven.minecraftforge.net` (hosts file) and delete `libraries/` | The libraries come from `libraries.minecraft.net`; the Forge installer's own checksum cannot be read, and the run stops with a sentence naming that address rather than unpacking an unverified jar |
| Block `libraries.minecraft.net` and delete `libraries/` | The run stops at the libraries stage with `the library <coordinate> could not be installed: … is not published by any repository this launcher reads (…)` and every address that was tried |
| Cut the connection for ten seconds during the asset stage | The transfer resumes from the bytes already on disk and the run finishes |
| Corrupt a cached library jar by hand | The next run notices the digest mismatch, downloads it again, and the game starts |
| Make the game folder read-only and press **Play** | The run stops before downloading anything: `the folder … cannot be written (permissions or a read-only disk)` |
| Point the game folder at a nearly full volume and press **Play** | The run stops with `there is not enough free space for Minecraft: … bytes are free, and this installation needs about … bytes` |
| Delete one library from `libraries/` after a successful run | The next run fetches that file only, and the readiness check passes |
| Delete `versions/1.8.9-forge/natives/` and press **Play** | The natives are unpacked again and the game starts |

## 6. The client

| Step | Expected |
| --- | --- |
| A machine with no client at all: press **Play** | The second step installs the published release (stage `client`, the bar moves with the bytes actually transferred), checks what it installed, and the game starts with `.nebula/client/1.8.9.jar` attached to the class path — the run does not stop with a sentence about an unknown version |
| Delete `.nebula/client/1.8.9.jar` and press **Play** | The release is installed again from the signed manifest before the launch, and the file is back in the same place |
| Press **Play** again with nothing changed | Nothing is downloaded: the installed jar's SHA-256 and size match the manifest, and the run goes to the launch |
| Look in `mods/` after any row above | There is no `NebulaClient-*.jar` there: the launcher never puts the client in `mods/`, and an update removes what an older layout left |
| Press **Play** with no client release reachable | The run stops at the client step with the release's own sentence (an address that names nothing, a signature that does not verify); nothing is downloaded and no version is invented |
| Home → Client → **Install client** with no release configured | The status bar says no client release is configured; nothing is downloaded and nothing is invented |
| With a client manifest and key configured (a release build) | The release is downloaded, its SHA-256 checked, installed as `.nebula/client/1.8.9.jar`, and `.nebula/client.json` (with `format`, `jar`, `jarSize`, `jarSha256`) and `.nebula/client-files.json` appear |
| Corrupt the installed jar by hand | Home says the client is broken, the integrity row shows the mismatch, and Play refuses with that sentence |
| **Start anyway** on the banner | The override is remembered, the integrity pass is skipped for that launch, and it is cleared again once the files match |
| **Start anyway** with the client deleted from the game folder | The launch still installs the client: the override covers a file that does not match, never an installation that is absent |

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
| Look at `%LOCALAPPDATA%\Nebula\launcher.json` | It holds the memory, the window, the mode, the game folder, the language, the last launch and the account UUID — and **no token** |
| Look at `%LOCALAPPDATA%\Nebula\vault\` | One DPAPI file per account and one for the Skins pair; none of them readable as JSON in a text editor |
| Open the log from Settings | Explorer opens the folder with `launcher.log` in it |

## 10. The launcher's own update

| Step | Expected |
| --- | --- |
| Settings → **Check for an update** with no release configured | "this build has no launcher release address and key", and nothing is downloaded |
| With a manifest and key configured, and a newer version published | The card names the new version, and **Update the launcher** becomes visible |
| Press **Update the launcher** | The package is downloaded and its SHA-256 checked; `NebulaUpdater.exe` starts, the launcher closes, the files are replaced and the launcher starts again at the new version |
| Interrupt the replacement (make one target file read-only) | The updater restores every file it had replaced from `.nebula-backup`, and the launcher starts at the version it had |
| `NebulaUpdater.exe --rollback --install <install>` | The backup is put back |
| `NebulaUpdater.exe --repair --package <zip> --install <install>` | Every file that does not match the package is written again; the ones that match are untouched |
| `NebulaUpdater.exe --uninstall --install <install>` | `Nebula.exe`, the modules, `NebulaUpdater.exe` (after it exits) and the record are removed; the game folder, its worlds, `mods/`, `screenshots/` and `resourcepacks/` are untouched |
| `NebulaUpdater.exe --selftest` | Every vector passes: the ZIP reader, the extraction, the path refusals and the record |

## 11. What must never happen

* A password form drawn by the launcher: the password is typed on Microsoft's
  page, in the browser.
* A token in the window, in a log, in an event or in `launcher.json`.
* A file taken from a third-party mirror: Mojang's metadata, the libraries,
  the assets and the Java runtime come from their own official hosts, and
  OptiFine comes from the file the player saved from its own page.
* "Offline, 0/0 players" for a server that did not answer.
* A launch that skips a step it could not do and starts the game anyway.
* An uninstall that touches the game folder.
