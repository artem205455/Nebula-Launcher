package mc

import (
	"errors"
	"fmt"
	"path/filepath"
	"strings"

	"github.com/nebula-client/launcher/internal/config"
	"github.com/nebula-client/launcher/internal/paths"
)

// ErrNoProfileDir is a call that has no game folder to remove the profile from.
var ErrNoProfileDir = errors.New("mc: the game folder is required")

// RemovableProfile answers the one folder that removing the installation
// deletes: <game dir>/versions/1.8.9-forge, the folder the preparation itself
// writes and can write again.
//
// The answer is checked rather than assumed, because everything else lives
// under the same game directory — worlds, mods, resource packs, screenshots,
// logs and the client's own settings. A game folder that was emptied, made
// relative or given a trailing separator must not turn this into a deletion of
// the folder itself or of anything above it, so the target has to be a plain
// version name joined onto <game dir>/versions and it has to stay strictly
// inside it.
func RemovableProfile(gameDir string) (string, error) {
	root := strings.TrimSpace(gameDir)
	if root == "" {
		return "", ErrNoProfileDir
	}
	if !filepath.IsAbs(root) {
		return "", fmt.Errorf("mc: %q is not an absolute game folder", gameDir)
	}
	name := strings.TrimSpace(config.VersionDir)
	if name == "" || name == "." || name == ".." || strings.ContainsAny(name, `/\:`) {
		return "", fmt.Errorf("mc: %q is not a version folder name", config.VersionDir)
	}

	versions := filepath.Clean(VersionsDir(root))
	target := filepath.Clean(VersionDir(root, name))
	if filepath.Dir(target) != versions {
		return "", fmt.Errorf("mc: %s is not a profile inside %s", target, versions)
	}
	if !paths.IsSubPath(versions, target) {
		return "", fmt.Errorf("mc: %s escapes %s", target, versions)
	}
	return target, nil
}
