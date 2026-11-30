// Package optifine installs OptiFine beside Forge for Minecraft 1.8.9.
//
// OptiFine is not downloaded by this package, and that is deliberate: its own
// site hands a file to a browser after its advertisement page, and its terms do
// not allow a program to walk around that page. So the launcher opens the
// official page in the player's browser, the player saves the file the site
// offered, and this package installs exactly that file. No mirror, no third
// party and no guessed URL is used, and nothing here pretends to have an API
// the site does not publish.
//
// The build a version needs is resolved twice: from the table this package
// ships, which is updated with a launcher release, and from the file the player
// provides, whose name is the official name. A file that is already installed
// and still matches its recorded digest is never copied again.
package optifine

import (
	"archive/zip"
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"time"

	"github.com/nebula-client/launcher/internal/paths"
)

// PageURL is the official page a player downloads OptiFine from. It is opened
// in the browser: this package fetches nothing from it.
const PageURL = "https://optifine.net/downloads"

// PreviewURL is the official preview list, for a build that is not a release.
const PreviewURL = "https://optifine.net/preview"

// ModsDirName is where Forge reads a mod from, inside the game directory.
const ModsDirName = "mods"

// RecordFile is the launcher's own record of the OptiFine it installed.
const RecordFile = "optifine.json"

// Build is one official OptiFine release for one Minecraft version.
type Build struct {
	// MinecraftVersion is the version this build belongs to.
	MinecraftVersion string `json:"minecraftVersion"`
	// Version is the build's own letter, e.g. "M5".
	Version string `json:"version"`
	// File is the official file name, e.g. OptiFine_1.8.9_HD_U_M5.jar.
	File string `json:"file"`
	// SHA256 is the digest of that exact file when this launcher knows it,
	// and empty when it does not: an unknown digest is not a check that
	// passes, it is one that cannot be made.
	SHA256 string `json:"sha256,omitempty"`
	// PageURL is the official page the file comes from.
	PageURL string `json:"pageUrl"`
}

// Record is what the launcher installed, and it is the only thing Remove
// trusts: a jar this launcher did not put there is never deleted.
type Record struct {
	MinecraftVersion string    `json:"minecraftVersion"`
	Version          string    `json:"version"`
	File             string    `json:"file"`
	SHA256           string    `json:"sha256"`
	Size             int64     `json:"size"`
	InstalledAt      time.Time `json:"installedAt"`
}

// The optifine/1.8.9 releases this launcher ships knowledge of.
//
// Adding a build is one line, and it is the release's own file name: the table
// is what the launcher can resolve with no file from the player. A build that is
// newer than this table is still installed when the player provides its file,
// so an old launcher is never stuck on an old OptiFine.
var catalog = []Build{
	{
		MinecraftVersion: "1.8.9",
		Version:          "M5",
		File:             "OptiFine_1.8.9_HD_U_M5.jar",
		PageURL:          PageURL,
	},
}

// Refusals this package reports.
var (
	// ErrNoBuild is a Minecraft version this launcher knows no build for.
	ErrNoBuild = errors.New("optifine: no OptiFine build for that Minecraft version")
	// ErrSourceRequired is a call that has to install but was given no file.
	ErrSourceRequired = errors.New("optifine: the OptiFine file has to be chosen from the official page first")
	// ErrSourceVersion is a file whose name belongs to another version.
	ErrSourceVersion = errors.New("optifine: that file is not for this Minecraft version")
	// ErrSourceNotOptiFine is a file that is not an OptiFine jar.
	ErrSourceNotOptiFine = errors.New("optifine: that file is not an OptiFine jar")
	// ErrDigest is a file that is not the one the record or the table names.
	ErrDigest = errors.New("optifine: the file does not match its published digest")
	// ErrNoModsDir is a call without a game directory's mods folder.
	ErrNoModsDir = errors.New("optifine: the mods folder is required")
)

// filePattern is the official name: OptiFine_<minecraft>_HD_U_<build>.jar.
var filePattern = regexp.MustCompile(`^OptiFine_([0-9]+\.[0-9]+(?:\.[0-9]+)?)_HD_U_([A-Za-z0-9]+?)(?:_preview)?\.jar$`)

// Catalog returns the builds this launcher knows, in the order it tries them.
func Catalog() []Build {
	out := make([]Build, len(catalog))
	copy(out, catalog)
	return out
}

// For returns the newest build this launcher knows for a Minecraft version.
func For(minecraftVersion string) (Build, bool) {
	wanted := strings.TrimSpace(minecraftVersion)
	for _, build := range catalog {
		if strings.EqualFold(build.MinecraftVersion, wanted) {
			return build, true
		}
	}
	return Build{}, false
}

