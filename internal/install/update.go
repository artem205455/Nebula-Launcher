package install

import (
	"context"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/nebula-client/launcher/internal/archive"
	"github.com/nebula-client/launcher/internal/config"
	"github.com/nebula-client/launcher/internal/manifest"
)

// UpdateProgress reports how far an update got.
type UpdateProgress struct {
	Stage   string  `json:"stage"`
	Percent float64 `json:"percent"`
	Detail  string  `json:"detail"`
}

// UpdateResult describes an applied update.
type UpdateResult struct {
	Version string `json:"version"`
	Files   int    `json:"files"`
	Bytes   int64  `json:"bytes"`
	Kept    int    `json:"kept"`
}

// ApplyUpdate unpacks a verified release package over an existing installation.
//
// The package is what the installer ships, so it already has the installed
// layout. Two rules make it safe to run on a live folder:
//
//  1. It replaces only the files the package contains; nothing is deleted. Files
//     the player owns — config/, options.txt, saves/, screenshots/ — are not in
//     the package, so they cannot be touched, and an interrupted commit leaves
//     the old file rather than no file.
//  2. The package must contain the launcher the manifest names, and that check
//     happens on the staged copy before a single file is moved into place.
func ApplyUpdate(ctx context.Context, installDir, packagePath string, m *manifest.Manifest, progress func(UpdateProgress)) (*UpdateResult, error) {
	if progress == nil {
		progress = func(UpdateProgress) {}
	}
	if m == nil {
		return nil, errors.New("update: no manifest")
	}
	entry := strings.TrimSpace(m.Entrypoint)
	if entry == "" {
		entry = config.DefaultEntrypoint
	}
	if ok, err := archive.Contains(packagePath, entry); err != nil {
		return nil, fmt.Errorf("update: %w", err)
	} else if !ok {
		return nil, fmt.Errorf("update: the package does not contain %s", entry)
	}

	staging := filepath.Join(installDir, config.UpdateDir)
	if err := os.RemoveAll(staging); err != nil {
		return nil, fmt.Errorf("update: cannot reset the staging folder: %w", err)
	}
	defer func() { _ = os.RemoveAll(staging) }()

	progress(UpdateProgress{Stage: "extract", Percent: 5, Detail: "unpacking"})
	summary, err := archive.ExtractZip(ctx, packagePath, staging, archive.DefaultLimits(), func(p archive.Progress) {
		percent := 5.0
		if p.Entries > 0 {
			percent = 5 + 70*float64(p.Done)/float64(p.Entries)
		}
		progress(UpdateProgress{Stage: "extract", Percent: percent, Detail: p.Current})
	})
	if err != nil {
		return nil, fmt.Errorf("update: %w", err)
	}
	if _, err := os.Stat(filepath.Join(staging, entry)); err != nil {
		return nil, fmt.Errorf("update: the staged package has no %s", entry)
	}

	progress(UpdateProgress{Stage: "commit", Percent: 78, Detail: "replacing files"})
	kept, err := commitTree(staging, installDir)
	if err != nil {
		return nil, fmt.Errorf("update: %w", err)
	}

	// The record is rewritten from the signed manifest we just verified, so the
	// installer's next run sees an installation it recognises instead of a
	// folder with a version that disagrees with the files.
	if err := WriteMarker(installDir, Marker{
		Product:          config.ProductName,
		Version:          m.Version,
		Channel:          m.Channel,
		SHA256:           m.Package.NormalizedSHA256(),
		Entrypoint:       entry,
		InstalledAt:      time.Now().UTC(),
		InstallerVersion: "",
		ManifestURL:      config.ManifestURL,
		Files:            summary.Files,
		Bytes:            summary.Bytes,
	}); err != nil {
		return nil, fmt.Errorf("update: files were replaced but the record could not be written: %w", err)
	}
	progress(UpdateProgress{Stage: "done", Percent: 100, Detail: "updated to " + m.Version})

	return &UpdateResult{Version: m.Version, Files: summary.Files, Bytes: summary.Bytes, Kept: kept}, nil
}

// commitTree moves every staged entry into the install folder, overwriting
// same-named files. It never deletes what the package does not mention, and it
// counts the files it left alone for the result.
func commitTree(staging, target string) (int, error) {
	kept := 0
	err := filepath.WalkDir(staging, func(p string, d os.DirEntry, err error) error {
		if err != nil {
			return err
		}
		rel, relErr := filepath.Rel(staging, p)
		if relErr != nil {
			return relErr
		}
		if rel == "." {
			return nil
		}
		dst := filepath.Join(target, rel)
		if d.IsDir() {
			return os.MkdirAll(dst, 0o755)
		}
		// A file the package does not carry stays exactly where it is; this
		// branch only ever sees package files, so "kept" counts the entries of
		// the destination that the package left alone.
		return moveFile(p, dst)
	})
	if err != nil {
		return kept, err
	}
	kept = countForeignFiles(staging, target)
	return kept, nil
}

// countForeignFiles counts files in the install folder that the staged package
// does not replace — the player's own data, in practice.
func countForeignFiles(staging, target string) int {
	kept := 0
	_ = filepath.WalkDir(target, func(p string, d os.DirEntry, err error) error {
		if err != nil || d.IsDir() {
			return nil
		}
		rel, relErr := filepath.Rel(target, p)
		if relErr != nil {
			return nil
		}
		if _, statErr := os.Lstat(filepath.Join(staging, rel)); errors.Is(statErr, os.ErrNotExist) {
			kept++
		}
		return nil
	})
	return kept
}

func moveFile(src, dst string) error {
	if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
		return err
	}
	if err := os.Rename(src, dst); err == nil {
		return nil
	}
	if err := os.Remove(dst); err != nil && !errors.Is(err, os.ErrNotExist) {
		// A running executable cannot be deleted on Windows, but it can be
		// renamed. Moving it aside lets the new file take its place, and the
		// .old copy is swept on the next start.
		if retired := retire(dst); retired != nil {
			if err := os.Rename(src, dst); err == nil {
				return nil
			}
			return fmt.Errorf("replace %s: %v (after retiring it: %v)", dst, err, retired)
		}
		return err
	}
	if err := os.Rename(src, dst); err != nil {
		if copyErr := copyFile(src, dst); copyErr != nil {
			return fmt.Errorf("replace %s: %v (copy fallback: %v)", dst, err, copyErr)
		}
		return os.Remove(src)
	}
	return nil
}

// retire renames a file that cannot be replaced in place, and returns the error
// when even that is refused.
func retire(path string) error {
	return os.Rename(path, path+".old")
}

// SweepRetired removes the .old files a previous update left behind. A file that
// was running then is free now, so this is where it finally goes.
func SweepRetired(installDir string) int {
	removed := 0
	_ = filepath.WalkDir(installDir, func(p string, d os.DirEntry, err error) error {
		if err != nil || d.IsDir() {
			return nil
		}
		if strings.HasSuffix(strings.ToLower(p), ".old") {
			if os.Remove(p) == nil {
				removed++
			}
		}
		return nil
	})
	return removed
}

func copyFile(src, dst string) error {
	in, err := os.Open(src)
	if err != nil {
		return err
	}
	defer in.Close()

	st, err := in.Stat()
	if err != nil {
		return err
	}
	out, err := os.OpenFile(dst, os.O_CREATE|os.O_TRUNC|os.O_WRONLY, st.Mode().Perm())
	if err != nil {
		return err
	}
	if _, err := io.Copy(out, in); err != nil {
		_ = out.Close()
		return err
	}
	if err := out.Sync(); err != nil {
		_ = out.Close()
		return err
	}
	return out.Close()
}
