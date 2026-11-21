// Package paths resolves the folders the launcher touches and validates user
// supplied paths.
//
// The install folder is where the launcher itself lives: the installer unpacks
// the payload into it, so the executable's own directory is the one fact that
// needs no configuration. Everything the launcher stores about itself — logs,
// the selected game directory, the Java runtime — lives under %LOCALAPPDATA%\Nebula
// and never inside the install folder, so a reinstall cannot lose it.
package paths

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"strings"
)

// ErrEmpty is returned for a blank path.
var ErrEmpty = errors.New("path is empty")

var (
	winVarRe    = regexp.MustCompile(`%([A-Za-z0-9_#()]+)%`)
	dollarVarRe = regexp.MustCompile(`\$\{([A-Za-z0-9_]+)\}|\$([A-Za-z0-9_]+)`)
)

// reservedNames are the Windows device names that can never be used as a file
// or directory name, with or without an extension.
var reservedNames = map[string]bool{
	"CON": true, "PRN": true, "AUX": true, "NUL": true,
	"CONIN$": true, "CONOUT$": true,
	"COM0": true, "COM1": true, "COM2": true, "COM3": true, "COM4": true,
	"COM5": true, "COM6": true, "COM7": true, "COM8": true, "COM9": true,
	"LPT0": true, "LPT1": true, "LPT2": true, "LPT3": true, "LPT4": true,
	"LPT5": true, "LPT6": true, "LPT7": true, "LPT8": true, "LPT9": true,
}

// IsReservedName reports whether name is a Windows device name (CON, NUL,
// COM1…), looking past the extension the way Windows does: "CON.txt" is still
// the console device.
func IsReservedName(name string) bool {
	base := name
	if i := strings.IndexByte(base, '.'); i >= 0 {
		base = base[:i]
	}
	return reservedNames[strings.ToUpper(strings.TrimSpace(base))]
}

// LocalAppData is %LOCALAPPDATA%, with portable fallbacks.
func LocalAppData() string {
	if v := strings.TrimSpace(os.Getenv("LOCALAPPDATA")); v != "" {
		return v
	}
	if dir, err := os.UserConfigDir(); err == nil && dir != "" {
		return dir
	}
	home, err := os.UserHomeDir()
	if err != nil {
		return os.TempDir()
	}
	return home
}

// DataDir is where the launcher keeps its own state.
func DataDir() string {
	return filepath.Join(LocalAppData(), "Nebula")
}

// DefaultGameDir is the Minecraft game directory: the launcher fills it with
// libraries, assets, versions and the client mod, and the player's settings,
// worlds and screenshots live there.
//
// It is deliberately not the install folder. The installer owns the install
// folder and replaces the launcher in it; the game directory belongs to the
// player and is never part of an installation transaction.
func DefaultGameDir() string {
	if roaming := strings.TrimSpace(os.Getenv("APPDATA")); roaming != "" {
		return filepath.Join(roaming, ".nebula")
	}
	if configDir, err := os.UserConfigDir(); err == nil && configDir != "" {
		return filepath.Join(configDir, ".nebula")
	}
	home, err := os.UserHomeDir()
	if err != nil {
		return filepath.Join(os.TempDir(), "nebula-game")
	}
	return filepath.Join(home, ".nebula")
}

// LogDir holds launcher.log.
func LogDir() string {
	return filepath.Join(DataDir(), "logs")
}

// RuntimeDir holds the Java runtime the launcher manages itself.
func RuntimeDir() string {
	return filepath.Join(DataDir(), "runtime")
}

// SettingsFile is the launcher's own small settings document.
func SettingsFile() string {
	return filepath.Join(DataDir(), "launcher.json")
}

// ExecutableDir is the folder the running launcher lives in. That is the install
// folder for an installed copy.
func ExecutableDir() (string, error) {
	exe, err := os.Executable()
	if err != nil {
		return "", err
	}
	if resolved, evalErr := filepath.EvalSymlinks(exe); evalErr == nil {
		exe = resolved
	}
	return filepath.Dir(exe), nil
}

// NormalizeUserPath expands environment variables, makes the path absolute and
// cleans it. The directory does not have to exist.
func NormalizeUserPath(p string) (string, error) {
	p = strings.TrimSpace(p)
	p = strings.Trim(p, `"`)
	if p == "" {
		return "", ErrEmpty
	}
	p = expandVars(p)
	if strings.HasPrefix(p, "~") {
		home, err := os.UserHomeDir()
		if err != nil {
			return "", fmt.Errorf("resolve home directory: %w", err)
		}
		p = filepath.Join(home, strings.TrimPrefix(p, "~"))
	}
	abs, err := filepath.Abs(p)
	if err != nil {
		return "", fmt.Errorf("resolve %q: %w", p, err)
	}
	return filepath.Clean(abs), nil
}

// expandVars understands both $VAR / ${VAR} and Windows %VAR% syntax. Unknown
// variables are left alone instead of collapsing to an empty string.
func expandVars(s string) string {
	s = winVarRe.ReplaceAllStringFunc(s, func(m string) string {
		if v, ok := os.LookupEnv(m[1 : len(m)-1]); ok {
			return v
		}
		return m
	})
	return dollarVarRe.ReplaceAllStringFunc(s, func(m string) string {
		name := strings.TrimSuffix(strings.TrimPrefix(m, "${"), "}")
		name = strings.TrimPrefix(name, "$")
		if v, ok := os.LookupEnv(name); ok {
			return v
		}
		return m
	})
}

// EnsureDir creates dir if needed and proves it is writable.
func EnsureDir(dir string) error {
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	st, err := os.Stat(dir)
	if err != nil {
		return err
	}
	if !st.IsDir() {
		return fmt.Errorf("%s is not a directory", dir)
	}
	probe := filepath.Join(dir, ".nebula-write-probe")
	f, err := os.OpenFile(probe, os.O_CREATE|os.O_WRONLY|os.O_TRUNC, 0o644)
	if err != nil {
		return err
	}
	if err := f.Close(); err != nil {
		return err
	}
	return os.Remove(probe)
}

// IsSubPath reports whether p is root itself or lives under it.
func IsSubPath(root, p string) bool {
	root = filepath.Clean(root)
	p = filepath.Clean(p)
	rel, err := filepath.Rel(root, p)
	if err != nil {
		return false
	}
	if rel == "." {
		return true
	}
	if rel == ".." || strings.HasPrefix(rel, ".."+string(os.PathSeparator)) {
		return false
	}
	return !filepath.IsAbs(rel)
}

// SafeJoin joins a slash separated relative path onto root, refusing anything
// that would escape it. Every path that comes from a manifest, a version json or
// an archive entry goes through here.
func SafeJoin(root, rel string) (string, error) {
	if strings.ContainsRune(rel, 0) {
		return "", fmt.Errorf("path %q contains a NUL byte", rel)
	}
	clean := filepath.Clean(filepath.FromSlash(strings.TrimSpace(rel)))
	if clean == "." || clean == "" {
		return "", fmt.Errorf("path %q is empty", rel)
	}
	if filepath.IsAbs(clean) || filepath.VolumeName(clean) != "" {
		return "", fmt.Errorf("path %q is absolute", rel)
	}
	if strings.HasPrefix(clean, "..") {
		return "", fmt.Errorf("path %q escapes the folder", rel)
	}
	full := filepath.Join(root, clean)
	if !IsSubPath(root, full) {
		return "", fmt.Errorf("path %q escapes %s", rel, root)
	}
	return full, nil
}
