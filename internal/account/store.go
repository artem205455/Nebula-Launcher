package account

import (
	"bytes"
	"context"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

// ErrNoVault is returned on a platform where the launcher cannot protect a
// vault. It never falls back to a plain file: a token written in the clear is a
// token every program on the machine can read.
var ErrNoVault = errors.New("this platform has no protected storage for account tokens")

// Protector encrypts the vault's bytes with the operating system's own
// protection. On Windows that is DPAPI, scoped to the current user: only the
// same Windows account on the same machine can undo it.
type Protector struct {
	Protect   func([]byte) ([]byte, error)
	Unprotect func([]byte) ([]byte, error)
}

// Entry is one account the launcher remembers, without any token.
type Entry struct {
	UUID     string    `json:"uuid"`
	Name     string    `json:"name"`
	Skin     string    `json:"skin"`
	Entitled bool      `json:"entitled"`
	SignedIn time.Time `json:"signedIn"`
}

// document is what the vault holds. It is encrypted as a whole, so the refresh
// token is never a readable field of a JSON file on disk.
type document struct {
	Schema   int        `json:"schema"`
	Active   string     `json:"active"`
	Sessions []*Session `json:"sessions"`
}

// Store is the launcher's account vault: one protected file, a list of accounts
// and the active one.
type Store struct {
	mu        sync.Mutex
	path      string
	protector Protector
	doc       document
}

// ErrVaultUnreadable is reported when the vault cannot be decrypted: the
// accounts are lost, and a new sign-in replaces the file.
var ErrVaultUnreadable = errors.New("the account vault cannot be decrypted")

// Open reads the vault, or starts an empty one when there is none yet.
func Open(path string, protector Protector) (*Store, error) {
	store := &Store{path: path, protector: protector, doc: document{Schema: 1}}
	data, err := os.ReadFile(path)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return store, nil
		}
		return store, err
	}
	plain, err := protector.Unprotect(data)
	if err != nil {
		return store, fmt.Errorf("%w: %v", ErrVaultUnreadable, err)
	}
	if err := json.Unmarshal(plain, &store.doc); err != nil {
		return store, fmt.Errorf("%w: %v", ErrVaultUnreadable, err)
	}
	store.prune()
	return store, nil
}

// Path is the vault's file.
func (s *Store) Path() string {
	if s == nil {
		return ""
	}
	return s.path
}

