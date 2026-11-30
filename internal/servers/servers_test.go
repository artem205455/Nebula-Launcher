package servers

import (
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

// TestNormalize pins the one spelling a server is stored under: a host with the
// port the game fills in itself, unless the player chose another.
func TestNormalize(t *testing.T) {
	cases := []struct {
		in    string
		want  string
		valid bool
	}{
		{"play.example.com", "play.example.com:25565", true},
		{" play.example.com ", "play.example.com:25565", true},
		{"play.example.com:25566", "play.example.com:25566", true},
		{"127.0.0.1:25565", "127.0.0.1:25565", true},
		{"play.example.com:0", "", false},
		{"play.example.com:99999", "", false},
		{"play.example.com:http", "", false},
		{"has space.com", "", false},
		{"example.com/path", "", false},
		{"user@example.com", "", false},
		{"", "", false},
		{"   ", "", false},
	}
	for _, test := range cases {
		got, err := Normalize(test.in)
		if test.valid {
			if err != nil {
				t.Fatalf("Normalize(%q): %v", test.in, err)
			}
			if got != test.want {
				t.Fatalf("Normalize(%q) = %q, want %q", test.in, got, test.want)
			}
			continue
		}
		if err == nil {
			t.Fatalf("Normalize(%q) = %q, the address was accepted", test.in, got)
		}
	}
}

// TestLabelHidesTheDefaultPort proves the page shows what the player typed
// rather than the port every server already knows.
func TestLabelHidesTheDefaultPort(t *testing.T) {
	if got := Label("play.example.com"); got != "play.example.com" {
		t.Fatalf("Label = %q", got)
	}
	if got := Label("play.example.com:25566"); got != "play.example.com:25566" {
		t.Fatalf("Label = %q", got)
	}
}

// TestStoreKeepsOneEntryPerServer proves the list holds a server once, whatever
// spelling it was added under, and that it survives a reopen.
func TestStoreKeepsOneEntryPerServer(t *testing.T) {
	path := filepath.Join(t.TempDir(), "servers.json")
	store, err := Open(path)
	if err != nil {
		t.Fatalf("Open: %v", err)
	}
	if len(store.List()) != 0 {
		t.Fatalf("a new store has %d entries", len(store.List()))
	}

	first, err := store.Add("Survival", "play.example.com")
	if err != nil {
		t.Fatalf("Add: %v", err)
	}
	if first.ID != "play.example.com:25565" {
		t.Fatalf("the entry's id is %q", first.ID)
	}
	if first.Name != "Survival" {
		t.Fatalf("the entry's name is %q", first.Name)
	}

	if _, err := store.Add("Again", "play.example.com:25565"); !errors.Is(err, ErrDuplicate) {
		t.Fatalf("a duplicate answered %v, want ErrDuplicate", err)
	}
	if got := len(store.List()); got != 1 {
		t.Fatalf("the list holds %d entries after a duplicate", got)
	}

	if _, err := store.Add("", "mc.example.com"); err != nil {
		t.Fatalf("Add: %v", err)
	}
	list := store.List()
	if len(list) != 2 || list[1].Name != "mc.example.com" {
		t.Fatalf("a server without a name is not labelled by its address: %+v", list)
	}

	reopened, err := Open(path)
	if err != nil {
		t.Fatalf("Open: %v", err)
	}
	if got := len(reopened.List()); got != 2 {
		t.Fatalf("the file holds %d entries, the list had 2", got)
	}

	removed, ok, err := reopened.Remove(first.ID)
	if err != nil || !ok {
		t.Fatalf("Remove: ok=%t err=%v", ok, err)
	}
	if removed.Address != "play.example.com:25565" {
		t.Fatalf("Remove answered %+v", removed)
	}
	if _, ok, err := reopened.Remove(first.ID); ok || err != nil {
		t.Fatalf("a second Remove answered ok=%t err=%v", ok, err)
	}

	after, err := Open(path)
	if err != nil {
		t.Fatalf("Open: %v", err)
	}
	if got := len(after.List()); got != 1 {
		t.Fatalf("the removal did not reach the file: %d entries", got)
	}
}

// TestStoreRefusesWhatItCannotUse proves an address the launcher cannot store
// is refused before anything is written.
func TestStoreRefusesWhatItCannotUse(t *testing.T) {
	path := filepath.Join(t.TempDir(), "servers.json")
	store, err := Open(path)
	if err != nil {
		t.Fatalf("Open: %v", err)
	}
	if _, err := store.Add("Bad", "not an address"); !errors.Is(err, ErrAddress) {
		t.Fatalf("Add answered %v, want ErrAddress", err)
	}
	if _, err := os.Stat(path); err == nil {
		t.Fatal("a refused entry wrote the file")
	}
}

// TestOpenSkipsAnEntryItCannotRead proves one damaged line does not lose the
// rest of the list.
func TestOpenSkipsAnEntryItCannotRead(t *testing.T) {
	path := filepath.Join(t.TempDir(), "servers.json")
	file := `{"version":1,"servers":[
		{"id":"a","name":"Kept","address":"play.example.com","addedAt":"2026-01-01T00:00:00Z"},
		{"id":"b","name":"Dropped","address":"not an address"}
	]}`
	if err := os.WriteFile(path, []byte(file), 0o644); err != nil {
		t.Fatalf("write: %v", err)
	}
	store, err := Open(path)
	if err != nil {
		t.Fatalf("Open: %v", err)
	}
	list := store.List()
	if len(list) != 1 {
		t.Fatalf("the list holds %d entries, want the one that could be read", len(list))
	}
	if !strings.EqualFold(list[0].Name, "Kept") {
		t.Fatalf("the kept entry is %+v", list[0])
	}
}
