// Package account signs a Microsoft account in and proves it owns Minecraft
// Java Edition.
//
// The chain is Microsoft's own: OAuth 2.0 (authorization code with PKCE, S256)
// gives a Microsoft token, Xbox Live authenticates it, XSTS authorizes it, and
// Minecraft Services exchanges the XSTS token for a Minecraft token. A Microsoft
// sign-in on its own proves nothing about the game: only the entitlements
// endpoint and the profile endpoint do.
//
// Nothing here keeps a password, a client secret or a token in the clear. The
// client ID is a public identifier, the browser is the system's own browser, and
// the refresh token is encrypted with Windows DPAPI by internal/account/store.
// No token is ever logged, and no token is handed to the window.
package account

import (
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"errors"
	"fmt"
	"net/http"
	"os/exec"
	"runtime"
	"strings"
	"time"
)

// Microsoft's endpoints. The consumers tenant is the one for personal Microsoft
// accounts; a work or school account is refused by it, which is what the
// launcher wants.
const (
	DefaultAuthorizeURL   = "https://login.microsoftonline.com/consumers/oauth2/v2.0/authorize"
	DefaultTokenURL       = "https://login.microsoftonline.com/consumers/oauth2/v2.0/token"
	DefaultXBLURL         = "https://user.auth.xboxlive.com/user/authenticate"
	DefaultXSTSURL        = "https://xsts.auth.xboxlive.com/xsts/authorize"
	DefaultMinecraftURL   = "https://api.minecraftservices.com/authentication/login_with_xbox"
	DefaultEntitlementURL = "https://api.minecraftservices.com/entitlements/mcstore"
	DefaultProfileURL     = "https://api.minecraftservices.com/minecraft/profile"
	// DefaultScope asks for Xbox Live and for a refresh token.
	DefaultScope = "XboxLive.signin offline_access"
)

// RedirectURI is the URI Microsoft answers on: the loopback, with the host
// "localhost" because that is the name the application registration carries and
// the loopback exception ignores the port, and with no path, so it matches the
// registered "http://localhost" exactly. The port is the launcher's: a free one
// for every attempt, never a fixed one.
func RedirectURI(port int) string {
	return fmt.Sprintf("http://localhost:%d", port)
}

// Errors the window explains. They are distinct on purpose: "the password is
// wrong", "this account owns no Minecraft" and "Microsoft has not approved this
// application for Minecraft Services" are three different things, and the last
// one is never the player's fault.
var (
	ErrNotConfigured = errors.New("this build has no Microsoft application client ID")
	ErrCancelled     = errors.New("the sign-in was cancelled")
	ErrStateMismatch = errors.New("the sign-in answer carried another state")
	ErrCodeRejected  = errors.New("the sign-in answer carried no code, or the code had already been used")
	ErrUnauthorized  = errors.New("Microsoft rejected the sign-in")
	ErrNoXboxAccount = errors.New("this Microsoft account has no Xbox profile")
	ErrNoEntitlement = errors.New("this Microsoft account does not own Minecraft Java Edition")
	ErrNoProfile     = errors.New("this Microsoft account has no Minecraft Java profile")
	ErrAppNotApproved = errors.New("Microsoft has not approved this application for Minecraft Services")
	ErrBadResponse   = errors.New("the server answered with something unexpected")
)

// Profile is who the account is, as Minecraft Services describes it.
type Profile struct {
	ID   string `json:"id"`
	Name string `json:"name"`
	// Skin is the texture of the account's active skin, when it has one.
	Skin string `json:"skin"`
}

// Tokens is one OAuth token pair.
type Tokens struct {
	AccessToken  string    `json:"accessToken"`
	RefreshToken string    `json:"refreshToken"`
	Expires      time.Time `json:"expires"`
}

// Session is one signed-in account: who it is, whether it owns the game, and
// the tokens the chain produced. RefreshToken is the one that survives a
// restart; the Minecraft token lives a day.
type Session struct {
	Profile   Profile `json:"profile"`
	Entitled  bool    `json:"entitled"`
	XUID      string  `json:"xuid"`
	Microsoft Tokens  `json:"microsoft"`

	MinecraftToken   string    `json:"minecraftToken"`
	MinecraftExpires time.Time `json:"minecraftExpires"`

	SignedIn  time.Time `json:"signedIn"`
	CheckedAt time.Time `json:"checkedAt"`
}

// Licensed reports whether the chain proved that the account owns Minecraft
// Java Edition.
func (s *Session) Licensed() bool {
	return s != nil && s.Entitled && s.Profile.Name != "" && strings.TrimSpace(s.Profile.ID) != ""
}

// MinecraftExpired reports whether the Minecraft token needs the chain again.
func (s *Session) MinecraftExpired(now time.Time) bool {
	if s == nil || strings.TrimSpace(s.MinecraftToken) == "" {
		return true
	}
	return !s.MinecraftExpires.IsZero() && now.After(s.MinecraftExpires.Add(-5*time.Minute))
}

// Refreshable reports whether the session can renew itself without the player:
// a refresh token is what makes a restart silent.
func (s *Session) Refreshable() bool {
	return s != nil && strings.TrimSpace(s.Microsoft.RefreshToken) != ""
}

