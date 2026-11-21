package main

import (
	"context"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"time"

	"github.com/nebula-client/launcher/internal/config"
	"github.com/nebula-client/launcher/internal/download"
	"github.com/nebula-client/launcher/internal/install"
	"github.com/nebula-client/launcher/internal/java"
	"github.com/nebula-client/launcher/internal/keys"
	"github.com/nebula-client/launcher/internal/launch"
	"github.com/nebula-client/launcher/internal/logx"
	"github.com/nebula-client/launcher/internal/manifest"
	"github.com/nebula-client/launcher/internal/mc"
	"github.com/nebula-client/launcher/internal/paths"
	"github.com/nebula-client/launcher/internal/release"
	"github.com/nebula-client/launcher/internal/settings"
	"github.com/nebula-client/launcher/internal/shell"
	"github.com/nebula-client/launcher/internal/verify"
	"github.com/nebula-client/launcher/internal/version"
	wruntime "github.com/wailsapp/wails/v2/pkg/runtime"
)

// Event names. They are shared with frontend/dist/app.js.
const (
	eventProgress = "launcher:progress"
	eventState    = "launcher:state"
	eventError    = "launcher:error"
	eventExit     = "launcher:exit"
	eventUpdate   = "launcher:update"
)

// State is everything the UI renders, in one object, so a reload rebuilds the
// whole window from a single call.
type State struct {
	LauncherVersion string `json:"launcherVersion"`
	ClientVersion   string `json:"clientVersion"`
	Channel         string `json:"channel"`
	InstallDir      string `json:"installDir"`
	GameDir         string `json:"gameDir"`
	CustomGameDir   bool   `json:"customGameDir"`
	Username        string `json:"username"`
	MemoryMB        int    `json:"memoryMB"`
	Installed       bool   `json:"installed"`
	InstalledAt     string `json:"installedAt"`
	ModJar          string `json:"modJar"`
	Java            string `json:"java"`
	JavaVersion     string `json:"javaVersion"`
	JavaProblem     string `json:"javaProblem"`
	Integrity       string `json:"integrity"`
	IntegrityDetail string `json:"integrityDetail"`
	Prepared        bool   `json:"prepared"`
	Busy            bool   `json:"busy"`
	Running         bool   `json:"running"`
	Stage           string `json:"stage"`
	Percent         float64 `json:"percent"`
	Detail          string `json:"detail"`
	Update          *UpdateInfo `json:"update"`
	LogFile         string `json:"logFile"`
	Platform        string `json:"platform"`
	SkipIntegrity   bool   `json:"skipIntegrity"`
}

// UpdateInfo is what the UI shows about the published release.
type UpdateInfo struct {
	Configured bool   `json:"configured"`
	Available  bool   `json:"available"`
	Current    string `json:"current"`
	Latest     string `json:"latest"`
	Channel    string `json:"channel"`
	Notes      string `json:"notes"`
	ReleasedAt string `json:"releasedAt"`
	Size       int64  `json:"size"`
	Message    string `json:"message"`
}

// ErrorPayload is emitted when a launch or an update fails.
type ErrorPayload struct {
	Code    string `json:"code"`
	Message string `json:"message"`
}

// ExitPayload is emitted when the game exits.
type ExitPayload struct {
	Code     int    `json:"code"`
	Message  string `json:"message"`
	UptimeMS int64  `json:"uptimeMs"`
}

// ProgressPayload is one progress snapshot.
type ProgressPayload struct {
	Stage      string  `json:"stage"`
	Percent    float64 `json:"percent"`
	Detail     string  `json:"detail"`
	BytesDone  int64   `json:"bytesDone"`
	BytesTotal int64   `json:"bytesTotal"`
}

// App is the Wails bound object. Every exported method is callable from
// JavaScript as window.go.main.App.<Method>.
type App struct {
	ctx    context.Context
	logger *logx.Logger

	mu       sync.Mutex
	state    State
	settings *settings.Settings
	marker   *install.Marker
	prepared *mc.Prepared
	latest   *manifest.Manifest
	process  *launch.Process
	cancel   context.CancelFunc
	busy     bool
	running  bool
	closing  bool
}

