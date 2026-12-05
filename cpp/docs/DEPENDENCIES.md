# Where Minecraft's files come from, and what is checked before they are fetched

This is the launcher's side of the installation: which repository every file is
asked for, how a Maven coordinate becomes an address, and what the launcher
proves before it downloads a single byte of the game.

## The only sources

| Host | What it serves | Used for |
| --- | --- | --- |
| `piston-meta.mojang.com` | `version_manifest_v2.json` | which 1.8.9 document to read |
| `launchermeta.mojang.com` | the 1.8.9 document, the asset index | the version metadata and the asset list |
| `launcher.mojang.com` | `client.jar` | the game jar |
| `libraries.minecraft.net` | every library and native jar Mojang publishes | class path, natives |
| `resources.download.minecraft.net` | asset objects, addressed by SHA-1 | assets |
| `maven.minecraftforge.net` | Forge's own artifacts | the installer, the universal jar, Forge's libraries |
| `files.minecraftforge.net/maven/` | the pre-2019 official Forge host, which redirects to the one above | a profile that still names it |
| `repo1.maven.org/maven2/` | Maven Central | last resort, and only for a file whose digest the profile states |
| `optifine.net` | the downloads page and the ad-load page | OptiFine, chosen by the player |

Nothing else is read. A host that is not in that table is never asked, and an
address the metadata does not name is never invented.

## How a coordinate becomes an address

1. **The path.** `group:artifact:version[:classifier][@extension]` becomes
   `group/artifact/version/artifact-version[-classifier].extension`, with the
   group's dots turned into folders. One function builds it, so a segment cannot
   appear twice.
2. **The Forge artifact.** 1.8.9's Forge entry is
   `net.minecraftforge:forge:1.8.9-11.15.1.2318-1.8.9` with no classifier, and the
   file at that coordinate does not exist — Forge publishes
   `forge-1.8.9-11.15.1.2318-1.8.9-universal.jar`, the artifact its own
   `install_profile.json` names in `install.filePath`. The rule is applied to
   that group and artifact only, and the preflight proves the universal file is
   published before the installation starts.
3. **The address.** In order, and only these:
   * `downloads.artifact.url`, when the metadata names the file's own address;
   * the repository the entry names in `url` (a 1.8.9-era Forge profile writes
     `http://files.minecraftforge.net/maven/`), upgraded to https, with
     `maven.minecraftforge.net` as the same publisher's current name;
   * otherwise Mojang's libraries, the Forge Maven, and Maven Central last and
     only when the profile states a digest.
4. **The digest.** `downloads.artifact.sha1`, or the first entry of the
   pre-1.13 `checksums` list. Every downloaded file is hashed against it; a file
   that does not match is deleted and fetched once more.
5. **Natives.** `natives.windows` is a classifier, not a file name:
   `natives-windows-${arch}` becomes `natives-windows-64` on the x64 runtime this
   launcher installs. A library that declares `natives` and no artifact is a
   natives-only entry (`net.java.jinput:jinput-platform`,
   `tv.twitch:twitch-platform`) and never a class path file.
6. **The profile's own filters.** `clientreq: false` and the allow/disallow
   rules decide what a client install takes.

## The check before the installation

`mc.prepare` builds the plan from the merged profile — the game jar, every
library on the class path, every native jar, the asset index and every object it
lists — and probes each address before it downloads anything:

* a `HEAD`, and a one-byte `GET` with `Range: bytes=0-0` when the host answers
  405 or 501, so "HEAD unsupported" is never read as "no such file";
* six workers, so a thousand addresses are seconds rather than a minute;
* a 404 moves to the next address the metadata earned; a 403, a 429 or a 5xx is
  that address's answer and stops the file — another host is not substituted;
* an address whose path does not end with the file its coordinate names is
  refused as a defect of this launcher before it is even sent;
* the verdict is a stop: a required file that is not published ends the run with
  its coordinate, its address and the reason, and the whole table is written to
  `mc-dependencies-report.json` in the launcher's cache folder;
* the answer of a passed check is cached for an hour, so a second Play does not
  ask the repositories again.

The report file holds, for every file: its purpose, its coordinate or asset key,
the address that answered, the HTTP status, the method that answered, the digest
the metadata states, and the result.

## What a person can check

`cpp/docs/MANUAL-TESTING-WINDOWS.md` §5a has the rows: a fresh install, the
second Play, a blocked repository, a corrupted cached jar, a read-only folder
and a nearly full disk.
