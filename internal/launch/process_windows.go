//go:build windows

package launch

import (
	"os/exec"
	"syscall"
)

// hideWindow starts the child without a console window. Minecraft draws its own
// window; a black console behind it is only noise, and closing it would kill the
// game in a way the player would not connect to this launcher.
func hideWindow(cmd *exec.Cmd) {
	if cmd == nil {
		return
	}
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true}
}
