// Package keys holds the embedded Ed25519 public keys that release manifests
// are verified against.
//
// Two keys, one per component, because the two releases are signed separately
// and by separate workflows:
//
//	launcher-release-1  this executable's own updates
//	client-release-1    the Minecraft mod this launcher installs
//
// Both entries ship empty on purpose: a public key only exists once the project
// owner has generated the pair (docs/CONTRACT.md). A build with an empty entry
// compiles and runs; it refuses the release that key would authenticate instead
// of trusting an unsigned manifest.
package keys

import (
	"crypto/ed25519"
	"encoding/base64"
	"errors"
	"fmt"
	"strings"
)

// The key ids the release workflows sign with.
const (
	// LauncherKeyID signs launcher-manifest.json.
	LauncherKeyID = "launcher-release-1"
	// ClientKeyID signs client-manifest.json.
	ClientKeyID = "client-release-1"
)

// DefaultKeyID is used when a manifest omits key_id.
const DefaultKeyID = LauncherKeyID

// ErrNotConfigured means no public key is embedded for the requested key id.
var ErrNotConfigured = errors.New("release signing key is not configured in this build")

// Keyring maps a key id to a base64 Ed25519 public key.
//
// Rotation: publish the new key under a new id, ship a launcher that knows both
// ids, then sign manifests with the new id.
var Keyring = map[string]string{
	LauncherKeyID: "vsrlW7yitFY3hf9pEyWdN56CBgJJl0FS/27V1KF1Ns0=",
	ClientKeyID:   "cQ0qM0yWEsYtqe0SAOOmg/fnytd7Sx+2oUX5MMUdQv4=",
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

// Configured reports whether the key a component needs is embedded. The launcher
// then says "updates are not configured in this build" instead of trying the
// network and failing with a signature error.
func Configured(keyID string) bool {
	id := strings.TrimSpace(keyID)
	if id == "" {
		id = DefaultKeyID
	}
	if strings.TrimSpace(overrideKey(id)) != "" {
		return true
	}
	return strings.TrimSpace(Keyring[id]) != ""
}

// ConfiguredAny reports whether any key is embedded, for diagnostics.
func ConfiguredAny() bool {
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
