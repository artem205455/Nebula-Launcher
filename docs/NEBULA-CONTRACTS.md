# Nebula — the contracts of the three components

One product, three repositories, and nine documents between them. This file is the
index: each row is a format that one component writes and another reads, with the
code that writes it, the code that reads it, and what proves the two agree.

`Installer` = `Nebula-Installer`, `Launcher` = `Nebula-Launcher`,
`Client` = `Nebula-Client`.

## 1. The release manifest

| Who writes | Who reads | Format |
| --- | --- | --- |
| Installer (`cmd/nebula-release`, `internal/manifest`) | Launcher (`Nebula.Core` `update.check`) | `launcher-manifest.json` |
| Client (`release.yml`, same tool) | Launcher (`Nebula.Core` `update.check`) | `client-manifest.json` |

| Field | Type | Rule |
| --- | --- | --- |
| `schema` | int | `2`; any other value is refused by both the installer and the launcher |
| `component` | string | `launcher` or `client`, compared in lower case |
| `channel` | string | `stable` |
| `version` | string | without a leading `v` |
| `released_at` | RFC 3339 | the release's own time, in UTC |
| `notes` | string, optional | left out when empty |
| `entrypoint` | string, optional | **launcher only**, `Nebula.exe` by default; a client release that names one is refused |
| `required_installer` | string, optional | the oldest installer that may install it |
| `package.url` | https URL | http only for the host the build already carries |
| `package.size` | int64 | bytes |
| `package.sha256` | 64 hex | written in upper case, **signed in lower case** |
| `package.format` | string | `zip` |
| `package.compression` | string, optional | `deflate` |
| `package.encrypted` | bool, optional | `true` when the package is a container |
| `package.key_id` | string, optional | the container's key id |
| `signature` | base64 | 64 bytes, over §2 |
| `key_id` | string, optional | `launcher-release-1`, `client-release-1` |

## 2. The signed bytes

The signature covers a **canonical document**, not the file as it arrived
(Installer `internal/manifest`, `SigningPayload`):

* the field order of §1, without `signature` and `key_id`;
* `component` trimmed and lower-cased, `package.sha256` lower-cased;
* `notes`, `entrypoint`, `required_installer`, `package.compression`,
  `package.encrypted` and `package.key_id` left out when empty.

The launcher rebuilds exactly those bytes (`Nebula.Core`, `release_payload`) and its
`--selftest` carries the installer's own document as `release-payload`. A
document whose field order, spacing or `key_id` differs from the canonical one is
a different message and does not verify.

## 3. Keys and signatures

| Value | Written as | Read as |
| --- | --- | --- |
| `signature` | base64 (`nebula-release`, `signing.Sign`) | base64 or hex (`Nebula.Core` converts to hex for `Nebula.Security` `verify`) |
| public key in a keyring | base64 (`internal/keys`) | same (`Nebula.Core` converts) |
| `key_id` | a name, e.g. `client-release-1` | the same name |

A key is 32 bytes and a signature 64 bytes; anything else is refused. The
launcher's keyring is the **public** half of `launcher-release-1` (Installer
`internal/keys`), and the client's is the public half of `client-release-1`, which
belongs to the client's release and is a setting in the launcher
(`clientKey`). Neither private key is in any of the three repositories.

## 4. The client package and the client record

| Path | Written by | Read by |
| --- | --- | --- |
| `1.8.9.jar` (`format: jar`) or `nebula-client-<v>.zip` → `.nebula/client/1.8.9.jar`, `nebula-files.json` (`format: zip`) | Client (`nebulaClientJar`, `nebulaClientPackage`) | Launcher (`Nebula.Minecraft` `client.install`), Client (`IntegrityChecker`) |
| `<gamedir>/.nebula/client/1.8.9.jar` | Launcher | Forge 1.8.9, from the class path the launcher builds |
| `<gamedir>/.nebula/client.json` | Launcher | Client (`InstallRecord`) |
| `<gamedir>/.nebula/client-files.json` | Launcher (from the release, or from the installed jar) | Client (`IntegrityChecker`) |

`1.8.9.jar` is the Nebula Client for Minecraft 1.8.9 and not a vanilla
Minecraft jar: the game's own jar is `versions/1.8.9/1.8.9.jar`, which the
preparation puts in the class path for launchwrapper.

`client.json` fields, as the client reads them (`InstallRecord`):

