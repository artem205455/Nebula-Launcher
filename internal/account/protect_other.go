//go:build !windows

package account

// There is no DPAPI here, and the launcher never writes a refresh token in the
// clear: on this platform the vault refuses to store anything rather than
// pretending to protect it. The launcher itself is a Windows application; this
// file exists so the package builds and its tests run on the machines CI has.

import "errors"

// ErrUnsupportedPlatform is what the vault reports off Windows.
var ErrUnsupportedPlatform = errors.New("account tokens are stored with Windows DPAPI; this platform has none")

// DefaultProtector refuses to protect anything off Windows.
func DefaultProtector() Protector {
	refuse := func([]byte) ([]byte, error) { return nil, ErrUnsupportedPlatform }
	return Protector{Protect: refuse, Unprotect: refuse}
}
