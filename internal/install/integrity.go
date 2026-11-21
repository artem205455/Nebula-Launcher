package install

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"time"

	"github.com/nebula-client/launcher/internal/config"
	"github.com/nebula-client/launcher/internal/paths"
	"github.com/nebula-client/launcher/internal/verify"
)

// Status is the outcome of an integrity pass.
type Status string

// The states the UI can show.
const (
	StatusOK              Status = "ok"
	StatusMismatch        Status = "mismatch"
	StatusMissingManifest Status = "missing-manifest"
	StatusNotInstalled    Status = "not-installed"
	StatusUnchecked       Status = "unchecked"
	StatusError           Status = "error"
)

// FileEntry is one line of nebula-files.json.
type FileEntry struct {
	Path   string `json:"path"`
	Size   int64  `json:"size"`
	SHA256 string `json:"sha256"`
}

// FileManifest is nebula-files.json, written by the client's build.
type FileManifest struct {
	Schema      int         `json:"schema"`
	Client      string      `json:"client"`
	Channel     string      `json:"channel"`
	GeneratedAt string      `json:"generatedAt"`
	Files       []FileEntry `json:"files"`
}

// maxFileEntries caps how much of a manifest is trusted.
const maxFileEntries = 65536

// ReadFileManifest loads <install dir>/nebula-files.json.
func ReadFileManifest(installDir string) (*FileManifest, error) {
	path := filepath.Join(installDir, config.FileManifest)
	data, err := os.ReadFile(path)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return nil, nil
		}
		return nil, err
	}
	var m FileManifest
	if err := json.Unmarshal(data, &m); err != nil {
		return nil, fmt.Errorf("%s is not valid JSON: %w", config.FileManifest, err)
	}
	if m.Schema != 1 {
		return nil, fmt.Errorf("%s has schema %d, this launcher understands 1", config.FileManifest, m.Schema)
	}
	if len(m.Files) > maxFileEntries {
		return nil, fmt.Errorf("%s lists %d files, the limit is %d", config.FileManifest, len(m.Files), maxFileEntries)
	}
	return &m, nil
}

// Report is the result of an integrity pass, in words a player can act on.
type Report struct {
	Status     Status    `json:"status"`
	Detail     string    `json:"detail"`
	Checked    int       `json:"checked"`
	Mismatched int       `json:"mismatched"`
	Missing    int       `json:"missing"`
	Problems   []string  `json:"problems"`
	CheckedAt  time.Time `json:"checkedAt"`
}

// Progress reports how far an integrity pass got.
type Progress struct {
	Done  int
	Total int
	File  string
}

// VerifyFiles hashes every file the manifest lists and compares it with the
// recorded size and digest.
//
// This is not a second trust chain: the installer verified the signature over
// the release manifest and the digest of the package before writing anything.
// What this answers is "is what is on this disk still what was installed", which
// is what a quarantine, a partial copy or a hand-edited install makes worth
// asking — and it is the check the client jar runs on itself at startup.
func VerifyFiles(ctx context.Context, installDir string, progress func(Progress)) (*Report, error) {
	if progress == nil {
		progress = func(Progress) {}
	}
	report := &Report{CheckedAt: time.Now().UTC()}

	marker, err := ReadMarker(installDir)
	if err != nil {
		report.Status = StatusError
		report.Detail = err.Error()
		return report, nil
	}
	if marker == nil {
		report.Status = StatusNotInstalled
		report.Detail = "no installation record in " + installDir
		return report, nil
	}
	manifest, err := ReadFileManifest(installDir)
	if err != nil {
		report.Status = StatusError
		report.Detail = err.Error()
		return report, err
	}
	if manifest == nil {
		report.Status = StatusMissingManifest
		report.Detail = config.FileManifest + " is not part of this installation"
		return report, nil
	}
	if len(manifest.Files) == 0 {
		report.Status = StatusMissingManifest
		report.Detail = config.FileManifest + " has no file list"
		return report, nil
	}

	entries := manifest.Files
	total := len(entries)
	var (
		mu       sync.Mutex
		done     int
		problems []string
		missing  int
	)

	workers := config.VerifyWorkers
	if workers < 1 {
		workers = 1
	}
	if workers > total {
		workers = total
	}
	index := make(chan int)
	var wg sync.WaitGroup

	worker := func() {
		defer wg.Done()
		for i := range index {
			if ctx.Err() != nil {
				return
			}
			entry := entries[i]
			problem, wasMissing := verifyEntry(installDir, entry)
			mu.Lock()
			done++
			if problem != "" {
				problems = append(problems, problem)
			}
			if wasMissing {
				missing++
			}
			current := done
			mu.Unlock()
			progress(Progress{Done: current, Total: total, File: entry.Path})
		}
	}

	wg.Add(workers)
	for i := 0; i < workers; i++ {
		go worker()
	}
	for i := 0; i < total; i++ {
		select {
		case <-ctx.Done():
			close(index)
			wg.Wait()
			report.Status = StatusError
			report.Detail = "the check was cancelled"
			report.Checked = done
			return report, ctx.Err()
		case index <- i:
		}
	}
	close(index)
	wg.Wait()

	report.Checked = done
	report.Missing = missing
	report.Mismatched = len(problems)
	sort.Strings(problems)
	if len(problems) > 0 {
		report.Problems = problems
		report.Status = StatusMismatch
		report.Detail = fmt.Sprintf("%d of %d files differ: %s", len(problems), done, problems[0])
		return report, nil
	}
	report.Status = StatusOK
	report.Detail = fmt.Sprintf("all %d files match", done)
	return report, nil
}

// verifyEntry returns a description of the first problem, and whether the file
// was missing altogether.
func verifyEntry(root string, entry FileEntry) (problem string, missing bool) {
	target, err := paths.SafeJoin(root, entry.Path)
	if err != nil {
		return fmt.Sprintf("a manifest entry points outside the installation: %s", entry.Path), false
	}
	st, err := os.Stat(target)
	if err != nil || st.IsDir() {
		return "missing: " + entry.Path, true
	}
	if entry.Size >= 0 && st.Size() != entry.Size {
		return "wrong size: " + entry.Path, false
	}
	if strings.TrimSpace(entry.SHA256) == "" {
		return "", false
	}
	sum, err := verify.SHA256File(target)
	if err != nil {
		return "unreadable: " + entry.Path, false
	}
	if !verify.EqualHex(sum, entry.SHA256) {
		return "wrong checksum: " + entry.Path, false
	}
	return "", false
}
