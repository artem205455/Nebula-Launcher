// Package install reads what Nebula Installer put on disk and keeps a launcher
// update honest.
//
// Nothing here writes the installation record: the installer owns it. The one
// exception is an update the launcher applied itself, which rewrites the record
// from the signed manifest it just verified — the same fields, the same file, so
// the installer still recognises the folder on its next run.
package install

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/nebula-client/launcher/internal/config"
)

// Marker is the installation record written by Nebula Installer.
type Marker struct {
	Product          string    `json:"product"`
	Version          string    `json:"version"`
	Channel          string    `json:"channel"`
	SHA256           string    `json:"sha256"`
	Entrypoint       string    `json:"entrypoint"`
	InstalledAt      time.Time `json:"installedAt"`
	InstallerVersion string    `json:"installerVersion"`
	ManifestURL      string    `json:"manifestUrl"`
	Files            int       `json:"files"`
	Bytes            int64     `json:"bytes"`
}

// MarkerPath is the path of the installation record for an install folder.
func MarkerPath(installDir string) string {
	return filepath.Join(installDir, config.MarkerDir, config.MarkerFile)
}

// ReadMarker loads the installation record. A missing record is reported as
// (nil, nil): the folder simply is not a Nebula installation as far as this
// launcher is concerned.
func ReadMarker(installDir string) (*Marker, error) {
	data, err := os.ReadFile(MarkerPath(installDir))
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return nil, nil
		}
		return nil, err
	}
	var m Marker
	if err := json.Unmarshal(data, &m); err != nil {
		return nil, fmt.Errorf("installation record is corrupt: %w", err)
	}
	if strings.TrimSpace(m.Version) == "" {
		return nil, errors.New("installation record has no version")
	}
	return &m, nil
}

// WriteMarker writes the record atomically: a temporary file is renamed onto it,
// so a power loss cannot leave a half-written record.
func WriteMarker(installDir string, m Marker) error {
	dir := filepath.Join(installDir, config.MarkerDir)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	data, err := json.MarshalIndent(m, "", "  ")
	if err != nil {
		return err
	}
	data = append(data, '\n')
	tmp := MarkerPath(installDir) + ".tmp"
	if err := os.WriteFile(tmp, data, 0o644); err != nil {
		return err
	}
	if err := os.Rename(tmp, MarkerPath(installDir)); err != nil {
		_ = os.Remove(tmp)
		return err
	}
	return nil
}

// Entrypoint resolves the launcher recorded for installDir, falling back to the
// configured default so a record lost between updates is still usable.
func Entrypoint(installDir string) (string, error) {
	m, err := ReadMarker(installDir)
	if err != nil {
		return "", err
	}
	name := config.LauncherEntrypoint
	if m != nil && strings.TrimSpace(m.Entrypoint) != "" {
		name = m.Entrypoint
	}
	exe := filepath.Join(installDir, name)
	if _, err := os.Stat(exe); err != nil {
		return "", fmt.Errorf("%s is not installed: %w", config.ProductName, err)
	}
	return exe, nil
}

// ModJar returns the Nebula Client jar the installation holds, or an error when
// there is exactly none.
//
// More than one jar in mods/ is a real failure, not a preference: two Nebula
// versions in the same folder is what a half-finished update looks like, and
// starting the game with both is worse than refusing.
func ModJar(installDir string) (string, error) {
	dir := filepath.Join(installDir, "mods")
	entries, err := os.ReadDir(dir)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return "", fmt.Errorf("no mods folder in %s", installDir)
		}
		return "", err
	}
	var found []string
	for _, e := range entries {
		if e.IsDir() {
			continue
		}
		name := strings.ToLower(e.Name())
		if strings.HasPrefix(name, "nebulaclient-") && strings.HasSuffix(name, ".jar") {
			found = append(found, filepath.Join(dir, e.Name()))
		}
	}
	switch len(found) {
	case 1:
		return found[0], nil
	case 0:
		return "", fmt.Errorf("no NebulaClient jar in %s", dir)
	default:
		return "", fmt.Errorf("%d NebulaClient jars in %s: %s", len(found), dir, strings.Join(found, ", "))
	}
}

// GameDirIsUsable reports whether dir holds (or can hold) a Minecraft game
// directory. An empty folder is fine — the launcher will fill it.
func GameDirIsUsable(dir string) error {
	st, err := os.Stat(dir)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return nil
		}
		return err
	}
	if !st.IsDir() {
		return fmt.Errorf("%s is not a folder", dir)
	}
	return nil
}
