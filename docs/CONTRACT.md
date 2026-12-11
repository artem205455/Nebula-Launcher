# The Nebula contract

Three independent repositories, three jobs, one direction:

```
Nebula Installer  ──installs──►  Nebula Launcher  ──installs──►  Nebula Client
<install dir>                     <gamedir>                       <gamedir>/.nebula/client
```

* **Installer** puts the launcher on disk. It does not install the client, Java,
  Minecraft, Forge or a single game library.
* **Launcher** installs and updates the client, downloads a Java 8 runtime when
  the machine has none, prepares Minecraft 1.8.9 Forge, and starts the game.
* **Client** is the mod: main menu, ClickGUI, HUD, profiles, settings. It has no
  installer, no launcher and no network access.

Each component releases on its own: its own version, its own manifest, its own
key, its own GitHub workflow. None of them needs a release of another to ship.

## The manifest format

One document format, two documents. `schema: 2` carries a signed `component`
field, so a client package can never be applied as a launcher update.

```json
{
  "schema": 2,
  "component": "launcher",
  "channel": "stable",
  "version": "1.0.0",
  "released_at": "2026-11-21T12:00:00Z",
  "notes": "…",
  "entrypoint": "Nebula.exe",
  "required_installer": "1.0.0",
  "package": {
    "url": "https://…/nebula-launcher-1.0.0.zip",
    "size": 9449984,
    "sha256": "…64 hex…",
    "format": "zip",
    "compression": "deflate"
  },
  "signature": "…base64 Ed25519…",
  "key_id": "launcher-release-1"
}
```