// NewApp constructs the application object.
func NewApp() *App {
	return &App{
		logger:   logx.Discard(),
		settings: &settings.Settings{MemoryMB: settings.DefaultMemoryMB, Username: "Player"},
		state: State{
			LauncherVersion: config.LauncherVersion,
			Channel:         config.Channel,
			MemoryMB:        settings.DefaultMemoryMB,
			Username:        "Player",
			Platform:        runtime.GOOS + "/" + runtime.GOARCH,
			Integrity:       string(install.StatusNotInstalled),
		},
	}
}

// startup is called by Wails once the runtime is ready.
func (a *App) startup(ctx context.Context) {
	a.ctx = ctx

	if logger, err := logx.New(filepath.Join(paths.LogDir(), "launcher.log")); err == nil {
		a.logger = logger
	}
	installDir, err := paths.ExecutableDir()
	if err != nil {
		a.logger.Printf("startup: cannot resolve the install folder: %v", err)
		installDir = "."
	}

	loaded, err := settings.Load()
	if err != nil {
		a.logger.Printf("startup: settings could not be read: %v", err)
	}
	if loaded != nil {
		a.settings = loaded
	}

	a.mu.Lock()
	a.state.InstallDir = installDir
	a.state.LogFile = a.logger.Path()
	a.state.Username = a.settings.Username
	a.state.MemoryMB = a.settings.MemoryMB
	a.state.SkipIntegrity = a.settings.SkipIntegrity
	a.state.GameDir = settings.ResolveGameDir(a.settings, installDir)
	a.state.CustomGameDir = filepath.Clean(a.state.GameDir) != filepath.Clean(installDir)
	a.mu.Unlock()

	a.logger.Printf("startup: launcher=%s install=%s platform=%s/%s java8=%t channels=%s",
		config.LauncherVersion, installDir, runtime.GOOS, runtime.GOARCH,
		keys.Configured(), config.Channel)

	if retired := install.SweepRetired(installDir); retired > 0 {
		a.logger.Printf("startup: removed %d file(s) retired by a previous update", retired)
	}

	a.refresh()
	go a.discoverJava()
}

// shutdown is called by Wails before the process exits.
func (a *App) shutdown(context.Context) {
	a.mu.Lock()
	a.closing = true
	cancel := a.cancel
	process := a.process
	a.mu.Unlock()

	if cancel != nil {
		cancel()
	}
	if process != nil {
		_ = process.Stop()
	}
	a.logger.Printf("shutdown")
	_ = a.logger.Close()
}

// Bootstrap returns the initial state.
func (a *App) Bootstrap() State {
	a.refresh()
	return a.snapshot()
}

// Refresh re-reads what is on disk and re-runs Java discovery.
func (a *App) Refresh() State {
	a.refresh()
	a.discoverJava()
	return a.snapshot()
}

// SetGameDir validates and remembers a game directory.
func (a *App) SetGameDir(dir string) (State, error) {
	trimmed := strings.TrimSpace(dir)
	candidate := *a.prefs()
	candidate.GameDir = trimmed
	if trimmed == "" {
		candidate.GameDir = ""
	} else if err := candidate.Validate(); err != nil {
		return a.snapshot(), err
	}
	if err := settings.Save(&candidate); err != nil {
		return a.snapshot(), err
	}
	a.mu.Lock()
	*a.settings = candidate
	a.state.GameDir = settings.ResolveGameDir(&candidate, a.state.InstallDir)
	a.state.CustomGameDir = filepath.Clean(a.state.GameDir) != filepath.Clean(a.state.InstallDir)
	a.mu.Unlock()
	a.logger.Printf("settings: game directory is now %s", a.state.GameDir)
	return a.emitState(), nil
}

// PickGameDir opens the native folder picker for the game directory.
func (a *App) PickGameDir() (string, error) {
	current := a.snapshot().GameDir
	dir, err := wruntime.OpenDirectoryDialog(a.ctx, wruntime.OpenDialogOptions{
		Title:                "Select the Minecraft game directory",
		DefaultDirectory:     current,
		CanCreateDirectories: true,
	})
	if err != nil {
		return "", err
	}
	if strings.TrimSpace(dir) == "" {
		return "", nil
	}
	if _, err := a.SetGameDir(dir); err != nil {
		return "", err
	}
	return a.snapshot().GameDir, nil
}

