# The Nebula contract

Three independent repositories, three jobs, one direction:

```
Nebula Installer  ──installs──►  Nebula Launcher  ──installs──►  Nebula Client
<install dir>                     <gamedir>        versions/1.8.9-SteinLoader/nebula
```

* **Installer** puts the launcher on disk. It does not install the client, Java,
  Minecraft, Stein Loader or a single game library.
* **Launcher** installs and updates the client inside the Stein runtime,
  downloads Stein's Java 25 runtime and installer when the machine has none,
  prepares Minecraft 1.8.9 on Stein Loader, and starts the game.
* **Client** is an embedded built-in component: main menu, ClickGUI, HUD,
  profiles, settings. It has no installer, no launcher and no network access.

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
`entrypoint` (a mod jar is not executable), and `key_id: "client-release-1"`.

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
https://installer.nebula.xyz.ci/client/stable/nebula-client-<version>.zip
https://installer.nebula.xyz.ci/launcher/stable/launcher-manifest.json
https://installer.nebula.xyz.ci/launcher/stable/nebula-launcher-<version>.zip
```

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
├── mods/                         the player's own mods; the launcher writes nothing here
├── .nebula/
│   └── client.json                the launcher's client record (version, jar, digest)
├── libraries/ assets/ versions/  filled by the launcher from Mojang and Stein's release
├── config/nebula/                 the client's settings and profiles — user data
├── saves/ screenshots/ options.txt   the game's, and the player's
└── versions/1.8.9-SteinLoader/    Stein Loader's own profile and patched 1.8.9 jar
    ├── nebula/
    │   ├── NebulaClient.steinmod  the embedded client, installed by the launcher
    │   └── boot/                  its Stein Loader Boot, extracted ahead of steinloader.jar
    └── runtime/                   Java 25
```

The game directory is deliberately not the install folder. The installer owns the
install folder and replaces the launcher in it; the game directory belongs to the
player and is never part of an installation transaction.

## The client package

```
NebulaClient.steinmod               the published mod itself (a jar with another extension)
```

The launcher downloads it, verifies its SHA-256 against the signed manifest,
reads and checks its `steinmod.json` (`id: nebula`, the entry class, the version)
and its embedded Stein Loader Boot before writing a byte, installs it inside the
Stein runtime as
`<gamedir>/versions/1.8.9-SteinLoader/nebula/NebulaClient.steinmod`, and writes
the record from the installed file. `mc.prepare` extracts the Boot classes to
`<gamedir>/versions/1.8.9-SteinLoader/nebula/boot` and puts that directory
first on the game's class path, ahead of `steinloader.jar`; there the runtime's
`dev.xavier.stein.loader.Boot` implements the Loader's `ModSource` and adds the
client to the Loader as a built-in mod. Nothing is written to `mods/`. A package
that fails any check installs nothing. An old file at
`mods/NebulaClient.steinmod`, written by an earlier launcher, is the launcher's
own and is removed when the client moves into the runtime.

An installed client whose version and jar digest already match the manifest is not
downloaded again: "do not download what is already verified" is a property of the
installer, not a hope.

## Updating

| What | Who applies it | What it touches |
| --- | --- | --- |
| The launcher | the launcher itself (`launcher-manifest.json`) | files inside `<install dir>`; the running `Nebula.exe` is renamed aside and swept next start |
| The client | the launcher (`client-manifest.json`) | `versions/1.8.9-SteinLoader/nebula/NebulaClient.steinmod`, its `boot/`, `.nebula/client.json` |
| Minecraft / Stein Loader / assets | the launcher, from Mojang's metadata and Stein's official installer | `libraries/`, `assets/`, `versions/1.8.9-SteinLoader/` |

Nothing else is a target. `config/`, `saves/`, `screenshots/`, `options.txt` and
every mod in `mods/` are never touched by an update, because no package
contains them and the launcher only replaces the embedded client, its extracted
boot and its record.

An update is refused when the signature, the key id, the component, the channel,
the package size or the package digest does not match. A failed update leaves the
previous build in place.

## Errors

| Code | Meaning |
| --- | --- |
| `client` | the client could not be installed or verified |
| `not-installed` | the client is not installed in this game directory |
| `integrity` | the client's files differ; update it, or start anyway |
| `java` | no Java 25 was found and it could not be downloaded |
| `prepare` | Minecraft 1.8.9 or Stein Loader could not be prepared |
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
