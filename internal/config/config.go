// Package config holds the launcher's build-time constants and the few
// defaults a release build is allowed to override with -ldflags.
//
// The architecture this file encodes:
//
//	Installer  installs this executable, and nothing else
//	Launcher   installs, verifies and updates the client mod, prepares Minecraft
//	Client     the mod itself
//
// The launcher therefore knows two release manifests — its own and the client's
// — and two public keys. The launcher's own updates and the client's updates
// move independently, and neither can be mistaken for the other: the manifests
// name their component and both are signed.
package config

import (
	"fmt"
	"net/url"
	"strings"
	"time"
	"unicode"
)

const (
	// ProductName is the user visible product name.
	ProductName = "Nebula"
	// ProductShortName is used where the full name is too long.
	ProductShortName = "Nebula"
	// Publisher is written next to the product in metadata.
	Publisher = "Nebula"

	// LauncherVersion is this executable's version. It is independent of the
	// client version: a launcher fix ships without a new client jar.
	LauncherVersion = "1.0.0"
	// Channel is the release channel this launcher tracks.
	Channel = "stable"

	// LauncherEntrypoint is the executable name the installer records and this
	// launcher must therefore be built as (wails.json: outputfilename).
	LauncherEntrypoint = "Nebula.exe"

	// The components a manifest may describe.
	ComponentLauncher = "launcher"
	ComponentClient   = "client"

	// MinecraftVersion and ForgeFullVersion are the pair the client jar is
	// compiled against. 1.8.9 Forge has no newer equivalent.
	MinecraftVersion = "1.8.9"
	ForgeVersion     = "11.15.1.2318"
	ForgeFullVersion = "1.8.9-11.15.1.2318-1.8.9"

	// VersionDir is the folder under versions/ that holds the Forge profile,
	// and the name the game is launched with (--version).
	VersionDir = "1.8.9-forge"
	// ForgeTweakClass is what launchwrapper needs to start FML.
	ForgeTweakClass = "net.minecraftforge.fml.common.launcher.FMLTweaker"

	// MarkerDir is the launcher's own metadata inside the install folder; the
	// installer writes install.json there and this launcher only reads it.
	MarkerDir  = ".nebula"
	MarkerFile = "install.json"
	// UpdateDir is where a downloaded launcher update is unpacked.
	UpdateDir = ".nebula-update"

	// ClientMetadataDir is where the launcher records the installed client, in
	// the game directory. The client reads these two documents at startup.
	ClientMetadataDir = ".nebula"
	// ClientRecordFile names the installed client's record (version, jar, digest).
	ClientRecordFile = "client.json"
	// ClientFilesFile is the package's own checksum manifest, kept beside the
	// record so the client can verify the jar it is running from.
	ClientFilesFile = "client-files.json"
	// ClientFilesInPackage is the file name the client's build puts the checksum
	// manifest under inside its package.
	ClientFilesInPackage = "nebula-files.json"
	// ClientStagingDir is where a downloaded client package is unpacked.
	ClientStagingDir = ".nebula-client-staging"
	// ClientModPrefix is the jar name prefix that marks a Nebula mod in mods/.
	ClientModPrefix = "NebulaClient-"

	// WindowWidth and WindowHeight are the window's initial size. The window
	// opens wide enough for the sidebar, the hero and the four cards beside it,
	// which is the layout the launcher is designed around.
	WindowWidth  = 1180
	WindowHeight = 720
	MinWidth     = 980
	MinHeight    = 620

	// MaxManifestBytes caps the size of a manifest response.
	MaxManifestBytes = 1 << 20
	// MaxVersionJSONBytes caps a Minecraft version json.
	MaxVersionJSONBytes = 8 << 20
	// ManifestTimeout bounds a manifest request.
	ManifestTimeout = 30 * time.Second
	// MetadataTimeout bounds the Mojang and Adoptium metadata requests.
	MetadataTimeout = 30 * time.Second
	// DownloadTimeout bounds a single large download.
	DownloadTimeout = 30 * time.Minute
	// DownloadRetries is how many extra attempts a transient failure gets.
	DownloadRetries = 3
	// RetryBaseDelay is doubled after every failed attempt.
	RetryBaseDelay = 700 * time.Millisecond
	// DownloadBuffer is the copy buffer used while streaming to disk.
	DownloadBuffer = 64 << 10
	// ProgressInterval throttles progress callbacks to the UI.
	ProgressInterval = 90 * time.Millisecond
	// AssetWorkers is how many asset objects are fetched at once.
	AssetWorkers = 8
	// LibraryWorkers is how many libraries are fetched at once.
	LibraryWorkers = 4
	// VerifyWorkers is how many files the integrity pass hashes at once.
	VerifyWorkers = 4

	// The Nebula Skins connection (docs/CONTRACT-SKINS.md §6.2–6.3). One
	// attempt lives long enough for a person to finish it in the browser; the
	// launcher then polls it every two seconds. One call on the service is
	// bounded here rather than by the service's own timeout, and one skin's
	// file is fetched with a shorter bound of its own, so a preview the
	// player is waiting for never holds up a whole page for a minute.
	SkinsPollInterval   = 2 * time.Second
	SkinsLinkTimeout    = 10 * time.Minute
	SkinsOpTimeout      = 2 * time.Minute
	SkinsPreviewTimeout = 5 * time.Second

	// ServerPingTimeout bounds one status query of one favourite server. A
	// server that does not answer inside it is reported as unchecked, never
	// as offline with numbers nobody measured.
	ServerPingTimeout = 3 * time.Second
	// OptiFineTimeout bounds one install of the file the player chose from the
	// official page: unpacking and digesting one jar, not a download.
	OptiFineTimeout = 2 * time.Minute
)