// SetUsername sets the offline profile name.
func (a *App) SetUsername(name string) (State, error) {
	candidate := *a.prefs()
	candidate.Username = strings.TrimSpace(name)
	if err := candidate.Validate(); err != nil {
		return a.snapshot(), err
	}
	if err := settings.Save(&candidate); err != nil {
		return a.snapshot(), err
	}
	a.mu.Lock()
	*a.settings = candidate
	a.state.Username = candidate.Username
	a.mu.Unlock()
	return a.emitState(), nil
}

// SetMemory sets the JVM heap size in megabytes.
func (a *App) SetMemory(mb int) (State, error) {
	candidate := *a.prefs()
	candidate.MemoryMB = settings.ClampMemory(mb)
	if err := settings.Save(&candidate); err != nil {
		return a.snapshot(), err
	}
	a.mu.Lock()
	*a.settings = candidate
	a.state.MemoryMB = candidate.MemoryMB
	a.mu.Unlock()
	return a.emitState(), nil
}

// ForceStart remembers "start anyway" and starts the game.
func (a *App) ForceStart() (State, error) {
	candidate := *a.prefs()
	candidate.SkipIntegrity = true
	if err := settings.Save(&candidate); err != nil {
		return a.snapshot(), err
	}
	a.mu.Lock()
	*a.settings = candidate
	a.state.SkipIntegrity = true
	a.mu.Unlock()
	return a.Start()
}

// CheckIntegrity hashes the installed files against nebula-files.json.
func (a *App) CheckIntegrity() (*install.Report, error) {
	dir := a.snapshot().InstallDir
	ctx, cancel := context.WithTimeout(a.ctx, 5*time.Minute)
	defer cancel()

	a.setProgress("check", 1, "checking installed files", 0, 0)
	report, err := install.VerifyFiles(ctx, dir, func(p install.Progress) {
		percent := 1.0
		if p.Total > 0 {
			percent = float64(p.Done) / float64(p.Total) * 100
		}
		a.setProgress("check", percent, p.File, 0, 0)
	})
	if err != nil {
		a.logger.Printf("integrity: %v", err)
	}
	if report != nil {
		a.logger.Printf("integrity: %s (%s)", report.Status, report.Detail)
		a.mu.Lock()
		a.state.Integrity = string(report.Status)
		a.state.IntegrityDetail = report.Detail
		a.mu.Unlock()
		// A clean pass means the reason for "start anyway" is gone, so the next
		// launch checks the files again instead of trusting them forever.
		if report.Status == install.StatusOK && a.prefs().SkipIntegrity {
			candidate := *a.prefs()
			candidate.SkipIntegrity = false
			if err := settings.Save(&candidate); err == nil {
				a.mu.Lock()
				*a.settings = candidate
				a.state.SkipIntegrity = false
				a.mu.Unlock()
				a.logger.Printf("integrity: files are clean again, the 'start anyway' override was cleared")
			}
		}
		a.emitState()
	}
	a.setProgress("idle", 0, "", 0, 0)
	return report, err
}

// CheckUpdates asks the release host for the newest published version.
func (a *App) CheckUpdates() (*UpdateInfo, error) {
	info, err := a.checkUpdates()
	if err != nil {
		a.logger.Printf("update check failed: %v", err)
		return info, err
	}
	return info, nil
}

// StartUpdate downloads and applies the published release.
func (a *App) StartUpdate() (State, error) {
	if !a.claim() {
		return a.snapshot(), errors.New("the launcher is busy")
	}
	ctx, cancel := context.WithCancel(a.ctx)
	a.mu.Lock()
	a.cancel = cancel
	a.busy = true
	a.state.Busy = true
	a.state.Stage = "update"
	a.state.Percent = 1
	a.state.Detail = "checking for updates"
	a.mu.Unlock()
	a.emitState()

	go a.runUpdate(ctx, cancel)
	return a.snapshot(), nil
}

// Start checks the installation, prepares the runtime and starts Minecraft.
func (a *App) Start() (State, error) {
	if !a.claim() {
		return a.snapshot(), errors.New("the launcher is busy")
	}
	ctx, cancel := context.WithCancel(a.ctx)
	a.mu.Lock()
	a.cancel = cancel
	a.busy = true
	a.state.Busy = true
	a.state.Stage = "check"
	a.state.Percent = 1
	a.state.Detail = "starting"
	a.mu.Unlock()
	a.emitState()

	go a.runGame(ctx, cancel)
	return a.snapshot(), nil
}

