// Package archive unpacks a release zip safely.
//
// The launcher receives archives over the network, so every entry is checked
// before it touches the disk: traversal, absolute paths, drive letters, UNC
// paths, device names, trailing dots, symlinks and device files are refused, and
// so is anything that would break the size limits (a zip bomb).
package archive

import (
	"archive/zip"
	"context"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"

	"github.com/nebula-client/launcher/internal/paths"
)

// Limits bounds one extraction.
type Limits struct {
	// MaxEntries is how many entries an archive may hold.
	MaxEntries int
	// MaxEntryBytes is the largest single file.
	MaxEntryBytes int64
	// MaxTotalBytes is the largest total uncompressed size.
	MaxTotalBytes int64
	// MaxRatio refuses an entry that expands more than this factor.
	MaxRatio float64
}

// DefaultLimits are what a Nebula release is expected to fit in: a launcher, a
// mod jar, a version json and a checksum manifest.
func DefaultLimits() Limits {
	return Limits{
		MaxEntries:    16384,
		MaxEntryBytes: 512 << 20,
		MaxTotalBytes: 2 << 30,
		MaxRatio:      200,
	}
}

// Progress reports extraction progress to the UI.
type Progress struct {
	Entries int
	Done    int
	Bytes   int64
	Current string
}

// Summary describes what was extracted.
type Summary struct {
	Files   int   `json:"files"`
	Bytes   int64 `json:"bytes"`
	Entries int   `json:"entries"`
}

// ExtractZip unpacks zipPath into dst, creating dst when missing.
func ExtractZip(ctx context.Context, zipPath, dst string, limits Limits, progress func(Progress)) (*Summary, error) {
	if progress == nil {
		progress = func(Progress) {}
	}
	reader, err := zip.OpenReader(zipPath)
	if err != nil {
		return nil, fmt.Errorf("open archive: %w", err)
	}
	defer reader.Close()

	if limits.MaxEntries > 0 && len(reader.File) > limits.MaxEntries {
		return nil, fmt.Errorf("archive has %d entries, the limit is %d", len(reader.File), limits.MaxEntries)
	}
	if err := paths.EnsureDir(dst); err != nil {
		return nil, err
	}

	var declared int64
	for _, f := range reader.File {
		if f.UncompressedSize64 > 0 {
			declared += int64(f.UncompressedSize64)
			if limits.MaxTotalBytes > 0 && declared > limits.MaxTotalBytes {
				return nil, fmt.Errorf("archive expands to more than %d bytes", limits.MaxTotalBytes)
			}
		}
	}

	summary := &Summary{Entries: len(reader.File)}
	buf := make([]byte, 128<<10)

	for _, f := range reader.File {
		if err := ctx.Err(); err != nil {
			return summary, err
		}
		rel, err := cleanEntryName(f.Name)
		if err != nil {
			return summary, err
		}
		if rel == "" {
			continue
		}
		target, err := paths.SafeJoin(dst, rel)
		if err != nil {
			return summary, fmt.Errorf("archive entry %q: %w", f.Name, err)
		}
		if f.FileInfo().IsDir() {
			if err := os.MkdirAll(target, 0o755); err != nil {
				return summary, err
			}
			continue
		}
		if f.Mode()&os.ModeSymlink != 0 {
			return summary, fmt.Errorf("archive entry %q is a symbolic link", f.Name)
		}
		if !f.Mode().IsRegular() {
			return summary, fmt.Errorf("archive entry %q is not a regular file", f.Name)
		}
		if limits.MaxEntryBytes > 0 && int64(f.UncompressedSize64) > limits.MaxEntryBytes {
			return summary, fmt.Errorf("archive entry %q is larger than %d bytes", f.Name, limits.MaxEntryBytes)
		}
		if limits.MaxRatio > 0 && f.CompressedSize64 > 0 {
			ratio := float64(f.UncompressedSize64) / float64(f.CompressedSize64)
			if ratio > limits.MaxRatio {
				return summary, fmt.Errorf("archive entry %q expands %.0f times, the limit is %.0f",
					f.Name, ratio, limits.MaxRatio)
			}
		}
		if err := refuseSymlinkedParents(dst, rel); err != nil {
			return summary, err
		}
		if err := os.MkdirAll(filepath.Dir(target), 0o755); err != nil {
			return summary, err
		}

		written, err := extractFile(ctx, f, target, buf)
		if err != nil {
			return summary, err
		}
		summary.Files++
		summary.Bytes += written
		progress(Progress{Entries: len(reader.File), Done: summary.Files, Bytes: summary.Bytes, Current: rel})
	}
	return summary, nil
}