A client manifest is the same document with `"component": "client"`, no
`entrypoint` (a mod jar is not executable), `key_id: "client-release-1"`, and
`"format": "jar"` with a `package.url` that names the mod jar
(`…/client/stable/1.8.9.jar`, with that jar's size and SHA-256). A client
manifest with `"format": "zip"` is the older shape, and is installed as a packed
tree.

| Field | Launcher | Client |
| --- | --- | --- |
| `component` | must be `launcher` | must be `client` |
| `entrypoint` | required, a plain `.exe` name | must be absent |
| `required_installer` | optional | not used |
| signing key id | `launcher-release-1` | `client-release-1` |

Both readers refuse the wrong component, the wrong key id and the wrong channel.
The signature covers the canonical re-serialisation of the document with
`signature` and `key_id` removed, in the field order above, with the package
digest lowercased — byte-identical in the installer's and the launcher's
implementations, which is why one tool signs both.

## Where the manifests live

They are served by `nebula-server` (in the installer repository), because the
three source repositories are private and a player cannot read them. The server
runs as two instances of one binary; each serves one component and refuses the
other:

```
https://installer.nebula.xyz.ci/client/stable/client-manifest.json
https://installer.nebula.xyz.ci/client/versions.json
https://installer.nebula.xyz.ci/client/stable/nebula-client-<version>.zip
https://installer.nebula.xyz.ci/launcher/stable/launcher-manifest.json
https://installer.nebula.xyz.ci/launcher/versions.json
https://installer.nebula.xyz.ci/launcher/stable/nebula-launcher-<version>.zip
```

`versions.json` is the release list the launcher reads beside the manifest: which
versions the component publishes and which files each package is made of, read
out of the published ZIP by the server. It is metadata — the signature over the
manifest and the package's own `nebula-files.json` decide what may be installed —
so a deployment that has not been updated to serve it costs the launcher the list
and nothing else.

The server holds the only GitHub token in the system, streams the assets out of the
private releases (with Range support) and stores nothing. It never re-signs: the
manifest bytes are exactly what CI signed, so each component's own key is still the
only thing that authenticates them.

Two stable tags, two manifests, two packages — so "the latest release" is never
ambiguous between components. The manifest URLs are baked into the binaries at
build time from repository variables (`LAUNCHER_MANIFEST_URL`,
`CLIENT_MANIFEST_URL`), and the `package.url` inside each manifest is signed as
`${PUBLIC_BASE_URL}/<component>/stable/<file>`.

### Plain http, and how narrow it is

This deployment publishes over plain http, so the launcher has to accept it — and
it does so only for the hosts its own two manifest URLs name, which are compiled
into the binary from the variables above. A signed manifest whose `package.url`
names any other http host is refused even though the signature is genuine: the
allow list comes from the build's configuration, never from the document being
checked. A build made with `https://` manifest URLs accepts no plain http at all.

What that costs, and why it is still safe: an attacker on the network can see
which release is being downloaded, but not change it — a modified manifest fails
the Ed25519 check, and modified bytes fail the SHA-256 check against the digest
the manifest carries.

## The install folder

```
<install dir>/                    %LOCALAPPDATA%\Nebula\Client by default
├── Nebula.exe                    the launcher — the only thing the installer installs
└── .nebula/install.json          the installer's record (product, version, entrypoint)
```

The installer writes nothing else. It creates the shortcut to `Nebula.exe`,
refuses a folder that holds foreign files, and can reinstall or repair over an
existing installation without touching anything else.

## The game directory

```
<gamedir>/                        %APPDATA%\.nebula by default, changeable in the launcher
├── .nebula/
│   ├── client/
│   │   └── 1.8.9.jar             the Nebula Client — installed and updated by the launcher
│   ├── client.json               the launcher's client record (version, jar, digest)
│   └── client-files.json         the checksum manifest of what was installed
├── mods/                         the player's own mods — the launcher puts no client here
├── libraries/ assets/            filled by the launcher from Mojang and Forge
├── versions/
│   ├── 1.8.9/1.8.9.jar           the vanilla Minecraft client, not the Nebula Client
│   └── 1.8.9-forge/1.8.9-forge.json   Forge's own profile
├── config/nebula/                the client's settings and profiles — user data
└── saves/ screenshots/ options.txt   the game's, and the player's
```

The game directory is deliberately not the install folder. The installer owns the
install folder and replaces the launcher in it; the game directory belongs to the
player and is never part of an installation transaction.

## The client release

A GitHub release publishes three assets, and one of them is signed:

```
client-manifest.json                  the signed manifest (schema 2, component client)
nebula-client-<version>.zip            the ZIP, carrying the jar at the path below
1.8.9.jar                              the jar itself, the file the manifest names
```

The manifest names the jar, so the launcher installs that file; the ZIP is the
other asset of the same release, it carries `nebula-files.json` and the files
that document describes, and the jar inside it is byte-identical to the published
`1.8.9.jar`. The ZIP's own description of itself is the release contract: it is
inside the archive, so the package's signed SHA-256 covers it, and the launcher
installs by the paths the release states rather than by a layout it remembers.

```
nebula-files.json                                    the release contract
{"schema": 1, "client": "1.0.0",
 "files": [{"path": "mods/NebulaClient-1.0.0.jar", "size": 180489, "sha256": "…"}]}
```

Both shapes a release has been published in install, each by what it says about
itself: the 1.0.0 package puts the mod at `mods/NebulaClient-1.0.0.jar`, and the
current one puts it at `.nebula/client/1.8.9.jar`. Whichever path it uses, the
launcher installs that jar at `<gamedir>/.nebula/client/1.8.9.jar` and removes
what an earlier layout left in `mods/`. A file the package does not describe, a
path it escapes with, two jars, or a digest that is not one are refused with
their own sentence before anything is written — the package is unpacked into
`<gamedir>/.nebula-client-staging`, checked there, and only then installed.

The signed manifest's `package.format` says which shape a client release has, and
the launcher installs by that statement — never by the file's name or extension:

```
format: jar                          format: zip
1.8.9.jar                            nebula-files.json
  the mod itself                     .nebula/client/1.8.9.jar
```

A jar is the mod itself: `com/nebula/client/Nebula.class`, `mcmod.info` that names
Nebula, no `net/minecraft/` classes. A zip is the older package, which carries the
jar inside it. Either way the file lands as
`<gamedir>/.nebula/client/1.8.9.jar`. That file is the Nebula Client for
Minecraft 1.8.9 and never a vanilla Minecraft jar — the game's own jar stays in
`versions/1.8.9/1.8.9.jar`. It is not copied into `mods/` either: the launcher
attaches it to the class path of the launch command (`clientJar`), and Forge 1.8.9
discovers `@Mod` classes on every class path entry.

The launcher downloads it, verifies the SHA-256 (and the size, when the manifest
names one) against the signed manifest, checks a jar's shape and `mcmod.info`
before a byte is copied, unpacks a zip into `<gamedir>/.nebula-client-staging` and
verifies every entry against its `nebula-files.json`, and only then writes
`.nebula/client/1.8.9.jar`, the record and `.nebula/client-files.json`. A release
that fails any check installs nothing.

An installation that already holds the published jar is not downloaded again: its
SHA-256 and size are compared with the manifest first, so a reinstall of the same
release, and a Play on an installed client, transfer no bytes at all. An update
also removes what an earlier layout left behind — `mods/NebulaClient-*.jar` and
any other `.nebula/client/*.jar` — so one installation never holds two clients
that Forge would both load.

## Updating

| What | Who applies it | What it touches |
| --- | --- | --- |
| The launcher | the launcher itself (`launcher-manifest.json`) | files inside `<install dir>`; the running `Nebula.exe` is renamed aside and swept next start |
| The client | the launcher (`client-manifest.json`) | `.nebula/client/1.8.9.jar`, `.nebula/client.json`, `.nebula/client-files.json` |
| Minecraft / Forge / assets | the launcher, from Mojang's and Forge's own metadata | `libraries/`, `assets/`, `versions/` |

Nothing else is a target. `config/`, `saves/`, `screenshots/`, `options.txt` and
any other mod in `mods/` are never touched by an update: no release contains
them, and the only files the launcher deletes are a client jar an earlier layout
left in `mods/` (matching `NebulaClient-*.jar`) and an older
`.nebula/client/*.jar`.

An update is refused when the signature, the key id, the component, the channel,
the package size or the package digest does not match. A failed update leaves the
previous build in place.

## Errors

| Code | Meaning |
| --- | --- |
| `client` | the client could not be installed or verified |
| `not-installed` | the client is not installed in this game directory |
| `integrity` | the client's files differ; update it, or start anyway |
| `java` | no Java 8 was found and it could not be downloaded |
| `prepare` | a Minecraft file could not be fetched or written |
| `launch` | the process did not start |
| `launcher-update` | the launcher's own update failed |
| `cancelled` | the player cancelled |

## External requirements

1. **Two signing key pairs** — `launcher-release-1` and `client-release-1`. The
   private keys are GitHub Actions secrets (`LAUNCHER_SIGNING_KEY`,
   `CLIENT_SIGNING_KEY`); the public keys are embedded in the installer (launcher
   only) and the launcher (both). Both keyrings ship empty, and a build without a
   key refuses that component's releases instead of trusting them.
2. **A public releases repository** (`RELEASES_REPO`) with `RELEASES_TOKEN`, since
   the source repositories are private and players need the packages.
3. **`NEBULA_SOURCE_TOKEN`** — read access to the sibling repositories, so the
   launcher and client release workflows can use the reference signing tool.
4. **Manifest URL variables** — `LAUNCHER_MANIFEST_URL`, `CLIENT_MANIFEST_URL`,
   and the matching public keys (`LAUNCHER_PUBKEY`, `CLIENT_PUBKEY`).
5. **A Microsoft OAuth application** for a signed-in profile; until it exists the
   launcher starts an offline profile and stores no credential.
6. **A code signing certificate** for the executables, otherwise SmartScreen warns.