// Config is what the launcher's build and tests hand in. Every endpoint is a
// field so a test can point it at an httptest server; a build sets only
// ClientID.
type Config struct {
	// ClientID is the Microsoft Entra application (client) ID. It is public,
	// never a secret, and comes from the build (-X …config.MicrosoftClientID).
	ClientID string
	// Client is the HTTP client; nil means a sane default with a timeout.
	Client *http.Client
	// OpenBrowser opens the system browser; nil means the platform's own.
	OpenBrowser func(url string) error
	// Timeout bounds the wait for the player to finish in the browser.
	Timeout time.Duration
	// Port pins the loopback port; 0 means a free one, which is the default.
	Port int
	// Scope is the OAuth scope; empty means DefaultScope.
	Scope string

	AuthorizeURL   string
	TokenURL       string
	XBLURL         string
	XSTSURL        string
	MinecraftURL   string
	EntitlementURL string
	ProfileURL     string
}

// withDefaults fills what the caller left out.
func (c Config) withDefaults() Config {
	if strings.TrimSpace(c.Scope) == "" {
		c.Scope = DefaultScope
	}
	if c.Timeout <= 0 {
		c.Timeout = 5 * time.Minute
	}
	if c.Client == nil {
		c.Client = &http.Client{Timeout: 30 * time.Second}
	}
	if c.OpenBrowser == nil {
		c.OpenBrowser = OpenBrowser
	}
	if c.AuthorizeURL == "" {
		c.AuthorizeURL = DefaultAuthorizeURL
	}
	if c.TokenURL == "" {
		c.TokenURL = DefaultTokenURL
	}
	if c.XBLURL == "" {
		c.XBLURL = DefaultXBLURL
	}
	if c.XSTSURL == "" {
		c.XSTSURL = DefaultXSTSURL
	}
	if c.MinecraftURL == "" {
		c.MinecraftURL = DefaultMinecraftURL
	}
	if c.EntitlementURL == "" {
		c.EntitlementURL = DefaultEntitlementURL
	}
	if c.ProfileURL == "" {
		c.ProfileURL = DefaultProfileURL
	}
	return c
}

// OpenBrowser opens the system's own browser at url. The launcher never shows a
// password form of its own: the sign-in happens on Microsoft's page.
func OpenBrowser(url string) error {
	var cmd *exec.Cmd
	switch runtime.GOOS {
	case "windows":
		// rundll32 is a GUI program, so no console window flashes; "explorer"
		// would open the URL in Explorer's own frame instead of the browser.
		cmd = exec.Command("rundll32", "url.dll,FileProtocolHandler", url)
	case "darwin":
		cmd = exec.Command("open", url)
	default:
		cmd = exec.Command("xdg-open", url)
	}
	return cmd.Start()
}

// newVerifier makes the PKCE code verifier: 32 random bytes, base64url.
func newVerifier() (string, error) {
	buf := make([]byte, 32)
	if _, err := rand.Read(buf); err != nil {
		return "", err
	}
	return base64.RawURLEncoding.EncodeToString(buf), nil
}

// challenge is the S256 code challenge of a verifier.
func challenge(verifier string) string {
	sum := sha256.Sum256([]byte(verifier))
	return base64.RawURLEncoding.EncodeToString(sum[:])
}

// newState makes the CSRF state: 16 random bytes, base64url.
func newState() (string, error) {
	buf := make([]byte, 16)
	if _, err := rand.Read(buf); err != nil {
		return "", err
	}
	return base64.RawURLEncoding.EncodeToString(buf), nil
}

// SignIn runs the whole chain: the browser, the loopback answer, the token
// exchange, and then the Minecraft chain. It is cancelled by its context, which
// closes the loopback listener.
func (c Config) SignIn(ctx context.Context) (*Session, error) {
	c = c.withDefaults()
	if strings.TrimSpace(c.ClientID) == "" {
		return nil, ErrNotConfigured
	}
	verifier, err := newVerifier()
	if err != nil {
		return nil, err
	}
	state, err := newState()
	if err != nil {
		return nil, err
	}

	server, redirect, err := newCallbackServer(c.Port)
	if err != nil {
		return nil, err
	}
	defer server.close()

	if err := c.OpenBrowser(c.authorizeURL(redirect, state, challenge(verifier))); err != nil {
		return nil, err
	}
	code, err := server.wait(ctx, state, c.Timeout)
	if err != nil {
		return nil, err
	}
	tokens, err := c.exchange(ctx, redirect, code, verifier)
	if err != nil {
		return nil, err
	}
	return c.chain(ctx, tokens)
}

// Refresh renews an expired session from its refresh token, without the
// browser and without the player.
func (c Config) Refresh(ctx context.Context, session *Session) (*Session, error) {
	c = c.withDefaults()
	if strings.TrimSpace(c.ClientID) == "" {
		return nil, ErrNotConfigured
	}
	if session == nil || !session.Refreshable() {
		return nil, ErrUnauthorized
	}
	tokens, err := c.refresh(ctx, session.Microsoft.RefreshToken)
	if err != nil {
		return nil, err
	}
	fresh, err := c.chain(ctx, tokens)
	if err != nil {
		return nil, err
	}
	fresh.SignedIn = session.SignedIn
	return fresh, nil
}
