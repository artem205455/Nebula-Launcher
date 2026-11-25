package main

import (
	"context"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"time"

	"github.com/nebula-client/launcher/internal/account"
	"github.com/nebula-client/launcher/internal/client"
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
	"github.com/nebula-client/launcher/internal/play"
	"github.com/nebula-client/launcher/internal/release"
	"github.com/nebula-client/launcher/internal/settings"
	"github.com/nebula-client/launcher/internal/shell"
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
	LauncherLatest  string `json:"launcherLatest"`
	LauncherUpdate  *UpdateInfo `json:"launcherUpdate"`

	ClientVersion string `json:"clientVersion"`
	ClientStatus  string `json:"clientStatus"`
	ClientDetail  string `json:"clientDetail"`
	ClientLatest  string `json:"clientLatest"`
	ClientUpdate  *UpdateInfo `json:"clientUpdate"`

	Channel       string `json:"channel"`
	// Product facts the window states without asking the disk: what the game is
	// built on, and the language the player chose.
	Language         string `json:"language"`
	MinecraftVersion string `json:"minecraftVersion"`
	ForgeVersion     string `json:"forgeVersion"`
	InstallDir    string `json:"installDir"`
	GameDir       string `json:"gameDir"`
	CustomGameDir bool   `json:"customGameDir"`
	Username      string `json:"username"`
	MemoryMB      int    `json:"memoryMB"`
	Installed     bool   `json:"installed"`
	InstalledAt   string `json:"installedAt"`
	ModJar        string `json:"modJar"`

	Java        string `json:"java"`
	JavaVersion string `json:"javaVersion"`
	JavaProblem string `json:"javaProblem"`

	Integrity       string `json:"integrity"`
	IntegrityDetail string `json:"integrityDetail"`

	Prepared      bool    `json:"prepared"`
	Busy          bool    `json:"busy"`
	Running       bool    `json:"running"`
	Stage         string  `json:"stage"`
	Percent       float64 `json:"percent"`
	Detail        string  `json:"detail"`
	SpeedBPS      float64 `json:"speedBps"`
	ETASeconds    int     `json:"etaSeconds"`
	LogFile       string  `json:"logFile"`
	Platform      string  `json:"platform"`
	SkipIntegrity bool    `json:"skipIntegrity"`

	// The account: who is signed in, whether the chain proved the licence,
	// and the accounts the launcher remembers. No token is ever in here.
	Account            *AccountInfo   `json:"account"`
	Accounts           []AccountEntry `json:"accounts"`
	ClientIDConfigured bool           `json:"clientIdConfigured"`
	SignInState        string         `json:"signInState"`
	SignInDetail       string         `json:"signInDetail"`

	// Nebula Skins: the launcher's own connection to the Skins service, the
	// skin the player shows, and the last skins of the history. It carries no
	// token: the pair lives in its own protected vault.
	Skins SkinsState `json:"skins"`
}

// SkinsState is what the window shows about Nebula Skins.
type SkinsState struct {
	Configured bool   `json:"configured"`
	Linked     bool   `json:"linked"`
	UUID       string `json:"uuid"`
	Name       string `json:"name"`
	Model      string `json:"model"`
	// Skin is the current skin, with its preview as a data URL.
	Skin *SkinsSkin `json:"skin"`
	// History is the last skins, newest first, without previews: a list of
	// twenty images would be a megabyte in one event.
	History []SkinsSkin `json:"history"`
	// Status is idle, waiting, linked or error.
	Status string `json:"status"`
	Detail string `json:"detail"`
	// Code and URL are the linking attempt the player finishes on the site.
	Code string `json:"code"`
	URL  string `json:"url"`
}

// SkinsSkin is one skin in the window.
type SkinsSkin struct {
	Preview   string `json:"preview"`
	SHA256    string `json:"sha256"`
	Model     string `json:"model"`
	Width     int    `json:"width"`
	Height    int    `json:"height"`
	UpdatedAt string `json:"updatedAt"`
	Current   bool   `json:"current"`
}

// AccountInfo is what the window shows about the signed-in account. It carries
// no token: the window never needs one, and a token in an event is a token in
// the WebView's memory.
type AccountInfo struct {
	SignedIn     bool   `json:"signedIn"`
	Name         string `json:"name"`
	UUID         string `json:"uuid"`
	Avatar       string `json:"avatar"`
	Entitled     bool   `json:"entitled"`
	Status       string `json:"status"`
	Detail       string `json:"detail"`
	TokenExpires string `json:"tokenExpires"`
}

// AccountEntry is one account in the switcher.
type AccountEntry struct {
	UUID   string `json:"uuid"`
	Name   string `json:"name"`
	Active bool   `json:"active"`
}

// UpdateInfo is what the UI shows about one component's published release.
type UpdateInfo struct {
	Component  string `json:"component"`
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

// ErrorPayload is emitted when a run fails.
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
	SpeedBPS   float64 `json:"speedBps"`
	ETASeconds int     `json:"etaSeconds"`
}

// App is the Wails bound object. Every exported method is callable from
// JavaScript as window.go.main.App.<Method>.
type App struct {
	ctx    context.Context
	logger *logx.Logger

	mu            sync.Mutex
	state         State
	settings      *settings.Settings
	marker        *install.Marker
	clientManifest *manifest.Manifest
	launcherManifest *manifest.Manifest
	prepared      *mc.Prepared
	process       *launch.Process
	cancel        context.CancelFunc
	busy          bool
	running       bool
	closing       bool

	// The account vault and the session the game launches with. A token never
	// leaves this process except into Minecraft's own command line.
	store        *account.Store
	session      *account.Session
	signInCancel context.CancelFunc
}

