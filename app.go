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
	"github.com/nebula-client/launcher/internal/optifine"
	"github.com/nebula-client/launcher/internal/paths"
	"github.com/nebula-client/launcher/internal/play"
	"github.com/nebula-client/launcher/internal/release"
	"github.com/nebula-client/launcher/internal/servers"
	"github.com/nebula-client/launcher/internal/settings"
	"github.com/nebula-client/launcher/internal/shell"
	"github.com/nebula-client/launcher/internal/skins"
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
	eventSkins    = "launcher:skins"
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

	// NebulaAccount is the state of the second sign-in, the one a Nebula
	// Account uses. No build has a provider for it yet, so it says
	// not_configured instead of a session it does not have.
	NebulaAccount NebulaAccountState `json:"nebulaAccount"`

	// The installation the player chose, its label, and the state of the mod
	// the second mode installs.
	Mode      string       `json:"mode"`
	ModeLabel string       `json:"modeLabel"`
	OptiFine  OptiFineInfo `json:"optifine"`

	// The game's own window and the player's switches, as the launch panel
	// shows them.
	WindowWidth  int    `json:"windowWidth"`
	WindowHeight int    `json:"windowHeight"`
	JVMArgs      string `json:"jvmArgs"`
	Animations   bool   `json:"animations"`

	// LastLaunch is the previous run, or nil when the launcher has never
	// started the game on this machine.
	LastLaunch *LaunchRecord `json:"lastLaunch"`
	// Servers are the favourites, each with the result of its last check.
	Servers []ServerView `json:"servers"`
	// Profile is the Minecraft installation the launcher prepares.
	Profile ProfileInfo `json:"profile"`
}

// OptiFineInfo is the state of OptiFine for the version this launcher runs.
//
// It carries the official page's address and the file name the page offers, so
// the window can send the player there. Nothing here downloads anything: the
// file is one the player saved from that page.
type OptiFineInfo struct {
	Mode      string `json:"mode"`
	Required  bool   `json:"required"`
	Installed bool   `json:"installed"`
	Version   string `json:"version"`
	File      string `json:"file"`
	Path      string `json:"path"`
	PageURL   string `json:"pageUrl"`
	Detail    string `json:"detail"`
}

// LaunchRecord is the previous run: when it started, as which installation, and
// how it ended.
type LaunchRecord struct {
	At        string `json:"at"`
	Mode      string `json:"mode"`
	Client    string `json:"client"`
	Minecraft string `json:"minecraft"`
	ExitCode  int    `json:"exitCode"`
	UptimeMS  int64  `json:"uptimeMs"`
	Exited    bool   `json:"exited"`
}

// ServerView is one favourite and the result of its last check. A server the
// launcher could not reach has no players, no version and no link state: the
// numbers are zero because nothing measured them.
type ServerView struct {
	ID        string `json:"id"`
	Name      string `json:"name"`
	Address   string `json:"address"`
	Checked   bool   `json:"checked"`
	Online    bool   `json:"online"`
	Players   int    `json:"players"`
	Max       int    `json:"max"`
	Version   string `json:"version"`
	MOTD      string `json:"motd"`
	LatencyMS int64  `json:"latencyMs"`
	Error     string `json:"error"`
	CheckedAt string `json:"checkedAt"`
}