// Cancel stops whatever is running: the preparation, the update or the game.
func (a *App) Cancel() {
	a.mu.Lock()
	cancel := a.cancel
	process := a.process
	running := a.running
	busy := a.busy
	a.cancel = nil
	a.mu.Unlock()

	if running && process != nil {
		a.logger.Printf("cancel: stopping Minecraft (pid %d)", process.PID())
		_ = process.Stop()
		return
	}
	if busy && cancel != nil {
		a.logger.Printf("cancel: stopping the current run")
		cancel()
	}
}

// OpenFolder reveals one of the launcher's folders.
func (a *App) OpenFolder(which string) error {
	state := a.snapshot()
	var target string
	switch strings.ToLower(strings.TrimSpace(which)) {
	case "game":
		target = state.GameDir
	case "logs":
		target = paths.LogDir()
	default:
		target = state.InstallDir
	}
	if err := paths.EnsureDir(target); err != nil {
		return err
	}
	return shell.OpenPath(target)
}

// Minimise hides the window to the taskbar.
func (a *App) Minimise() {
	wruntime.WindowMinimise(a.ctx)
}

// QuitApp closes the launcher, stopping the game first.
func (a *App) QuitApp() {
	a.Cancel()
	wruntime.Quit(a.ctx)
}

// Settings returns the current settings, for the settings panel.
func (a *App) Settings() settings.Settings {
	return *a.prefs()
}

// ---------- internals ----------

func (a *App) prefs() *settings.Settings {
	a.mu.Lock()
	defer a.mu.Unlock()
	if a.settings == nil {
		a.settings = &settings.Settings{MemoryMB: settings.DefaultMemoryMB, Username: "Player"}
	}
	return a.settings
}

func (a *App) snapshot() State {
	a.mu.Lock()
	defer a.mu.Unlock()
	return a.state
}

// claim takes the single-flight slot, or reports that it is taken.
func (a *App) claim() bool {
	a.mu.Lock()
	defer a.mu.Unlock()
	if a.busy || a.running {
		return false
	}
	a.busy = true
	return true
}

func (a *App) release(busy, running bool) {
	a.mu.Lock()
	a.busy = busy
	a.running = running
	if !busy && !running {
		a.cancel = nil
	}
	a.state.Busy = busy
	a.state.Running = running
	a.mu.Unlock()
}

func (a *App) setProgress(stage string, percent float64, detail string, done, total int64) {
	a.mu.Lock()
	a.state.Stage = stage
	if percent > a.state.Percent {
		a.state.Percent = percent
	}
	a.state.Detail = detail
	a.mu.Unlock()
	a.emit(eventProgress, ProgressPayload{
		Stage: stage, Percent: percent, Detail: detail, BytesDone: done, BytesTotal: total,
	})
}

func (a *App) emitState() State {
	state := a.snapshot()
	a.emit(eventState, state)
	return state
}

func (a *App) fail(code string, err error) {
	message := code
	if err != nil {
		message = err.Error()
	}
	a.logger.Printf("failed: %s: %s", code, message)
	a.release(false, false)
	a.mu.Lock()
	a.state.Stage = "error"
	a.state.Detail = message
	a.mu.Unlock()
	a.emit(eventError, ErrorPayload{Code: code, Message: message})
	a.emitState()
}

// refresh re-reads the installation record and the client jar.
func (a *App) refresh() {
	state := a.snapshot()
	dir := state.InstallDir

	marker, err := install.ReadMarker(dir)
	if err != nil {
		a.logger.Printf("install record: %v", err)
		marker = nil
	}
	modJar, modErr := install.ModJar(dir)
	if modErr != nil {
		a.logger.Printf("client jar: %v", modErr)
	}

	a.mu.Lock()
	a.marker = marker
	a.state.Installed = marker != nil
	a.state.InstalledAt = ""
	if marker != nil {
		a.state.ClientVersion = marker.Version
		a.state.Channel = marker.Channel
		if !marker.InstalledAt.IsZero() {
			a.state.InstalledAt = marker.InstalledAt.UTC().Format(time.RFC3339)
		}
		if strings.TrimSpace(a.state.Channel) == "" {
			a.state.Channel = config.Channel
		}
	}
	a.state.ModJar = modJar
	if marker == nil {
		a.state.Integrity = string(install.StatusNotInstalled)
		a.state.IntegrityDetail = "no installation record"
	} else if modJar == "" {
		a.state.Integrity = string(install.StatusMismatch)
		a.state.IntegrityDetail = "the NebulaClient jar is missing"
	} else if a.state.Integrity == "" || a.state.Integrity == string(install.StatusNotInstalled) {
		// Installed files have not been hashed yet in this session; saying "ok"
		// before the check would be a claim, not a result.
		a.state.Integrity = string(install.StatusUnchecked)
		a.state.IntegrityDetail = "not checked yet"
	}
	a.mu.Unlock()
	a.emitState()
}

