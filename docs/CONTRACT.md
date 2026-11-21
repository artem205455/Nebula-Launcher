# How the three repositories fit together

Nebula is three independent repositories and one product. This document is the
launcher's copy of the contract between them; the client's copy
(`Nebula-Client/docs/INSTALL-LAYOUT.md`) is the canonical description of the
install folder, and the installer's is `Nebula-Installer/docs/MANIFEST.md` plus
`docs/SIGNING.md`.

When documentation and code disagree, the code that has been built and run wins,
and the documentation is corrected. Nothing in this file is aspirational: every
field and path below is produced or read by code in this repository.

## Who is responsible for what

| Component | Owns |
| --- | --- |
| **Nebula Installer** | Choosing and preflighting the folder, verifying the signed manifest, downloading the package, SHA-256, safe extraction, committing files, the installation record, the desktop shortcut, reinstall and repair |
| **Nebula Launcher** (this repository) | Reading the installation, checking the files, Java 8 runtime, Minecraft 1.8.9 Forge preparation, the argument list, starting and stopping the game, applying a signed update |
| **Nebula Client** | The game interface: main menu, ClickGUI, HUD, profiles, settings, and the runtime integrity check of its own installation |

The three never share code. They share **files, names and digests**, which is what
this document fixes.

## Versions

| Thing | Value | Where it lives |
| --- | --- | --- |
| Client version | `1.0.0` | `Nebula-Client/gradle.properties` (`nebula_version`) and `core/Brand.java` |
| Launcher version | `1.0.0` | `internal/config/config.go` (`LauncherVersion`) and `wails.json` |
| Installer version | `1.0.0` | `Nebula-Installer/internal/config/config.go` (`InstallerVersion`) |
| Release channel | `stable` | all three; the manifest carries it and both readers check it |
| Minecraft | `1.8.9` | all three |
| Forge | `1.8.9-11.15.1.2318-1.8.9` | this repository and the client's `gradle.properties` |

The three version numbers move independently: a launcher fix ships without a new
client jar, and the installer only needs rebuilding when it has to change. The
**client** version is the product version, and it is the one the manifest carries
as `version` — it is what the launcher compares when it looks for an update.

## The install tree

The installer unpacks the release archive straight into the install folder, so the
archive root **is** the installed layout:

```
<install dir>/                    %LOCALAPPDATA%\Nebula\Client by default
├── Nebula.exe                    this repository's build, the manifest's entrypoint
├── mods/
│   └── NebulaClient-1.0.0.jar    the client's build
├── versions/1.8.9-forge/
│   └── 1.8.9-forge.json          this repository's build (Forge's own profile)
├── nebula-files.json             the client's build, extended over the whole payload
├── libraries/                    filled by the launcher on first start
├── assets/                       filled by the launcher on first start
└── .nebula/
    └── install.json              the installer's record; nobody else writes it
```

Two things are deliberately **not** in the payload:

* the **Java runtime** — downloaded by the launcher into
  `%LOCALAPPDATA%\Nebula\runtime`, because it is 40 MB of platform-specific files;
* **Minecraft's libraries and assets** — downloaded by the launcher on first
  start, ~120 MB, because a release archive that carried them would be
  needlessly large and immediately stale.

The launcher never deletes a folder the payload does not mention. Reinstalling
over an existing installation therefore keeps `libraries/`, `assets/` and every
file the player created.

## The installation record

`<install dir>/.nebula/install.json`, written by the installer, read by the
launcher and the client. Fields (JSON, camelCase keys):

| Field | Type | Meaning |
| --- | --- | --- |
| `product` | string | `Nebula Client` |
| `version` | string | the installed client version |
| `channel` | string | `stable` |
| `sha256` | string | SHA-256 of the package that was installed |
| `entrypoint` | string | `Nebula.exe` — the file the shortcut and the launcher point at |
| `installedAt` | RFC 3339 | when the commit finished |
| `installerVersion` | string | which installer wrote the record |
| `manifestUrl` | string | where the release manifest was read from |
| `files`, `bytes` | int, int64 | how much the package contained |

## The integrity manifest

`<install dir>/nebula-files.json`, produced by the payload build **after** every
file is in place (`nebula-release file-manifest` in the installer repository):

