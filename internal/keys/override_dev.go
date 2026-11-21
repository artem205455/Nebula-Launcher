//go:build dev

package keys

import (
	"os"
	"strings"
)

// overrideKey lets a development build take a public key from the environment,
// so release verification can be exercised without rebuilding. A release build
// compiles override_release.go instead, where this always returns "" — the key
// ring in a shipped binary cannot be replaced at runtime.
const overrideEnv = "NEBULA_RELEASE_PUBKEY"

func overrideKey(id string) string {
	if id != DefaultKeyID {
		return ""
	}
	return strings.TrimSpace(os.Getenv(overrideEnv))
}
