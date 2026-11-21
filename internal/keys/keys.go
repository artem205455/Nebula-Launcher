// Package keys holds the embedded Ed25519 public keys that release manifests
// are verified against.
//
// The keyring ships empty on purpose, exactly like the installer's: the public
// key only exists after the project owner generates the pair (see
// docs/CONTRACT.md and Nebula-Installer/docs/RELEASE.md). A build with an empty
// keyring still compiles and runs; it refuses to install an update with a clear
// message instead of trusting an unsigned manifest.
package keys

import (
	"crypto/ed25519"
	"encoding/base64"
	"errors"
	"fmt"
	"strings"
)

// DefaultKeyID is used when a manifest omits key_id.
const DefaultKeyID = "nebula-release-1"

// ErrNotConfigured means no public key is embedded for the requested key id.
var ErrNotConfigured = errors.New("release signing key is not configured in this build")

// Keyring maps a key id to a base64 Ed25519 public key.
//
// Rotation: publish the new key under a new id, ship a launcher that knows both
// ids, then sign manifests with the new id.
var Keyring = map[string]string{
	DefaultKeyID: "",
}

// Resolve returns the public key for keyID.
func Resolve(keyID string) (ed25519.PublicKey, error) {
	id := strings.TrimSpace(keyID)
	if id == "" {
		id = DefaultKeyID
	}
	if override := overrideKey(id); override != "" {
		return parse(override, id)
	}
	encoded, ok := Keyring[id]
	if !ok {
		return nil, fmt.Errorf("%w: unknown key id %q", ErrNotConfigured, id)
	}
	encoded = strings.TrimSpace(encoded)
	if encoded == "" {
		return nil, fmt.Errorf("%w: key %q has no public key embedded (generate one with "+
			"`nebula-release keygen` and embed it, see Nebula-Installer/docs/RELEASE.md)", ErrNotConfigured, id)
	}
	return parse(encoded, id)
}

// Configured reports whether any key is embedded. The launcher uses it to say
// "updates are not configured in this build" before it tries the network.
func Configured() bool {
	for _, v := range Keyring {
		if strings.TrimSpace(v) != "" {
			return true
		}
	}
	return false
}

// IDs lists the configured key ids, for diagnostics.
func IDs() []string {
	out := make([]string, 0, len(Keyring))
	for id := range Keyring {
		out = append(out, id)
	}
	return out
}

func parse(encoded, id string) (ed25519.PublicKey, error) {
	raw, err := base64.StdEncoding.DecodeString(strings.TrimSpace(encoded))
	if err != nil {
		return nil, fmt.Errorf("release key %q is not valid base64: %w", id, err)
	}
	if len(raw) != ed25519.PublicKeySize {
		return nil, fmt.Errorf("release key %q has %d bytes, want %d", id, len(raw), ed25519.PublicKeySize)
	}
	return ed25519.PublicKey(raw), nil
}