| Field | Meaning |
| --- | --- |
| `product` | informational |
| `version` | the installed jar's version |
| `channel` | shown in the client's settings |
| `sha256` | the **package's** digest |
| `jar` | the jar, relative to the game directory |
| `jarSize`, `jarSha256` | the jar's size and digest — what the client hashes itself against |
| `installedAt` | RFC 3339 |
| `launcherVersion` | which launcher installed it |

A record from an earlier installer that wrote `.nebula/install.json` is still read;
a record with no `jarSha256` falls back to `sha256`.

`nebula-files.json` is `{"schema":1,"client":"<version>","files":[{"path","size","sha256"}]}`
and names exactly what the archive carries.

## 5. What an archive may carry, and who says so

A client release's ZIP carries `nebula-files.json` and the files that document
describes. It is **inside** the archive, so the package's digest — the one the
signed manifest states, and the one the downloader checked against the bytes it
received — covers it. That makes the package its own release contract:

```json
{"schema": 1, "client": "1.0.0",
 "files": [{"path": "mods/NebulaClient-1.0.0.jar", "size": 180489, "sha256": "…"}]}
```

| Rule | Where |
| --- | --- |
| every file in the archive is described, and every path described is in the archive | `Nebula.Minecraft` `client_package_contract` |
| each described file is the size and the SHA-256 the package states | same, after the extraction into `<gamedir>/.nebula-client-staging` |
| no absolute path, no `..`, no backslash, no duplicate that differs only in case, a bounded file count and total | `Nebula.Network` `zip.check` |
| exactly one described file is a jar | `client_package_contract` |
| the jar is a Nebula Client (`com/nebula/client/Nebula.class`, `mcmod.info` naming Nebula, no `net/minecraft/`) | `client_jar_shape` |
| the release's file list, when the server publishes one, matches the package's | `client_package_matches_server` |

The paths are the **release's**, never the launcher's idea of one. A package that
puts the mod at `mods/NebulaClient-1.0.0.jar` (the published 1.0.0 package, built
by the older `nebulaPayload` task) and one that puts it at
`.nebula/client/1.8.9.jar` are both installed, each by what it says about itself.
The launcher then puts that jar at `<gamedir>/.nebula/client/1.8.9.jar` — the path
it owns, and the one it attaches to the class path — and removes what an earlier
layout left in `mods/`, so one installation never holds two clients. An entry the
package does not describe is refused before anything is written, with its name in
the sentence.

### The release list: `GET /{component}/versions.json`

`nebula-server` publishes, beside each component's manifest, the releases it
serves and the files each one is made of:

```json
{"schema": 1, "component": "client", "channel": "stable", "generatedAt": "…",
 "versions": [{"version": "1.0.0", "releasedAt": "…", "manifest": "…/client/stable/client-manifest.json",
   "package": {"name": "nebula-client-1.0.0.zip", "url": "…", "size": 165288, "sha256": "…", "format": "zip"},
   "files": [{"path": "mods/NebulaClient-1.0.0.jar", "size": 180489, "sha256": "…"}],
   "contract": {"manifest": "nebula-files.json", "complete": true}}]}
```

The server reads that file list out of the published ZIP's own directory over
HTTP Range requests (`internal/releaseserve/archive.go`), so the names are the
archive's and nothing is renamed or guessed. The launcher reads the document from
the folder its manifest URL names (`Nebula.Core` `versions_url_for`,
`enrich_release`) and passes the list to `client.install`.

It is metadata and never authority: a launcher that cannot reach it installs from
the signed manifest and the package's own `nebula-files.json`, and a server whose
package digest is not the one the signature covers has its file list ignored
(`metadataMatches: false`) rather than believed.

## 6. Installation and update

| Path | Owner | Replaced by |
| --- | --- | --- |
| `<install>/Nebula.exe`, `NebulaUpdater.exe`, the modules | Installer | the installer's update (through `NebulaUpdater.exe`) |
| `<install>/.nebula/install.json` | Installer | the installer's update |
| `<gamedir>/.nebula/client/1.8.9.jar`, `.nebula/client*.json` | Launcher | a client update |
| `<gamedir>/libraries`, `assets`, `versions` | Launcher | never (not in a package) |
| `<gamedir>/config/nebula/**` | Client | never |
| `<gamedir>/saves`, `screenshots`, `options.txt` | the game | never |

An update is atomic: it stages, copies every file it will replace, moves each
staged file into place, removes the files the previous version had and this one
does not, and on the first failed move puts the copy back (`NebulaUpdater.exe`).

## 7. Addresses and settings

