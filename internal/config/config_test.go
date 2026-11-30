package config

import (
	"encoding/json"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

// TestWailsConfigMatchesTheInstallContract is the integration check between this
// repository and the installer: the installer records an entrypoint name and
// creates a shortcut to it, so the launcher has to be built under exactly that
// name. A rename in wails.json would otherwise surface only on a user's machine.
func TestWailsConfigMatchesTheInstallContract(t *testing.T) {
	data, err := os.ReadFile(filepath.Join("..", "..", "wails.json"))
	if err != nil {
		t.Fatalf("wails.json: %v", err)
	}
	var cfg struct {
		Name           string `json:"name"`
		OutputFilename string `json:"outputfilename"`
		Info           struct {
			ProductName    string `json:"productName"`
			ProductVersion string `json:"productVersion"`
		} `json:"info"`
	}
	if err := json.Unmarshal(data, &cfg); err != nil {
		t.Fatalf("wails.json is not valid JSON: %v", err)
	}
	if cfg.OutputFilename+".exe" != LauncherEntrypoint {
		t.Fatalf("wails.json builds %q but the install layout expects %q",
			cfg.OutputFilename+".exe", LauncherEntrypoint)
	}
	if cfg.Info.ProductVersion != LauncherVersion {
		t.Fatalf("wails.json productVersion is %q, config.LauncherVersion is %q",
			cfg.Info.ProductVersion, LauncherVersion)
	}
	if !strings.EqualFold(cfg.Name, "nebula-launcher") {
		t.Fatalf("wails.json name = %q, want nebula-launcher", cfg.Name)
	}
}

// TestFrontendIsPresent proves the embed directive has something to embed.
func TestFrontendIsPresent(t *testing.T) {
	dir := filepath.Join("..", "..", "frontend", "dist")
	// logo.png is the original mark: the launcher must ship it, because the
	// page's images have nothing else to load.
	for _, name := range []string{"index.html", "app.js", "styles.css", "logo.png"} {
		info, err := os.Stat(filepath.Join(dir, name))
		if err != nil {
			t.Fatalf("frontend/dist/%s is missing: %v", name, err)
		}
		if info.Size() == 0 {
			t.Fatalf("frontend/dist/%s is empty", name)
		}
	}
	// The old violet mark must not come back: it is what the window rendered
	// instead of the logo.
	if _, err := os.Stat(filepath.Join(dir, "logo.svg")); err == nil {
		t.Fatal("frontend/dist/logo.svg still exists; the launcher must use logo.png")
	}
	html, err := os.ReadFile(filepath.Join(dir, "index.html"))
	if err != nil {
		t.Fatalf("index.html: %v", err)
	}
	for _, want := range []string{"app.js", "styles.css", "logo.png"} {
		if !strings.Contains(string(html), want) {
			t.Fatalf("index.html does not reference %s", want)
		}
	}
}

// TestManifestURLsAreSeparateAndHTTPS is the contract's most important property:
// two components, two manifests, two public HTTPS locations. One URL for both
// would make it impossible to update the client without the launcher.
func TestManifestURLsAreSeparateAndHTTPS(t *testing.T) {
	// These are the values in the source. A release build overrides them with
	// -ldflags and may name a plain http distribution server
	// (docs/CONTRACT.md); what this test pins is that the default is https, so a
	// build that was given no URLs talks to a TLS host.
	if !strings.HasPrefix(LauncherManifestURL, "https://") {
		t.Fatalf("the default LauncherManifestURL must be https, got %q", LauncherManifestURL)
	}
	if !strings.HasPrefix(ClientManifestURL, "https://") {
		t.Fatalf("the default ClientManifestURL must be https, got %q", ClientManifestURL)
	}
	if LauncherManifestURL == ClientManifestURL {
		t.Fatal("the launcher and the client must not share one manifest")
	}
	if !strings.Contains(LauncherManifestURL, ComponentLauncher) {
		t.Fatalf("LauncherManifestURL %q does not name the launcher", LauncherManifestURL)
	}
	if !strings.Contains(ClientManifestURL, ComponentClient) {
		t.Fatalf("ClientManifestURL %q does not name the client", ClientManifestURL)
	}
	for _, url := range []string{MojangVersionManifest, MojangLibraries, MojangResources, ForgeMaven, ForgeInstallerURL, AdoptiumAPI} {
		if !strings.HasPrefix(url, "https://") {
			t.Fatalf("%q must be https", url)
		}
	}
}

// TestTheDefaultManifestURLsCarryTheGatewayPort pins the address a build gets
// when it is assembled without -ldflags: the distribution server answers both
// manifests on its gateway port, 39079. The same host on :443 serves the
// download page, so a fallback that dropped the port asked a page for a release
// document — which is how an older launcher ended up unable to fetch the
// client's zip.
func TestTheDefaultManifestURLsCarryTheGatewayPort(t *testing.T) {
	for _, raw := range []string{LauncherManifestURL, ClientManifestURL} {
		parsed, err := url.Parse(raw)
		if err != nil || parsed.Host == "" {
			t.Fatalf("%q is not a URL", raw)
		}
		if got := parsed.Port(); got != "39079" {
			t.Fatalf("%q uses port %q, want the distribution gateway's 39079", raw, got)
		}
		if !strings.HasSuffix(parsed.Path, "-manifest.json") {
			t.Fatalf("%q does not name a signed manifest", raw)
		}
	}
}

// TestPlainHTTPHostsFollowsTheBuildURLs pins the one place a build may accept a
// plain http release URL: the hosts its own manifest URLs name. A build with
// https URLs allows nothing, so a manifest cannot talk it into plain http.
func TestPlainHTTPHostsFollowsTheBuildURLs(t *testing.T) {
	originalLauncher, originalClient := LauncherManifestURL, ClientManifestURL
	t.Cleanup(func() {
		LauncherManifestURL, ClientManifestURL = originalLauncher, originalClient
	})

	LauncherManifestURL = "https://releases.example.test/launcher/stable/launcher-manifest.json"
	ClientManifestURL = "https://releases.example.test/client/stable/client-manifest.json"
	if got := PlainHTTPHosts(); len(got) != 0 {
		t.Fatalf("an https build must allow no plain http, got %v", got)
	}

	LauncherManifestURL = "http://151.115.98.31:39081/launcher/stable/launcher-manifest.json"
	ClientManifestURL = "http://151.115.98.31:39080/client/stable/client-manifest.json"
	got := PlainHTTPHosts()
	if len(got) != 2 || got[0] != "151.115.98.31:39081" || got[1] != "151.115.98.31:39080" {
		t.Fatalf("PlainHTTPHosts() = %v, want both distribution hosts", got)
	}

	// The same host twice is listed once.
	ClientManifestURL = "http://151.115.98.31:39081/client/stable/client-manifest.json"
	if got := PlainHTTPHosts(); len(got) != 1 {
		t.Fatalf("PlainHTTPHosts() = %v, want one entry", got)
	}
}

// TestCleanURLRemovesOnlyWhatCannotBeInAURL pins the one cleaning the launcher
// performs on its manifest URLs: a zero-width character pasted into a repository
// variable with one must not survive into every request, and nothing else may be
// touched.
func TestCleanURLRemovesOnlyWhatCannotBeInAURL(t *testing.T) {
	cases := []struct {
		in      string
		want    string
		removed int
	}{
		{"http://151.115.98.31:39081/launcher/stable/launcher-manifest.json",
			"http://151.115.98.31:39081/launcher/stable/launcher-manifest.json", 0},
		{"http://151.115.98.31:39081/launcher/stable/launcher-manifest.json\u2060",
			"http://151.115.98.31:39081/launcher/stable/launcher-manifest.json", 1},
		// two leading spaces, a zero width space, a trailing space, a newline
		{"  https://example.test/a\u200B.json \n", "https://example.test/a.json", 5},
		{"https://example.test/\uFEFFa.json", "https://example.test/a.json", 1},
	}
	for _, tc := range cases {
		got, removed := CleanURL(tc.in)
		if got != tc.want || len(removed) != tc.removed {
			t.Fatalf("CleanURL(%q) = %q / %v, want %q with %d removed",
				tc.in, got, removed, tc.want, tc.removed)
		}
	}

	const odd = "https://example.test/a%20b?q=1#frag"
	if got, removed := CleanURL(odd); got != odd || removed != nil {
		t.Fatalf("CleanURL(%q) = %q / %v, want it untouched", odd, got, removed)
	}
}

// TestVersionNamesAgree pins the naming the Forge profile is stored under.
func TestVersionNamesAgree(t *testing.T) {
	if VersionDir == "" || strings.ContainsAny(VersionDir, `/\`) {
		t.Fatalf("VersionDir %q must be a plain folder name", VersionDir)
	}
	if !strings.HasPrefix(ForgeFullVersion, MinecraftVersion+"-") {
		t.Fatalf("ForgeFullVersion %q does not belong to Minecraft %s", ForgeFullVersion, MinecraftVersion)
	}
	if !strings.Contains(ForgeFullVersion, ForgeVersion) {
		t.Fatalf("ForgeFullVersion %q does not carry Forge %s", ForgeFullVersion, ForgeVersion)
	}
	if !strings.HasSuffix(LauncherEntrypoint, ".exe") {
		t.Fatalf("LauncherEntrypoint %q must be an .exe", LauncherEntrypoint)
	}
	if !strings.HasSuffix(ClientModPrefix, "-") {
		t.Fatalf("ClientModPrefix %q must end in a dash", ClientModPrefix)
	}
}


// TestTheSkinsAddressIsAPrefixOnTheDistributionHost pins the address a build
// carries: the Nebula Skins API answers as a path on the distribution server
// that already publishes this product, so the launcher is not pointed at a
// host of its own, and the address stays overridable with -ldflags.
func TestTheSkinsAddressIsAPrefixOnTheDistributionHost(t *testing.T) {
	skins, err := url.Parse(SkinsBaseURL)
	if err != nil || skins.Host == "" {
		t.Fatalf("SkinsBaseURL = %q", SkinsBaseURL)
	}
	if !strings.EqualFold(skins.Scheme, "https") {
		t.Fatalf("SkinsBaseURL must be https: %q", SkinsBaseURL)
	}
	if skins.Path != "/api/skins" {
		t.Fatalf("SkinsBaseURL = %q, want the API's prefix /api/skins", SkinsBaseURL)
	}
	if SkinsBaseURL != "https://installer.nebula.xyz.ci:39079/api/skins" {
		t.Fatalf("SkinsBaseURL = %q, want the distribution server's address, "+
			"the gateway port and the API prefix", SkinsBaseURL)
	}
	manifest, err := url.Parse(ClientManifestURL)
	if err != nil || manifest.Host == "" {
		t.Fatalf("ClientManifestURL = %q", ClientManifestURL)
	}
	if !strings.EqualFold(skins.Hostname(), manifest.Hostname()) {
		t.Fatalf("SkinsBaseURL is %q but the product is already published at %q: "+
			"the API is a path on that address, not a host of its own", skins.Host, manifest.Host)
	}
	if got := skins.Port(); got != "39079" {
		t.Fatalf("SkinsBaseURL uses port %q, want the gateway's 39079: the service "+
			"renders image URLs from its own public base, so the launcher and the mod would "+
			"refuse every skin and cape as a foreign origin", got)
	}
	if !strings.EqualFold(skins.Hostname(), manifest.Hostname()) {
		t.Fatalf("SkinsBaseURL names host %q but the product is published at %q",
			skins.Hostname(), manifest.Hostname())
	}
}


// TestTheNebulaPanelIsNotConfiguredWithoutABuildValue is the honest state of
// the second sign-in: a build that names no panel cannot offer it, and says
// not_configured rather than a session it does not have.
func TestTheNebulaPanelIsNotConfiguredWithoutABuildValue(t *testing.T) {
	saved := NebulaPanelURL
	defer func() { NebulaPanelURL = saved }()

	NebulaPanelURL = ""
	if NebulaPanelConfigured() {
		t.Fatal("an empty panel address is not a configuration")
	}
	NebulaPanelURL = "https://panel.example.test"
	if !NebulaPanelConfigured() {
		t.Fatal("a named panel address is a configuration")
	}
}
