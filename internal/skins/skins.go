// Package skins is the launcher's client of the Nebula Skins API, and the
// vault its token pair lives in.
//
// The launcher's Microsoft sign-in stays exactly where it is: this package
// never sees a Microsoft token and never sends one anywhere. What it holds is
// the Nebula Skins service's own pair (nb_at_… and nb_rt_…), which the
// service issues through the link flow of docs/CONTRACT-SKINS.md §6.2–6.3:
// the launcher starts an attempt with the Minecraft identity its own chain
// proved, the player confirms it on the site, and the launcher polls for the
// pair once.
//
// The pair is protected by the operating system's own protector (DPAPI on
// Windows), in its own file, exactly like accounts.dat: no token reaches the
// window, no token is written in the clear, and no token is put in a URL or a
// log.
package skins

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"

	"github.com/nebula-client/launcher/internal/account"
	"github.com/nebula-client/launcher/internal/config"
)

// What the API accepts and what this package sends.
const (
	// MaxSkinBytes is the largest PNG the API accepts (§4).
	MaxSkinBytes = 64 << 10
	// MaxAnswerBytes caps one answer; a skin file is at most 64 KiB.
	MaxAnswerBytes = 1 << 20
	// RequestTimeout bounds one request to the API.
	RequestTimeout = 20 * time.Second
	// HistoryLimit is how many skins the history answers.
	HistoryLimit = 20
	// ModelClassic and ModelSlim are the two models the API accepts.
	ModelClassic = "classic"
	ModelSlim    = "slim"
)

// Errors the window explains. A refused answer and an unreachable service are
// different things, and neither carries a token in its message.
var (
	ErrNotConfigured = errors.New("this build has no Nebula Skins address")
	ErrNoSession     = errors.New("the launcher is not connected to Nebula Skins")
	ErrExpired       = errors.New("the Nebula Skins session expired: connect again")
	ErrRejected      = errors.New("the Nebula Skins API refused the request")
	ErrNetwork       = errors.New("the Nebula Skins API could not be reached")
	ErrBadAnswer     = errors.New("the Nebula Skins API answered with something unexpected")
)

// Skin is one skin of a player, as §6.4 describes it.
type Skin struct {
	URL       string `json:"url"`
	SHA256    string `json:"sha256"`
	Model     string `json:"model"`
	Width     int    `json:"width"`
	Height    int    `json:"height"`
	UpdatedAt string `json:"updatedAt"`
	Current   bool   `json:"current,omitempty"`
}

// Profile is a Nebula user, public data only.
type Profile struct {
	UUID        string `json:"uuid"`
	Name        string `json:"name"`
	AccountType string `json:"accountType"`
	Skin        *Skin  `json:"skin"`
}

// Tokens is the pair the API issues.
type Tokens struct {
	Access    string `json:"access"`
	Refresh   string `json:"refresh"`
	ExpiresIn int    `json:"expiresIn"`
}

// Link is one linking attempt the launcher starts (§6.2).
type Link struct {
	State     string `json:"state"`
	Code      string `json:"code"`
	URL       string `json:"url"`
	ExpiresIn int    `json:"expiresIn"`
}

// Poll is one answer of the launcher's poll (§6.3).
type Poll struct {
	Status string   `json:"status"`
	User   *Profile `json:"user"`
	Tokens *Tokens  `json:"tokens"`
}

// vault is what the protected file holds. It is encrypted as a whole, so a
// token is never a readable field of a JSON file on disk.
type vault struct {
	Schema    int       `json:"schema"`
	UUID      string    `json:"uuid"`
	Name      string    `json:"name"`
	Tokens    *Tokens   `json:"tokens"`
	ExpiresAt time.Time `json:"expiresAt"`
}

// Store is the launcher's Skins vault: one protected file, separate from the
// account vault, so forgetting the skins session never touches the Microsoft
// account and the other way round.
type Store struct {
	mu        sync.Mutex
	path      string
	protector account.Protector
	doc       vault
}

// OpenStore reads the vault, or starts an empty one when there is none.
func OpenStore(path string, protector account.Protector) (*Store, error) {
	store := &Store{path: path, protector: protector, doc: vault{Schema: 1}}
	data, err := os.ReadFile(path)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return store, nil
		}
		return store, err
	}
	plain, err := protector.Unprotect(data)
	if err != nil {
		// A vault this user cannot read is not a reason to refuse to start:
		// connecting again replaces it.
		return store, fmt.Errorf("skins: the vault cannot be decrypted: %w", err)
	}
	if err := json.Unmarshal(plain, &store.doc); err != nil {
		return store, fmt.Errorf("skins: the vault cannot be read: %w", err)
	}
	return store, nil
}

