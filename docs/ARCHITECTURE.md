# Architecture

One small desktop application, one dependency direction, and one rule that keeps
it honest: **the launcher never re-implements a rule the installer or Minecraft
already publishes.** It reads the installer's record, Mojang's metadata and
Forge's own version profile, and it acts on what they say.

```
                 ┌────────────────────────────────────────────────┐
                 │ frontend/dist  (HTML · CSS · JS, no build)      │
                 └───────────────────┬────────────────────────────┘
                        bindings     │     events
                 ┌───────────────────▼────────────────────────────┐
                 │ app.go — the UI boundary and the state machine  │
                 │ Start · Cancel · CheckIntegrity · CheckUpdates  │
                 │ StartUpdate · Set* · OpenFolder · Quit          │
                 └───────────────────┬────────────────────────────┘
                          five steps │
                 ┌───────────────────▼────────────────────────────┐
                 │ play — the order, one bar, the speed, Cancel    │
                 └───┬────────┬────────┬────────┬─────────┬───────┘
                     │        │        │        │         │
               ┌─────▼──┐ ┌───▼───┐ ┌──▼───┐ ┌──▼─────┐ ┌─▼──────┐
               │ client │ │ java  │ │  mc  │ │release │ │ launch │
               └─┬────┬─┘ └───┬───┘ └──┬─┬─┘ └───┬────┘ └───┬────┘
                 │    │       │        │ │       │          │
               ┌─▼────▼───────▼────────▼─▼───────▼──────────▼────┐
               │ archive · download · install · manifest · keys   │
               │ verify · paths                                   │
               └──────────────────────────┬───────────────────────┘
                                          │
                               ┌──────────▼───────────┐
                               │ config · logx ·      │
                               │ settings · version   │
                               └──────────────────────┘
```

Nothing above points back down, and no package except `app.go` knows that Wails
exists. That is what makes `go test ./internal/...` possible on a machine with no
GUI and no game.

## Why it is split this way

**`app.go` owns the state machine, and only it.** Exactly one run can be in
flight (`busy`), and one game can be running (`running`). Every bound method
either takes that slot or answers a question about it; the long work happens in
one goroutine that reports through `launcher:progress` and ends with
`launcher:state`, `launcher:error` or `launcher:exit`.

**`play` owns the order, and only it.** One press of Play is five steps, and
`app.go` hands them to `internal/play` as functions; the steps themselves are
the components below. What lives in `play` is what the components cannot know:
their order, one bar for the whole run, one download speed, and that a cancelled
run stops between two steps instead of inside the next one. Anything cached there
would be one more thing that could hide a file the player deleted, so nothing is.

**`install` reads; the installer writes.** The record, the client jar and the
checksum manifest are read here. The single exception is an update the launcher
applied itself, which rewrites the record from the signed manifest it verified —
same fields, same file, so the installer still recognises the folder.

**`mc` prepares, `launch` runs.** `mc.Preparer` downloads and verifies the runtime
files and returns a merged profile plus a classpath; `mc.BuildLaunch` turns that
into an argument list; `launch.Start` starts a process and streams its output. A
launch never needs the network, and preparation never needs a process.

**`release` is the only thing that trusts a signature.** It fetches the manifest,
verifies Ed25519 against the embedded keyring, and hands the package to
`internal/download` with the digest from the signed document. Every other package
receives bytes that already authenticated.

**`verify` is deliberately thin.** `crypto/sha256`, `crypto/sha1` and
`crypto/ed25519` — nothing invented, and every check can be reproduced by hand.

## The launch sequence, end to end

```
Start()
  ├─ claim the single-flight slot
  └─ play.Runner.Run                 one goroutine, one bar, one error
       ├─ 1. java      java.Discover          nothing usable → java.Download (Windows)
       ├─ 2. client    client.Status → client.Install
       │                  an installed client that matches the manifest is
       │                  not downloaded again
       ├─ 3. integrity client.Verify          a mismatch → error integrity
       │                  (the player may ForceStart, remembered only until a
       │                   clean pass clears it)
       ├─ 4. prepare   mc.Preparer.Prepare
       │     ├─ Mojang version manifest → versions/1.8.9/1.8.9.json (+ SHA-1 check)
       │     ├─ Mojang client jar       → versions/1.8.9/1.8.9.jar  (+ SHA-1 check)
       │     ├─ Forge installer         → versions/1.8.9-forge/1.8.9-forge.json
       │     ├─ libraries               → libraries/…               (+ SHA-1 when given)
       │     ├─ natives                 → versions/1.8.9-forge/natives
       │     └─ asset index + objects   → assets/…                  (hash is the name)
       └─ 5. launch    mc.BuildLaunch          the profile's own template, substituted
                        launch.Start           javaw.exe, log streaming, exit reporting
```

Every step is idempotent — a file that is present and matches its publisher's
digest is not downloaded again — which is why the second press is measured in
milliseconds. That is the components' property, not a cache in `play`: a deleted
file is simply downloaded again.

## One click, and one bar

| Stage | Share of the bar | The step |
| --- | --- | --- |
| `java` | 20 | `java.Discover`, then `java.Download` |
| `client` | 22 | `client.Install` |
| `integrity` | 6 | `client.Verify` |
| `prepare` | 46 | `mc.Preparer.Prepare` |
| `launch` | 6 | `mc.BuildLaunch`, then `launch.Start` |