// Resolve answers the build a version needs: the file the player provided when
// there is one, and the table otherwise.
//
// A player's file wins because it may be newer than this launcher, and its name
// is still the official name — so a build this table has never heard of is
// accepted, and one for another Minecraft version is not.
func Resolve(minecraftVersion, sourcePath string) (Build, error) {
	wanted := strings.TrimSpace(minecraftVersion)
	if wanted == "" {
		return Build{}, ErrNoBuild
	}
	if strings.TrimSpace(sourcePath) != "" {
		name := filepath.Base(strings.TrimSpace(sourcePath))
		version, fileVersion, ok := parseName(name)
		if !ok {
			return Build{}, ErrSourceNotOptiFine
		}
		if !strings.EqualFold(version, wanted) {
			return Build{}, ErrSourceVersion
		}
		build := Build{
			MinecraftVersion: wanted,
			Version:          fileVersion,
			File:             "OptiFine_" + wanted + "_HD_U_" + fileVersion + ".jar",
			PageURL:          PageURL,
		}
		// The table's digest is the check when this exact build is known
		// here, and an unknown build simply has none.
		if known, found := For(wanted); found && strings.EqualFold(known.Version, fileVersion) {
			build.SHA256 = known.SHA256
		}
		return build, nil
	}
	build, found := For(wanted)
	if !found {
		return Build{}, ErrNoBuild
	}
	return build, nil
}

// parseName reads the official file name.
func parseName(name string) (minecraftVersion, buildVersion string, ok bool) {
	match := filePattern.FindStringSubmatch(strings.TrimSpace(name))
	if match == nil {
		return "", "", false
	}
	return match[1], strings.ToUpper(match[2]), true
}

// Options is one installation.
type Options struct {
	// MinecraftVersion is the version the player chose.
	MinecraftVersion string
	// ModsDir is <gamedir>/mods, where Forge reads a mod from.
	ModsDir string
	// RecordPath is where the launcher keeps its own record of the install.
	RecordPath string
	// SourcePath is the file the player saved from the official page. It is
	// required only when nothing is installed yet, or when what is there no
	// longer matches its record.
	SourcePath string
	// Now is the clock, which a test replaces.
	Now func() time.Time
	// Log receives one line per step.
	Log func(string)
}

// Result is what one installation did.
type Result struct {
	// Build is the build that is installed.
	Build Build `json:"build"`
	// Path is the installed jar.
	Path string `json:"path"`
	// Copied is false when the file was already there and correct.
	Copied bool `json:"copied"`
}

// Installed reads the launcher's record and proves the jar it names is still
// there and still the same file.
//
// A record that names a file the disk does not have, or one whose bytes changed,
// is not an installation: the answer is false and nothing is deleted, so the
// next call installs it again.
func Installed(recordPath, modsDir string) (Record, bool) {
	record, err := readRecord(recordPath)
	if err != nil {
		return Record{}, false
	}
	target, err := paths.SafeJoin(modsDir, record.File)
	if err != nil {
		return Record{}, false
	}
	info, err := os.Stat(target)
	if err != nil || info.Size() != record.Size || info.Size() == 0 {
		return Record{}, false
	}
	digest, err := digestFile(target)
	if err != nil || !strings.EqualFold(digest, record.SHA256) {
		return Record{}, false
	}
	return record, true
}

// Install puts one build into the mods folder, unless the record already
// proves the right file is there.
func Install(ctx context.Context, opts Options) (Result, error) {
	if strings.TrimSpace(opts.ModsDir) == "" {
		return Result{}, ErrNoModsDir
	}
	if err := ctx.Err(); err != nil {
		return Result{}, err
	}
	logf := opts.Log
	if logf == nil {
		logf = func(string) {}
	}
	now := opts.Now
	if now == nil {
		now = func() time.Time { return time.Now().UTC() }
	}

	if record, ok := Installed(opts.RecordPath, opts.ModsDir); ok {
		if strings.EqualFold(record.MinecraftVersion, opts.MinecraftVersion) {
			logf("optifine " + record.Version + " is already installed and verified")
			return Result{
				Build: Build{
					MinecraftVersion: record.MinecraftVersion,
					Version:          record.Version,
					File:             record.File,
					SHA256:           record.SHA256,
					PageURL:          PageURL,
				},
				Path:   filepath.Join(opts.ModsDir, record.File),
				Copied: false,
			}, nil
		}
	}

	build, err := Resolve(opts.MinecraftVersion, opts.SourcePath)
	if err != nil {
		return Result{}, err
	}
	if strings.TrimSpace(opts.SourcePath) == "" {
		return Result{}, ErrSourceRequired
	}

	// The file the player saved is read once, and everything below works on
	// the bytes it answered: the copy cannot change between the checks.
	raw, err := os.ReadFile(opts.SourcePath)
	if err != nil {
		return Result{}, fmt.Errorf("optifine: read %s: %w", filepath.Base(opts.SourcePath), err)
	}
	digest := sha256.Sum256(raw)
	sum := hex.EncodeToString(digest[:])
	if build.SHA256 != "" && !strings.EqualFold(sum, build.SHA256) {
		return Result{}, ErrDigest
	}
	if err := looksLikeOptiFine(raw); err != nil {
		return Result{}, err
	}

	if err := paths.EnsureDir(opts.ModsDir); err != nil {
		return Result{}, fmt.Errorf("optifine: mods folder: %w", err)
	}
	target, err := paths.SafeJoin(opts.ModsDir, build.File)
	if err != nil {
		return Result{}, err
	}
	if err := writeAtomically(target, raw); err != nil {
		return Result{}, err
	}
	logf("optifine " + build.Version + " installed into " + filepath.Base(target))

	record := Record{
		MinecraftVersion: build.MinecraftVersion,
		Version:          build.Version,
		File:             build.File,
		SHA256:           sum,
		Size:             int64(len(raw)),
		InstalledAt:      now().UTC().Truncate(time.Second),
	}
	if err := writeRecord(opts.RecordPath, record); err != nil {
		return Result{}, err
	}
	return Result{Build: build, Path: target, Copied: true}, nil
}

