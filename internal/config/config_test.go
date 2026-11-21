package config

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

// TestWailsConfigMatchesTheContract is the integration check between this
// repository and the installer: the installer records an entrypoint name and
// creates a shortcut to it, so the launcher has to be built under exactly that
// name. A rename in wails.json would otherwise surface only on a user's machine.
func TestWailsConfigMatchesTheContract(t *testing.T) {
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
	if cfg.OutputFilename+".exe" != DefaultEntrypoint {
		t.Fatalf("wails.json builds %q but the install layout expects %q",
			cfg.OutputFilename+".exe", DefaultEntrypoint)
	}
	if cfg.Info.ProductVersion != LauncherVersion {
		t.Fatalf("wails.json productVersion is %q, config.LauncherVersion is %q",
			cfg.Info.ProductVersion, LauncherVersion)
	}
	if !strings.EqualFold(cfg.Name, "nebula-launcher") {
		t.Fatalf("wails.json name = %q, want nebula-launcher", cfg.Name)
	}
}

// TestFrontendIsPresent proves the embed directive has something to embed: a
// missing frontend fails `wails build` in a way that reads like a toolchain bug.
func TestFrontendIsPresent(t *testing.T) {
	dir := filepath.Join("..", "..", "frontend", "dist")
	for _, name := range []string{"index.html", "app.js", "styles.css", "logo.svg"} {
		info, err := os.Stat(filepath.Join(dir, name))
		if err != nil {
			t.Fatalf("frontend/dist/%s is missing: %v", name, err)
		}
		if info.Size() == 0 {
			t.Fatalf("frontend/dist/%s is empty", name)
		}
	}
	html, err := os.ReadFile(filepath.Join(dir, "index.html"))
	if err != nil {
		t.Fatalf("index.html: %v", err)
	}
	for _, want := range []string{"app.js", "styles.css", "logo.svg"} {
		if !strings.Contains(string(html), want) {
			t.Fatalf("index.html does not reference %s", want)
		}
	}
}

// TestManifestURLIsHTTPS keeps the update check on a scheme the downloader will
// accept; a mistyped default would otherwise only fail at runtime.
func TestManifestURLIsHTTPS(t *testing.T) {
	if !strings.HasPrefix(ManifestURL, "https://") {
		t.Fatalf("ManifestURL must be https, got %q", ManifestURL)
	}
	for _, url := range []string{MojangVersionManifest, MojangLibraries, MojangResources, ForgeMaven, ForgeInstallerURL, AdoptiumAPI} {
		if !strings.HasPrefix(url, "https://") {
			t.Fatalf("%q must be https", url)
		}
	}
}

// TestVersionNamesAgree pins the naming the Forge profile is stored under: the
// launcher writes versions/<VersionDir>/<VersionDir>.json and passes the same
// name as --version, and FML reads it back by that name.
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
	if !strings.HasSuffix(DefaultEntrypoint, ".exe") {
		t.Fatalf("DefaultEntrypoint %q must be an .exe", DefaultEntrypoint)
	}
}
