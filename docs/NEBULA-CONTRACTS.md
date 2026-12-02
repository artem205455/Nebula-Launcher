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
| `nebula-client-<v>.zip` → `mods/NebulaClient-<v>.jar`, `nebula-files.json` | Client (`nebulaClientPackage`) | Launcher (`Nebula.Minecraft` `client.install`), Client (`IntegrityChecker`) |
| `<gamedir>/.nebula/client.json` | Launcher | Client (`InstallRecord`) |
| `<gamedir>/.nebula/client-files.json` | Launcher (a copy of the package's manifest) | Client (`IntegrityChecker`) |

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

## 5. What an archive may carry

A client package is two entries and nothing else:

```
mods/NebulaClient-<version>.jar
nebula-files.json
```

The launcher checks the archive's digest **and** its entry list before it writes
anything (`Nebula.Network` `zip.check`: absolute names, `..`, backslashes,
folders, duplicates that differ only in case, entries outside the list, too many
files, too many bytes). The client's preflight refuses the same things.

## 6. Installation and update

| Path | Owner | Replaced by |
| --- | --- | --- |
| `<install>/Nebula.exe`, `NebulaUpdater.exe`, the modules | Installer | the installer's update (through `NebulaUpdater.exe`) |
| `<install>/.nebula/install.json` | Installer | the installer's update |
| `<gamedir>/mods/NebulaClient-*.jar`, `.nebula/client*.json` | Launcher | a client update |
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
| `clientKey` | empty | the public half of `client-release-1` (base64) |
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
(not a secret): paste it, base64 as it is, into `launcher.json`. It is not in any
source file, and nothing here invents one; a build without it refuses a client
update with a sentence instead of trusting nothing.

## 8. What proves the agreement

| Check | Where | What it proves |
| --- | --- | --- |
| `release-payload` | `Nebula.Core --selftest` (CTest, Windows) | the launcher builds the installer's signed bytes exactly |
| `release-encoding` | same | a base64 key becomes the same bytes, hex is left alone |
| `TestSignatureRejectsEveryWrongPart` | Installer `go test` | every wrong signature is refused, digest case is not one |
| `TestSigningPayloadIsCanonical` | Installer `go test` | the canonical document is stable |
| `zip.check` vectors | `Nebula.Network` selftest (CTest) | every archive outside the contract is refused before writing |
| `nebula-verify` | Client `test` | the jar and its manifest describe each other |
| `nebula-icon-check` | Launcher `build` | both EXE carry the installer's own icon |
| `licence-ticket` | `nebula-tests` (CTest) | a ticket signed with a test key is accepted by the launch's own verification, and a changed signature, another account, another device, an expiry, another schema and a key this build does not pin are each refused |
| `licence-key-pair` | same | the base64 key the client pins and the hex key the launcher pins are the same 32 bytes |

## 9. The licence and its ticket

| Path | Written by | Read by |
| --- | --- | --- |
| `<gamedir>/.nebula/licence.json` | Launcher (`Nebula.Skins` `licence.write`) | Client (`Licence`) |

`licence.json` is one document and nothing else:

```json
{"schema":1,"device":"<sha256 hex>","ticket":"<payload>.<signature>"}
```

The two segments are base64url without padding, and the payload is the licence
service's own, signed with a key only the deployment holds (`Nebula-Installer`
`skins/internal/licence`):

```json
{"schema":1,"subject":"<nebula uuid>","device":"<sha256 hex>","licence":<id>,
 "issuedAt":<unix>,"expiresAt":<unix>}
```

`device` is the SHA-256 of this machine's identifier, hashed a second time: the
launcher sends the first hash as `deviceId`, the service hashes what it is sent,
and a ticket that names another device is refused by the launcher and by the
client. The two pinned forms are one key — hex `840364d5…0668` in the launcher,
base64 `hANk1X6z…Bmg=` in the client — and `licence-key-pair` proves it.

A launch asks the service for the licence, then for the ticket, and verifies it
before the run slot is taken (`licence_gate`): no key, no account, a revoked
licence, a seat limit, an unreachable service and a ticket for another device
each refuse the launch with their own sentence, and none of them leaves a file.
A sign-out and an account switch drop the ticket and remove the file; a ticket
that runs out while the game is open is the client's own state.

Real OAuth, a real Minecraft launch, the HUD and ClickGUI, skins, servers and
the updater need a Windows machine; no check above claims them. The licence's
key belongs to a deployment and is not in any repository: `licence-ticket` signs
with a test key, and a real launch with a real key is a machine that runs the
service.
