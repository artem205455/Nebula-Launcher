package mc

import (
	"errors"
	"fmt"
	"strconv"
	"strings"

	"github.com/nebula-client/launcher/internal/config"
)

// LaunchOptions is everything about the player and the window that the game's
// argument template needs.
type LaunchOptions struct {
	// JavaPath is the executable to start.
	JavaPath string
	// GameDir is the game directory; assets, libraries and versions always come
	// from the install folder, which is why both are passed in.
	GameDir string
	// InstallDir holds libraries/, assets/ and versions/.
	InstallDir string
	// Username is the player name (offline profile) or the account name.
	Username string
	// UUID is the player's UUID with dashes.
	UUID string
	// AccessToken is a real session token, or the offline placeholder.
	AccessToken string
	// UserType is "legacy" for 1.8.9, "mojang" for a Microsoft account.
	UserType string
	// MemoryMB is the JVM heap size.
	MemoryMB int
	// VersionName is what --version receives; it must match the folder the
	// Forge profile is stored in (config.VersionDir).
	VersionName string
	// ExtraJVMArgs are appended after the launcher's own switches.
	ExtraJVMArgs []string
	// WindowWidth and WindowHeight are the game window's size, passed to the
	// game as --width and --height. Zero leaves the game's own default alone.
	WindowWidth  int
	WindowHeight int
}

// Command is a ready-to-run launch: the executable, the full argument list and
// the working directory.
type Command struct {
	Java      string   `json:"java"`
	Args      []string `json:"-"`
	Dir       string   `json:"dir"`
	MainClass string   `json:"mainClass"`
	Classpath string   `json:"classpath"`
}

// BuildLaunch assembles the argument list for a prepared installation.
//
// The template is the profile's own minecraftArguments, split into arguments
// *before* substitution: a value that contains a space (a game folder under
// "C:\Users\Some One") then stays a single argument, which is exactly how the
// official launcher behaves and the only way paths with spaces work.
func BuildLaunch(prepared *Prepared, opts LaunchOptions) (*Command, error) {
	if prepared == nil || prepared.Version == nil {
		return nil, errors.New("launch: no prepared version")
	}
	if strings.TrimSpace(opts.JavaPath) == "" {
		return nil, errors.New("launch: no java executable")
	}
	if strings.TrimSpace(opts.InstallDir) == "" {
		return nil, errors.New("launch: no install folder")
	}
	gameDir := strings.TrimSpace(opts.GameDir)
	if gameDir == "" {
		gameDir = opts.InstallDir
	}
	versionName := strings.TrimSpace(opts.VersionName)
	if versionName == "" {
		versionName = config.VersionDir
	}
	username := strings.TrimSpace(opts.Username)
	if username == "" {
		username = "Player"
	}
	userType := strings.TrimSpace(opts.UserType)
	if userType == "" {
		userType = "legacy"
	}
	memory := opts.MemoryMB
	if memory < 1024 {
		memory = 1024
	}

	version := prepared.Version
	assetIndex := prepared.AssetIndex
	if assetIndex == "" {
		assetIndex = version.Assets
	}
	if assetIndex == "" {
		assetIndex = config.MinecraftVersion
	}

	vars := map[string]string{
		"auth_player_name":     username,
		"version_name":         versionName,
		"game_directory":       gameDir,
		"assets_root":          AssetsDir(opts.InstallDir),
		"assets_index_name":    assetIndex,
		"auth_uuid":            strings.TrimSpace(opts.UUID),
		"auth_access_token":    strings.TrimSpace(opts.AccessToken),
		"user_properties":      "{}",
		"user_type":            userType,
		"version_type":         "release",
		"natives_directory":    NativesDir(opts.InstallDir, config.VersionDir),
		"launcher_name":        config.ProductShortName,
		"launcher_version":     config.LauncherVersion,
		"classpath":            prepared.Classpath,
		"game_assets":          AssetsDir(opts.InstallDir),
		"auth_session":         strings.TrimSpace(opts.AccessToken),
		"clientid":             "",
		"auth_xuid":            "",
	}

	jvm := []string{
		fmt.Sprintf("-Xmx%dM", memory),
		fmt.Sprintf("-Xms%dM", minInt(512, memory)),
		"-Djava.library.path=" + vars["natives_directory"],
		"-Dminecraft.launcher.brand=" + config.ProductShortName,
		"-Dminecraft.launcher.version=" + config.LauncherVersion,
		"-Dfile.encoding=UTF-8",
		"-Dfml.ignorePatchDiscrepancies=true",
	}

	gameArgs, err := gameArguments(version, vars)
	if err != nil {
		return nil, err
	}
	if len(gameArgs) == 0 {
		return nil, errors.New("launch: the version profile defines no game arguments")
	}

	// A launchwrapper start without --tweakClass is vanilla Minecraft with a
	// mod jar on the classpath: the game would run and Nebula would silently not
	// be there. Refusing to start is worse than fixing it, so it is fixed.
	if strings.Contains(version.MainClass, "launchwrapper") && !containsArg(gameArgs, "--tweakClass") {
		gameArgs = append(gameArgs, "--tweakClass", config.ForgeTweakClass)
	}

	// The window's size is the game's own option, and it comes last so the
	// profile's template cannot override it with its own value.
	if opts.WindowWidth > 0 && opts.WindowHeight > 0 {
		gameArgs = append(gameArgs, "--width", strconv.Itoa(opts.WindowWidth),
			"--height", strconv.Itoa(opts.WindowHeight))
	}

	mainClass := strings.TrimSpace(version.MainClass)
	if mainClass == "" {
		return nil, errors.New("launch: the version profile has no main class")
	}

	args := make([]string, 0, len(jvm)+len(prepared.Classpath)+len(gameArgs)+4)
	args = append(args, jvm...)
	args = append(args, opts.ExtraJVMArgs...)
	args = append(args, "-cp", prepared.Classpath, mainClass)
	args = append(args, gameArgs...)

	return &Command{
		Java:      opts.JavaPath,
		Args:      args,
		Dir:       gameDir,
		MainClass: mainClass,
		Classpath: prepared.Classpath,
	}, nil
}