// NewApp constructs the application object.
func NewApp() *App {
	return &App{
		logger:   logx.Discard(),
		settings: &settings.Settings{MemoryMB: settings.DefaultMemoryMB, Username: "Player"},
		state: State{
			LauncherVersion:  config.LauncherVersion,
			Channel:          config.Channel,
			MinecraftVersion: config.MinecraftVersion,
			ForgeVersion:     config.ForgeVersion,
			MemoryMB:         settings.DefaultMemoryMB,
			Username:         "Player",
			Platform:         runtime.GOOS + "/" + runtime.GOARCH,
			Integrity:        string(install.StatusNotInstalled),
			ClientStatus:     "missing",
			ClientIDConfigured: strings.TrimSpace(config.MicrosoftClientID) != "",
			SignInState:      "idle",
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
	a.state.Language = a.settings.Language
	a.state.GameDir = settings.ResolveGameDir(a.settings, installDir)
	a.state.CustomGameDir = strings.TrimSpace(a.settings.GameDir) != ""
	a.mu.Unlock()

	a.logger.Printf("startup: launcher=%s install=%s game=%s platform=%s/%s keys=%v channel=%s",
		config.LauncherVersion, installDir, a.state.GameDir, runtime.GOOS, runtime.GOARCH, keys.IDs(), config.Channel)

	if retired := install.SweepRetired(installDir); retired > 0 {
		a.logger.Printf("startup: removed %d file(s) retired by a previous update", retired)
	}
	if err := paths.EnsureDir(a.state.GameDir); err != nil {
		a.logger.Printf("startup: cannot create the game directory: %v", err)
	}

	a.openAccounts()
	a.restoreAccount()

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
	// The game is not stopped: closing the launcher leaves Minecraft
	// running. Only the work this process owns is cancelled, and copying its
	// output is detached so the launcher itself can exit.
	if process != nil {
		process.Detach()
	}
	a.logger.Printf("shutdown: launcher exits, Minecraft keeps running")
	_ = a.logger.Close()
}

// ---------- the Microsoft account ----------

// SignIn starts the Microsoft sign-in: the system browser opens Microsoft's own
// page, and the call returns at once. The window shows that it is waiting, then
// the real account, or the reason the chain stopped.
//
// Nothing here ever shows a password form: the password is typed on Microsoft's
// page, in the system browser, and the launcher only sees the code that comes
// back on the loopback.
func (a *App) SignIn() (State, error) {
	if strings.TrimSpace(config.MicrosoftClientID) == "" {
		return a.snapshot(), fmt.Errorf("%w: build with -X github.com/nebula-client/launcher/internal/config.MicrosoftClientID=<id>", account.ErrNotConfigured)
	}
	a.mu.Lock()
	if a.signInCancel != nil {
		a.mu.Unlock()
		return a.snapshot(), errors.New("a sign-in is already waiting for the browser")
	}
	ctx, cancel := context.WithCancel(a.ctx)
	a.signInCancel = cancel
	a.state.SignInState = "waiting"
	a.state.SignInDetail = "the browser is open: finish the sign-in there"
	a.mu.Unlock()
	a.emitState()
	go a.runSignIn(ctx, cancel)
	return a.snapshot(), nil
}

// CancelSignIn stops a sign-in that is waiting for the browser. It closes the
// loopback listener, so a code that arrives later has nowhere to come back to.
func (a *App) CancelSignIn() (State, error) {
	a.mu.Lock()
	cancel := a.signInCancel
	a.mu.Unlock()
	if cancel != nil {
		cancel()
	}
	return a.snapshot(), nil
}

// SignOut forgets the active account and its tokens. The vault entry is
// removed, not hidden: the next start has nothing to renew.
func (a *App) SignOut() (State, error) {
	a.mu.Lock()
	session := a.session
	store := a.store
	a.mu.Unlock()
	if session != nil && store != nil {
		if err := store.Remove(session.Profile.ID); err != nil {
			return a.snapshot(), err
		}
	}
	a.mu.Lock()
	a.session = nil
	if store != nil {
		a.session = store.Active()
	}
	a.state.Username = ""
	a.mu.Unlock()
	a.applyAccount()
	go a.applyAvatar()
	if next := a.currentSession(); next != nil && next.MinecraftExpired(time.Now()) && next.Refreshable() {
		go a.refreshSession(next)
	}
	return a.snapshot(), nil
}

// SwitchAccount makes another remembered account the one the game launches as.
func (a *App) SwitchAccount(uuid string) (State, error) {
	store := a.currentStore()
	if store == nil {
		return a.snapshot(), errors.New("no account vault")
	}
	if err := store.SetActive(uuid); err != nil {
		return a.snapshot(), err
	}
	session := store.Session(uuid)
	if session == nil {
		return a.snapshot(), errors.New("that account is not stored")
	}
	a.mu.Lock()
	a.session = session
	a.mu.Unlock()
	a.applyAccount()
	go a.applyAvatar()
	if session.MinecraftExpired(time.Now()) && session.Refreshable() {
		go a.refreshSession(session)
	}
	return a.snapshot(), nil
}

// RefreshAccount renews the active session's tokens without the browser.
func (a *App) RefreshAccount() (State, error) {
	session := a.currentSession()
	if session == nil {
		return a.snapshot(), fmt.Errorf("%w: no account is signed in", account.ErrUnauthorized)
	}
	go a.refreshSession(session)
	return a.snapshot(), nil
}

// openAccounts opens the vault: one file, encrypted with Windows DPAPI.
func (a *App) openAccounts() {
	store, err := account.Open(filepath.Join(paths.DataDir(), "accounts.dat"), account.DefaultProtector())
	if err != nil {
		// A vault this user cannot read is not a reason to refuse to start:
		// the window offers the sign-in again, and the new vault replaces
		// the unreadable one.
		a.logger.Printf("accounts: %v", err)
	}
	a.mu.Lock()
	a.store = store
	a.mu.Unlock()
}

// restoreAccount makes the last account usable without the browser: its refresh
// token renews the Microsoft token and the whole chain behind it.
func (a *App) restoreAccount() {
	store := a.currentStore()
	var session *account.Session
	if store != nil {
		session = store.Active()
	}
	a.mu.Lock()
	a.session = session
	a.mu.Unlock()
	a.applyAccount()
	if session == nil {
		return
	}
	go a.applyAvatar()
	if session.MinecraftExpired(time.Now()) && session.Refreshable() {
		go a.refreshSession(session)
	}
}

func (a *App) accountConfig() account.Config {
	return account.Config{ClientID: config.MicrosoftClientID}
}

func (a *App) currentStore() *account.Store {
	a.mu.Lock()
	defer a.mu.Unlock()
	return a.store
}

func (a *App) currentSession() *account.Session {
	a.mu.Lock()
	defer a.mu.Unlock()
	return a.session
}

// ensureSession makes the account usable before the game starts: a signed-in
// account that owns the game, and a Minecraft token that has not expired.
func (a *App) ensureSession(ctx context.Context) error {
	session := a.currentSession()
	if session == nil {
		return fmt.Errorf("%w: sign in with your Microsoft account first", account.ErrUnauthorized)
	}
	if !session.Licensed() {
		return account.ErrNoEntitlement
	}
	if !session.MinecraftExpired(time.Now()) {
		return nil
	}
	if !session.Refreshable() {
		return fmt.Errorf("%w: the Minecraft session expired", account.ErrUnauthorized)
	}
	fresh, err := a.accountConfig().Refresh(ctx, session)
	if err != nil {
		return err
	}
	if store := a.currentStore(); store != nil {
		if putErr := store.Put(fresh); putErr != nil {
			a.logger.Printf("accounts: cannot store the refreshed session: %v", putErr)
		}
	}
	a.mu.Lock()
	a.session = fresh
	a.mu.Unlock()
	a.applyAccount()
	return nil
}

// runSignIn is the goroutine behind SignIn.
func (a *App) runSignIn(ctx context.Context, cancel context.CancelFunc) {
	defer cancel()
	session, err := a.accountConfig().SignIn(ctx)
	if err != nil {
		a.finishSignIn(err, nil)
		return
	}
	if store := a.currentStore(); store != nil {
		if putErr := store.Put(session); putErr != nil {
			a.logger.Printf("accounts: cannot store the session: %v", putErr)
		}
	}
	a.finishSignIn(nil, session)
}

// refreshSession renews a session in the background, without the browser.
func (a *App) refreshSession(session *account.Session) {
	ctx, cancel := context.WithTimeout(a.ctx, 2*time.Minute)
	defer cancel()
	fresh, err := a.accountConfig().Refresh(ctx, session)
	if err != nil {
		a.logger.Printf("accounts: the session could not be renewed: %v", err)
		a.mu.Lock()
		if a.state.Account != nil && a.state.Account.UUID == session.Profile.ID {
			a.state.Account.Status = "expired"
			a.state.Account.Detail = err.Error()
		}
		a.mu.Unlock()
		a.emitState()
		return
	}
	if store := a.currentStore(); store != nil {
		if putErr := store.Put(fresh); putErr != nil {
			a.logger.Printf("accounts: cannot store the renewed session: %v", putErr)
		}
	}
	a.mu.Lock()
	if a.session == nil || strings.EqualFold(a.session.Profile.ID, fresh.Profile.ID) {
		a.session = fresh
	}
	a.mu.Unlock()
	a.applyAccount()
}

// finishSignIn publishes the result of a sign-in.
func (a *App) finishSignIn(err error, session *account.Session) {
	a.mu.Lock()
	a.signInCancel = nil
	a.state.SignInState = "idle"
	a.state.SignInDetail = ""
	if session != nil {
		a.session = session
	}
	a.mu.Unlock()
	if err != nil {
		a.logger.Printf("accounts: %v", err)
		a.mu.Lock()
		a.state.SignInDetail = err.Error()
		a.mu.Unlock()
		a.emit(eventError, ErrorPayload{Code: accountCode(err), Message: err.Error()})
		a.applyAccount()
		return
	}
	a.applyAccount()
	go a.applyAvatar()
}

// applyAccount publishes the account and the switcher to the window.
func (a *App) applyAccount() {
	a.mu.Lock()
	session := a.session
	store := a.store
	a.state.Account = describeAccount(session)
	entries := make([]AccountEntry, 0, 4)
	if store != nil {
		for _, entry := range store.Entries() {
			entries = append(entries, AccountEntry{
				UUID:   entry.UUID,
				Name:   entry.Name,
				Active: session != nil && strings.EqualFold(entry.UUID, session.Profile.ID),
			})
		}
	}
	a.state.Accounts = entries
	if session != nil {
		a.state.Username = session.Profile.Name
	}
	a.mu.Unlock()
	a.emitState()
}

// applyAvatar fetches the account's own face once, so the window shows the
// player rather than a letter. A skin that cannot be read is not an error.
func (a *App) applyAvatar() {
	session := a.currentSession()
	if session == nil || strings.TrimSpace(session.Profile.Skin) == "" {
		return
	}
	ctx, cancel := context.WithTimeout(a.ctx, 10*time.Second)
	defer cancel()
	avatar := a.accountConfig().Avatar(ctx, session)
	if avatar == "" {
		return
	}
	a.mu.Lock()
	if a.state.Account != nil && strings.EqualFold(a.state.Account.UUID, session.Profile.ID) {
		a.state.Account.Avatar = avatar
	}
	a.mu.Unlock()
	a.emitState()
}

// describeAccount is what the window shows, and it carries no token.
func describeAccount(session *account.Session) *AccountInfo {
	if session == nil {
		return &AccountInfo{Status: "signed-out"}
	}
	info := &AccountInfo{
		SignedIn: true,
		Name:     session.Profile.Name,
		UUID:     session.Profile.ID,
		Entitled: session.Entitled,
		Status:   "ready",
		Detail:   "Minecraft Java Edition",
	}
	if !session.Licensed() {
		info.Status = "no-license"
		info.Detail = "this account does not own Minecraft Java Edition"
	}
	if !session.MinecraftExpires.IsZero() {
		info.TokenExpires = session.MinecraftExpires.UTC().Format(time.RFC3339)
	}
	return info
}

// accountCode maps the chain's refusal to the code the window explains. A
// missing application approval is not a wrong password, and it says so.
func accountCode(err error) string {
	switch {
	case errors.Is(err, account.ErrNotConfigured):
		return "account-config"
	case errors.Is(err, account.ErrCancelled):
		return "account-cancelled"
	case errors.Is(err, account.ErrNoEntitlement):
		return "account-license"
	case errors.Is(err, account.ErrNoProfile):
		return "account-profile"
	case errors.Is(err, account.ErrAppNotApproved):
		return "account-app"
	case errors.Is(err, account.ErrNoXboxAccount):
		return "account-xbox"
	case errors.Is(err, account.ErrStateMismatch), errors.Is(err, account.ErrCodeRejected):
		return "account-again"
	default:
		return "account"
	}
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
	candidate := *a.prefs()
	candidate.GameDir = strings.TrimSpace(dir)
	if candidate.GameDir != "" {
		if err := candidate.Validate(); err != nil {
			return a.snapshot(), err
		}
	}
	if err := settings.Save(&candidate); err != nil {
		return a.snapshot(), err
	}
	a.mu.Lock()
	*a.settings = candidate
	a.state.GameDir = settings.ResolveGameDir(&candidate, a.state.InstallDir)
	a.state.CustomGameDir = strings.TrimSpace(candidate.GameDir) != ""
	a.mu.Unlock()
	if err := paths.EnsureDir(a.snapshot().GameDir); err != nil {
		return a.snapshot(), err
	}
	a.logger.Printf("settings: game directory is now %s", a.snapshot().GameDir)
	a.refresh()
	return a.snapshot(), nil
}

// PickGameDir opens the native folder picker for the game directory.
func (a *App) PickGameDir() (string, error) {
	dir, err := wruntime.OpenDirectoryDialog(a.ctx, wruntime.OpenDialogOptions{
		Title:                "Select the Minecraft game directory",
		DefaultDirectory:     a.snapshot().GameDir,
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

// SetLanguage sets the interface language: "ru", "en", or "" to follow the
// system. It is remembered in the launcher's own settings file, next to the
// game folder and the player name, so the window opens in it next time.
func (a *App) SetLanguage(lang string) (State, error) {
	candidate := *a.prefs()
	candidate.Language = settings.NormalizeLanguage(lang)
	if err := settings.Save(&candidate); err != nil {
		return a.snapshot(), err
	}
	a.mu.Lock()
	*a.settings = candidate
	a.state.Language = candidate.Language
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

// CheckIntegrity hashes the installed client against its checksum manifest.
func (a *App) CheckIntegrity() (*install.Report, error) {
	gameDir := a.snapshot().GameDir
	ctx, cancel := context.WithTimeout(a.ctx, 5*time.Minute)
	defer cancel()

	a.setProgress("check", 1, "checking the client", 0, 0)
	report, err := client.Verify(ctx, gameDir, func(p install.Progress) {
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
		if report.Status == install.StatusOK && a.prefs().SkipIntegrity {
			candidate := *a.prefs()
			candidate.SkipIntegrity = false
			if err := settings.Save(&candidate); err == nil {
				a.mu.Lock()
				*a.settings = candidate
				a.state.SkipIntegrity = false
				a.mu.Unlock()
				a.logger.Printf("integrity: the client is clean again, the 'start anyway' override was cleared")
			}
		}
		a.emitState()
	}
	a.setProgress("idle", 0, "", 0, 0)
	return report, err
}

// CheckClientUpdates asks the client's release host for the newest version.
func (a *App) CheckClientUpdates() (*UpdateInfo, error) {
	info, err := a.checkClientUpdates()
	return info, err
}

// CheckLauncherUpdates asks the launcher's own release host.
func (a *App) CheckLauncherUpdates() (*UpdateInfo, error) {
	return a.checkLauncherUpdates()
}

// InstallClient downloads and installs the published client.
func (a *App) InstallClient() (State, error) {
	if !a.claim() {
		return a.snapshot(), errors.New("the launcher is busy")
	}
	ctx, cancel := context.WithCancel(a.ctx)
	a.begin(ctx, cancel, "client", "checking the client release")
	go a.runClientInstall(ctx, cancel)
	return a.snapshot(), nil
}

// UpdateLauncher downloads and applies the published launcher release.
func (a *App) UpdateLauncher() (State, error) {
	if !a.claim() {
		return a.snapshot(), errors.New("the launcher is busy")
	}
	ctx, cancel := context.WithCancel(a.ctx)
	a.begin(ctx, cancel, "launcher", "checking the launcher release")
	go a.runLauncherUpdate(ctx, cancel)
	return a.snapshot(), nil
}

// Start installs the client if needed, prepares the runtime and starts Minecraft.
func (a *App) Start() (State, error) {
	if !a.claim() {
		return a.snapshot(), errors.New("the launcher is busy")
	}
	ctx, cancel := context.WithCancel(a.ctx)
	a.begin(ctx, cancel, "check", "starting")
	go a.runGame(ctx, cancel)
	return a.snapshot(), nil
}

// Cancel stops whatever is running: a preparation, an update or the game.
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

// ToggleMaximise maximises the window, or restores it when it is already
// maximised. The window is frameless, so these custom buttons are the only way
// to reach either state: without this one the window could never be maximised.
func (a *App) ToggleMaximise() {
	if wruntime.WindowIsMaximised(a.ctx) {
		wruntime.WindowUnmaximise(a.ctx)
		return
	}
	wruntime.WindowMaximise(a.ctx)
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

// begin claims the slot's follow-up state for a background run.
func (a *App) begin(ctx context.Context, cancel context.CancelFunc, stage, detail string) {
	_ = ctx
	a.mu.Lock()
	a.cancel = cancel
	a.busy = true
	a.state.Busy = true
	a.state.Stage = stage
	a.state.Percent = 1
	a.state.Detail = detail
	a.mu.Unlock()
	a.emitState()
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

// setPlayProgress publishes one snapshot of the one-click play: the step that is
// running, the one bar, and — while a download is in flight — its speed and the
// time the bytes still to come will take.
func (a *App) setPlayProgress(p play.Progress) {
	a.mu.Lock()
	a.state.Stage = p.Stage
	if p.Percent > a.state.Percent {
		a.state.Percent = p.Percent
	}
	a.state.Detail = p.Detail
	a.state.SpeedBPS = p.SpeedBPS
	a.state.ETASeconds = p.ETASeconds
	a.mu.Unlock()
	a.emit(eventProgress, ProgressPayload{
		Stage: p.Stage, Percent: p.Percent, Detail: p.Detail,
		BytesDone: p.BytesDone, BytesTotal: p.BytesTotal,
		SpeedBPS: p.SpeedBPS, ETASeconds: p.ETASeconds,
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
	a.state.SpeedBPS = 0
	a.state.ETASeconds = 0
	a.mu.Unlock()
	a.emit(eventError, ErrorPayload{Code: code, Message: message})
	a.emitState()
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

// refresh re-reads the launcher's install record and the installed client.
func (a *App) refresh() {
	state := a.snapshot()
	marker, err := install.ReadMarker(state.InstallDir)
	if err != nil {
		a.logger.Printf("install record: %v", err)
		marker = nil
	}
	status, statusErr := client.Status(state.GameDir)
	if statusErr != nil {
		a.logger.Printf("client status: %v", statusErr)
	}

	a.mu.Lock()
	a.marker = marker
	a.state.Installed = marker != nil
	a.state.InstalledAt = ""
	if marker != nil && !marker.InstalledAt.IsZero() {
		a.state.InstalledAt = marker.InstalledAt.UTC().Format(time.RFC3339)
	}
	if status != nil {
		a.state.ClientVersion = status.Version
		a.state.ModJar = status.Jar
		a.state.ClientDetail = status.Detail
		switch {
		case !status.Installed:
			a.state.ClientStatus = "missing"
		case !status.Healthy:
			a.state.ClientStatus = "broken"
			a.state.Integrity = string(install.StatusMismatch)
			a.state.IntegrityDetail = status.Detail
		default:
			a.state.ClientStatus = "ready"
			if a.state.Integrity == "" || a.state.Integrity == string(install.StatusNotInstalled) {
				a.state.Integrity = string(install.StatusUnchecked)
				a.state.IntegrityDetail = "not checked yet"
			}
		}
	} else {
		a.state.ClientStatus = "missing"
		a.state.ClientVersion = ""
		a.state.ModJar = ""
	}
	a.state.Account = describeAccount(a.session)
	a.mu.Unlock()
	a.emitState()
}

// discoverJava finds a Java 8 runtime without the network.
func (a *App) discoverJava() {
	rt, err := java.Discover(a.prefs().JavaPath)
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

// fetchClientManifest verifies and returns the published client manifest.
func (a *App) fetchClientManifest(ctx context.Context) (*manifest.Manifest, error) {
	if !keys.Configured(keys.ClientKeyID) {
		return nil, fmt.Errorf("%w: the client release key is not embedded in this build", release.ErrNotConfigured)
	}
	m, err := release.Fetch(ctx, release.Options{
		Component:   config.ComponentClient,
		ManifestURL: config.ClientManifestURL,
		KeyID:       keys.ClientKeyID,
	})
	if err != nil {
		return nil, err
	}
	if !strings.EqualFold(strings.TrimSpace(m.Channel), config.Channel) {
		return nil, fmt.Errorf("the client release is on channel %q, this launcher tracks %q", m.Channel, config.Channel)
	}
	a.mu.Lock()
	a.clientManifest = m
	a.state.ClientLatest = m.Version
	a.mu.Unlock()
	return m, nil
}

// fetchLauncherManifest verifies and returns this executable's own manifest.
func (a *App) fetchLauncherManifest(ctx context.Context) (*manifest.Manifest, error) {
	if !keys.Configured(keys.LauncherKeyID) {
		return nil, fmt.Errorf("%w: the launcher release key is not embedded in this build", release.ErrNotConfigured)
	}
	m, err := release.Fetch(ctx, release.Options{
		Component:   config.ComponentLauncher,
		ManifestURL: config.LauncherManifestURL,
		KeyID:       keys.LauncherKeyID,
	})
	if err != nil {
		return nil, err
	}
	if !strings.EqualFold(strings.TrimSpace(m.Channel), config.Channel) {
		return nil, fmt.Errorf("the launcher release is on channel %q, this launcher tracks %q", m.Channel, config.Channel)
	}
	a.mu.Lock()
	a.launcherManifest = m
	a.state.LauncherLatest = m.Version
	a.mu.Unlock()
	return m, nil
}

func (a *App) checkClientUpdates() (*UpdateInfo, error) {
	current := a.snapshot().ClientVersion
	info := &UpdateInfo{
		Component:  config.ComponentClient,
		Configured: keys.Configured(keys.ClientKeyID),
		Current:    current,
		Channel:    config.Channel,
	}
	if !info.Configured {
		info.Message = "this build has no client release key, so client releases cannot be verified — " +
			"embed the public key to enable client updates"
		a.storeClientInfo(info)
		return info, nil
	}
	ctx, cancel := context.WithTimeout(a.ctx, config.ManifestTimeout)
	defer cancel()
	m, err := a.fetchClientManifest(ctx)
	if err != nil {
		info.Message = err.Error()
		a.storeClientInfo(info)
		return info, err
	}
	fill(info, m, current)
	a.storeClientInfo(info)
	a.logger.Printf("client update: current=%s latest=%s available=%t", current, m.Version, info.Available)
	return info, nil
}

func (a *App) checkLauncherUpdates() (*UpdateInfo, error) {
	current := config.LauncherVersion
	info := &UpdateInfo{
		Component:  config.ComponentLauncher,
		Configured: keys.Configured(keys.LauncherKeyID),
		Current:    current,
		Channel:    config.Channel,
	}
	if !info.Configured {
		info.Message = "this build has no launcher release key, so launcher releases cannot be verified"
		a.storeLauncherInfo(info)
		return info, nil
	}
	ctx, cancel := context.WithTimeout(a.ctx, config.ManifestTimeout)
	defer cancel()
	m, err := a.fetchLauncherManifest(ctx)
	if err != nil {
		info.Message = err.Error()
		a.storeLauncherInfo(info)
		return info, err
	}
	fill(info, m, current)
	a.storeLauncherInfo(info)
	return info, nil
}

// fill copies a manifest's release facts into the UI's view of it.
func fill(info *UpdateInfo, m *manifest.Manifest, current string) {
	info.Latest = m.Version
	info.Channel = m.Channel
	info.Notes = m.Notes
	info.Size = m.Package.Size
	if !m.ReleasedAt.IsZero() {
		info.ReleasedAt = m.ReleasedAt.UTC().Format(time.RFC3339)
	}
	info.Available = version.Newer(m.Version, current)
	switch {
	case current == "":
		info.Message = "no version installed yet; " + m.Version + " will be installed"
		info.Available = true
	case !info.Available:
		info.Message = "up to date"
	default:
		info.Message = "version " + m.Version + " is available"
	}
}

func (a *App) storeClientInfo(info *UpdateInfo) {
	a.mu.Lock()
	a.state.ClientUpdate = info
	if info.Latest != "" {
		a.state.ClientLatest = info.Latest
	}
	a.mu.Unlock()
	a.emitState()
}

func (a *App) storeLauncherInfo(info *UpdateInfo) {
	a.mu.Lock()
	a.state.LauncherUpdate = info
	if info.Latest != "" {
		a.state.LauncherLatest = info.Latest
	}
	a.mu.Unlock()
	a.emitState()
}

// ensureClient installs or repairs the client so the game can start.
//
// It prefers the published manifest, but a healthy installed client is enough
// when the release host cannot be reached: an offline player should be able to
// play the build they already have. It is idempotent — an installed client
// that already matches the manifest is not downloaded again — which is what
// makes the second press of Play cheap.
func (a *App) ensureClient(ctx context.Context, report func(play.Step)) (*client.State, error) {
	gameDir := a.snapshot().GameDir
	before, err := client.Status(gameDir)
	if err != nil {
		a.logger.Printf("client: %v", err)
		before = &client.State{}
	}

	report(play.Step{Percent: 2, Detail: "checking the client"})
	var target *manifest.Manifest
	if keys.Configured(keys.ClientKeyID) {
		fetchCtx, cancel := context.WithTimeout(ctx, config.ManifestTimeout)
		published, fetchErr := a.fetchClientManifest(fetchCtx)
		cancel()
		if fetchErr != nil {
			if before.Installed && before.Healthy {
				a.logger.Printf("client: could not check for updates (%v); using the installed %s", fetchErr, before.Version)
				a.mu.Lock()
				a.state.ClientDetail = "installed " + before.Version + "; the release host could not be reached"
				a.mu.Unlock()
				report(play.Step{Percent: 100, Detail: "client " + before.Version + " is installed"})
				return before, nil
			}
			return nil, fmt.Errorf("the client is not installed and the release host could not be read: %w", fetchErr)
		}
		target = published
		if before.Installed && before.Healthy && before.Version == strings.TrimPrefix(target.Version, "v") {
			a.logger.Printf("client: %s is installed and up to date", before.Version)
			report(play.Step{Percent: 100, Detail: "client " + before.Version + " is up to date"})
			return before, nil
		}
	} else if !(before.Installed && before.Healthy) {
		return nil, fmt.Errorf("%w: the client is not installed and this build cannot verify a client release "+
			"(embed the client public key, docs/CONTRACT.md)", release.ErrNotConfigured)
	}

	if target == nil {
		report(play.Step{Percent: 100, Detail: "client " + before.Version + " is installed"})
		return before, nil
	}

	a.logger.Printf("client: installing %s (was %q, healthy=%t)", target.Version, before.Version, before.Healthy)
	status, err := client.Install(ctx, client.Options{
		GameDir:         gameDir,
		Manifest:        target,
		LauncherVersion: config.LauncherVersion,
		AllowInsecure:   config.DevMode,
		Logger:          a.logger,
		Progress: func(p client.InstallProgress) {
			report(play.Step{
				Percent:    p.Percent,
				Detail:     p.Detail,
				BytesDone:  p.BytesDone,
				BytesTotal: p.BytesTotal,
			})
		},
	})
	if err != nil {
		return nil, err
	}
	a.mu.Lock()
	a.state.ClientVersion = status.Version
	a.state.ClientStatus = "ready"
	a.state.ClientDetail = status.Detail
	a.state.ClientUpdate = nil
	a.mu.Unlock()
	a.emitState()
	report(play.Step{Percent: 100, Detail: status.Detail})
	return status, nil
}

// runClientInstall is the goroutine behind InstallClient.
func (a *App) runClientInstall(ctx context.Context, cancel context.CancelFunc) {
	defer cancel()

	needsFetch := keys.Configured(keys.ClientKeyID)
	var target *manifest.Manifest
	if needsFetch {
		a.setProgress("client", 2, "checking the client release", 0, 0)
		fetchCtx, cancelFetch := context.WithTimeout(ctx, config.ManifestTimeout)
		m, err := a.fetchClientManifest(fetchCtx)
		cancelFetch()
		if err != nil {
			a.fail("client", err)
			return
		}
		if m == nil {
			a.fail("client", errors.New("no client release was published"))
			return
		}
		target = m
	} else {
		a.fail("client", fmt.Errorf("%w: this build cannot verify a client release", release.ErrNotConfigured))
		return
	}

	status, err := client.Install(ctx, client.Options{
		GameDir:         a.snapshot().GameDir,
		Manifest:        target,
		LauncherVersion: config.LauncherVersion,
		AllowInsecure:   config.DevMode,
		Logger:          a.logger,
		Progress: func(p client.InstallProgress) {
			a.setProgress("client", p.Percent, p.Detail, p.BytesDone, p.BytesTotal)
		},
	})
	if err != nil {
		if ctx.Err() != nil {
			a.fail("cancelled", ctx.Err())
			return
		}
		a.fail("client", err)
		return
	}
	a.release(false, false)
	a.refresh()
	a.mu.Lock()
	a.state.Stage = "idle"
	a.state.Percent = 0
	a.state.Detail = "client " + status.Version + " installed"
	a.mu.Unlock()
	a.emitState()
}

// runLauncherUpdate is the goroutine behind UpdateLauncher.
func (a *App) runLauncherUpdate(ctx context.Context, cancel context.CancelFunc) {
	defer cancel()

	a.setProgress("launcher", 2, "checking the launcher release", 0, 0)
	info, err := a.checkLauncherUpdates()
	if err != nil {
		a.fail("launcher-update", err)
		return
	}
	if !info.Configured {
		a.fail("launcher-update", errors.New(info.Message))
		return
	}
	if !info.Available {
		a.release(false, false)
		a.mu.Lock()
		a.state.Stage = "idle"
		a.state.Percent = 0
		a.state.Detail = "the launcher is up to date"
		a.mu.Unlock()
		a.emitState()
		return
	}
	a.mu.Lock()
	m := a.launcherManifest
	installDir := a.state.InstallDir
	a.mu.Unlock()
	if m == nil {
		a.fail("launcher-update", errors.New("the launcher manifest disappeared between calls"))
		return
	}

	tempDir, err := os.MkdirTemp("", "nebula-launcher-update-")
	if err != nil {
		a.fail("launcher-update", err)
		return
	}
	defer func() { _ = os.RemoveAll(tempDir) }()
	packagePath := filepath.Join(tempDir, "nebula-launcher-"+m.Version+".zip")

	a.setProgress("launcher", 5, "downloading launcher "+m.Version, 0, 0)
	if _, err := release.Download(ctx, m, packagePath, func(p download.Progress) {
		a.setProgress("launcher", 5+p.Percent*0.6, "downloading launcher "+m.Version, p.BytesDone, p.BytesTotal)
	}); err != nil {
		a.fail("launcher-update", err)
		return
	}

	a.setProgress("launcher", 70, "applying the launcher update", 0, 0)
	result, err := install.ApplyUpdate(ctx, installDir, packagePath, m, func(p install.UpdateProgress) {
		a.setProgress("launcher", 70+p.Percent*0.25, p.Detail, 0, 0)
	})
	if err != nil {
		a.fail("launcher-update", err)
		return
	}
	install.SweepRetired(installDir)
	a.release(false, false)
	a.mu.Lock()
	a.launcherManifest = nil
	a.state.Stage = "idle"
	a.state.Percent = 0
	a.state.Detail = "the launcher was updated to " + result.Version + "; restart it"
	a.mu.Unlock()
	a.emit(eventUpdate, result)
	a.emitState()
}

// runGame is the goroutine behind Start: the whole one-click play.
//
// One press of Play takes the machine all the way to a running game:
//
//	1. Java 8                internal/java, downloaded when the machine has none
//	2. the client            internal/client, installed or updated
//	3. the client's files    hashed against the package's checksum manifest
//	4. Minecraft and Forge   internal/mc, with every library, native and asset
//	5. the game              internal/mc's arguments, then internal/launch
//
// The order, the single progress bar, its download speed and the rule that a
// cancelled run stops between steps are internal/play's; the steps are the
// components' own, so nothing is re-implemented here. A second press runs the
// same five steps, and each of them skips what is already on disk and
// verified: no file is downloaded twice.
func (a *App) runGame(ctx context.Context, cancel context.CancelFunc) {
	state := a.snapshot()
	gameDir := state.GameDir
	installDir := state.InstallDir

	a.setPlayProgress(play.Progress{Stage: play.StageJava, Percent: 1, Detail: "checking the installation"})
	if err := paths.EnsureDir(gameDir); err != nil {
		a.fail("game-dir", err)
		return
	}
	// The game is launched as the signed-in account: without one that owns
	// Minecraft Java Edition there is nothing to launch as, and the run stops
	// with the reason instead of inventing a player.
	if err := a.ensureSession(ctx); err != nil {
		a.fail(accountCode(err), err)
		return
	}

	runner := &play.Runner{
		Logger:        a.logger,
		SkipIntegrity: a.prefs().SkipIntegrity,
		Progress:      a.setPlayProgress,
		Steps: play.Steps{
			Java: func(ctx context.Context, report func(play.Step)) (*java.Runtime, error) {
				return a.ensureJava(ctx, report)
			},
			Client: func(ctx context.Context, report func(play.Step)) (*client.State, error) {
				return a.ensureClient(ctx, report)
			},
			// The client's own files, hashed against the checksum manifest
			// the package carried. A mismatch is not started silently: the
			// banner says what changed and the next press — "start anyway",
			// which ForceStart remembers — skips this step.
			Integrity: func(ctx context.Context, report func(play.Step)) (*install.Report, error) {
				report(play.Step{Percent: 1, Detail: "verifying the client"})
				checked, err := client.Verify(ctx, gameDir, func(p install.Progress) {
					percent := 1.0
					if p.Total > 0 {
						percent = 1 + float64(p.Done)/float64(p.Total)*97
					}
					report(play.Step{Percent: percent, Detail: p.File})
				})
				if err != nil {
					return nil, err
				}
				report(play.Step{Percent: 100, Detail: checked.Detail})
				a.logger.Printf("integrity: %s (%s)", checked.Status, checked.Detail)
				a.mu.Lock()
				a.state.Integrity = string(checked.Status)
				a.state.IntegrityDetail = checked.Detail
				a.mu.Unlock()
				return checked, nil
			},
			// Minecraft, Forge, the libraries, the natives and the assets.
			// Preparing is idempotent: the second press checks the files it
			// already wrote instead of downloading them again.
			Minecraft: func(ctx context.Context, report func(play.Step)) (*mc.Prepared, error) {
				preparer := &mc.Preparer{
					InstallDir:    gameDir,
					Logger:        a.logger,
					AllowInsecure: config.DevMode,
					Progress: func(p mc.Progress) {
						report(play.Step{
							Percent:    p.Percent,
							Detail:     p.Detail,
							BytesDone:  p.BytesDone,
							BytesTotal: p.BytesTotal,
						})
					},
				}
				return preparer.Prepare(ctx)
			},
			// The argument list, then javaw.exe. The process is the game's
			// own: closing the launcher leaves it running (docs/ARCHITECTURE.md).
			Launch: func(ctx context.Context, prepared *mc.Prepared, javaRuntime *java.Runtime, report func(play.Step)) (*launch.Process, error) {
				return a.startGame(ctx, report, gameDir, prepared, javaRuntime)
			},
		},
	}

	result, err := runner.Run(ctx)
	if err != nil {
		if ctx.Err() != nil {
			a.fail("cancelled", ctx.Err())
			return
		}
		a.fail(play.Code(err), err)
		return
	}

	a.mu.Lock()
	a.prepared = result.Prepared
	a.process = result.Process
	a.busy = false
	a.running = true
	a.state.Busy = false
	a.state.Running = true
	a.state.Prepared = true
	a.state.Stage = "running"
	a.state.Percent = 100
	a.state.Detail = "Minecraft is running"
	a.state.SpeedBPS = 0
	a.state.ETASeconds = 0
	a.mu.Unlock()
	a.emitState()

	clientVersion := ""
	if result.Client != nil {
		clientVersion = result.Client.Version
	}
	a.logger.Printf("launch: started with client %s in %s (install folder %s)", clientVersion, gameDir, installDir)

	go a.watchProcess(result.Process, cancel)
}

// startGame builds the launch arguments for a prepared installation and starts
// the game, reporting the two steps in between.
func (a *App) startGame(ctx context.Context, report func(play.Step), gameDir string, prepared *mc.Prepared, javaRuntime *java.Runtime) (*launch.Process, error) {
	player := a.prefs()
	session := a.currentSession()
	if session == nil || !session.Licensed() {
		// A launch without a real account would be a launch against an
		// invented profile, and Minecraft's own servers refuse it. Nothing
		// is substituted here: the run stops with the reason.
		return nil, fmt.Errorf("%w: sign in with a Microsoft account that owns Minecraft Java Edition", account.ErrNoEntitlement)
	}
	report(play.Step{Percent: 10, Detail: "building the launch arguments"})
	command, err := mc.BuildLaunch(prepared, mc.LaunchOptions{
		JavaPath:    javaRuntime.WindowedExecutable(),
		GameDir:     gameDir,
		InstallDir:  gameDir,
		Username:    session.Profile.Name,
		UUID:        session.Profile.ID,
		AccessToken: session.MinecraftToken,
		UserType:    "msa",
		MemoryMB:    player.MemoryMB,
		VersionName: config.VersionDir,
	})
	if err != nil {
		return nil, err
	}
	report(play.Step{Percent: 55, Detail: "starting Minecraft"})
	return launch.Start(ctx, launch.Spec{
		Java: command.Java,
		Args: command.Args,
		Dir:  gameDir,
	}, a.logger)
}

// watchProcess reports the game's exit and clears the run slot.
func (a *App) watchProcess(process *launch.Process, cancel context.CancelFunc) {
	<-process.Done()

	// The launcher may already be gone. Emitting into a closed runtime is
	// pointless, and the state this would clear no longer exists, so the
	// goroutine ends here instead of reaching into Wails after shutdown.
	a.mu.Lock()
	closing := a.closing
	a.mu.Unlock()
	if closing {
		cancel()
		return
	}
	uptime := process.Uptime()
	exitErr := process.ExitError()

	a.mu.Lock()
	a.process = nil
	a.running = false
	a.state.Running = false
	a.state.Stage = "idle"
	a.state.Percent = 0
	a.state.Detail = ""
	a.state.SpeedBPS = 0
	a.state.ETASeconds = 0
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
//
// The order of the candidates is internal/java's — the player's setting, the
// runtime the launcher manages, JAVA_HOME, then the PATH — and a Java 17 on the
// machine is refused there with the version it found, which is what this
// download exists for.
func (a *App) ensureJava(ctx context.Context, report func(play.Step)) (*java.Runtime, error) {
	report(play.Step{Percent: 2, Detail: "looking for Java 8"})
	preferred := a.prefs().JavaPath
	rt, err := java.Discover(preferred)
	if err == nil {
		a.setJavaState(rt, nil)
		report(play.Step{Percent: 100, Detail: "Java " + rt.Version + " is ready"})
		return rt, nil
	}
	a.logger.Printf("java: %v", err)
	if runtime.GOOS != "windows" {
		return nil, fmt.Errorf("%w (and the launcher only downloads a runtime on Windows)", err)
	}
	report(play.Step{Percent: 4, Detail: "downloading a Java 8 runtime"})
	downloaded, downloadErr := java.Download(ctx, func(p java.InstallProgress) {
		report(play.Step{
			Percent:    4 + p.Percent*0.96,
			Detail:     p.Detail,
			BytesDone:  p.BytesDone,
			BytesTotal: p.BytesTotal,
		})
	})
	if downloadErr != nil {
		a.setJavaState(nil, downloadErr)
		return nil, fmt.Errorf("no usable Java 8 runtime: %v; downloading one failed: %w", err, downloadErr)
	}
	a.setJavaState(downloaded, nil)
	report(play.Step{Percent: 100, Detail: "Java " + downloaded.Version + " is ready"})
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