// discoverJava finds a Java 8 runtime without the network and reports what it
// found, including "what you have is not usable".
func (a *App) discoverJava() {
	preferred := a.prefs().JavaPath
	rt, err := java.Discover(preferred)
	a.mu.Lock()
	if err != nil {
		a.state.Java = ""
		a.state.JavaVersion = ""
		a.state.JavaProblem = err.Error()
	} else {
		a.state.Java = rt.Path
		a.state.JavaVersion = rt.Version
		a.state.JavaProblem = ""
	}
	a.mu.Unlock()
	if err != nil {
		a.logger.Printf("java: %v", err)
	} else {
		a.logger.Printf("java: %s %s (%s)", rt.Version, rt.Path, rt.Source)
	}
	a.emitState()
}

// runGame is the goroutine behind Start.
func (a *App) runGame(ctx context.Context, cancel context.CancelFunc) {
	state := a.snapshot()
	dir := state.InstallDir
	gameDir := state.GameDir

	a.setProgress("check", 2, "checking the installation", 0, 0)
	if err := ctx.Err(); err != nil {
		a.fail("cancelled", err)
		return
	}

	marker, err := install.ReadMarker(dir)
	if err != nil {
		a.fail("install", err)
		return
	}
	if marker == nil {
		a.fail("not-installed", fmt.Errorf("%s is not installed in %s — run Nebula Installer first",
			config.ProductName, dir))
		return
	}
	modJar, err := install.ModJar(dir)
	if err != nil {
		a.fail("client-missing", err)
		return
	}

	// --- integrity ----------------------------------------------------------
	skipIntegrity := a.prefs().SkipIntegrity
	if !skipIntegrity {
		a.setProgress("check", 4, "verifying installed files", 0, 0)
		report, verifyErr := install.VerifyFiles(ctx, dir, func(p install.Progress) {
			percent := 4.0
			if p.Total > 0 {
				percent = 4 + float64(p.Done)/float64(p.Total)*20
			}
			a.setProgress("check", percent, p.File, 0, 0)
		})
		if verifyErr != nil {
			a.fail("integrity", verifyErr)
			return
		}
		a.logger.Printf("integrity: %s (%s)", report.Status, report.Detail)
		a.mu.Lock()
		a.state.Integrity = string(report.Status)
		a.state.IntegrityDetail = report.Detail
		a.mu.Unlock()
		if report.Status == install.StatusMismatch {
			a.fail("integrity", fmt.Errorf("%s — press Start again to launch anyway", report.Detail))
			return
		}
	} else {
		a.logger.Printf("integrity: skipped by the player's setting")
	}

	// --- java ---------------------------------------------------------------
	runtimeObj, err := a.ensureJava(ctx)
	if err != nil {
		a.fail("java", err)
		return
	}

	// --- minecraft ----------------------------------------------------------
	a.setProgress("prepare", 24, "preparing Minecraft "+config.MinecraftVersion, 0, 0)
	preparer := &mc.Preparer{
		InstallDir:    dir,
		Logger:        a.logger,
		AllowInsecure: config.DevMode,
		Progress: func(p mc.Progress) {
			percent := 24 + p.Percent*0.6
			a.setProgress("prepare", percent, p.Detail, p.BytesDone, p.BytesTotal)
		},
	}
	prepared, err := preparer.Prepare(ctx)
	if err != nil {
		if ctx.Err() != nil {
			a.fail("cancelled", ctx.Err())
			return
		}
		a.fail("prepare", err)
		return
	}
	a.mu.Lock()
	a.prepared = prepared
	a.state.Prepared = true
	a.mu.Unlock()

	// --- the game directory the client runs in -------------------------------
	a.setProgress("prepare", 86, "staging the client in the game directory", 0, 0)
	if err := syncGameDir(dir, gameDir, modJar, a.logger); err != nil {
		a.fail("prepare", err)
		return
	}

	// --- launch -------------------------------------------------------------
	player := a.prefs()
	command, err := mc.BuildLaunch(prepared, mc.LaunchOptions{
		JavaPath:         runtimeObj.WindowedExecutable(),
		GameDir:          gameDir,
		InstallDir:       dir,
		Username:         player.Username,
		UUID:             launch.OfflineUUID(player.Username),
		AccessToken:      "0",
		UserType:         "legacy",
		MemoryMB:         player.MemoryMB,
		VersionName:      config.VersionDir,
	})
	if err != nil {
		a.fail("launch", err)
		return
	}
	a.setProgress("launch", 94, "starting Minecraft", 0, 0)

	process, err := launch.Start(ctx, launch.Spec{
		Java: command.Java,
		Args: command.Args,
		Dir:  gameDir,
	}, a.logger)
	if err != nil {
		a.fail("launch", err)
		return
	}

	a.mu.Lock()
	a.process = process
	a.busy = false
	a.running = true
	a.state.Busy = false
	a.state.Running = true
	a.state.Stage = "running"
	a.state.Percent = 100
	a.state.Detail = "Minecraft is running"
	a.mu.Unlock()
	a.emitState()

	go a.watchProcess(process, cancel)
}

