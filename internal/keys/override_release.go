//go:build !dev

package keys

// overrideKey is a no-op outside development builds: a release binary verifies
// manifests only with the key embedded in Keyring.
func overrideKey(string) string {
	return ""
}
