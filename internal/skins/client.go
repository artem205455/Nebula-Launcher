package skins

// The file the mod reads: <gamedir>/.nebula/nebula.json.
//
// It is the last step of the linking flow of docs/CONTRACT-SKINS.md §2.2: the
// launcher proved the Minecraft UUID on the site, the site bound it to a Nebula
// UUID, and this file tells the game which Nebula user its own player is and
// where the API answers. It carries no token, because the mod reads public data
// only (§7): a skin and a cape are public, as a profile is.
//
// The file is written after every successful read of the profile, and a
// disconnect removes it, so a game directory never names an identity the
// launcher no longer holds. A write goes to a temporary file that is then
// renamed over the target: a power cut leaves either the old file or the new
// one, never half of either.

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
)

const (
	// ClientSettingsDir is the folder inside the game directory.
	ClientSettingsDir = ".nebula"
	// ClientSettingsFile is the file's name.
	ClientSettingsFile = "nebula.json"
	// clientSettingsSchema is the document this launcher writes.
	clientSettingsSchema = 1
)

// ClientSettings is what the mod reads: its own identity, and where the API is.
type ClientSettings struct {
	Schema     int    `json:"schema"`
	NebulaUUID string `json:"nebulaUuid"`
	APIBase    string `json:"apiBase"`
}

// ClientSettingsPath is <gameDir>/.nebula/nebula.json.
func ClientSettingsPath(gameDir string) string {
	return filepath.Join(gameDir, ClientSettingsDir, ClientSettingsFile)
}

// WriteClientSettings writes the file the mod reads.
//
// A game directory, a Nebula UUID and an https API base are all required: an
// empty value is an error rather than a file the mod would refuse, because a
// file naming no identity would turn the catalogue off without saying why. The
// base is https because a skin is public but a plain-http read is not one this
// product publishes (§9.8).
func WriteClientSettings(gameDir, nebulaUUID, apiBase string) error {
	dir := strings.TrimSpace(gameDir)
	uuid := strings.ToLower(strings.TrimSpace(nebulaUUID))
	base := strings.TrimRight(strings.TrimSpace(apiBase), "/")
	if dir == "" {
		return errors.New("skins: no game directory for the client's settings")
	}
	if !validNebulaUUID(uuid) {
		return fmt.Errorf("skins: %q is not a Nebula UUID", nebulaUUID)
	}
	if !strings.HasPrefix(base, "https://") || len(base) <= len("https://") {
		return fmt.Errorf("skins: %q is not the https API base the mod reads", apiBase)
	}

	document := ClientSettings{Schema: clientSettingsSchema, NebulaUUID: uuid, APIBase: base}
	body, err := json.MarshalIndent(document, "", "  ")
	if err != nil {
		return err
	}
	target := ClientSettingsPath(dir)
	// The folder and the file belong to this user: the mod reads the file as
	// this user, and nobody else has a reason to. Neither carries a token —
	// this file never has — but the game directory can be shared.
	if err := os.MkdirAll(filepath.Dir(target), 0o700); err != nil {
		return err
	}
	temporary := target + ".tmp"
	if err := os.WriteFile(temporary, append(body, '\n'), 0o600); err != nil {
		return err
	}
	if err := os.Rename(temporary, target); err != nil {
		_ = os.Remove(temporary)
		return err
	}
	return nil
}

// RemoveClientSettings removes the file, and a file that is not there is not an
// error: a game directory that never held one is already what a disconnect
// leaves.
func RemoveClientSettings(gameDir string) error {
	dir := strings.TrimSpace(gameDir)
	if dir == "" {
		return nil
	}
	err := os.Remove(ClientSettingsPath(dir))
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return err
	}
	return nil
}

// validNebulaUUID is the shape of a Nebula UUID: 36 characters, dashes at the
// five places a UUID has them, and hex everywhere else.
func validNebulaUUID(value string) bool {
	if len(value) != 36 {
		return false
	}
	for index := 0; index < len(value); index++ {
		character := value[index]
		switch index {
		case 8, 13, 18, 23:
			if character != '-' {
				return false
			}
		default:
			hex := (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f')
			if !hex {
				return false
			}
		}
	}
	return true
}
