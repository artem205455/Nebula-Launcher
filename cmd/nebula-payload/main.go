// Command nebula-payload assembles the launcher's half of the Nebula install
// tree, so a release payload is built by a program rather than by hand.
//
// It writes:
//
//	payload/Nebula.exe
//	payload/versions/1.8.9-forge/1.8.9-forge.json
//
// The version profile is not invented: it is the launch profile the official
// Forge installer carries — for 1.8.9, install_profile.json's versionInfo — with
// its id set to the folder name the launcher uses. The client jar and
// nebula-files.json are added by the client's build and by
// `nebula-release filemanifest` in the installer's repository, in that order.
package main

import (
	"archive/zip"
	"context"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"os"
	"path"
	"path/filepath"
	"strings"

	"github.com/nebula-client/launcher/internal/config"
	"github.com/nebula-client/launcher/internal/download"
)

func main() {
	exe := flag.String("exe", filepath.Join("build", "bin", "Nebula.exe"), "the built launcher executable")
	out := flag.String("out", filepath.Join("build", "payload"), "the payload directory to write")
	flag.Parse()

	if err := run(*exe, *out); err != nil {
		fmt.Fprintf(os.Stderr, "nebula-payload: %v\n", err)
		os.Exit(1)
	}
}

func run(exePath, outDir string) error {
	if strings.TrimSpace(exePath) == "" {
		return errors.New("no -exe given")
	}
	info, err := os.Stat(exePath)
	if err != nil {
		return fmt.Errorf("the launcher executable %s is missing: %w", exePath, err)
	}
	if info.IsDir() || info.Size() == 0 {
		return fmt.Errorf("%s is not a usable executable", exePath)
	}
	if !strings.HasSuffix(strings.ToLower(exePath), ".exe") {
		return fmt.Errorf("%s is not an .exe", exePath)
	}

	for _, dir := range []string{
		outDir,
		filepath.Join(outDir, "versions", config.VersionDir),
	} {
		if err := os.MkdirAll(dir, 0o755); err != nil {
			return err
		}
	}

	if err := copyFile(exePath, filepath.Join(outDir, config.DefaultEntrypoint)); err != nil {
		return fmt.Errorf("cannot place %s: %w", config.DefaultEntrypoint, err)
	}

	versionPath := filepath.Join(outDir, "versions", config.VersionDir, config.VersionDir+".json")
	if err := writeForgeProfile(versionPath); err != nil {
		return err
	}
	fmt.Printf("nebula-payload: %s\n", outDir)
	return nil
}

// writeForgeProfile downloads the official Forge installer, takes its embedded
// version.json and writes it under the name the launcher launches.
func writeForgeProfile(target string) error {
	temp, err := os.MkdirTemp("", "nebula-forge-")
	if err != nil {
		return err
	}
	defer func() { _ = os.RemoveAll(temp) }()

	installer := filepath.Join(temp, "forge-installer.jar")
	fmt.Printf("nebula-payload: fetching the Forge %s profile\n", config.ForgeVersion)
	ctx, cancel := context.WithTimeout(context.Background(), config.DownloadTimeout)
	defer cancel()
	if _, err := download.Fetch(ctx, config.ForgeInstallerURL, installer, download.Options{
		Timeout: config.DownloadTimeout,
	}); err != nil {
		return fmt.Errorf("cannot download the Forge installer: %w", err)
	}

	raw, err := zipEntry(installer, "version.json")
	if err != nil {
		// Older installers (the 1.8.9 one among them) keep the same document
		// under install_profile.json's versionInfo. Either location is the
		// Forge profile Forge itself publishes; neither is invented here.
		profile, profileErr := zipEntry(installer, "install_profile.json")
		if profileErr != nil {
			return fmt.Errorf("the Forge installer has neither version.json nor install_profile.json: %v", err)
		}
		var wrapper struct {
			VersionInfo json.RawMessage `json:"versionInfo"`
		}
		if unmarshalErr := json.Unmarshal(profile, &wrapper); unmarshalErr != nil {
			return fmt.Errorf("the Forge install_profile.json is not valid JSON: %w", unmarshalErr)
		}
		if len(wrapper.VersionInfo) == 0 {
			return errors.New("the Forge install_profile.json carries no versionInfo")
		}
		raw = wrapper.VersionInfo
	}
	var document map[string]any
	if err := json.Unmarshal(raw, &document); err != nil {
		return fmt.Errorf("the Forge version.json is not valid JSON: %w", err)
	}
	// The launcher launches versions/<VersionDir> and FML looks the profile up
	// by that name, so the id inside the document has to agree with the folder.
	document["id"] = config.VersionDir
	if inherited, ok := document["inheritsFrom"].(string); !ok || strings.TrimSpace(inherited) == "" {
		document["inheritsFrom"] = config.MinecraftVersion
	}
	for _, field := range []string{"mainClass", "minecraftArguments", "libraries"} {
		if _, ok := document[field]; !ok {
			return fmt.Errorf("the Forge version.json has no %q", field)
		}
	}

	encoded, err := json.MarshalIndent(document, "", "  ")
	if err != nil {
		return err
	}
	if err := os.MkdirAll(filepath.Dir(target), 0o755); err != nil {
		return err
	}
	if err := os.WriteFile(target, append(encoded, '\n'), 0o644); err != nil {
		return err
	}
	fmt.Printf("nebula-payload: wrote %s\n", target)
	return nil
}

func zipEntry(archivePath, name string) ([]byte, error) {
	reader, err := zip.OpenReader(archivePath)
	if err != nil {
		return nil, err
	}
	defer reader.Close()
	want := path.Clean(strings.TrimSpace(name))
	for _, f := range reader.File {
		if path.Clean(f.Name) != want {
			continue
		}
		rc, err := f.Open()
		if err != nil {
			return nil, err
		}
		defer rc.Close()
		return io.ReadAll(io.LimitReader(rc, 32<<20))
	}
	// Naming a few entries makes a wrong guess about the archive self-evident in
	// the log instead of a mystery.
	var seen []string
	for _, f := range reader.File {
		if len(seen) >= 12 {
			seen = append(seen, "…")
			break
		}
		seen = append(seen, f.Name)
	}
	return nil, fmt.Errorf("%s is not in %s (it holds: %s)", name, archivePath, strings.Join(seen, ", "))
}

func copyFile(src, dst string) error {
	in, err := os.Open(src)
	if err != nil {
		return err
	}
	defer in.Close()
	if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
		return err
	}
	out, err := os.OpenFile(dst, os.O_CREATE|os.O_TRUNC|os.O_WRONLY, 0o755)
	if err != nil {
		return err
	}
	if _, err := io.Copy(out, in); err != nil {
		_ = out.Close()
		return err
	}
	if err := out.Sync(); err != nil {
		_ = out.Close()
		return err
	}
	return out.Close()
}