// Path is the vault's file.
func (s *Store) Path() string {
	if s == nil {
		return ""
	}
	return s.path
}

// Identity is the Nebula user the launcher is connected as, and a name for the
// window.
func (s *Store) Identity() (string, string, bool) {
	if s == nil {
		return "", "", false
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.doc.Tokens == nil || strings.TrimSpace(s.doc.UUID) == "" {
		return "", "", false
	}
	return s.doc.UUID, s.doc.Name, true
}

// Token is the access token with the time it expires.
func (s *Store) Token() (string, time.Time, bool) {
	if s == nil {
		return "", time.Time{}, false
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.doc.Tokens == nil || strings.TrimSpace(s.doc.Tokens.Access) == "" {
		return "", time.Time{}, false
	}
	return s.doc.Tokens.Access, s.doc.ExpiresAt, true
}

// RefreshToken is the refresh token, or an empty string.
func (s *Store) RefreshToken() string {
	if s == nil {
		return ""
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.doc.Tokens == nil {
		return ""
	}
	return s.doc.Tokens.Refresh
}

// Save keeps one pair and the identity it belongs to, then writes the vault.
func (s *Store) Save(uuid, name string, tokens Tokens, now time.Time) error {
	if s == nil {
		return errors.New("skins: no vault")
	}
	s.mu.Lock()
	s.doc.Schema = 1
	s.doc.UUID = strings.TrimSpace(uuid)
	s.doc.Name = strings.TrimSpace(name)
	s.doc.Tokens = &tokens
	s.doc.ExpiresAt = now.Add(time.Duration(tokens.ExpiresIn) * time.Second)
	s.mu.Unlock()
	return s.save()
}

// Clear forgets the pair and removes the file, so no encrypted copy of a token
// is left behind.
func (s *Store) Clear() error {
	if s == nil {
		return nil
	}
	s.mu.Lock()
	s.doc = vault{Schema: 1}
	s.mu.Unlock()
	if err := os.Remove(s.path); err != nil && !errors.Is(err, os.ErrNotExist) {
		return err
	}
	return nil
}

// save encrypts the whole document and writes it atomically.
func (s *Store) save() error {
	s.mu.Lock()
	plain, err := json.MarshalIndent(s.doc, "", "  ")
	s.mu.Unlock()
	if err != nil {
		return err
	}
	protected, err := s.protector.Protect(plain)
	if err != nil {
		return err
	}
	if err := os.MkdirAll(filepath.Dir(s.path), 0o755); err != nil {
		return err
	}
	tmp := s.path + ".tmp"
	if err := os.WriteFile(tmp, protected, 0o600); err != nil {
		return err
	}
	if err := os.Rename(tmp, s.path); err != nil {
		_ = os.Remove(tmp)
		return err
	}
	return nil
}

// Config is what a Service needs.
type Config struct {
	// BaseURL is the API's address; an empty value takes config.SkinsBaseURL.
	BaseURL string
	// Store is the vault. Without one, every call that needs a token is a
	// refusal.
	Store *Store
	// Client is the HTTP client; a nil value takes RequestTimeout.
	Client *http.Client
	// Now is the clock, which a test replaces.
	Now func() time.Time
}

// Service is the launcher's whole use of the Skins API.
type Service struct {
	base   string
	store  *Store
	client *http.Client
	now    func() time.Time
}

// BaseURL is the API's address, which is what the mod is told to read
// (docs/CONTRACT-SKINS.md §2.2, step 5).
func (s *Service) BaseURL() string {
	if s == nil {
		return ""
	}
	return s.base
}

// New builds the service.
func New(cfg Config) *Service {
	base := strings.TrimRight(strings.TrimSpace(cfg.BaseURL), "/")
	if base == "" {
		base = strings.TrimRight(strings.TrimSpace(config.SkinsBaseURL), "/")
	}
	client := cfg.Client
	if client == nil {
		client = &http.Client{Timeout: RequestTimeout}
	}
	now := cfg.Now
	if now == nil {
		now = time.Now
	}
	return &Service{base: base, store: cfg.Store, client: client, now: now}
}

// Available reports whether this build has an address the service accepts at
// all: no window offers a connection to nothing.
func (s *Service) Available() bool {
	return s != nil && s.base != "" && allowedBase(s.base)
}

// Store is the vault, for the window's own path label.
func (s *Service) Vault() *Store {
	if s == nil {
		return nil
	}
	return s.store
}

// Identity is who the launcher is connected to Nebula Skins as.
func (s *Service) Identity() (string, string, bool) {
	if s == nil {
		return "", "", false
	}
	return s.store.Identity()
}

// StartLink begins one linking attempt with the Minecraft identity the
// launcher's own chain proved. It returns the code the player types on the
// site and the address the browser opens; nothing is sent but that identity.
func (s *Service) StartLink(ctx context.Context, minecraftUUID, name, callback string) (Link, error) {
	if !s.Available() {
		return Link{}, ErrNotConfigured
	}
	status, payload, err := s.do(ctx, http.MethodPost, "/v1/link/start", map[string]string{
		"minecraftUuid": strings.TrimSpace(minecraftUUID),
		"name":          strings.TrimSpace(name),
		"return":        strings.TrimSpace(callback),
	}, "")
	if err != nil {
		return Link{}, err
	}
	if status != http.StatusCreated {
		return Link{}, s.problem(status, payload)
	}
	var link Link
	if err := json.Unmarshal(payload, &link); err != nil {
		return Link{}, ErrBadAnswer
	}
	if strings.TrimSpace(link.State) == "" || strings.TrimSpace(link.Code) == "" {
		return Link{}, ErrBadAnswer
	}
	return link, nil
}

// PollLink asks where an attempt stands, and keeps the pair when the site has
// confirmed it. The pair is answered once; a second poll answers "expired".
func (s *Service) PollLink(ctx context.Context, state string) (Poll, error) {
	if !s.Available() {
		return Poll{}, ErrNotConfigured
	}
	status, payload, err := s.do(ctx, http.MethodGet, "/v1/link/"+url.PathEscape(strings.TrimSpace(state)), nil, "")
	if err != nil {
		return Poll{}, err
	}
	if status == http.StatusGone {
		return Poll{Status: "expired"}, nil
	}
	if status != http.StatusOK {
		return Poll{}, s.problem(status, payload)
	}
	var poll Poll
	if err := json.Unmarshal(payload, &poll); err != nil {
		return Poll{}, ErrBadAnswer
	}
	if poll.Status == "confirmed" && poll.User != nil && poll.Tokens != nil {
		if err := s.store.Save(poll.User.UUID, poll.User.Name, *poll.Tokens, s.now()); err != nil {
			return Poll{}, err
		}
	}
	return poll, nil
}

// Me is the caller's own profile on the Skins service.
//
// §6.5 answers `{"user":…,"tokens":{"expiresAt":…}}`, so the profile is the
// `user` object and not the whole body: a client that read the body as a
// profile would show a player with no name and no skin. An answer without a
// user is not a profile, and it is refused rather than rendered blank.
func (s *Service) Me(ctx context.Context) (Profile, error) {
	var answer struct {
		User   Profile `json:"user"`
		Tokens struct {
			ExpiresAt string `json:"expiresAt"`
		} `json:"tokens"`
	}
	err := s.withAccess(ctx, func(access string) error {
		status, payload, err := s.do(ctx, http.MethodGet, "/v1/me", nil, access)
		if err != nil {
			return err
		}
		if status != http.StatusOK {
			return s.problem(status, payload)
		}
		if err := json.Unmarshal(payload, &answer); err != nil {
			return ErrBadAnswer
		}
		return nil
	})
	if err != nil {
		return Profile{}, err
	}
	if strings.TrimSpace(answer.User.UUID) == "" || strings.TrimSpace(answer.User.Name) == "" {
		return Profile{}, fmt.Errorf("%w: the answer carries no user", ErrBadAnswer)
	}
	return answer.User, nil
}

// Upload sets one skin: the model is classic or slim, and the bytes are the
// PNG itself, at most 64 KiB.
func (s *Service) Upload(ctx context.Context, model string, png []byte) (Skin, bool, error) {
	model = strings.ToLower(strings.TrimSpace(model))
	if model != ModelClassic && model != ModelSlim {
		return Skin{}, false, fmt.Errorf("%w: the model is classic or slim", ErrRejected)
	}
	if len(png) == 0 {
		return Skin{}, false, fmt.Errorf("%w: the file is empty", ErrRejected)
	}
	if len(png) > MaxSkinBytes {
		return Skin{}, false, fmt.Errorf("%w: the PNG must be at most 64 KiB", ErrRejected)
	}
	var answer struct {
		Skin    Skin `json:"skin"`
		Changed bool `json:"changed"`
	}
	err := s.withAccess(ctx, func(access string) error {
		status, payload, err := s.do(ctx, http.MethodPost,
			"/v1/me/skin?model="+url.QueryEscape(model), png, access)
		if err != nil {
			return err
		}
		if status != http.StatusOK {
			return s.problem(status, payload)
		}
		if err := json.Unmarshal(payload, &answer); err != nil {
			return ErrBadAnswer
		}
		return nil
	})
	return answer.Skin, answer.Changed, err
}

// Delete clears the current skin on the server; every file stays.
func (s *Service) Delete(ctx context.Context) error {
	return s.withAccess(ctx, func(access string) error {
		status, payload, err := s.do(ctx, http.MethodDelete, "/v1/me/skin", nil, access)
		if err != nil {
			return err
		}
		if status != http.StatusNoContent && status != http.StatusOK {
			return s.problem(status, payload)
		}
		return nil
	})
}

// History is the last skins the player showed, newest first.
func (s *Service) History(ctx context.Context) ([]Skin, error) {
	var answer struct {
		Skins []Skin `json:"skins"`
	}
	err := s.withAccess(ctx, func(access string) error {
		status, payload, err := s.do(ctx, http.MethodGet, "/v1/me/skins", nil, access)
		if err != nil {
			return err
		}
		if status != http.StatusOK {
			return s.problem(status, payload)
		}
		if err := json.Unmarshal(payload, &answer); err != nil {
			return ErrBadAnswer
		}
		return nil
	})
	if err != nil {
		return nil, err
	}
	if len(answer.Skins) > HistoryLimit {
		answer.Skins = answer.Skins[:HistoryLimit]
	}
	return answer.Skins, nil
}

// Public is another player's profile, by Nebula UUID. It is public data: no
// token is needed and none is sent.
func (s *Service) Public(ctx context.Context, uuid string) (Profile, error) {
	if !s.Available() {
		return Profile{}, ErrNotConfigured
	}
	uuid = strings.TrimSpace(strings.ToLower(uuid))
	if uuid == "" {
		return Profile{}, fmt.Errorf("%w: no UUID", ErrRejected)
	}
	status, payload, err := s.do(ctx, http.MethodGet, "/v1/users/"+url.PathEscape(uuid), nil, "")
	if err != nil {
		return Profile{}, err
	}
	if status != http.StatusOK {
		return Profile{}, s.problem(status, payload)
	}
	var profile Profile
	if err := json.Unmarshal(payload, &profile); err != nil {
		return Profile{}, ErrBadAnswer
	}
	return profile, nil
}

// SkinPNG downloads one skin's file from the address the API answered with,
// and only when the bytes are the image that answer named.
//
// The address is data, not a permission: it must be on this service's own
// origin — the address the launcher was built with — so an answer cannot send
// the launcher to a machine of somebody else's. A redirect is refused for the
// same reason: the file's address is the one the service answered with, and a
// second one could point anywhere, so TLS is not the only thing trusted. The
// body must be a PNG of at most MaxSkinBytes, and its own SHA-256 must be the
// digest the answer named: a file that is not is refused before the window
// sees it, which is what a host, a proxy or a cache in between cannot
// substitute. The window cannot load the file itself: it is handed the bytes,
// never a URL to fetch, so the page keeps working offline and no token is in
// a URL.
func (s *Service) SkinPNG(ctx context.Context, raw, sha256 string) ([]byte, error) {
	raw = strings.TrimSpace(raw)
	expected := strings.ToLower(strings.TrimSpace(sha256))
	if !validDigest(expected) {
		return nil, fmt.Errorf("%w: a skin file is read only with the digest the answer named", ErrRejected)
	}
	if !s.onThisService(raw) {
		return nil, fmt.Errorf("%w: the skin is not an address this service answers on", ErrRejected)
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, raw, nil)
	if err != nil {
		return nil, fmt.Errorf("%w: %v", ErrNetwork, err)
	}
	// A redirect is never followed: the file's address is the one the service
	// answered with, and the client keeps its own transport.
	client := *s.client
	client.CheckRedirect = func(*http.Request, []*http.Request) error {
		return http.ErrUseLastResponse
	}
	resp, err := client.Do(req)
	if err != nil {
		return nil, fmt.Errorf("%w: %v", ErrNetwork, err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("%w: the skin file answered %d", ErrRejected, resp.StatusCode)
	}
	payload, err := io.ReadAll(io.LimitReader(resp.Body, int64(MaxSkinBytes)+1))
	if err != nil {
		return nil, fmt.Errorf("%w: %v", ErrNetwork, err)
	}
	if len(payload) > MaxSkinBytes {
		return nil, fmt.Errorf("%w: the skin file is larger than %d bytes", ErrRejected, MaxSkinBytes)
	}
	if !isPNGFile(payload) {
		return nil, fmt.Errorf("%w: the skin file is not a PNG", ErrRejected)
	}
	if !matchesDigest(payload, expected) {
		return nil, fmt.Errorf("%w: the skin file is not the image the answer named", ErrRejected)
	}
	return payload, nil
}

// validDigest is the digest an answer names: 64 lowercase hex characters.
func validDigest(value string) bool {
	if len(value) != 64 {
		return false
	}
	for index := 0; index < len(value); index++ {
		character := value[index]
		hex := (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f')
		if !hex {
			return false
		}
	}
	return true
}

// matchesDigest is the file's own SHA-256, compared with the answer's.
func matchesDigest(payload []byte, expected string) bool {
	sum := sha256.Sum256(payload)
	return hex.EncodeToString(sum[:]) == expected
}

// onThisService reports whether the address is on the API this launcher was
// built for: a file's address comes from an answer, and an answer is not a
// permission to fetch from anywhere. The transport's own rule still holds:
// https, or http only on this machine, which is what a local run answers.
func (s *Service) onThisService(raw string) bool {
	if s == nil || raw == "" {
		return false
	}
	base, err := url.Parse(s.base)
	if err != nil || base.Host == "" {
		return false
	}
	target, err := url.Parse(raw)
	if err != nil || target.Host == "" {
		return false
	}
	if !allowedBase(raw) {
		return false
	}
	if !strings.EqualFold(target.Host, base.Host) {
		return false
	}
	// The address must also be under the base's own path. The API's base is the
	// gateway plus /api/skins, so a substituted answer cannot walk this launcher
	// to another path on the same host; a base with no path is a run against
	// the service itself, which serves its routes at its root.
	prefix := strings.TrimRight(base.Path, "/")
	path := target.Path
	if path == "" {
		return false
	}
	if prefix != "" && path != prefix && !strings.HasPrefix(path, prefix+"/") {
		return false
	}
	remainder := strings.TrimPrefix(path, prefix)
	for _, segment := range strings.Split(remainder, "/") {
		// url.Parse has already decoded %2e and %2f into "." and "/", so a
		// segment compared here is the one the server routes on. A backslash is
		// refused for the same reason: a server may read it as a separator.
		if segment == "." || segment == ".." || strings.Contains(segment, `\`) {
			return false
		}
	}
	return true
}

// isPNGFile is the signature every PNG begins with.
func isPNGFile(payload []byte) bool {
	signature := []byte{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}
	if len(payload) < len(signature) {
		return false
	}
	for index, value := range signature {
		if payload[index] != value {
			return false
		}
	}
	return true
}

// SignOut ends the pair's family on the service and forgets its file.
//
// The revocation is best effort: the vault is cleared whether or not the
// service answers, because the player asked the launcher to forget the pair,
// and a pair left in the vault is one the next start would send. A service
// that answers at all revokes the family, so the pair cannot be used anywhere
// after this call.
func (s *Service) SignOut() error {
	if s == nil {
		return nil
	}
	if s.store != nil && s.Available() {
		if access, _, ok := s.store.Token(); ok {
			s.revoke(access)
		}
	}
	return s.store.Clear()
}

// revoke tells the service to end one pair's family (§6.5, §7). A refusal is
// not an error here: an expired token has nothing left to revoke, and the
// vault is cleared either way.
func (s *Service) revoke(access string) {
	ctx, cancel := context.WithTimeout(context.Background(), RequestTimeout)
	defer cancel()
	_, _, _ = s.do(ctx, http.MethodPost, "/v1/logout", nil, access)
}

// withAccess runs one call with a usable access token: a token near its end is
// renewed first, and a call the service refused for an expired token is run
// once more after a renewal. A renewal is the API's own rotation; the new pair
// is saved.
func (s *Service) withAccess(ctx context.Context, run func(access string) error) error {
	if s == nil || s.store == nil {
		return ErrNoSession
	}
	access, expires, ok := s.store.Token()
	if !ok {
		return ErrNoSession
	}
	if !expires.IsZero() && s.now().After(expires.Add(-2*time.Minute)) {
		if err := s.refresh(ctx); err != nil {
			return err
		}
		if access, _, ok = s.store.Token(); !ok {
			return ErrNoSession
		}
	}
	err := run(access)
	if err == nil || !errors.Is(err, ErrExpired) {
		return err
	}
	if refreshErr := s.refresh(ctx); refreshErr != nil {
		return refreshErr
	}
	if access, _, ok = s.store.Token(); !ok {
		return ErrNoSession
	}
	return run(access)
}

// refresh rotates the pair and keeps the answer.
func (s *Service) refresh(ctx context.Context) error {
	if s == nil || s.store == nil {
		return ErrNoSession
	}
	refresh := s.store.RefreshToken()
	if strings.TrimSpace(refresh) == "" {
		return ErrExpired
	}
	status, payload, err := s.do(ctx, http.MethodPost, "/v1/tokens/refresh",
		map[string]string{"refresh": refresh}, "")
	if err != nil {
		return err
	}
	if status != http.StatusOK {
		return ErrExpired
	}
	var tokens Tokens
	if err := json.Unmarshal(payload, &tokens); err != nil {
		return ErrBadAnswer
	}
	if strings.TrimSpace(tokens.Access) == "" || strings.TrimSpace(tokens.Refresh) == "" {
		return ErrBadAnswer
	}
	uuid, name, _ := s.store.Identity()
	return s.store.Save(uuid, name, tokens, s.now())
}

// do sends one request and returns its status and its body. A token travels in
// the Authorization header only: never in the URL, never in a query.
func (s *Service) do(ctx context.Context, method, path string, body any, access string) (int, []byte, error) {
	if !s.Available() {
		return 0, nil, ErrNotConfigured
	}
	var reader io.Reader
	mediaType := "application/json"
	switch value := body.(type) {
	case nil:
	case []byte:
		reader = bytes.NewReader(value)
		mediaType = "image/png"
	default:
		encoded, err := json.Marshal(value)
		if err != nil {
			return 0, nil, err
		}
		reader = bytes.NewReader(encoded)
	}
	req, err := http.NewRequestWithContext(ctx, method, s.base+path, reader)
	if err != nil {
		return 0, nil, fmt.Errorf("%w: %v", ErrNetwork, err)
	}
	if body != nil {
		req.Header.Set("Content-Type", mediaType)
	}
	req.Header.Set("Accept", "application/json")
	if strings.TrimSpace(access) != "" {
		req.Header.Set("Authorization", "Bearer "+access)
	}
	resp, err := s.client.Do(req)
	if err != nil {
		return 0, nil, fmt.Errorf("%w: %v", ErrNetwork, err)
	}
	defer resp.Body.Close()
	payload, readErr := io.ReadAll(io.LimitReader(resp.Body, MaxAnswerBytes))
	if readErr != nil {
		return resp.StatusCode, nil, fmt.Errorf("%w: %v", ErrNetwork, readErr)
	}
	return resp.StatusCode, payload, nil
}

// problem maps one refusal onto the error the window explains. The service's
// own message is kept: it says which rule was broken, and it never carries a
// token, a code or a state.
func (s *Service) problem(status int, payload []byte) error {
	var body struct {
		Error   string `json:"error"`
		Message string `json:"message"`
	}
	_ = json.Unmarshal(payload, &body)
	message := strings.TrimSpace(body.Message)
	if message == "" {
		message = fmt.Sprintf("HTTP %d", status)
	}
	if status == http.StatusUnauthorized {
		return fmt.Errorf("%w: %s", ErrExpired, message)
	}
	return fmt.Errorf("%w: %s", ErrRejected, message)
}

// allowedBase is https, or http only for the loopback, which is what a test
// and a local run use: the pair is never sent over plain http to a host.
func allowedBase(raw string) bool {
	parsed, err := url.Parse(raw)
	if err != nil || parsed.Host == "" {
		return false
	}
	if strings.EqualFold(parsed.Scheme, "https") {
		return true
	}
	if !strings.EqualFold(parsed.Scheme, "http") {
		return false
	}
	host := strings.TrimSpace(parsed.Hostname())
	if strings.EqualFold(host, "localhost") {
		return true
	}
	address := net.ParseIP(host)
	return address != nil && address.IsLoopback()
}