// gameArguments produces the game argument list. The profile's own
// minecraftArguments template wins; the modern arguments list is honoured when a
// profile has no template; a built-in 1.8.9 template is the last resort.
func gameArguments(version *Version, vars map[string]string) ([]string, error) {
	template := strings.TrimSpace(version.MinecraftArguments)
	if template != "" {
		return substituteAll(SplitArguments(template), vars), nil
	}
	if version.Arguments != nil {
		raw := StringArguments(version.Arguments.Game)
		if len(raw) > 0 {
			return substituteAll(raw, vars), nil
		}
	}
	return substituteAll(SplitArguments(defaultTemplate), vars), nil
}

// defaultTemplate is the argument list Minecraft 1.8.9 itself declares. It is
// only used when a profile somehow carries no template of its own.
const defaultTemplate = "--username ${auth_player_name} --version ${version_name} " +
	"--gameDir ${game_directory} --assetsDir ${assets_root} --assetIndex ${assets_index_name} " +
	"--uuid ${auth_uuid} --accessToken ${auth_access_token} --userProperties ${user_properties} " +
	"--userType ${user_type}"

// SplitArguments splits an argument template on whitespace. Substitution happens
// afterwards, per token, so a value with spaces never splits.
func SplitArguments(template string) []string {
	return strings.Fields(template)
}

func substituteAll(tokens []string, vars map[string]string) []string {
	out := make([]string, 0, len(tokens))
	for _, token := range tokens {
		out = append(out, Substitute(token, vars))
	}
	return out
}

func containsArg(args []string, want string) bool {
	for _, arg := range args {
		if arg == want {
			return true
		}
	}
	return false
}

func minInt(a, b int) int {
	if a < b {
		return a
	}
	return b
}