// URLs used to prepare the game. All of them are official, public and HTTPS.
const (
	// MojangVersionManifest lists every published Minecraft version.
	MojangVersionManifest = "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json"
	// MojangLibraries serves the vanilla libraries.
	MojangLibraries = "https://libraries.minecraft.net/"
	// MojangResources serves the asset objects.
	MojangResources = "https://resources.download.minecraft.net/"
	// ForgeMaven serves the Forge libraries and the Forge installer.
	ForgeMaven = "https://maven.minecraftforge.net"
	// ForgeInstallerURL is the official 1.8.9 Forge installer. Its install
	// profile is the authoritative library list, so the launcher reads it
	// instead of hard-coding one.
	ForgeInstallerURL = "https://maven.minecraftforge.net/net/minecraftforge/forge/" +
		ForgeFullVersion + "/forge-" + ForgeFullVersion + "-installer.jar"
	// AdoptiumAPI resolves the current Java 8 JRE for Windows x64, with the
	// package's SHA-256 in the same document.
	AdoptiumAPI = "https://api.adoptium.net/v3/assets/latest/8/hotspot" +
		"?architecture=x64&image_type=jre&os=windows&vendor=eclipse"
)

var (
	// LauncherManifestURL is the signed manifest for this executable's own
	// updates, served by the Nebula distribution server (cmd/nebula-server in the
	// installer repository). The installer reads the same document.
	//
	//	-ldflags "-X github.com/nebula-client/launcher/internal/config.LauncherManifestURL=https://..."
	LauncherManifestURL = "https://installer.nebula.xyz.ci/launcher/stable/launcher-manifest.json"

	// ClientManifestURL is the signed manifest for the Minecraft mod, on the same
	// server under the client's own route. It is a separate document with its own
	// version and its own key, so the client can be updated without touching the
	// launcher and the other way round.
	//
	//	-ldflags "-X github.com/nebula-client/launcher/internal/config.ClientManifestURL=https://..."
	ClientManifestURL = "https://installer.nebula.xyz.ci/client/stable/client-manifest.json"

	// SkinsBaseURL is the Nebula Skins API this launcher connects to. The API
	// is not a host of its own: it answers as a path on the distribution
	// server that already publishes this product, so this address is that
	// server's own address and gateway port (39079) plus its prefix
	// (/api/skins). The port is not optional: the service renders every skin
	// and cape URL from the same base, and the launcher and the mod refuse
	// an image whose origin differs from the base they were given. A build
	// that overrides this value must keep the port and be https (internal/skins
	// accepts plain http only on this machine, for a local run).
	//
	//	-ldflags "-X github.com/nebula-client/launcher/internal/config.SkinsBaseURL=https://..."
	SkinsBaseURL = "https://installer.nebula.xyz.ci:39079/api/skins"

	// NebulaPanelURL is the Nebula Account panel this build would use for the
	// second sign-in. It is empty in every build today: the panel's adapter
	// does not exist yet, so the window reports not_configured instead of a
	// session it does not have.
	//
	//	-ldflags "-X github.com/nebula-client/launcher/internal/config.NebulaPanelURL=https://..."
	NebulaPanelURL = ""

	// DevMode relaxes production guards. It is only ever true in builds that
	// pass -X ...config.DevMode=true, never in a release build.
	DevMode = false

	// MicrosoftClientID is the Microsoft Entra application (client) ID the
	// sign-in uses. It is a public identifier, never a secret, and it is the
	// registration named "Nebula-Client":
	//
	//	accounts in any organizational directory and personal accounts
	//	redirect URI http://localhost (loopback, the port is the launcher's)
	//	public client flows enabled, access token version 2, no client secret
	//
	// The workflows pass it explicitly with -X, and a local build gets the
	// same value from here; neither may differ, and neither may ship a build
	// without it (internal/config's oauth_test.go holds both to that).
	//
	//	-ldflags "-X github.com/nebula-client/launcher/internal/config.MicrosoftClientID=<id>"
	MicrosoftClientID = "ff21113e-815a-4837-bd33-5b32978c4e19"

	// MicrosoftTenantID is the directory the application was registered in.
	// The launcher does not put it in a request: it asks the consumers
	// authority, because a Minecraft Java account is a personal Microsoft
	// account. The value is kept here so the registration can be traced back
	// from the binary (docs/AUTH.md).
	MicrosoftTenantID = "5907b0b9-1bec-40b3-bfdd-403f8a8e1764"
)