// watchProcess reports the game's exit and clears the run slot.
func (a *App) watchProcess(process *launch.Process, cancel context.CancelFunc) {
	<-process.Done()
	uptime := process.Uptime()
	exitErr := process.ExitError()

	a.mu.Lock()
	a.process = nil
	a.running = false
	a.state.Running = false
	a.state.Stage = "idle"
	a.state.Percent = 0
	a.state.Detail = ""
	if !a.busy {
		a.cancel = nil
	}
	a.mu.Unlock()
	cancel()

	code := 0
	message := "Minecraft closed"
	if exitErr != nil {
		message = exitErr.Error()
		code = -1
		var processExit *exec.ExitError
		if errors.As(exitErr, &processExit) {
			code = processExit.ExitCode()
		}
	}
	a.logger.Printf("game exited: code=%d uptime=%s", code, uptime.Round(time.Second))
	a.emit(eventExit, ExitPayload{Code: code, Message: message, UptimeMS: uptime.Milliseconds()})
	a.emitState()
}

// ensureJava returns a usable Java 8 runtime, downloading one when the machine
// has none that fits.
func (a *App) ensureJava(ctx context.Context) (*java.Runtime, error) {
	preferred := a.prefs().JavaPath
	rt, err := java.Discover(preferred)
	if err == nil {
		a.setJavaState(rt, nil)
		return rt, nil
	}
	a.logger.Printf("java: %v", err)
	if runtime.GOOS != "windows" {
		return nil, fmt.Errorf("%w (and the launcher only downloads a runtime on Windows)", err)
	}
	a.setProgress("java", 3, "downloading a Java 8 runtime", 0, 0)
	downloaded, downloadErr := java.Download(ctx, func(p java.InstallProgress) {
		percent := p.Percent * 0.2
		a.setProgress("java", percent, p.Detail, p.BytesDone, p.BytesTotal)
	})
	if downloadErr != nil {
		a.setJavaState(nil, downloadErr)
		return nil, fmt.Errorf("no usable Java 8 runtime: %v; downloading one failed: %w", err, downloadErr)
	}
	a.setJavaState(downloaded, nil)
	return downloaded, nil
}

func (a *App) setJavaState(rt *java.Runtime, problem error) {
	a.mu.Lock()
	if rt == nil {
		a.state.Java = ""
		a.state.JavaVersion = ""
	} else {
		a.state.Java = rt.Path
		a.state.JavaVersion = rt.Version
	}
	if problem == nil {
		a.state.JavaProblem = ""
	} else {
		a.state.JavaProblem = problem.Error()
	}
	a.mu.Unlock()
	a.emitState()
}

