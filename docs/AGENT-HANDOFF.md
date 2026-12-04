# Handoff: the client on the class path, in its own folder

## What the change is

Nebula Client is one file, `<gamedir>/.nebula/client/1.8.9.jar`, and the launcher
attaches it to the class path of the launch command instead of installing it into
`mods/`. `1.8.9.jar` is the Nebula Client for Minecraft 1.8.9, not a vanilla
Minecraft jar: the game's own jar is `versions/1.8.9/1.8.9.jar`, which the
preparation puts in the class path for launchwrapper.

## Done, and where

* `Nebula.Minecraft` `client.install` (`client_install_jar`): the signed
  manifest's size and SHA-256 are compared with the installed file first
  (`installed_jar_matches`), so a reinstall of the same release — and a Play on
  an installed client — transfer no bytes. The download is checked as a jar
  (`client_jar_shape`, `mcmod.info`) before it is copied; the copy is hashed
  again and the record and `.nebula/client-files.json` are written from the file
  on disk. An update removes `mods/NebulaClient-*.jar` and any other
  `.nebula/client/*.jar`.
* `Nebula.Minecraft` `client.install` (`client_install_package`, the `zip`
  shape): the package's entries are checked as a list, unpacked, and the jar
  installed at the same path; the package's `nebula-files.json` is kept beside
  the record and removed from the game folder's root.
* `Nebula.Minecraft` `client.check`: the installed jar at that path, hashed by
  `Nebula.Security`.
* `Nebula.Minecraft` `launch.command`: `clientJar` is appended to the class path
  after the profile's own entries, and a jar that is absent, empty, inside
  `mods/` or already listed in the class path is refused.
* `Nebula.Minecraft` `mc.prepare`: the game's own jar is named `gameJar`; it used
  to be `clientJar`, which the launch step copied, so a launch handed Forge the
  vanilla jar as the client.
* `Nebula.Core`: the launch step reads the client's own record and attaches
  `clientJar` (`launch_client_jar`, `attach_client_jar`); a record whose `jar`
  is in `mods/` adds nothing, because Forge loads that file itself. The window's
  **Install client** sends the signed `format`, so a jar release is installed as
  a jar.
* Selftest: `client-relative`, `launch-clientjar` and `client-relative-mods`
  (`Nebula.Core`), `client-reinstall`, `client-stale-folder`,
  `launch-client-jar` and `launch-client-jar-refusal` (`Nebula.Minecraft`).

## Why the class path works, read from FML 1.8.9's source

* `Loader.identifyMods()` calls `ModDiscoverer.findClasspathMods(modClassLoader)`
  and then `findModDirMods(mods/)`: the class path and `mods/` are both sources.
* `findClasspathMods` takes `modClassLoader.getParentSources()` — every class
  path entry — and adds each jar it does not know as a library or a coremod as a
  mod candidate, which `identifyMods` then explores for `@Mod`.
* `Loader.identifyDuplicates` throws `DuplicateModsFoundException` when one mod
  id comes from two files, which is why the client is attached from its own
  folder and never also from `mods/`.

That is a reading of the loader, not a run of it.

## Checks

`cpp.yml` runs on the project's own runner: `test` (native GCC build with
warnings as errors, `ctest`, and `Nebula --selftest` with every module) and
`build` (Windows x64 cross-build against Qt 6, `manifest.json`, the export and
package checks). `gitleaks` is the security job.

## What is not verified here

* A real Windows run: the window, the install, the class path and the game are
  §6 and §7 of `cpp/docs/MANUAL-TESTING-WINDOWS.md`. No run of it is claimed.
* The client's own build and release: `Nebula-Client` builds `1.8.9.jar` and its
  package in that repository's CI.