// NebulaPanelConfigured reports whether this build names a Nebula Account
// panel at all. A build that names none cannot offer the second sign-in, and the
// window says so rather than showing an account it does not have.
func NebulaPanelConfigured() bool {
	return strings.TrimSpace(NebulaPanelURL) != ""
}

// UserAgent identifies the launcher to every host it talks to.
func UserAgent() string {
	return fmt.Sprintf("%s-Launcher/%s (%s)", ProductShortName, LauncherVersion, Channel)
}

// CleanURL removes the characters that cannot be part of a URL — whitespace and
// the invisible formatting ones — and returns them as "U+2060" style codepoints.
//
// Both manifest URLs reach a release build through repository variables and
// -ldflags. A zero-width character pasted along with one is invisible everywhere
// it is displayed, and it turns every request into a 404 for a document published
// under exactly the address it appears to be. Only these characters are removed;
// nothing else in the URL is touched, so a genuinely different URL stays
// different.
func CleanURL(raw string) (string, []string) {
	var b strings.Builder
	b.Grow(len(raw))
	var removed []string
	for _, r := range raw {
		if unicode.IsSpace(r) || invisibleRune(r) {
			removed = append(removed, fmt.Sprintf("U+%04X", r))
			continue
		}
		b.WriteRune(r)
	}
	return b.String(), removed
}

// invisibleRune reports whether r is a zero-width or formatting character that
// cannot be part of a URL or an asset name: word joiner, zero width space and
// joiners, the bidi marks and embeddings, the invisible operators, a BOM, the
// soft hyphen, and control characters.
func invisibleRune(r rune) bool {
	switch r {
	case '\u00AD', '\u180E', '\u200B', '\u200C', '\u200D', '\u200E', '\u200F',
		'\u202A', '\u202B', '\u202C', '\u202D', '\u202E',
		'\u2060', '\u2061', '\u2062', '\u2063', '\u2064', '\uFEFF':
		return true
	}
	return r < 0x20 || r == 0x7F
}

// PlainHTTPHosts lists the "host:port" values for which a plain http release URL
// is accepted.
//
// It is derived from the two manifest URLs this build carries — never from an
// environment variable, never from a manifest. A build published over https
// allows no plain http at all; the deployed build, whose two manifests are at
// https://installer.nebula.xyz.ci, allows those two hosts and no others. A
// signed manifest that names a third http host is refused even though its
// signature is valid, which is the whole point of deriving the list here.
func PlainHTTPHosts() []string {
	hosts := make([]string, 0, 2)
	for _, raw := range []string{LauncherManifestURL, ClientManifestURL} {
		cleaned, _ := CleanURL(raw)
		u, err := url.Parse(strings.TrimSpace(cleaned))
		if err != nil || !strings.EqualFold(u.Scheme, "http") {
			continue
		}
		host := strings.TrimSpace(u.Host)
		if host == "" {
			continue
		}
		duplicate := false
		for _, known := range hosts {
			if strings.EqualFold(known, host) {
				duplicate = true
				break
			}
		}
		if !duplicate {
			hosts = append(hosts, host)
		}
	}
	return hosts
}
