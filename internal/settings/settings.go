// Package settings is the launcher's own small document: which game directory
// to use, which Java to run, and who is playing.
//
// It lives in %LOCALAPPDATA%\Nebula, never inside the install folder, so an
// update or a reinstall cannot lose it. Writes are atomic, the same guarantee the
// installer gives its installation record.
package settings

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"

	"github.com/nebula-client/launcher/internal/paths"
)

// Settings is the document on disk.
type Settings struct {
	// GameDir is where Minecraft keeps its data. Empty means "the install
	// folder", which is what the installer's layout expects.
	GameDir string `json:"gameDir,omitempty"`
	// JavaPath pins a Java executable. Empty means "find or download one".
	JavaPath string `json:"javaPath,omitempty"`
	// Username is the offline profile name.
	Username string `json:"username,omitempty"`
	// SkipIntegrity remembers a deliberate "start anyway".
	SkipIntegrity bool `json:"skipIntegrity,omitempty"`
	// MemoryMB is the JVM heap size.
	MemoryMB int `json:"memoryMB,omitempty"`
	// Language is the interface language: one of the Language* codes below.
	// Empty means "follow the system", which is what the window shows before
	// the player chooses.
	Language string `json:"language,omitempty"`
}

// The interface languages the launcher carries. They are the two the window is
// written in; an unknown code falls back to the system's language rather than
// to an interface with no strings.
const (
	LanguageSystem  = ""
	LanguageRussian = "ru"
	LanguageEnglish = "en"
)

// NormalizeLanguage maps anything that is not a language the launcher carries
// to "follow the system".
func NormalizeLanguage(lang string) string {
	switch strings.ToLower(strings.TrimSpace(lang)) {
	case LanguageRussian:
		return LanguageRussian
	case LanguageEnglish:
		return LanguageEnglish
	default:
		return LanguageSystem
	}
}

// DefaultMemoryMB is what the launcher starts with: enough for 1.8.9 with the
// client's modules, small enough for a laptop.
const DefaultMemoryMB = 2048

// Load reads the document, returning defaults when it does not exist yet.
func Load() (*Settings, error) {
	s := &Settings{MemoryMB: DefaultMemoryMB, Username: "Player"}
	data, err := os.ReadFile(paths.SettingsFile())
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return s, nil
		}
		return s, err
	}
	if err := json.Unmarshal(data, s); err != nil {
		// A damaged settings file costs a setting, not a launch.
		return &Settings{MemoryMB: DefaultMemoryMB, Username: "Player"}, nil
	}
	s.applyDefaults()
	return s, nil
}

// Save writes the document atomically.
func Save(s *Settings) error {
	if s == nil {
		return errors.New("settings are nil")
	}
	s.applyDefaults()
	path := paths.SettingsFile()
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return err
	}
	data, err := json.MarshalIndent(s, "", "  ")
	if err != nil {
		return err
	}
	tmp := path + ".tmp"
	if err := os.WriteFile(tmp, append(data, '\n'), 0o644); err != nil {
		return err
	}
	if err := os.Rename(tmp, path); err != nil {
		_ = os.Remove(tmp)
		return err
	}
	return nil
}

// ResolveGameDir returns the game directory to use: the configured one when it
// is set, otherwise %APPDATA%\.nebula.
//
// The game directory is the player's, not the installer's: it holds libraries,
// assets, versions, the client mod, worlds, screenshots and the client's
// settings. The install folder belongs to the installer and holds the launcher.
func ResolveGameDir(s *Settings, _ string) string {
	if s != nil && strings.TrimSpace(s.GameDir) != "" {
		return s.GameDir
	}
	return paths.DefaultGameDir()
}

// ClampMemory keeps the heap inside a range the JVM accepts.
func ClampMemory(mb int) int {
	switch {
	case mb <= 0:
		return DefaultMemoryMB
	case mb < 1024:
		return 1024
	case mb > 16384:
		return 16384
	default:
		return mb
	}
}

func (s *Settings) applyDefaults() {
	s.MemoryMB = ClampMemory(s.MemoryMB)
	s.Language = NormalizeLanguage(s.Language)
	if strings.TrimSpace(s.Username) == "" {
		s.Username = "Player"
	}
	if strings.TrimSpace(s.JavaPath) != "" {
		if _, err := os.Stat(s.JavaPath); err != nil {
			// A stale path is worse than none: fall back to discovery.
			s.JavaPath = ""
		}
	}
}

// Validate checks a candidate settings object before it is saved.
func (s *Settings) Validate() error {
	if s == nil {
		return errors.New("settings are nil")
	}
	if dir := strings.TrimSpace(s.GameDir); dir != "" {
		abs, err := paths.NormalizeUserPath(dir)
		if err != nil {
			return fmt.Errorf("game directory: %w", err)
		}
		s.GameDir = abs
	}
	if p := strings.TrimSpace(s.JavaPath); p != "" {
		abs, err := paths.NormalizeUserPath(p)
		if err != nil {
			return fmt.Errorf("java path: %w", err)
		}
		s.JavaPath = abs
	}
	if name := strings.TrimSpace(s.Username); name != "" {
		if len(name) > 16 {
			return fmt.Errorf("the player name is %d characters long, the limit is 16", len(name))
		}
		for _, r := range name {
			if r < 0x20 || r == ' ' {
				return errors.New("the player name contains a space or a control character")
			}
		}
	}
	return nil
}
