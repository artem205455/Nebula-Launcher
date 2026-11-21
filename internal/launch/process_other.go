//go:build !windows

package launch

import "os/exec"

// hideWindow has nothing to do outside Windows, where a console child is normal.
func hideWindow(*exec.Cmd) {}