// checkUpdates fetches and verifies the published manifest.
func (a *App) checkUpdates() (*UpdateInfo, error) {
	current := a.snapshot().ClientVersion
	info := &UpdateInfo{
		Configured: keys.Configured(),
		Current:    current,
		Channel:    config.Channel,
	}
	if !keys.Configured() {
		info.Message = "this build has no release key, so updates cannot be verified — " +
			"install releases with Nebula Installer, or embed the key (docs/CONTRACT.md)"
		a.mu.Lock()
		a.state.Update = info
		a.mu.Unlock()
		a.emitState()
		return info, nil
	}

	ctx, cancel := context.WithTimeout(a.ctx, config.ManifestTimeout)
	defer cancel()
	m, err := release.Fetch(ctx, release.Options{ManifestURL: config.ManifestURL})
	if err != nil {
		info.Message = err.Error()
		a.mu.Lock()
		a.state.Update = info
		a.mu.Unlock()
		a.emitState()
		return info, err
	}
	if !strings.EqualFold(strings.TrimSpace(m.Channel), config.Channel) {
		info.Message = fmt.Sprintf("the published release is on channel %q, this launcher tracks %q",
			m.Channel, config.Channel)
		a.mu.Lock()
		a.state.Update = info
		a.mu.Unlock()
		a.emitState()
		return info, nil
	}

	info.Latest = m.Version
	info.Channel = m.Channel
	info.Notes = m.Notes
	info.Size = m.Package.Size
	if !m.ReleasedAt.IsZero() {
		info.ReleasedAt = m.ReleasedAt.UTC().Format(time.RFC3339)
	}
	info.Available = current != "" && version.Newer(m.Version, current)
	if current == "" {
		info.Message = "no installation record, so there is nothing to compare with"
	} else if !info.Available {
		info.Message = "up to date"
	} else {
		info.Message = "version " + m.Version + " is available"
	}

	a.mu.Lock()
	a.latest = m
	a.state.Update = info
	a.mu.Unlock()
	a.emitState()
	a.logger.Printf("update: current=%s latest=%s available=%t", current, m.Version, info.Available)
	return info, nil
}

// runUpdate is the goroutine behind StartUpdate.
func (a *App) runUpdate(ctx context.Context, cancel context.CancelFunc) {
	defer cancel()

	state := a.snapshot()
	if !state.Installed {
		a.fail("not-installed", fmt.Errorf("%s is not installed in %s — run Nebula Installer first",
			config.ProductName, state.InstallDir))
		return
	}

	a.setProgress("update", 2, "checking for updates", 0, 0)
	info, err := a.checkUpdates()
	if err != nil {
		a.fail("update", err)
		return
	}
	if !info.Configured {
		a.fail("update", errors.New(info.Message))
		return
	}
	if !info.Available {
		a.logger.Printf("update: nothing to do (%s)", info.Message)
		a.release(false, false)
		a.mu.Lock()
		a.state.Stage = "idle"
		a.state.Percent = 0
		a.state.Detail = "up to date"
		a.mu.Unlock()
		a.emitState()
		return
	}

	a.mu.Lock()
	m := a.latest
	a.mu.Unlock()
	if m == nil {
		a.fail("update", errors.New("the release manifest disappeared between calls"))
		return
	}

	tempDir, err := os.MkdirTemp("", "nebula-update-")
	if err != nil {
		a.fail("update", err)
		return
	}
	defer func() { _ = os.RemoveAll(tempDir) }()
	packagePath := filepath.Join(tempDir, "nebula-"+m.Version+".zip")

	a.setProgress("update", 5, "downloading "+m.Version, 0, 0)
	if _, err := release.Download(ctx, m, packagePath, func(p download.Progress) {
		percent := 5 + p.Percent*0.55
		a.setProgress("update", percent, "downloading "+m.Version, p.BytesDone, p.BytesTotal)
	}); err != nil {
		a.fail("update", err)
		return
	}

	a.setProgress("update", 65, "applying the update", 0, 0)
	result, err := install.ApplyUpdate(ctx, state.InstallDir, packagePath, m, func(p install.UpdateProgress) {
		percent := 65 + p.Percent*0.3
		a.setProgress("update", percent, p.Detail, 0, 0)
	})
	if err != nil {
		a.fail("update", err)
		return
	}
	install.SweepRetired(state.InstallDir)
	a.mu.Lock()
	a.latest = nil
	a.prepared = nil
	a.state.Prepared = false
	a.mu.Unlock()

	a.release(false, false)
	a.refresh()
	a.mu.Lock()
	a.state.Stage = "idle"
	a.state.Percent = 0
	a.state.Detail = "updated to " + result.Version
	a.mu.Unlock()
	a.emit(eventUpdate, result)
	a.emitState()

	// The new files are the ones that were just signed and verified, so the
	// integrity pass is expected to pass; running it is what proves it.
	if _, err := a.CheckIntegrity(); err != nil {
		a.logger.Printf("update: the post-update integrity check reported %v", err)
	}
}