// Entries lists the accounts the launcher remembers.
func (s *Store) Entries() []Entry {
	if s == nil {
		return nil
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	entries := make([]Entry, 0, len(s.doc.Sessions))
	for _, session := range s.doc.Sessions {
		entries = append(entries, Entry{
			UUID:     session.Profile.ID,
			Name:     session.Profile.Name,
			Skin:     session.Profile.Skin,
			Entitled: session.Entitled,
			SignedIn: session.SignedIn,
		})
	}
	return entries
}

// Active is the account the launcher launches with, or nil.
func (s *Store) Active() *Session {
	if s == nil {
		return nil
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, session := range s.doc.Sessions {
		if strings.EqualFold(session.Profile.ID, s.doc.Active) {
			return session
		}
	}
	return nil
}

// Session finds one account by UUID.
func (s *Store) Session(uuid string) *Session {
	if s == nil {
		return nil
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, session := range s.doc.Sessions {
		if strings.EqualFold(session.Profile.ID, uuid) {
			return session
		}
	}
	return nil
}

// Put adds or replaces one account and makes it active, then writes the vault.
func (s *Store) Put(session *Session) error {
	if s == nil || session == nil || !session.Licensed() {
		return errors.New("only a licensed account can be stored")
	}
	s.mu.Lock()
	replaced := false
	for i, existing := range s.doc.Sessions {
		if strings.EqualFold(existing.Profile.ID, session.Profile.ID) {
			s.doc.Sessions[i] = session
			replaced = true
			break
		}
	}
	if !replaced {
		s.doc.Sessions = append(s.doc.Sessions, session)
	}
	s.doc.Active = session.Profile.ID
	s.mu.Unlock()
	return s.save()
}

// SetActive switches the account the launcher launches with.
func (s *Store) SetActive(uuid string) error {
	if s == nil {
		return errors.New("no account vault")
	}
	s.mu.Lock()
	found := false
	for _, session := range s.doc.Sessions {
		if strings.EqualFold(session.Profile.ID, uuid) {
			found = true
			break
		}
	}
	if !found {
		s.mu.Unlock()
		return errors.New("that account is not stored")
	}
	s.doc.Active = uuid
	s.mu.Unlock()
	return s.save()
}

// Remove forgets one account and its tokens.
func (s *Store) Remove(uuid string) error {
	if s == nil {
		return nil
	}
	s.mu.Lock()
	kept := make([]*Session, 0, len(s.doc.Sessions))
	for _, session := range s.doc.Sessions {
		if !strings.EqualFold(session.Profile.ID, uuid) {
			kept = append(kept, session)
		}
	}
	if len(kept) == len(s.doc.Sessions) {
		s.mu.Unlock()
		return nil
	}
	s.doc.Sessions = kept
	if strings.EqualFold(s.doc.Active, uuid) {
		s.doc.Active = ""
		if len(kept) > 0 {
			s.doc.Active = kept[0].Profile.ID
		}
	}
	empty := len(kept) == 0
	s.mu.Unlock()
	if empty {
		// The last account is gone: the file is removed, not rewritten, so
		// no encrypted copy of a token is left behind.
		if err := os.Remove(s.path); err != nil && !errors.Is(err, os.ErrNotExist) {
			return err
		}
		return nil
	}
	return s.save()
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

// prune drops entries that could never be launched.
func (s *Store) prune() {
	kept := make([]*Session, 0, len(s.doc.Sessions))
	for _, session := range s.doc.Sessions {
		if session != nil && session.Licensed() {
			kept = append(kept, session)
		}
	}
	s.doc.Sessions = kept
	if s.doc.Active != "" {
		found := false
		for _, session := range kept {
			if strings.EqualFold(session.Profile.ID, s.doc.Active) {
				found = true
				break
			}
		}
		if !found {
			s.doc.Active = ""
		}
	}
	if s.doc.Active == "" && len(kept) > 0 {
		s.doc.Active = kept[0].Profile.ID
	}
}

// Avatar fetches the account's skin once and returns its head as a data URL, so
// the window shows the player's own face and loads nothing from the network.
// A skin that cannot be read is not an error: the window shows initials.
func (c Config) Avatar(ctx context.Context, session *Session) string {
	if session == nil || strings.TrimSpace(session.Profile.Skin) == "" {
		return ""
	}
	c = c.withDefaults()
	status, payload, err := c.getBinary(ctx, session.Profile.Skin)
	if err != nil || status != 200 {
		return ""
	}
	image, err := png.Decode(bytes.NewReader(payload))
	if err != nil {
		return ""
	}
	return headDataURL(image)
}

// headDataURL crops the 8×8 face out of a skin; the window scales it up with
// image-rendering: pixelated, so the face stays crisp.
func headDataURL(skin image.Image) string {
	bounds := skin.Bounds()
	if bounds.Dx() < 16 || bounds.Dy() < 16 {
		return ""
	}
	head := image.NewNRGBA(image.Rect(0, 0, 8, 8))
	for y := 0; y < 8; y++ {
		for x := 0; x < 8; x++ {
			head.SetNRGBA(x, y, color.NRGBAModel.Convert(skin.At(bounds.Min.X+8+x, bounds.Min.Y+8+y)).(color.NRGBA))
		}
	}
	var out bytes.Buffer
	if err := png.Encode(&out, head); err != nil {
		return ""
	}
	return "data:image/png;base64," + base64.StdEncoding.EncodeToString(out.Bytes())
}

func (c Config) getBinary(ctx context.Context, endpoint string) (int, []byte, error) {
	if !strings.HasPrefix(endpoint, "https://") {
		return 0, nil, errors.New("the skin must be https")
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, endpoint, nil)
	if err != nil {
		return 0, nil, err
	}
	resp, err := c.Client.Do(req)
	if err != nil {
		return 0, nil, err
	}
	defer resp.Body.Close()
	payload, err := io.ReadAll(io.LimitReader(resp.Body, 1<<20))
	return resp.StatusCode, payload, err
}