func extractFile(ctx context.Context, f *zip.File, target string, buf []byte) (int64, error) {
	rc, err := f.Open()
	if err != nil {
		return 0, fmt.Errorf("read archive entry %q: %w", f.Name, err)
	}
	defer rc.Close()

	out, err := os.OpenFile(target, os.O_CREATE|os.O_TRUNC|os.O_WRONLY, 0o644)
	if err != nil {
		return 0, err
	}
	written, copyErr := io.CopyBuffer(out, readerWithContext{ctx: ctx, r: rc}, buf)
	closeErr := out.Close()
	if copyErr != nil {
		return written, fmt.Errorf("write %s: %w", target, copyErr)
	}
	if closeErr != nil {
		return written, closeErr
	}
	return written, nil
}

// readerWithContext stops a large copy when the run is cancelled.
type readerWithContext struct {
	ctx context.Context
	r   io.Reader
}

func (r readerWithContext) Read(p []byte) (int, error) {
	if err := r.ctx.Err(); err != nil {
		return 0, err
	}
	return r.r.Read(p)
}

// cleanEntryName validates one archive entry and returns its slash separated
// relative path, or "" for an entry that names the root itself.
func cleanEntryName(name string) (string, error) {
	raw := strings.TrimSpace(strings.ReplaceAll(name, "\\", "/"))
	if raw == "" {
		return "", nil
	}
	if strings.ContainsRune(raw, 0) {
		return "", fmt.Errorf("archive entry %q contains a NUL byte", name)
	}
	trimmed := strings.TrimSuffix(raw, "/")
	if trimmed == "" || trimmed == "." {
		return "", nil
	}
	if strings.HasPrefix(trimmed, "/") {
		return "", fmt.Errorf("archive entry %q is an absolute path", name)
	}
	if len(trimmed) >= 2 && trimmed[1] == ':' {
		return "", fmt.Errorf("archive entry %q names a drive", name)
	}
	if strings.HasPrefix(trimmed, "//") {
		return "", fmt.Errorf("archive entry %q is a UNC path", name)
	}
	for _, part := range strings.Split(trimmed, "/") {
		switch part {
		case "", ".", "..":
			return "", fmt.Errorf("archive entry %q is not a safe relative path", name)
		}
		if strings.HasSuffix(part, ".") || strings.HasSuffix(part, " ") {
			return "", fmt.Errorf("archive entry %q has a part ending with a dot or a space", name)
		}
		if paths.IsReservedName(part) {
			return "", fmt.Errorf("archive entry %q uses the reserved name %q", name, part)
		}
	}
	return trimmed, nil
}

// refuseSymlinkedParents makes sure no folder between dst and the entry is a
// link, so a link planted in the target cannot redirect a write outside it.
func refuseSymlinkedParents(root, rel string) error {
	current := root
	parts := strings.Split(rel, "/")
	for i := 0; i < len(parts)-1; i++ {
		current = filepath.Join(current, parts[i])
		st, err := os.Lstat(current)
		if err != nil {
			if errors.Is(err, os.ErrNotExist) {
				return nil
			}
			return err
		}
		if st.Mode()&os.ModeSymlink != 0 {
			return fmt.Errorf("%s is a symbolic link, refusing to extract through it", current)
		}
	}
	return nil
}

// Contains reports whether the archive holds an entry with exactly this name. It
// is how the launcher proves a downloaded update really carries a launcher
// before applying it.
func Contains(zipPath, name string) (bool, error) {
	reader, err := zip.OpenReader(zipPath)
	if err != nil {
		return false, err
	}
	defer reader.Close()
	want := strings.TrimPrefix(strings.ReplaceAll(strings.TrimSpace(name), "\\", "/"), "/")
	for _, f := range reader.File {
		if strings.TrimSuffix(strings.ReplaceAll(f.Name, "\\", "/"), "/") == want {
			return true, nil
		}
	}
	return false, nil
}