// Remove takes out the jar this launcher installed, and only that one: another
// OptiFine the player put in the folder by hand is left alone.
func Remove(recordPath, modsDir string) (bool, error) {
	record, err := readRecord(recordPath)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return false, nil
		}
		return false, err
	}
	target, err := paths.SafeJoin(modsDir, record.File)
	if err != nil {
		return false, err
	}
	removed := false
	if err := os.Remove(target); err == nil {
		removed = true
	} else if !errors.Is(err, os.ErrNotExist) {
		return false, fmt.Errorf("optifine: remove %s: %w", record.File, err)
	}
	if err := os.Remove(recordPath); err != nil && !errors.Is(err, os.ErrNotExist) {
		return removed, err
	}
	return removed, nil
}

// readRecord reads the launcher's record.
func readRecord(recordPath string) (Record, error) {
	if strings.TrimSpace(recordPath) == "" {
		return Record{}, os.ErrNotExist
	}
	raw, err := os.ReadFile(recordPath)
	if err != nil {
		return Record{}, err
	}
	var record Record
	if err := json.Unmarshal(raw, &record); err != nil {
		return Record{}, fmt.Errorf("optifine: the record is not valid JSON: %w", err)
	}
	if strings.TrimSpace(record.File) == "" || len(record.SHA256) != 64 || record.Size <= 0 {
		return Record{}, errors.New("optifine: the record does not name a verified file")
	}
	return record, nil
}

// writeRecord writes the record atomically, so a crash never leaves half of it.
func writeRecord(recordPath string, record Record) error {
	if strings.TrimSpace(recordPath) == "" {
		return nil
	}
	encoded, err := json.MarshalIndent(record, "", "  ")
	if err != nil {
		return err
	}
	if err := os.MkdirAll(filepath.Dir(recordPath), 0o755); err != nil {
		return err
	}
	return writeAtomically(recordPath, append(encoded, '\n'))
}

// writeAtomically writes bytes to target through a temporary file in the same
// folder, so a reader never sees half a file and a crash leaves the old one.
func writeAtomically(target string, raw []byte) error {
	dir := filepath.Dir(target)
	temp, err := os.CreateTemp(dir, ".optifine-*")
	if err != nil {
		return fmt.Errorf("optifine: write %s: %w", filepath.Base(target), err)
	}
	name := temp.Name()
	discard := func() {
		_ = temp.Close()
		_ = os.Remove(name)
	}
	if _, err := temp.Write(raw); err != nil {
		discard()
		return fmt.Errorf("optifine: write %s: %w", filepath.Base(target), err)
	}
	if err := temp.Sync(); err != nil {
		discard()
		return fmt.Errorf("optifine: write %s: %w", filepath.Base(target), err)
	}
	if err := temp.Close(); err != nil {
		_ = os.Remove(name)
		return fmt.Errorf("optifine: write %s: %w", filepath.Base(target), err)
	}
	if err := os.Rename(name, target); err != nil {
		_ = os.Remove(name)
		return fmt.Errorf("optifine: rename %s: %w", filepath.Base(target), err)
	}
	return nil
}

// digestFile is the SHA-256 of one file.
func digestFile(path string) (string, error) {
	file, err := os.Open(path)
	if err != nil {
		return "", err
	}
	defer func() { _ = file.Close() }()
	hash := sha256.New()
	if _, err := io.Copy(hash, file); err != nil {
		return "", err
	}
	return hex.EncodeToString(hash.Sum(nil)), nil
}

// looksLikeOptiFine proves the bytes are an OptiFine jar and not the game: the
// jar carries OptiFine's own package, and a jar that carries Minecraft's
// classes instead is a patched game, which Forge would refuse.
func looksLikeOptiFine(raw []byte) error {
	reader, err := zip.NewReader(bytes.NewReader(raw), int64(len(raw)))
	if err != nil {
		return ErrSourceNotOptiFine
	}
	hasOptiFine := false
	hasGame := false
	classes := 0
	for _, entry := range reader.File {
		name := strings.ToLower(entry.Name)
		if strings.HasSuffix(name, ".class") {
			classes++
		}
		if strings.HasPrefix(name, "net/minecraft/") {
			hasGame = true
		}
		if strings.Contains(name, "optifine/") {
			hasOptiFine = true
		}
	}
	if hasGame {
		return ErrSourceNotOptiFine
	}
	if !hasOptiFine || classes == 0 {
		return ErrSourceNotOptiFine
	}
	return nil
}
