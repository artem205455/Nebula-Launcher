// Package servers is the launcher's favourites list and the one network call
// that list needs: a Minecraft Server List Ping.
//
// Two rules hold everywhere in this package. An address is stored once, in the
// one spelling the launcher talks to, so the same server cannot be added twice
// under two names. And a server is never described by anything the launcher did
// not measure: a server that does not answer is reported unchecked, with the
// reason, and the window says so instead of showing a zero it invented.
package servers

import (
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"
)

const (
	// DefaultPort is the port a Minecraft server listens on when the address
	// names none.
	DefaultPort = 25565
	// Max is how many favourites the list holds.
	Max = 40
	// MaxNameLength is how long a favourite's own name may be.
	MaxNameLength = 48
)

// The refusals the list reports. The window quotes them as they are.
var (
	// ErrNoAddress is an empty address.
	ErrNoAddress = errors.New("servers: an address is required")
	// ErrAddress is an address that is neither a host nor host:port.
	ErrAddress = errors.New("servers: that is not a host, a host:port or an ip:port")
	// ErrDuplicate is a server already in the list.
	ErrDuplicate = errors.New("servers: that server is already in the list")
	// ErrNotFound is an id the list does not hold.
	ErrNotFound = errors.New("servers: that server is not in the list")
	// ErrFull is a list with no room left.
	ErrFull = errors.New("servers: the favourites list is full")
)

// Server is one favourite.
type Server struct {
	// ID is the normalised address: one server, one entry.
	ID      string    `json:"id"`
	Name    string    `json:"name"`
	Address string    `json:"address"`
	AddedAt time.Time `json:"addedAt"`
}

// Normalize reads an address the way the player wrote it and answers the one
// spelling the launcher stores: host:port, with the default port filled in.
func Normalize(address string) (string, error) {
	raw := strings.TrimSpace(address)
	if raw == "" {
		return "", ErrNoAddress
	}

	host, port := raw, DefaultPort
	if h, p, err := net.SplitHostPort(raw); err == nil {
		number, convErr := strconv.Atoi(p)
		if convErr != nil || number < 1 || number > 65535 {
			return "", ErrAddress
		}
		host, port = h, number
	} else if strings.Count(raw, ":") > 1 {
		// A bare IPv6 address has more than one colon and no port of its own.
		host = strings.Trim(raw, "[]")
	}

	clean := strings.TrimSpace(host)
	if clean == "" || len(clean) > 253 {
		return "", ErrAddress
	}
	for _, r := range clean {
		if r <= 0x20 || r == 0x7F || r == '/' || r == '\\' || r == '@' || r == '?' || r == '#' {
			return "", ErrAddress
		}
	}
	return net.JoinHostPort(clean, strconv.Itoa(port)), nil
}

// Label is the address as the page shows it: one without the port the game
// fills in itself, and one with it when the player chose another.
func Label(address string) string {
	normalized, err := Normalize(address)
	if err != nil {
		return strings.TrimSpace(address)
	}
	host, port, splitErr := net.SplitHostPort(normalized)
	if splitErr != nil {
		return normalized
	}
	if port == strconv.Itoa(DefaultPort) {
		return host
	}
	return normalized
}

// Store is the favourites list on disk.
//
// It is one small JSON document next to the account vault, written atomically:
// a crash leaves the previous list, never half of one.
type Store struct {
	mu      sync.Mutex
	path    string
	servers []Server
}

// document is the file's own shape, versioned so a later field can be added
// without guessing what an old file meant.
type document struct {
	Version int      `json:"version"`
	Servers []Server `json:"servers"`
}

// Open reads the list. A file that does not exist yet is an empty list; a file
// that cannot be read is an error the launcher logs and carries on from.
func Open(path string) (*Store, error) {
	store := &Store{path: path}
	raw, err := os.ReadFile(path)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return store, nil
		}
		return nil, err
	}
	var file document
	if err := json.Unmarshal(raw, &file); err != nil {
		return nil, fmt.Errorf("servers: the favourites file is not valid JSON: %w", err)
	}
	for _, entry := range file.Servers {
		address, normalizeErr := Normalize(entry.Address)
		if normalizeErr != nil {
			// One unreadable line is not the whole list: it is dropped and
			// the rest opens.
			continue
		}
		name := strings.TrimSpace(entry.Name)
		if name == "" {
			name = Label(address)
		}
		store.servers = append(store.servers, Server{
			ID:      address,
			Name:    clip(name, MaxNameLength),
			Address: address,
			AddedAt: entry.AddedAt,
		})
	}
	return store, nil
}

