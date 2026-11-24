//go:build !windows

package java

import "os/exec"

// hideWindow has nothing to hide off Windows.
func hideWindow(cmd *exec.Cmd) {}
