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
	// Mode is the installation the player chose: "forge" or
	// "forge-optifine". Empty is Forge alone, which is what every settings
	// file written before the choice existed says.
	Mode string `json:"mode,omitempty"`
	// WindowWidth and WindowHeight are the game window's size, handed to the
	// game as --width and --height. Zero means the game's own default.
	WindowWidth  int `json:"windowWidth,omitempty"`
	WindowHeight int `json:"windowHeight,omitempty"`
	// JVMArgs are the player's own extra switches for the game's JVM, written
	// as one line and split on whitespace. Nothing is added to them.
	JVMArgs string `json:"jvmArgs,omitempty"`
	// AnimationsOff turns the window's transitions off for a player who
	// prefers it, or a machine that stutters. False is the shipped state.
	AnimationsOff bool `json:"animationsOff,omitempty"`
	// The last run, so the home page can say when the game last started and
	// how it ended. A launcher that has never started the game has none.
	LastLaunchAt      string `json:"lastLaunchAt,omitempty"`
	LastLaunchMode    string `json:"lastLaunchMode,omitempty"`
	LastLaunchVersion string `json:"lastLaunchVersion,omitempty"`
	LastExitCode      int    `json:"lastExitCode,omitempty"`
	LastUptimeMS      int64  `json:"lastUptimeMs,omitempty"`
	LastExited        bool   `json:"lastExited,omitempty"`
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

// The game window's size. The launcher opens at the size Minecraft 1.8.9
// itself starts at, and anything larger than a 4K screen is clamped to it.
const (
	DefaultWindowWidth  = 854
	DefaultWindowHeight = 480
	MinWindowWidth      = 640
	MaxWindowWidth      = 3840
	MinWindowHeight     = 400
	MaxWindowHeight     = 2160
)

// MaxJVMArgs is how many extra switches the player may hand the JVM: enough for
// the handful a person writes, few enough that the argument list stays a list.
const MaxJVMArgs = 32

// MaxJVMArgsLength is how long the line the player writes may be.
const MaxJVMArgsLength = 800

// entryPointArgs are the switches that decide what Java runs rather than how it
// runs. The launcher owns both — the classpath and the main class are built from
// the prepared version — so one of these in the player's line would replace them
// and start something that is not the game, or nothing at all. They are refused
// with a sentence rather than passed on and left to fail at launch.
var entryPointArgs = []string{
	"-cp", "-classpath", "--class-path",
	"-jar",
	"-m", "--module",
}

// ValidateJVMArgs checks the player's own switches: the length, the characters,
// and that none of them takes over the classpath or the entry point.
func ValidateJVMArgs(raw string) error {
	if len(raw) > MaxJVMArgsLength {
		return fmt.Errorf("the JVM arguments are %d characters long, the limit is %d", len(raw), MaxJVMArgsLength)
	}
	for _, r := range raw {
		if r < 0x20 || r == 0x7F {
			return errors.New("the JVM arguments contain a control character")
		}
	}
	for _, field := range SplitArgs(raw) {
		lowered := strings.ToLower(field)
		for _, reserved := range entryPointArgs {
			if lowered == reserved || strings.HasPrefix(lowered, reserved+"=") {
				return fmt.Errorf("%s cannot be set here: the launcher builds the classpath and the main class", reserved)
			}
		}
	}
	return nil
}

// ClampWindow keeps a game window inside the sizes the game can use, and
// returns (0, 0) for "the game's own default" when either side is missing.
func ClampWindow(width, height int) (int, int) {
	if width <= 0 || height <= 0 {
		return 0, 0
	}
	if width < MinWindowWidth {
		width = MinWindowWidth
	}
	if width > MaxWindowWidth {
		width = MaxWindowWidth
	}
	if height < MinWindowHeight {
		height = MinWindowHeight
	}
	if height > MaxWindowHeight {
		height = MaxWindowHeight
	}
	return width, height
}

// SplitArgs turns the player's switches into the argument list the launcher
// hands the JVM. They are split on whitespace and nothing is interpreted: a
// quote is a character, which is why the window says so next to the field.
func SplitArgs(raw string) []string {
	fields := strings.Fields(raw)
	if len(fields) > MaxJVMArgs {
		fields = fields[:MaxJVMArgs]
	}
	return fields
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
	if s.WindowWidth != 0 || s.WindowHeight != 0 {
		width, height := ClampWindow(s.WindowWidth, s.WindowHeight)
		if width == 0 || height == 0 {
			return errors.New("the game window needs both a width and a height")
		}
		s.WindowWidth, s.WindowHeight = width, height
	}
	if err := ValidateJVMArgs(s.JVMArgs); err != nil {
		return err
	}
	if len(strings.TrimSpace(s.Mode)) > 32 {
		return errors.New("the installation is not one the launcher has")
	}
	return nil
}