// ProfileInfo is the Minecraft profile this launcher installs: which game,
// which Forge, where its folder is, and whether it is prepared.
type ProfileInfo struct {
	Name        string `json:"name"`
	Minecraft   string `json:"minecraft"`
	Forge       string `json:"forge"`
	Dir         string `json:"dir"`
	Prepared    bool   `json:"prepared"`
	ClientReady bool   `json:"clientReady"`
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

// NebulaAccountState is what the window shows about the second sign-in: the one
// a Nebula Account uses, with no Minecraft licence and its own cosmetics.
//
// It is not configured in any build today. The panel's adapter
// (docs/NEBULA-ACCOUNT-INTEGRATION.md) does not exist, and the window says so
// rather than showing a session, a token or an account it does not have.
type NebulaAccountState struct {
	Configured bool   `json:"configured"`
	Status     string `json:"status"`
	Detail     string `json:"detail"`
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

	// Nebula Skins: the launcher's own client of the Skins API, the vault its
	// pair lives in, and the one attempt that may be waiting. The pair never
	// reaches the window, and no two calls on the vault run at once: two
	// rotations of the same refresh token would end the session.
	skins       *skins.Service
	skinsCancel context.CancelFunc
	skinsMu     sync.Mutex
	previews    map[string]string
	previewsMu  sync.Mutex

	// The favourites list, and the result of the last check of each, keyed by
	// the normalised address.
	servers  *servers.Store
	statuses map[string]servers.Status
	serverMu sync.Mutex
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
			Mode:             string(mc.ModeForge),
			ModeLabel:        mc.ModeForge.Label(),
			Animations:       true,
			ClientIDConfigured: strings.TrimSpace(config.MicrosoftClientID) != "",
			SignInState:      "idle",
			NebulaAccount:    nebulaAccountState(),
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
	a.openSkins()
	a.restoreSkins()
	a.openServers()

	a.refresh()
	go a.discoverJava()
}

// shutdown is called by Wails before the process exits.
func (a *App) shutdown(context.Context) {
	a.mu.Lock()
	a.closing = true
	cancel := a.cancel
	process := a.process
	skinsCancel := a.skinsCancel
	a.mu.Unlock()

	if cancel != nil {
		cancel()
	}
	// A linking attempt that is waiting for the site is a goroutine with a
	// listener of its own: it is cancelled here, so the process can exit
	// without one left behind.
	if skinsCancel != nil {
		skinsCancel()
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

// ---------- Nebula Skins ----------

// The launcher's own connection to Nebula Skins.
//
// The Microsoft sign-in stays exactly where it is: this section never sees a
// Microsoft token and never sends one anywhere. What it holds is the Skins
// service's own pair (nb_at_… and nb_rt_…), in its own protected vault next
// to accounts.dat and separate from it — forgetting one never touches the
// other. No pair, no code and no address of the service ever reaches the
// window, and the page loads nothing: every skin arrives as a data URL.
var (
	// errSkinsBusy is a call that arrived while another one holds the vault.
	errSkinsBusy = errors.New("another Nebula Skins operation is already running")
	// errSkinsExpired is an attempt whose code the site never confirmed.
	errSkinsExpired = errors.New("the Nebula Skins linking code expired: connect again")
	// errSkinsCancelled is an attempt the player stopped.
	errSkinsCancelled = errors.New("the Nebula Skins connection was cancelled")
)

// SkinsConnect starts one attempt to connect the launcher to Nebula Skins.
//
// The identity is the one the launcher's own Microsoft chain proved — the
// Minecraft UUID and the name in the session — never anything the window
// sends. The call returns at once with the code the player types on the site;
// the attempt itself is polled from a goroutine every two seconds.
func (a *App) SkinsConnect() (State, error) {
	service := a.currentSkins()
	if service == nil || !service.Available() {
		return a.snapshot(), fmt.Errorf("%w: build with -X github.com/nebula-client/launcher/internal/config.SkinsBaseURL=https://...", skins.ErrNotConfigured)
	}
	session := a.currentSession()
	if session == nil || strings.TrimSpace(session.Profile.ID) == "" {
		return a.snapshot(), fmt.Errorf("%w: sign in with Microsoft first", account.ErrUnauthorized)
	}
	a.mu.Lock()
	if a.skinsCancel != nil {
		a.mu.Unlock()
		return a.snapshot(), errors.New("a Nebula Skins connection is already waiting")
	}
	ctx, cancel := context.WithCancel(a.ctx)
	a.skinsCancel = cancel
	a.state.Skins.Configured = true
	a.state.Skins.Status = "waiting"
	a.state.Skins.Detail = ""
	a.state.Skins.Code = ""
	a.state.Skins.URL = ""
	a.mu.Unlock()
	a.emitSkins()

	go a.runSkinsLink(ctx, cancel, service, session.Profile.ID, session.Profile.Name)
	return a.snapshot(), nil
}

// SkinsCancel stops an attempt that is waiting for the site. Its listener is
// closed, so a code confirmed afterwards has nowhere to come back to, and the
// poll ends on its next tick.
func (a *App) SkinsCancel() (State, error) {
	a.mu.Lock()
	cancel := a.skinsCancel
	a.mu.Unlock()
	if cancel != nil {
		cancel()
	}
	return a.snapshot(), nil
}

// SkinsDisconnect forgets the Skins pair and its file. The Microsoft account
// is untouched: this is not a sign-out of the launcher, and the game still
// launches as the same player.
func (a *App) SkinsDisconnect() (State, error) {
	a.mu.Lock()
	cancel := a.skinsCancel
	a.mu.Unlock()
	if cancel != nil {
		cancel()
	}
	service := a.currentSkins()
	if service == nil {
		return a.snapshot(), nil
	}
	// The vault's calls are serialised with the poll's own: a poll that is
	// still in flight finishes first, so a pair it just saved cannot be
	// written back after the file is removed.
	a.skinsMu.Lock()
	err := service.SignOut()
	a.skinsMu.Unlock()
	if err != nil {
		a.skinsFailure(err)
		return a.snapshot(), err
	}
	a.mu.Lock()
	a.state.Skins = SkinsState{Configured: service.Available(), Status: "idle"}
	if !service.Available() {
		a.state.Skins.Status = "missing"
	}
	a.mu.Unlock()
	a.clearPreviews()
	// The game directory no longer names an identity the launcher holds: the
	// mod draws the game's own skins again (§2.2, step 5).
	if err := skins.RemoveClientSettings(a.snapshot().GameDir); err != nil {
		a.logger.Printf("skins: the client's settings could not be removed: %v", err)
	}
	a.emitSkins()
	a.logger.Printf("skins: the launcher is disconnected from Nebula Skins")
	return a.snapshot(), nil
}

// SkinsRefresh re-reads the launcher's own profile, its current skin and the
// last skins, so the page shows what the service holds now rather than what
// was there when the connection finished.
func (a *App) SkinsRefresh() (State, error) {
	if _, _, linked := a.skinsIdentity(); !linked {
		return a.snapshot(), fmt.Errorf("%w: connect to Nebula Skins first", skins.ErrNoSession)
	}
	err := a.skinsOperation(a.ctx, true, func(ctx context.Context, service *skins.Service) error {
		return a.syncSkins(ctx, service)
	})
	if err != nil {
		a.skinsFailure(err)
		return a.snapshot(), err
	}
	return a.snapshot(), nil
}

// UploadSkin sets one skin: the model is classic or slim, and the file is the
// PNG itself, as a data URL the window read from the player's disk.
//
// The model and the bytes are checked before the service sees them, so a wrong
// file is a sentence at once rather than a round trip and a refusal. The
// window's model and the file it picked are never trusted as identity: the
// answer the service gives is what the page then shows.
func (a *App) UploadSkin(model, dataURL string) (State, error) {
	file, err := skins.DecodeDataURL(dataURL)
	if err != nil {
		return a.snapshot(), err
	}
	service := a.currentSkins()
	if service == nil || !service.Available() {
		return a.snapshot(), fmt.Errorf("%w: this build has no Nebula Skins address", skins.ErrNotConfigured)
	}
	a.mu.Lock()
	a.state.Skins.Status = "uploading"
	a.mu.Unlock()
	a.emitSkins()

	err = a.skinsOperation(a.ctx, true, func(ctx context.Context, service *skins.Service) error {
		skin, changed, uploadErr := service.Upload(ctx, model, file)
		if uploadErr != nil {
			return uploadErr
		}
		a.logger.Printf("skins: %s is the current skin (%s, %dx%d, changed=%t)",
			skin.SHA256, skin.Model, skin.Width, skin.Height, changed)
		return a.syncSkins(ctx, service)
	})
	if err != nil {
		a.skinsFailure(err)
		return a.snapshot(), err
	}
	return a.snapshot(), nil
}

// DeleteSkin clears the current skin on the service. Every file stays in the
// history, so what the player showed before is still there.
func (a *App) DeleteSkin() (State, error) {
	service := a.currentSkins()
	if service == nil || !service.Available() {
		return a.snapshot(), fmt.Errorf("%w: this build has no Nebula Skins address", skins.ErrNotConfigured)
	}
	a.mu.Lock()
	a.state.Skins.Status = "removing"
	a.mu.Unlock()
	a.emitSkins()

	err := a.skinsOperation(a.ctx, true, func(ctx context.Context, service *skins.Service) error {
		if deleteErr := service.Delete(ctx); deleteErr != nil {
			return deleteErr
		}
		a.logger.Printf("skins: the current skin was removed")
		return a.syncSkins(ctx, service)
	})
	if err != nil {
		a.skinsFailure(err)
		return a.snapshot(), err
	}
	return a.snapshot(), nil
}

// openSkins opens the Skins vault: one file, encrypted with the same Windows
// protector as accounts.dat, and a vault of its own.
func (a *App) openSkins() {
	store, err := skins.OpenStore(filepath.Join(paths.DataDir(), "skins.dat"), account.DefaultProtector())
	if err != nil {
		// A vault this user cannot read is not a reason to refuse to start:
		// connecting again replaces it.
		a.logger.Printf("skins: %v", err)
	}
	service := skins.New(skins.Config{Store: store})
	configured := service.Available()
	uuid, name, linked := service.Identity()

	a.mu.Lock()
	a.skins = service
	a.state.Skins = SkinsState{Configured: configured, Status: "idle"}
	if !configured {
		a.state.Skins.Status = "missing"
		a.state.Skins.Detail = "this build has no Nebula Skins address"
	}
	if linked {
		a.state.Skins.Linked = true
		a.state.Skins.UUID = uuid
		a.state.Skins.Name = name
		a.state.Skins.Status = "linked"
	}
	a.mu.Unlock()
	a.logger.Printf("skins: configured=%t linked=%t", configured, linked)
}

// restoreSkins reads what the vault already holds without waiting for the
// player, so a launcher that is connected shows its current skin at once.
//
// A service that cannot be reached is a line in the log and a sentence on the
// Skins page, not a failure banner: nothing was launched, and the attempt to
// read a skin must not look like a broken launcher.
func (a *App) restoreSkins() {
	if _, _, linked := a.skinsIdentity(); !linked {
		return
	}
	go func() {
		err := a.skinsOperation(a.ctx, true, func(ctx context.Context, service *skins.Service) error {
			return a.syncSkins(ctx, service)
		})
		if err == nil {
			return
		}
		a.logger.Printf("skins: the stored session could not be read: %v", err)
		a.mu.Lock()
		if a.state.Skins.Status != "error" {
			a.state.Skins.Detail = err.Error()
		}
		a.mu.Unlock()
		a.emitSkins()
	}()
}

// skinsOperation runs one call to Nebula Skins with the vault's calls
// serialised. Two calls at once would rotate the same refresh token twice, and
// the service's reuse detection would end the session (§7), so one runs at a
// time; the poll — which is idempotent and repeats — is skipped instead of
// waiting behind an upload the player just pressed.
func (a *App) skinsOperation(parent context.Context, wait bool, run func(ctx context.Context, service *skins.Service) error) error {
	service := a.currentSkins()
	if service == nil || !service.Available() {
		return skins.ErrNotConfigured
	}
	if wait {
		a.skinsMu.Lock()
	} else if !a.skinsMu.TryLock() {
		return errSkinsBusy
	}
	defer a.skinsMu.Unlock()

	if parent == nil {
		parent = a.ctx
	}
	ctx, cancel := context.WithTimeout(parent, config.SkinsOpTimeout)
	defer cancel()
	return run(ctx, service)
}

// runSkinsLink is the goroutine behind SkinsConnect: one attempt, one code,
// and a poll every two seconds until the site confirms it, the code expires,
// or the player cancels.
func (a *App) runSkinsLink(ctx context.Context, cancel context.CancelFunc, service *skins.Service, uuid, name string) {
	defer cancel()
	defer a.settleSkinsLink()

	attempt, stop := context.WithTimeout(ctx, config.SkinsLinkTimeout)
	defer stop()

	callback, err := skins.OpenCallback()
	if err != nil {
		a.skinsFailure(err)
		return
	}
	defer callback.Close()

	link, err := service.StartLink(attempt, uuid, name, callback.URL())
	if err != nil {
		a.skinsFailure(err)
		return
	}
	a.mu.Lock()
	a.state.Skins.Status = "waiting"
	a.state.Skins.Code = link.Code
	a.state.Skins.URL = link.URL
	a.state.Skins.Detail = ""
	a.mu.Unlock()
	a.emitSkins()
	a.logger.Printf("skins: the code %s is waiting for the site", link.Code)

	ticker := time.NewTicker(config.SkinsPollInterval)
	defer ticker.Stop()
	for {
		select {
		case <-attempt.Done():
			if ctx.Err() != nil {
				a.logger.Printf("skins: the connection was cancelled")
				a.skinsFailure(errSkinsCancelled)
			} else {
				a.skinsFailure(errSkinsExpired)
			}
			return
		case <-ticker.C:
		}

		poll, err := a.pollSkinsLink(attempt, link.State)
		if err != nil {
			switch {
			case errors.Is(err, errSkinsBusy):
				// An upload holds the vault: the next tick asks again.
				continue
			case errors.Is(err, skins.ErrNetwork):
				// A blip is not the end of the attempt: the code is
				// still good, and the next tick asks again.
				a.logger.Printf("skins: the poll did not reach the service: %v", err)
				continue
			}
			a.skinsFailure(err)
			return
		}
		switch poll.Status {
		case "pending":
			continue
		case "confirmed":
			a.logger.Printf("skins: the site confirmed the connection")
			a.linkConfirmed()
			return
		case "expired":
			a.skinsFailure(errSkinsExpired)
			return
		default:
			a.skinsFailure(fmt.Errorf("%w: the link answered %q", skins.ErrBadAnswer, poll.Status))
			return
		}
	}
}

// pollSkinsLink asks where the attempt stands. A poll that arrives while
// another call holds the vault is skipped, and the next tick asks again.
func (a *App) pollSkinsLink(parent context.Context, state string) (skins.Poll, error) {
	var poll skins.Poll
	err := a.skinsOperation(parent, false, func(ctx context.Context, service *skins.Service) error {
		answer, pollErr := service.PollLink(ctx, state)
		if pollErr != nil {
			return pollErr
		}
		poll = answer
		return nil
	})
	return poll, err
}

// linkConfirmed finishes an attempt the site confirmed: the pair is already in
// the vault, and the profile and the history follow it.
func (a *App) linkConfirmed() {
	a.mu.Lock()
	a.state.Skins.Status = "linked"
	a.state.Skins.Detail = ""
	a.mu.Unlock()
	a.emitSkins()

	err := a.skinsOperation(a.ctx, true, func(ctx context.Context, service *skins.Service) error {
		return a.syncSkins(ctx, service)
	})
	if err != nil {
		a.skinsFailure(err)
	}
}

// settleSkinsLink clears the attempt's slot, its code and its address. What
// happened is the status the caller already set; this says nothing itself.
func (a *App) settleSkinsLink() {
	a.mu.Lock()
	a.skinsCancel = nil
	a.state.Skins.Code = ""
	a.state.Skins.URL = ""
	a.mu.Unlock()
	a.emitSkins()
}

// skinsFailure publishes a refusal or a cancellation on the Skins page. It is
// not the launch banner: nothing was launched, and the page the player is on
// explains it where the connection is.
func (a *App) skinsFailure(err error) {
	message := "the connection to Nebula Skins failed"
	if err != nil && strings.TrimSpace(err.Error()) != "" {
		message = err.Error()
	}
	a.logger.Printf("skins: %s", message)

	a.mu.Lock()
	if errors.Is(err, errSkinsCancelled) {
		a.state.Skins.Status = "idle"
		a.state.Skins.Detail = ""
	} else {
		a.state.Skins.Status = "error"
		a.state.Skins.Detail = message
	}
	// A pair the service no longer accepts is not a session the page can
	// use: it offers Connect again, and the vault keeps its file until the
	// player disconnects.
	if errors.Is(err, skins.ErrNoSession) || errors.Is(err, skins.ErrExpired) {
		a.state.Skins.Linked = false
	}
	a.mu.Unlock()
	a.emitSkins()
}

// syncSkins reads the profile, the current skin and the last skins, and
// publishes them. It never invents a skin: an answer it cannot read is an
// error the caller explains, not a blank picture.
func (a *App) syncSkins(ctx context.Context, service *skins.Service) error {
	profile, err := service.Me(ctx)
	if err != nil {
		return err
	}

	current := describeSkinsSkin(profile.Skin, true)
	if profile.Skin != nil {
		current.Preview = a.skinPreview(ctx, service, *profile.Skin)
	}

	// The history is the last skins the service kept. A history that cannot
	// be read is a logged refusal: the current skin is already known, and the
	// page shows it without the list rather than nothing at all.
	entries := make([]SkinsSkin, 0, skins.HistoryLimit)
	history, historyErr := service.History(ctx)
	if historyErr != nil {
		a.logger.Printf("skins: the history could not be read: %v", historyErr)
	}
	for i := range history {
		entry := describeSkinsSkin(&history[i], history[i].Current)
		entry.Preview = a.skinPreview(ctx, service, history[i])
		entries = append(entries, entry)
	}

	model := ""
	if profile.Skin != nil {
		model = strings.ToLower(strings.TrimSpace(profile.Skin.Model))
	}

	a.mu.Lock()
	a.state.Skins.Configured = service.Available()
	a.state.Skins.Linked = true
	a.state.Skins.UUID = profile.UUID
	a.state.Skins.Name = profile.Name
	a.state.Skins.Model = model
	a.state.Skins.Status = "linked"
	a.state.Skins.Detail = ""
	a.state.Skins.Code = ""
	a.state.Skins.URL = ""
	a.state.Skins.Skin = nil
	if profile.Skin != nil {
		a.state.Skins.Skin = &current
	}
	a.state.Skins.History = entries
	a.mu.Unlock()
	a.emitSkins()

	// The mod reads this one file and nothing else of the launcher's
	// (§2.2, step 5): the game draws the skins of the players who are
	// Nebula users, so it needs the Nebula UUID of its own player and the
	// API's address. A launcher that cannot write it is a logged refusal —
	// the page it just filled is not the mod's business.
	if err := skins.WriteClientSettings(a.snapshot().GameDir, profile.UUID, service.BaseURL()); err != nil {
		a.logger.Printf("skins: the client's settings could not be written: %v", err)
	}
	return nil
}

// describeSkinsSkin is one skin as the window draws it, without a preview: a
// preview is fetched for the skin on screen and for each of the history's own,
// and one that cannot be read is a hole the row shows.
func describeSkinsSkin(skin *skins.Skin, current bool) SkinsSkin {
	if skin == nil {
		return SkinsSkin{}
	}
	return SkinsSkin{
		SHA256:    skin.SHA256,
		Model:     skin.Model,
		Width:     skin.Width,
		Height:    skin.Height,
		UpdatedAt: skin.UpdatedAt,
		Current:   current,
	}
}

// skinPreview is one skin file as a data URL: from the cache when its digest
// is known, and fetched once when it is not. The fetch is bounded by its own
// short timeout, so a page the player is waiting for never waits a minute for
// one picture that a broken host will never answer.
func (a *App) skinPreview(ctx context.Context, service *skins.Service, skin skins.Skin) string {
	sha := strings.ToLower(strings.TrimSpace(skin.SHA256))
	if sha != "" {
		a.previewsMu.Lock()
		cached, ok := a.previews[sha]
		a.previewsMu.Unlock()
		if ok {
			return cached
		}
	}
	if sha == "" {
		// A file is read with the digest the answer named, and an answer
		// without one is not a picture this launcher can verify: no fetch,
		// and the page shows the row without a preview.
		a.logger.Printf("skins: a preview was skipped, because the answer named no digest")
		return ""
	}
	fetchCtx, cancel := context.WithTimeout(ctx, config.SkinsPreviewTimeout)
	defer cancel()
	file, err := service.SkinPNG(fetchCtx, skin.URL, sha)
	if err != nil {
		a.logger.Printf("skins: the file of %s could not be read: %v", sha, err)
		return ""
	}
	data := skins.DataURL(file)
	if data == "" || sha == "" {
		return data
	}
	a.previewsMu.Lock()
	if a.previews == nil {
		a.previews = map[string]string{}
	}
	a.previews[sha] = data
	a.previewsMu.Unlock()
	return data
}

// clearPreviews drops the cached pictures: another player's skins are not
// this player's, and a disconnected launcher shows none.
func (a *App) clearPreviews() {
	a.previewsMu.Lock()
	a.previews = map[string]string{}
	a.previewsMu.Unlock()
}

// emitSkins publishes the Skins state on its own event. It is the one channel
// that changes while an attempt waits, so a tick of the poll reaches the
// window through it and not through a whole state event.
func (a *App) emitSkins() {
	state := a.snapshot()
	a.emit(eventSkins, state.Skins)
}

func (a *App) currentSkins() *skins.Service {
	a.mu.Lock()
	defer a.mu.Unlock()
	return a.skins
}

// skinsIdentity is who the launcher is connected to Nebula Skins as, from the
// vault alone: no network, no token in the answer.
func (a *App) skinsIdentity() (string, string, bool) {
	service := a.currentSkins()
	if service == nil {
		return "", "", false
	}
	return service.Identity()
}

// NebulaAccount is the state of the second sign-in.
//
// A build with no panel address, and a build with one and no adapter, answer
// not_configured: nothing here invents a session, a token or an account, and
// the Microsoft sign-in is untouched.
func (a *App) NebulaAccount() (NebulaAccountState, error) {
	return nebulaAccountState(), nil
}

// nebulaAccountState is what the window shows: the address a build carries, and
// whether this build can use it at all.
func nebulaAccountState() NebulaAccountState {
	if !config.NebulaPanelConfigured() {
		return NebulaAccountState{
			Status: "not_configured",
			Detail: "this build has no Nebula Account panel address",
		}
	}
	return NebulaAccountState{
		Configured: true,
		Status:     "not_configured",
		Detail:     "this build has no Nebula Account provider yet",
	}
}

// ---------- the installation, the profile and the favourites ----------

// SetMode chooses the installation: Forge alone, or Forge with OptiFine.
//
// The choice is part of the installation and lives in the launcher's settings,
// so it survives a restart. The plain mode is not only "do not install
// OptiFine": the launch removes the one this launcher installed, because a
// player who asked for plain Forge must not be running a patched game.
func (a *App) SetMode(mode string) (State, error) {
	parsed, ok := mc.ParseMode(mode)
	if !ok {
		return a.snapshot(), mc.ErrMode
	}
	// The choice decides what goes into mods/ at the next launch. A run in
	// flight has already prepared its own, so the switch waits rather than
	// describing an installation the running game does not have.
	if current := a.snapshot(); current.Busy || current.Running {
		return current, errors.New("finish the run before changing the installation")
	}
	candidate := *a.prefs()
	candidate.Mode = string(parsed)
	if err := settings.Save(&candidate); err != nil {
		return a.snapshot(), err
	}
	a.mu.Lock()
	*a.settings = candidate
	a.state.Mode = string(parsed)
	a.state.ModeLabel = parsed.Label()
	a.mu.Unlock()
	a.refreshOptiFine()
	a.logger.Printf("settings: the installation is now %s", parsed.Label())
	return a.emitState(), nil
}

// SetWindow sets the game window's size, which the game receives as --width and
// --height. The launcher's own window is not touched.
func (a *App) SetWindow(width, height int) (State, error) {
	clampedWidth, clampedHeight := settings.ClampWindow(width, height)
	if clampedWidth == 0 || clampedHeight == 0 {
		return a.snapshot(), errors.New("the game window needs both a width and a height")
	}
	candidate := *a.prefs()
	candidate.WindowWidth, candidate.WindowHeight = clampedWidth, clampedHeight
	if err := settings.Save(&candidate); err != nil {
		return a.snapshot(), err
	}
	a.mu.Lock()
	*a.settings = candidate
	a.state.WindowWidth, a.state.WindowHeight = clampedWidth, clampedHeight
	a.mu.Unlock()
	return a.emitState(), nil
}

// SetJVMArgs sets the extra switches the game's JVM is started with. They are
// split on whitespace and handed over exactly as written, after the launcher's
// own switches.
func (a *App) SetJVMArgs(raw string) (State, error) {
	candidate := *a.prefs()
	candidate.JVMArgs = strings.TrimSpace(raw)
	if err := candidate.Validate(); err != nil {
		return a.snapshot(), err
	}
	if err := settings.Save(&candidate); err != nil {
		return a.snapshot(), err
	}
	a.mu.Lock()
	*a.settings = candidate
	a.state.JVMArgs = candidate.JVMArgs
	a.mu.Unlock()
	return a.emitState(), nil
}

// SetAnimations turns the window's transitions on or off. The window is the one
// that uses it; the setting is kept here so it survives a restart.
func (a *App) SetAnimations(on bool) (State, error) {
	candidate := *a.prefs()
	candidate.AnimationsOff = !on
	if err := settings.Save(&candidate); err != nil {
		return a.snapshot(), err
	}
	a.mu.Lock()
	*a.settings = candidate
	a.state.Animations = on
	a.mu.Unlock()
	return a.emitState(), nil
}

// OpenOptiFinePage opens the official OptiFine page in the system browser.
//
// The launcher does not download from it: that page is the site's own, with its
// advertisement and its terms, and a program that walked around it would be
// taking something the site did not offer it.
func (a *App) OpenOptiFinePage() error {
	if a.ctx == nil {
		return errors.New("the window is not ready yet")
	}
	wruntime.BrowserOpenURL(a.ctx, optifine.PageURL)
	a.logger.Printf("optifine: opened the official page")
	return nil
}

// PickOptiFineFile asks for the file the player saved from the official page
// and installs exactly that file beside Forge.
//
// The file is not trusted because of where it came from: internal/optifine
// checks its name, its version, that it is an OptiFine jar and not a patched
// game, and its digest when this launcher knows one.
func (a *App) PickOptiFineFile() (State, error) {
	if a.snapshot().Running {
		return a.snapshot(), errors.New("close Minecraft before changing the mods folder")
	}
	source, err := wruntime.OpenFileDialog(a.ctx, wruntime.OpenDialogOptions{
		Title: "Choose the OptiFine file you downloaded from optifine.net",
		Filters: []wruntime.FileFilter{
			{DisplayName: "OptiFine jar", Pattern: "*.jar"},
		},
	})
	if err != nil {
		return a.snapshot(), err
	}
	if strings.TrimSpace(source) == "" {
		return a.snapshot(), nil
	}
	result, err := a.installOptiFine(source)
	if err != nil {
		a.refreshOptiFine()
		return a.snapshot(), err
	}
	a.logger.Printf("optifine: %s is installed (%s, copied=%t)",
		result.Build.Version, filepath.Base(result.Path), result.Copied)
	a.refreshOptiFine()
	return a.emitState(), nil
}

// installOptiFine puts one file into the game's mods folder.
func (a *App) installOptiFine(source string) (optifine.Result, error) {
	modsDir, recordPath := a.optiFinePaths()
	ctx, cancel := context.WithTimeout(a.ctx, config.OptiFineTimeout)
	defer cancel()
	return optifine.Install(ctx, optifine.Options{
		MinecraftVersion: config.MinecraftVersion,
		ModsDir:          modsDir,
		RecordPath:       recordPath,
		SourcePath:       source,
		Log: func(line string) {
			a.logger.Printf("optifine: %s", line)
		},
	})
}

// optiFinePaths is where the mod goes, and where the launcher records that it
// put it there.
func (a *App) optiFinePaths() (modsDir, recordPath string) {
	gameDir := a.snapshot().GameDir
	return filepath.Join(gameDir, optifine.ModsDirName),
		filepath.Join(gameDir, config.ClientMetadataDir, optifine.RecordFile)
}

// refreshOptiFine republishes what the mods folder holds, so the page says what
// is installed rather than what the player last chose.
func (a *App) refreshOptiFine() {
	mode, _ := mc.ParseMode(a.prefs().Mode)
	modsDir, recordPath := a.optiFinePaths()
	info := OptiFineInfo{
		Mode:     string(mode),
		Required: mode.OptiFine(),
		PageURL:  optifine.PageURL,
	}
	if build, found := optifine.For(config.MinecraftVersion); found {
		info.Version = build.Version
		info.File = build.File
	} else {
		info.Detail = optifine.ErrNoBuild.Error()
	}
	if record, installed := optifine.Installed(recordPath, modsDir); installed {
		info.Installed = true
		info.Version = record.Version
		info.File = record.File
		info.Path = filepath.Join(modsDir, record.File)
	}
	switch {
	case info.Required && !info.Installed:
		info.Detail = "OptiFine is not installed: open the official page, download the file and choose it here"
	case info.Required:
		info.Detail = "OptiFine " + info.Version + " is installed and verified"
	case info.Installed:
		info.Detail = "OptiFine is installed, and the plain Forge mode removes it on the next launch"
	default:
		info.Detail = ""
	}
	a.mu.Lock()
	a.state.OptiFine = info
	a.mu.Unlock()
}

// ensureOptiFine is the launch's own step for the chosen mode.
func (a *App) ensureOptiFine(ctx context.Context) error {
	if err := ctx.Err(); err != nil {
		return err
	}
	mode, _ := mc.ParseMode(a.prefs().Mode)
	modsDir, recordPath := a.optiFinePaths()

	if !mode.OptiFine() {
		removed, err := optifine.Remove(recordPath, modsDir)
		if err != nil {
			return err
		}
		if removed {
			a.logger.Printf("optifine: removed, the installation is plain Forge")
		}
		a.refreshOptiFine()
		return nil
	}

	if record, installed := optifine.Installed(recordPath, modsDir); installed &&
		strings.EqualFold(record.MinecraftVersion, config.MinecraftVersion) {
		a.logger.Printf("optifine: %s is installed and verified", record.Version)
		a.refreshOptiFine()
		return nil
	}

	name := "the OptiFine file for " + config.MinecraftVersion
	if build, found := optifine.For(config.MinecraftVersion); found {
		name = build.File
	}
	a.refreshOptiFine()
	return fmt.Errorf("%w: open the official page, download %s and choose it on the Versions page",
		optifine.ErrSourceRequired, name)
}

// PrepareProfile installs Minecraft and Forge into the game folder without
// starting the game. It is the Versions page's own Install.
func (a *App) PrepareProfile() (State, error) {
	if !a.claim() {
		return a.snapshot(), errors.New("the launcher is busy")
	}
	ctx, cancel := context.WithCancel(a.ctx)
	a.begin(ctx, cancel, "prepare", "preparing Minecraft "+config.MinecraftVersion)
	go a.runPrepare(ctx, cancel)
	return a.snapshot(), nil
}

// runPrepare is the goroutine behind PrepareProfile.
func (a *App) runPrepare(ctx context.Context, cancel context.CancelFunc) {
	defer cancel()
	gameDir := a.snapshot().GameDir
	if err := paths.EnsureDir(gameDir); err != nil {
		a.fail("game-dir", err)
		return
	}
	preparer := &mc.Preparer{
		InstallDir:    gameDir,
		Logger:        a.logger,
		AllowInsecure: config.DevMode,
		Progress: func(p mc.Progress) {
			a.setProgress("prepare", p.Percent, p.Detail, p.BytesDone, p.BytesTotal)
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
	a.mu.Unlock()
	a.release(false, false)
	a.refresh()
	a.mu.Lock()
	a.state.Stage = "idle"
	a.state.Percent = 0
	a.state.Detail = "Minecraft " + config.MinecraftVersion + " and Forge are prepared"
	a.mu.Unlock()
	a.emitState()
}

// RemoveProfile deletes the Minecraft profile the launcher prepared: the one
// version folder under versions/.
//
// Worlds, mods, resource packs, screenshots and the client's own settings are
// not touched. The folder is what the launcher writes and what it can rebuild,
// which is why it is the only thing this removes.
func (a *App) RemoveProfile() (State, error) {
	current := a.snapshot()
	if current.Busy || current.Running {
		return current, errors.New("stop the running launch first")
	}
	gameDir := strings.TrimSpace(current.GameDir)
	if gameDir == "" {
		return current, errors.New("the game folder is not known yet")
	}
	// The folder is the one the preparation wrote, and it is proved to be
	// inside versions/ before anything is deleted: worlds, mods, screenshots
	// and the client's own settings live in the same game folder.
	target, err := mc.RemovableProfile(gameDir)
	if err != nil {
		return current, err
	}
	if err := os.RemoveAll(target); err != nil {
		return current, err
	}
	a.logger.Printf("profile: removed %s", target)
	a.mu.Lock()
	a.prepared = nil
	a.state.Prepared = false
	a.mu.Unlock()
	a.refresh()
	return a.snapshot(), nil
}

// ServersAdd puts one server in the favourites.
func (a *App) ServersAdd(name, address string) (State, error) {
	store := a.currentServers()
	if store == nil {
		return a.snapshot(), errors.New("the favourites list could not be opened")
	}
	entry, err := store.Add(name, address)
	if err != nil {
		return a.snapshot(), err
	}
	a.logger.Printf("servers: %s added (%s)", entry.Name, entry.Address)
	a.publishServers()
	return a.snapshot(), nil
}

// ServersRemove takes one server out of the favourites, and its last status
// with it.
func (a *App) ServersRemove(id string) (State, error) {
	store := a.currentServers()
	if store == nil {
		return a.snapshot(), errors.New("the favourites list could not be opened")
	}
	entry, removed, err := store.Remove(id)
	if err != nil {
		return a.snapshot(), err
	}
	if removed {
		a.logger.Printf("servers: %s removed", entry.Address)
	}
	a.serverMu.Lock()
	delete(a.statuses, entry.ID)
	a.serverMu.Unlock()
	a.publishServers()
	return a.snapshot(), nil
}

// ServersRefresh asks every favourite for its status: one query each, in
// parallel, every one of them bounded by the same timeout.
//
// A server that does not answer is reported unchecked with the reason. Nothing
// here turns "no answer" into "offline with 0/0 players", because that would be
// a number the launcher made up.
func (a *App) ServersRefresh() (State, error) {
	store := a.currentServers()
	if store == nil {
		return a.snapshot(), errors.New("the favourites list could not be opened")
	}
	list := store.List()
	if len(list) == 0 {
		a.publishServers()
		return a.snapshot(), nil
	}

	results := make([]servers.Status, len(list))
	var group sync.WaitGroup
	for index := range list {
		group.Add(1)
		go func(index int) {
			defer group.Done()
			ctx, cancel := context.WithTimeout(a.ctx, config.ServerPingTimeout)
			defer cancel()
			results[index] = servers.Check(ctx, list[index].Address, config.ServerPingTimeout)
		}(index)
	}
	group.Wait()

	answered := 0
	a.serverMu.Lock()
	if a.statuses == nil {
		a.statuses = map[string]servers.Status{}
	}
	for _, status := range results {
		a.statuses[status.Address] = status
		if status.Online {
			answered++
		}
	}
	a.serverMu.Unlock()
	a.logger.Printf("servers: %d of %d answered", answered, len(list))
	a.publishServers()
	return a.snapshot(), nil
}

// openServers opens the favourites list next to the account vault. A list that
// cannot be read is a line in the log and an empty page, not a launcher that
// refuses to start.
func (a *App) openServers() {
	store, err := servers.Open(filepath.Join(paths.DataDir(), "servers.json"))
	if err != nil {
		a.logger.Printf("servers: %v", err)
	}
	a.mu.Lock()
	a.servers = store
	a.mu.Unlock()
	a.publishServers()
}

func (a *App) currentServers() *servers.Store {
	a.mu.Lock()
	defer a.mu.Unlock()
	return a.servers
}

// publishServers fills the window's list from the store and the last check.
func (a *App) publishServers() {
	views := []ServerView{}
	if store := a.currentServers(); store != nil {
		for _, entry := range store.List() {
			view := ServerView{ID: entry.ID, Name: entry.Name, Address: entry.Address}
			a.serverMu.Lock()
			status, known := a.statuses[entry.ID]
			a.serverMu.Unlock()
			if known {
				view.Checked = status.Checked
				view.Online = status.Online
				view.Players = status.Players
				view.Max = status.Max
				view.Version = status.Version
				view.MOTD = status.MOTD
				view.LatencyMS = status.LatencyMS
				view.Error = status.Error
				view.CheckedAt = status.CheckedAt
			}
			views = append(views, view)
		}
	}
	a.mu.Lock()
	a.state.Servers = views
	a.mu.Unlock()
	a.emitState()
}

// recordLaunch remembers the run, so the home page can say when the game last
// started and as which installation.
func (a *App) recordLaunch() {
	mode, _ := mc.ParseMode(a.prefs().Mode)
	candidate := *a.prefs()
	candidate.LastLaunchAt = time.Now().UTC().Truncate(time.Second).Format(time.RFC3339)
	candidate.LastLaunchMode = string(mode)
	candidate.LastLaunchVersion = a.snapshot().ClientVersion
	candidate.LastExitCode = 0
	candidate.LastUptimeMS = 0
	candidate.LastExited = false
	if err := settings.Save(&candidate); err != nil {
		a.logger.Printf("settings: the last launch could not be saved: %v", err)
		return
	}
	a.mu.Lock()
	*a.settings = candidate
	a.state.LastLaunch = lastLaunch(&candidate)
	a.mu.Unlock()
}

// recordExit remembers how the last run ended.
func (a *App) recordExit(code int, uptime time.Duration) {
	candidate := *a.prefs()
	if strings.TrimSpace(candidate.LastLaunchAt) == "" {
		return
	}
	candidate.LastExitCode = code
	candidate.LastUptimeMS = uptime.Milliseconds()
	candidate.LastExited = true
	if err := settings.Save(&candidate); err != nil {
		a.logger.Printf("settings: the last exit could not be saved: %v", err)
		return
	}
	a.mu.Lock()
	*a.settings = candidate
	a.state.LastLaunch = lastLaunch(&candidate)
	a.mu.Unlock()
}

// lastLaunch is the home page's record of the previous run.
func lastLaunch(prefs *settings.Settings) *LaunchRecord {
	if prefs == nil || strings.TrimSpace(prefs.LastLaunchAt) == "" {
		return nil
	}
	return &LaunchRecord{
		At:        prefs.LastLaunchAt,
		Mode:      prefs.LastLaunchMode,
		Client:    prefs.LastLaunchVersion,
		Minecraft: config.MinecraftVersion,
		ExitCode:  prefs.LastExitCode,
		UptimeMS:  prefs.LastUptimeMS,
		Exited:    prefs.LastExited,
	}
}

// applyPreferencesLocked copies the player's choices into the state. The caller
// holds the lock.
func (a *App) applyPreferencesLocked() {
	prefs := a.settings
	if prefs == nil {
		return
	}
	mode, _ := mc.ParseMode(prefs.Mode)
	a.state.Mode = string(mode)
	a.state.ModeLabel = mode.Label()
	a.state.WindowWidth = prefs.WindowWidth
	a.state.WindowHeight = prefs.WindowHeight
	a.state.JVMArgs = prefs.JVMArgs
	a.state.Animations = !prefs.AnimationsOff
	a.state.LastLaunch = lastLaunch(prefs)
}

// profileInfo is the Minecraft installation the launcher prepares, as the
// Versions page shows it. A profile is prepared when its version json is on
// disk and not empty, which is what the preparation writes last.
func profileInfo(gameDir string, status *client.State) ProfileInfo {
	info := ProfileInfo{
		Name:      config.VersionDir,
		Minecraft: config.MinecraftVersion,
		Forge:     config.ForgeVersion,
		Dir:       mc.VersionDir(gameDir, config.VersionDir),
	}
	jsonPath := mc.VersionJSONPath(gameDir, config.VersionDir)
	if entry, err := os.Stat(jsonPath); err == nil && !entry.IsDir() && entry.Size() > 0 {
		info.Prepared = true
	}
	if status != nil {
		info.ClientReady = status.Installed && status.Healthy
	}
	return info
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
	a.state.Profile = profileInfo(a.state.GameDir, status)
	a.applyPreferencesLocked()
	a.state.Account = describeAccount(a.session)
	a.mu.Unlock()
	a.refreshOptiFine()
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
	// The chosen installation decides whether OptiFine is in mods/ before the
	// game starts: Forge alone must not have it, and Forge + OptiFine must.
	if err := a.ensureOptiFine(ctx); err != nil {
		a.fail("optifine", err)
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
	a.recordLaunch()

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
		// The player's own switches and the game window's size. Both are
		// theirs, and the window is where they are set.
		ExtraJVMArgs: settings.SplitArgs(player.JVMArgs),
		WindowWidth:  player.WindowWidth,
		WindowHeight: player.WindowHeight,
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
	a.recordExit(code, uptime)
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
