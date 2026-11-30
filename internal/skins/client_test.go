package skins

// The file the mod reads, end to end: what it carries, what it refuses, and
// what a disconnect leaves behind (docs/CONTRACT-SKINS.md §2.2 and §7).

import (
	"encoding/json"
	"os"
	"strings"
	"testing"
)

// TestTheModReadsTheLinkedIdentity is §2.2, step 5: the game finds the Nebula
// UUID of its own player and the API's base, and no token of any kind.
func TestTheModReadsTheLinkedIdentity(t *testing.T) {
	dir := t.TempDir()
	const uuid = "7c9e6679-7425-40de-944b-e07fc1f90ae7"
	const base = "https://skins.example.test/api"

	if err := WriteClientSettings(dir, uuid, base+"/"); err != nil {
		t.Fatalf("WriteClientSettings: %v", err)
	}

	path := ClientSettingsPath(dir)
	if path != dir+string(os.PathSeparator)+".nebula"+string(os.PathSeparator)+"nebula.json" {
		t.Fatalf("the file is at %q", path)
	}
	body, err := os.ReadFile(path)
	if err != nil {
		t.Fatalf("read the file: %v", err)
	}
	var document ClientSettings
	if err := json.Unmarshal(body, &document); err != nil {
		t.Fatalf("the file is not JSON: %v (%s)", err, body)
	}
	if document.Schema != clientSettingsSchema {
		t.Fatalf("the file records schema %d", document.Schema)
	}
	if document.NebulaUUID != uuid {
		t.Fatalf("the file records %q", document.NebulaUUID)
	}
	if document.APIBase != base {
		t.Fatalf("the file records %q, want %q", document.APIBase, base)
	}
	for _, secret := range []string{"nb_at_", "nb_rt_", "token", "refresh", "access"} {
		if strings.Contains(strings.ToLower(string(body)), secret) {
			t.Fatalf("the file carries %q: %s", secret, body)
		}
	}
}

// TestTheFileRefusesWhatTheModWouldRefuse is the write's own contract: no game
// directory, no Nebula UUID, a UUID of the wrong shape, and an API base that is
// not https are errors rather than a file that turns the catalogue off.
func TestTheFileRefusesWhatTheModWouldRefuse(t *testing.T) {
	const uuid = "7c9e6679-7425-40de-944b-e07fc1f90ae7"
	const base = "https://skins.example.test/api"
	cases := map[string]struct {
		dir  string
		uuid string
		base string
	}{
		"no game directory": {"", uuid, base},
		"no Nebula UUID":    {t.TempDir(), "", base},
		"not a UUID":        {t.TempDir(), "not-a-uuid", base},
		"a short UUID":      {t.TempDir(), "7c9e6679-7425-40de-944b-e07fc1f90ae", base},
		"no API base":       {t.TempDir(), uuid, ""},
		"a plain http base": {t.TempDir(), uuid, "http://skins.example.test/api"},
	}
	for name, test := range cases {
		if err := WriteClientSettings(test.dir, test.uuid, test.base); err == nil {
			t.Fatalf("%s was accepted", name)
		}
		if test.dir != "" {
			if _, err := os.Stat(ClientSettingsPath(test.dir)); !os.IsNotExist(err) {
				t.Fatalf("%s wrote a file", name)
			}
		}
	}
}

// TestADisconnectLeavesNoIdentity is what a game directory holds afterwards:
// no file, and a second disconnect is not an error.
func TestADisconnectLeavesNoIdentity(t *testing.T) {
	dir := t.TempDir()
	if err := WriteClientSettings(dir, "7c9e6679-7425-40de-944b-e07fc1f90ae7",
		"https://skins.example.test/api"); err != nil {
		t.Fatalf("WriteClientSettings: %v", err)
	}
	if err := RemoveClientSettings(dir); err != nil {
		t.Fatalf("RemoveClientSettings: %v", err)
	}
	if _, err := os.Stat(ClientSettingsPath(dir)); !os.IsNotExist(err) {
		t.Fatal("the file is still there")
	}
	if err := RemoveClientSettings(dir); err != nil {
		t.Fatalf("a second RemoveClientSettings: %v", err)
	}
	if err := RemoveClientSettings(""); err != nil {
		t.Fatalf("RemoveClientSettings without a directory: %v", err)
	}
}
