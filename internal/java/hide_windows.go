//go:build windows

package java

import (
	"os/exec"
	"syscall"
)

// hideWindow keeps a console binary from flashing a window.
//
// `java.exe` is a console program, so starting it from the launcher without
// CREATE_NO_WINDOW shows a black window for as long as `-version` runs. Every
// probe goes through here.
func hideWindow(cmd *exec.Cmd) {
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: 0x08000000}
}
