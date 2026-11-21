// Package shell opens folders and files with the desktop's own handler.
package shell

import (
	"os/exec"
	"runtime"
)

// OpenPath reveals a folder or opens a file with the platform's handler.
func OpenPath(path string) error {
	var cmd *exec.Cmd
	switch runtime.GOOS {
	case "windows":
		cmd = exec.Command("explorer", path)
	case "darwin":
		cmd = exec.Command("open", path)
	default:
		cmd = exec.Command("xdg-open", path)
	}
	// Explorer returns a non-zero exit code even when it succeeds, so the
	// launcher only reports that it could not be started at all.
	return cmd.Start()
}
