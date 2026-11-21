// Package config holds the launcher's build-time constants and the few
// defaults a release build is allowed to override with -ldflags.
//
// The values that matter to the other two repositories — the Minecraft and
// Forge versions, the install record's file names, the payload's layout — are
// the ones in docs/CONTRACT.md. Changing one here means changing it there too.
package config

import (
	"fmt"
	"time"
)

const (
	// ProductName is the user visible product name.
	ProductName = "Nebula Client"
	// ProductShortName is used where the full name is too long.
	ProductShortName = "Nebula"
	// Publisher is written next to the product in metadata.
	Publisher = "Nebula"

	// LauncherVersion is this executable's version. It is independent of the
	// client version: a launcher fix ships without a new client jar.
	LauncherVersion = "1.0.0"
	// Channel is the release channel this launcher tracks.
	Channel = "stable"

	// DefaultEntrypoint is the executable name the installer records and this
	// launcher must therefore be built as (wails.json: outputfilename).
	DefaultEntrypoint = "Nebula.exe"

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

	// MarkerDir and MarkerFile are the installation record the installer owns
	// and this launcher only reads.
	MarkerDir  = ".nebula"
	MarkerFile = "install.json"
	// FileManifest is the integrity manifest the client's build writes.
	FileManifest = "nebula-files.json"
	// UpdateDir is where a downloaded update is unpacked before it is applied.
	UpdateDir = ".nebula-update"

	// WindowWidth and WindowHeight are the window's initial size.
	WindowWidth  = 960
	WindowHeight = 600
	MinWidth     = 880
	MinHeight    = 540

	// MaxManifestBytes caps the size of a manifest response.
	MaxManifestBytes = 1 << 20
	// MaxVersionJSONBytes caps a Minecraft version json.
	MaxVersionJSONBytes = 8 << 20
	// ManifestTimeout bounds the manifest request.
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
	// ForgeInstallerURL is the official 1.8.9 Forge installer. Its embedded
	// version.json is the authoritative library list, so the launcher reads it
	// instead of hard-coding one.
	ForgeInstallerURL = "https://maven.minecraftforge.net/net/minecraftforge/forge/" +
		ForgeFullVersion + "/forge-" + ForgeFullVersion + "-installer.jar"
	// AdoptiumAPI resolves the current Java 8 JRE for Windows x64, with the
	// package's SHA-256 in the same document.
	AdoptiumAPI = "https://api.adoptium.net/v3/assets/latest/8/hotspot" +
		"?architecture=x64&image_type=jre&os=windows&vendor=eclipse"
)

var (
	// ManifestURL is the signed release manifest this launcher checks for
	// updates. It points at the newest published release by default and can be
	// repointed without touching the source:
	//
	//	-ldflags "-X github.com/nebula-client/launcher/internal/config.ManifestURL=https://..."
	ManifestURL = "https://github.com/artem205455/Nebula-Installer/releases/latest/download/manifest.json"

	// DevMode relaxes production guards. It is only ever true in builds that
	// pass -X ...config.DevMode=true, never in a release build.
	DevMode = false
)

// UserAgent identifies the launcher to every host it talks to.
func UserAgent() string {
	return fmt.Sprintf("%s/%s (%s)", ProductShortName, LauncherVersion, Channel)
}