```json
{
  "schema": 1,
  "client": "1.0.0",
  "channel": "stable",
  "generatedAt": "2026-11-21T12:00:00Z",
  "files": [
    { "path": "mods/NebulaClient-1.0.0.jar", "size": 184320, "sha256": "…64 hex…" },
    { "path": "Nebula.exe", "size": 12000000, "sha256": "…64 hex…" }
  ]
}
```

Both the launcher and the client verify it: paths are resolved inside the install
folder and refused otherwise, and a missing file, a wrong size and a wrong digest
are each a mismatch. This is **not** a second trust chain — the installer already
verified the signature and the package digest — it answers "is what is on this
disk still what was installed", which quarantine, a half-copied update and a
hand-edited install make worth asking.

## The release manifest

The installer and the launcher both consume a signed JSON document:

```json
{
  "schema": 1,
  "channel": "stable",
  "version": "1.0.0",
  "released_at": "2026-11-21T12:00:00Z",
  "notes": "…",
  "entrypoint": "Nebula.exe",
  "required_installer": "1.0.0",
  "package": {
    "url": "https://…/nebula-client-1.0.0.zip",
    "size": 13200000,
    "sha256": "…64 hex…",
    "format": "zip",
    "compression": "deflate"
  },
  "signature": "…base64 Ed25519…",
  "key_id": "nebula-release-1"
}
```

* The signature covers the **canonical re-serialisation** of the document with
  `signature` and `key_id` removed, in the field order above, with the package
  digest lowercased. Both repositories implement the same function and the byte
  layout is documented in `Nebula-Installer/docs/SIGNING.md`.
* The key is Ed25519. The public key is embedded in both binaries' `keys` package,
  which **ships empty on purpose**: without the owner's key, both refuse rather
  than trust. The private key is a GitHub secret and never lives in a repository.
* `package.sha256` is checked over the downloaded bytes before anything is
  extracted; `package.size` must match what the host announces.
* `package.encrypted` (AES-256-GCM) is supported by the installer only. The
  launcher refuses such a release with a message pointing at the installer,
  rather than pretending it can open it.

## Update rules

1. An update is a **partial replace**: the package's files overwrite same-named
   files, and nothing else is touched. `config/`, `saves/`, `screenshots/`,
   `options.txt` and `libraries/` are not in the package.
2. The launcher refuses a package that does not contain the entrypoint the
   manifest names, and it checks that on the staged copy **before** moving
   anything into the install folder.
3. The staged copy lives in `<install dir>/.nebula-update` and is removed whether
   the update succeeds or fails.
4. A file that Windows has locked (the running launcher) is renamed aside to
   `*.old`, the new file takes its place, and the `.old` copies are swept on the
   next start.
5. The record is rewritten from the manifest that was just verified, so the
   installer's next run sees a version that agrees with the files.
6. The integrity pass runs again after the update, and the result is what the UI
   shows — not an assumption that it worked.

## Errors

Each component reports its own failures with a code the UI turns into one
sentence, and none of them retries past a digest mismatch:

| Code | Meaning |
| --- | --- |
| `not-installed` | there is no `.nebula/install.json`; run the installer |
| `client-missing` | the record exists but `mods/NebulaClient-*.jar` is missing or duplicated |
| `integrity` | a listed file differs; the installer can repair it, or the player can start anyway |
| `java` | no Java 8 was found and it could not be downloaded |
| `prepare` | a Minecraft file could not be fetched or written |
| `launch` | the process did not start |
| `update` | the manifest, the package or the commit failed |
| `cancelled` | the player cancelled |

## External requirements

Nothing in this list can be satisfied from the code:

1. **Release signing key** — `nebula-release keygen`, the private key into the
   GitHub secret `NEBULA_SIGNING_KEY`, the public key into the installer's and the
   launcher's `keys` package. Until then a release cannot be signed and both
   binaries refuse to update.
2. **Release host** — a public HTTPS location for `manifest.json` and the package
   (a GitHub release works). Point `config.ManifestURL` at it.
3. **Cross-repository token** — the installer's release workflow needs a PAT to
   download the client jar and the launcher payload from the other two private
   repositories (`NEBULA_SOURCE_TOKEN`).
4. **Microsoft OAuth application** — for a signed-in profile. Until it exists the
   launcher starts an offline profile and stores no credentials.
5. **Code signing certificate** — otherwise SmartScreen warns about an unsigned
   installer and launcher.
