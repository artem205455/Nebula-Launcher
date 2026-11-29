// Package platform is the single statement of which Windows builds Nebula
// ships and supports. Both this launcher and the installer are Wails v2
// applications, and Wails v2 has no windows/386 target.
package platform

import (
	"fmt"
	"runtime"
)

// SupportedWindows are the supported Windows releases.
const (
	Windows10 = "Windows 10 x64"
	Windows11 = "Windows 11 x64"
)

// Supported refuses a hand-built 32-bit Windows binary early. Non-Windows
// builds are allowed: the Go packages are unit-tested on Linux.
func Supported() error {
	return Check(runtime.GOOS, runtime.GOARCH)
}

// Check is the policy with an explicit platform, so tests run anywhere.
func Check(goos, goarch string) error {
	if goos != "windows" {
		return nil
	}
	if goarch == "amd64" {
		return nil
	}
	return fmt.Errorf(
		"Nebula supports %s and %s only; this executable is windows/%s. "+
			"Windows 10 x86 (32-bit) is not supported: the launcher is a Wails v2 "+
			"application, and Wails v2 has no windows/386 target",
		Windows10, Windows11, goarch)
}