// List returns a copy of the list, in the order the player added it.
func (s *Store) List() []Server {
	if s == nil {
		return nil
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	out := make([]Server, len(s.servers))
	copy(out, s.servers)
	return out
}

// Add puts one server in the list.
func (s *Store) Add(name, address string) (Server, error) {
	if s == nil {
		return Server{}, ErrNotFound
	}
	normalized, err := Normalize(address)
	if err != nil {
		return Server{}, err
	}
	name = strings.TrimSpace(name)
	if name == "" {
		name = Label(normalized)
	}
	name = clip(name, MaxNameLength)

	s.mu.Lock()
	defer s.mu.Unlock()
	for _, entry := range s.servers {
		if strings.EqualFold(entry.Address, normalized) {
			return entry, ErrDuplicate
		}
	}
	if len(s.servers) >= Max {
		return Server{}, ErrFull
	}
	entry := Server{
		ID:      normalized,
		Name:    name,
		Address: normalized,
		AddedAt: time.Now().UTC().Truncate(time.Second),
	}
	s.servers = append(s.servers, entry)
	if err := s.save(); err != nil {
		// The list in memory must not claim an entry the disk refused.
		s.servers = s.servers[:len(s.servers)-1]
		return Server{}, err
	}
	return entry, nil
}

// Remove takes one server out of the list.
//
// A server that is already gone is not a failure: the second press of the same
// button, or a list the launcher reloaded while the page still showed it, must
// not answer with an error the player has to read. Only a list that cannot be
// written is one.
func (s *Store) Remove(id string) (Server, bool, error) {
	if s == nil {
		return Server{}, false, ErrNotFound
	}
	key := strings.TrimSpace(id)
	s.mu.Lock()
	defer s.mu.Unlock()
	for index, entry := range s.servers {
		if !strings.EqualFold(entry.ID, key) {
			continue
		}
		// The three-index slice is what keeps the write from touching the
		// array the previous list still points at, so a failed save can put
		// the entry back instead of leaving the memory and the disk apart.
		previous := s.servers
		s.servers = append(s.servers[:index:index], s.servers[index+1:]...)
		if err := s.save(); err != nil {
			s.servers = previous
			return Server{}, false, err
		}
		return entry, true, nil
	}
	return Server{}, false, nil
}

// save writes the list atomically. The caller holds the lock.
func (s *Store) save() error {
	if strings.TrimSpace(s.path) == "" {
		return nil
	}
	file := document{Version: 1, Servers: s.servers}
	if file.Servers == nil {
		file.Servers = []Server{}
	}
	encoded, err := json.MarshalIndent(file, "", "  ")
	if err != nil {
		return err
	}
	dir := filepath.Dir(s.path)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	temp, err := os.CreateTemp(dir, ".servers-*")
	if err != nil {
		return fmt.Errorf("servers: write %s: %w", filepath.Base(s.path), err)
	}
	name := temp.Name()
	if _, err := temp.Write(append(encoded, '\n')); err != nil {
		_ = temp.Close()
		_ = os.Remove(name)
		return fmt.Errorf("servers: write %s: %w", filepath.Base(s.path), err)
	}
	if err := temp.Close(); err != nil {
		_ = os.Remove(name)
		return fmt.Errorf("servers: write %s: %w", filepath.Base(s.path), err)
	}
	if err := os.Rename(name, s.path); err != nil {
		_ = os.Remove(name)
		return fmt.Errorf("servers: write %s: %w", filepath.Base(s.path), err)
	}
	return nil
}

// clip shortens a label to a number of runes, so a name of emoji is not cut in
// the middle of one.
func clip(value string, limit int) string {
	runes := []rune(strings.TrimSpace(value))
	if len(runes) <= limit {
		return string(runes)
	}
	return strings.TrimSpace(string(runes[:limit]))
}