// emit sends an event unless the application is shutting down.
func (a *App) emit(name string, payload any) {
	if a.ctx == nil {
		return
	}
	a.mu.Lock()
	closing := a.closing
	a.mu.Unlock()
	if closing {
		return
	}
	wruntime.EventsEmit(a.ctx, name, payload)
}

// syncGameDir puts the client jar and the Forge profile where the game will look
// for them when the game directory is not the install folder.
//
// Forge reads mods/ and versions/ from the game directory, while libraries and
// assets are passed by absolute path. Copying the two small things that must be
// local — the version json and the client jar — is what makes a custom game
// directory actually work instead of silently starting vanilla.
func syncGameDir(installDir, gameDir, modJar string, logger *logx.Logger) error {
	if filepath.Clean(installDir) == filepath.Clean(gameDir) {
		return nil
	}
	if logger == nil {
		logger = logx.Discard()
	}
	versionSrc := mc.VersionJSONPath(installDir, config.VersionDir)
	versionDst := mc.VersionJSONPath(gameDir, config.VersionDir)
	if err := copyFileInto(versionSrc, versionDst); err != nil {
		return fmt.Errorf("cannot place the Forge profile in %s: %w", gameDir, err)
	}
	modsDir := filepath.Join(gameDir, "mods")
	if err := paths.EnsureDir(modsDir); err != nil {
		return err
	}
	entries, err := os.ReadDir(modsDir)
	if err != nil {
		return err
	}
	for _, entry := range entries {
		name := strings.ToLower(entry.Name())
		if entry.IsDir() || !strings.HasPrefix(name, "nebulaclient-") || !strings.HasSuffix(name, ".jar") {
			continue
		}
		if strings.EqualFold(entry.Name(), filepath.Base(modJar)) {
			continue
		}
		// A second Nebula jar in the game directory is a half-finished update in
		// the making; the installation's jar is the one that runs.
		full := filepath.Join(modsDir, entry.Name())
		if err := os.Remove(full); err != nil {
			logger.Printf("game dir: cannot remove the stale %s: %v", full, err)
		} else {
			logger.Printf("game dir: removed the stale %s", full)
		}
	}
	target := filepath.Join(modsDir, filepath.Base(modJar))
	if err := copyFileInto(modJar, target); err != nil {
		return fmt.Errorf("cannot place the client jar in %s: %w", modsDir, err)
	}
	logger.Printf("game dir: staged %s and %s", filepath.Base(modJar), filepath.Base(versionDst))
	return nil
}

// copyFileInto copies src onto dst atomically, skipping the copy when the file
// is already identical.
func copyFileInto(src, dst string) error {
	in, err := os.Open(src)
	if err != nil {
		return err
	}
	defer in.Close()
	st, err := in.Stat()
	if err != nil {
		return err
	}
	if dstInfo, statErr := os.Stat(dst); statErr == nil {
		if dstInfo.Size() == st.Size() {
			srcSum, srcErr := verify.SHA256Reader(in)
			dstSum, dstErr := verify.SHA256File(dst)
			if srcErr == nil && dstErr == nil && verify.EqualHex(srcSum, dstSum) {
				return nil
			}
		}
	}
	if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
		return err
	}
	if _, err := in.Seek(0, io.SeekStart); err != nil {
		return err
	}
	tmp := dst + ".tmp"
	out, err := os.OpenFile(tmp, os.O_CREATE|os.O_TRUNC|os.O_WRONLY, 0o644)
	if err != nil {
		return err
	}
	if _, err := io.Copy(out, in); err != nil {
		_ = out.Close()
		_ = os.Remove(tmp)
		return err
	}
	if err := out.Sync(); err != nil {
		_ = out.Close()
		_ = os.Remove(tmp)
		return err
	}
	if err := out.Close(); err != nil {
		_ = os.Remove(tmp)
		return err
	}
	if err := os.Rename(tmp, dst); err != nil {
		_ = os.Remove(tmp)
		return err
	}
	return nil
}