The launcher reads all of these from `launcher.json` (`Nebula.Core` settings) and
they are never written into a document:

| Setting | Default | Meaning |
| --- | --- | --- |
| `skinsBaseUrl` | `https://nebula.xyz.ci/api/skins` | the Skins API, on the product's main domain |
| `clientReleaseUrl` | `https://installer.nebula.xyz.ci:39079/client/stable/client-manifest.json` | the client's release |
| `clientKey` | the public half the Client repository publishes as `CLIENT_PUBKEY` | the key a client release is verified with |
| `launcherReleaseUrl` | `https://installer.nebula.xyz.ci:39079/launcher/stable/launcher-manifest.json` | the launcher's own release |
| `launcherKey` | the public half of `launcher-release-1` | its key |

**Release addresses.** The installer's `docs/RELEASE.md` still documents the
release servers as `http://151.115.98.31:39080` (client) and `:39081` (launcher);
the launcher's defaults are the gateway host above. Either way it is one address
of the release, and it stays a setting. The Skins API is not one of them: it is a
path on the product's main domain, and no cosmetics request goes to the
distribution host — a cosmetic image whose address names that host is refused, and
the client's own check says so.

`clientKey` is the value of the Client repository's `CLIENT_PUBKEY` **variable**
(not a secret). The launcher embeds that public key — it is the constant a
published release is signed against, and `.gitleaks.toml` records it — so a build
with no setting verifies a client release already. The setting exists to trust a
different pair without a new build: paste the variable, base64 as it is, into
`launcher.json`, and it wins over the embedded one.

The product signs **both** components with one key pair today, so the embedded
client key and the launcher key are the same 32 bytes; the manifests are told
apart by their `component` field, which is inside the signed bytes, and `key_id`
is only a label (`client-release-1` names the document, not another private key).
The two constants stay separate because the day the client gets its own pair is a
one-line change in `Nebula.Core` rather than a settings file every player would
have to edit. An earlier revision of this page said the opposite, and a build made
from it refused the published client release with "its signature does not
verify"; `release-live` in the selftest now pins the published manifest against
the embedded key, so a wrong key fails the build instead of a player's launcher.

## 8. What proves the agreement

| Check | Where | What it proves |
| --- | --- | --- |
| `release-payload` | `Nebula.Core --selftest` (CTest, Windows) | the launcher builds the installer's signed bytes exactly |
| `release-encoding` | same | a base64 key becomes the same bytes, hex is left alone |
| `TestSignatureRejectsEveryWrongPart` | Installer `go test` | every wrong signature is refused, digest case is not one |
| `TestSigningPayloadIsCanonical` | Installer `go test` | the canonical document is stable |
| `zip.check` vectors | `Nebula.Network` selftest (CTest) | every archive outside the contract is refused before writing |
| `client-contract-*` vectors | `Nebula.Minecraft` selftest (CTest) | the contract is the package's own `nebula-files.json`: both published layouts install, an undescribed entry, a missing file, two jars, a path that escapes and a missing digest are refused |
| `TestVersionsReports*`, `TestVersionsDescribes*` | Installer `go test ./internal/releaseserve` | the file list the server publishes is the archive's own, read from the ZIP |
| `release-versions-url` | `Nebula.Core` selftest (CTest) | the release list is read from the folder the manifest URL names, and nowhere else |
| `nebula-verify` | Client `test` | the jar and its manifest describe each other |
| `nebula-icon-check` | Launcher `build` | both EXE carry the installer's own icon |

## 9. No licence

The product is free, so there is no licence document and no ticket: the
launcher writes no `<gamedir>/.nebula/licence.json`, and the client verifies
nothing on launch. A launch asks nothing of the licence service, so no key, no
seat, no revocation and no expiry can refuse one; the only gate a launch
passes is the Microsoft sign-in, and it is the game's own.

`<gamedir>/.nebula/nebula.json` is the one file the launcher writes for the
mod, and it is one of two documents. A Nebula Account's document names its
Nebula UUID; a Microsoft account's document names the Minecraft profile UUID
the launcher proved — never its name — and, when the launcher recorded them,
the official skin and cape addresses of that profile. Both documents carry the
API base and the type of the account, and neither identity is written for the
other. The mod draws each player by their own type: the catalog's cosmetics
for a Nebula Account, Mojang's own for a Microsoft one, whose game draws that
profile itself.

Real OAuth, a real Minecraft launch, the HUD and ClickGUI, skins, servers and
the updater need a Windows machine; no check above claims them.