The shares are not a measurement — on a first start the assets are about half of
the bytes — and their only job is that the bar moves steadily instead of jumping.

A step reports its own 0–100 and the runner maps it into the bar, which never
moves backwards. The download speed comes from the bytes the steps report, taken
at one clock and smoothed; a step that reports no length shows neither speed nor
time left. Cancelling is checked between the steps, and `play.Code` turns the
failure into the code the UI explains: `cancelled` for the player's own Cancel,
the failed step's own name otherwise.

The sequence is tested as a sequence, in `internal/play`: the order, one bar, a
failing step, a cancel between steps, the speed — and, with the real
`internal/client` behind two of the five steps and a real package over
`httptest`, that the second press makes no HTTP request at all.

## The Forge profile

The launcher does **not** carry a hand-written list of Forge libraries. It takes
the launch profile from the official Forge installer — for 1.8.9 that is
`install_profile.json` → `versionInfo`; the newer `version.json` layout does not
exist in that installer, so both are read — rewrites its `id` to the folder name
it is stored under (`1.8.9-forge`), and launches with `--version 1.8.9-forge`.
FML looks the profile up by that name, so the three readers of that one document —
the launcher, launchwrapper and FML — agree.

Three details of that generation of profile need handling, and each is the
profile's own answer rather than a guess:

* the Forge entry is `net.minecraftforge:forge:<version>` with **no classifier**,
  while the only artefact published at that coordinate is the universal jar, so
  the resolver adds `:universal`;
* only that one entry names Forge's Maven, so the remaining libraries are tried at
  Mojang's mirror, then Forge's Maven, then Maven Central — a single-URL resolver
  would 404 on `lzma`, `vecmath` and `trove4j`;
* libraries are filtered with `clientreq`/`serverreq` and carry their digests in
  `checksums`, not in `downloads.artifact`, so both are honoured.

The vanilla half comes from Mojang's own metadata. `Merge(child, parent)` folds
them together: the child wins wherever it says anything, libraries are
concatenated child-first, and duplicates are dropped by Maven coordinate.

## Arguments, and paths with spaces

`minecraftArguments` is split into tokens **before** substitution, and each token
is substituted on its own. A game folder called `C:\Users\Some One\game` is
therefore one argument, not two. The official launcher does the same, and it is
the only way a path with a space works.

If the profile names a launchwrapper main class and the template carries no
`--tweakClass`, the launcher appends FML's tweak class. Without it Minecraft
starts, the client jar sits unused on the classpath, and the user sees vanilla.

## The integrity pass and concurrency

`install.VerifyFiles` hashes the listed files with four workers, checks that each
path resolves inside the install folder, and reports the first problem per file.
Progress is a counter, not a guess.

`download.Fetch` writes `<name>.part` and renames it only after the digest
matches, so an interrupted download can never be picked up as a real file.
`archive.ExtractZip` validates every entry before writing it, refuses symlinks and
device files, and enforces entry-count and expansion limits.

## Files that are never touched

The update path replaces only the files the package carries. `config/`, `saves/`,
`screenshots/`, `options.txt`, `libraries/` and `assets/` are not in a Nebula
release, so they cannot be lost — not by a failed update either, because nothing
is deleted before the new file is in place.

## The window

`frontend/dist` is three files with no build step: `index.html` is the shell —
title bar, sidebar, the five pages and the overlays — `styles.css` is the design
system, and `app.js` is the only script. Nothing is a framework, and nothing is
fetched: the window looks right on a machine with no connection.

The pages are toggled, not rebuilt. `app.js` keeps one `State` object from
`launcher:state` and repaints from it; `launcher:progress` updates the bar, the
stage, the speed and the time left in place, so a download that reports every
90 ms never relayouts a page. Every control calls a bound method of `*App`, and
`internal/config`'s `frontend_test.go` proves it statically: every `#id` the
script looks up is in the document once, every icon it draws is in the sprite,
every method it calls exists in `app.go`, all five pages and three settings
groups are there, and the whole lifecycle from `Bootstrap` to `QuitApp` is
reachable. A redesign that loses a control fails `go test ./internal/...`
instead of the player.

The mark is the original `frontend/dist/logo.png`, and the Windows icon is
built from it by `cmd/nebula-icon` through `wails.json`'s `preBuildHooks`:
Wails writes `build/windows/icon.ico` only when that file is missing, and
otherwise draws its own, which is how the executable kept the default mark.
`internal/brandicon` checks the frames by their pixels, not by their presence,
and the build job then checks that those frames reached `Nebula.exe`. The
installer points each shortcut at that executable, so the desktop and Start menu
shortcuts carry the same mark without a second icon file.

## Known limits

* A launch has not been verified on this machine or in CI: CI compiles the
  launcher and runs the Go tests, but starting Minecraft needs Windows and a GPU.
  `docs/BUILD.md` lists exactly what to check by hand. The sequence itself is
  verified with fakes where a Java runtime, a Minecraft and a process would be,
  and with the real client installer over `httptest`.
* The Microsoft account path is not implemented. The offline profile is honest
  about what it is (`launch.OfflineUUID`), and no credential is stored anywhere.
* The launcher downloads about 120 MB of libraries and assets on first start and
  about 40 MB of Java on a machine without a Java 8. That is the price of not
  shipping a stale copy of both in the release archive.
