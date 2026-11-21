// Package client installs, verifies and updates the Nebula Client mod.
//
// The launcher owns the client now, not the installer, so this package is where
// the whole client lifecycle lives:
//
//	Status   what is installed, and whether it is still intact
//	Install  download a signed client package, verify it, put the jar in place
//	Verify   hash the installed jar against the package's own manifest
//
// Nothing here trusts a byte it has not checked: the manifest is Ed25519-verified
// by internal/release before Install is called, the archive's SHA-256 comes from
// that manifest, and every file inside is compared with the checksum manifest the
// client's own build produced (nebula-files.json).
package client

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"time"

	"github.com/nebula-client/launcher/internal/archive"
	"github.com/nebula-client/launcher/internal/config"
	"github.com/nebula-client/launcher/internal/download"
	"github.com/nebula-client/launcher/internal/install"
	"github.com/nebula-client/launcher/internal/logx"
	"github.com/nebula-client/launcher/internal/manifest"
	"github.com/nebula-client/launcher/internal/paths"
	"github.com/nebula-client/launcher/internal/release"
	"github.com/nebula-client/launcher/internal/verify"
)

// Record is what the launcher writes into <gamedir>/.nebula/client.json.
//
// The client reads it at startup to say which build is running, and the launcher
// reads it to decide whether an update is needed. It is the only handshake
// between the two, and it never contains anything the player typed.
type Record struct {
	Product         string    `json:"product"`
	Version         string    `json:"version"`
	Channel         string    `json:"channel"`
	SHA256          string    `json:"sha256"`
	Jar             string    `json:"jar"`
	JarSize         int64     `json:"jarSize"`
	JarSHA256       string    `json:"jarSha256"`
	InstalledAt     time.Time `json:"installedAt"`
	LauncherVersion string    `json:"launcherVersion"`
}

// State is the client's installed state, as the UI renders it.
type State struct {
	Installed   bool      `json:"installed"`
	Version     string    `json:"version"`
	Channel     string    `json:"channel"`
	Jar         string    `json:"jar"`
	JarSHA256   string    `json:"jarSha256"`
	Healthy     bool      `json:"healthy"`
	Detail      string    `json:"detail"`
	InstalledAt time.Time `json:"installedAt"`
}

// RecordPath is <gamedir>/.nebula/client.json.
func RecordPath(gameDir string) string {
	return filepath.Join(gameDir, config.ClientMetadataDir, config.ClientRecordFile)
}

// FilesPath is <gamedir>/.nebula/client-files.json: the package's checksum
// manifest, kept so the client and the launcher can verify the jar later without
// the network.
func FilesPath(gameDir string) string {
	return filepath.Join(gameDir, config.ClientMetadataDir, config.ClientFilesFile)
}

// ModsDir is <gamedir>/mods.
func ModsDir(gameDir string) string {
	return filepath.Join(gameDir, "mods")
}

// JarName is the jar a version installs as.
func JarName(version string) string {
	return config.ClientModPrefix + strings.TrimPrefix(strings.TrimSpace(version), "v") + ".jar"
}

// ReadRecord loads the installed client's record, or (nil, nil) when the client
// is not installed.
func ReadRecord(gameDir string) (*Record, error) {
	data, err := os.ReadFile(RecordPath(gameDir))
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return nil, nil
		}
		return nil, err
	}
	var record Record
	if err := json.Unmarshal(data, &record); err != nil {
		return nil, fmt.Errorf("the client record is corrupt: %w", err)
	}
	if strings.TrimSpace(record.Version) == "" {
		return nil, errors.New("the client record has no version")
	}
	return &record, nil
}

// WriteRecord writes the record atomically.
func WriteRecord(gameDir string, record Record) error {
	path := RecordPath(gameDir)
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return err
	}
	data, err := json.MarshalIndent(record, "", "  ")
	if err != nil {
		return err
	}
	tmp := path + ".tmp"
	if err := os.WriteFile(tmp, append(data, '\n'), 0o644); err != nil {
		return err
	}
	if err := os.Rename(tmp, path); err != nil {
		_ = os.Remove(tmp)
		return err
	}
	return nil
}

// Status reports what is installed and whether the jar still matches the record.
//
// The jar hash is the cheap check (a ~200 KB file); the whole package manifest is
// verified by Verify when the launcher wants the long version.
func Status(gameDir string) (*State, error) {
	record, err := ReadRecord(gameDir)
	if err != nil {
		return &State{Installed: false, Detail: err.Error()}, err
	}
	if record == nil {
		return &State{Installed: false, Detail: "the client is not installed"}, nil
	}
	status := &State{
		Installed:   true,
		Version:     record.Version,
		Channel:     record.Channel,
		Jar:         filepath.Join(gameDir, filepath.FromSlash(record.Jar)),
		JarSHA256:   record.JarSHA256,
		InstalledAt: record.InstalledAt,
	}
	st, statErr := os.Stat(status.Jar)
	switch {
	case statErr != nil:
		status.Detail = "the client jar is missing"
		return status, nil
	case record.JarSize > 0 && st.Size() != record.JarSize:
		status.Detail = "the client jar has the wrong size"
		return status, nil
	}
	if record.JarSHA256 != "" {
		sum, hashErr := verify.SHA256File(status.Jar)
		if hashErr != nil {
			status.Detail = "the client jar cannot be read"
			return status, nil
		}
		if !verify.EqualHex(sum, record.JarSHA256) {
			status.Detail = "the client jar does not match its recorded checksum"
			return status, nil
		}
	}
	status.Healthy = true
	status.Detail = "client " + record.Version + " installed"
	return status, nil
}

// Verify hashes the whole installed client against the package's checksum
// manifest, which the launcher keeps in .nebula/client-files.json.
func Verify(ctx context.Context, gameDir string, progress func(install.Progress)) (*install.Report, error) {
	fileManifest, err := install.ReadFileManifestAt(FilesPath(gameDir))
	if err != nil {
		return &install.Report{Status: install.StatusError, Detail: err.Error(), CheckedAt: time.Now().UTC()}, err
	}
	if fileManifest == nil {
		return &install.Report{
			Status:    install.StatusMissingManifest,
			Detail:    "the client checksum manifest is missing",
			CheckedAt: time.Now().UTC(),
		}, nil
	}
	return install.VerifyManifest(ctx, gameDir, fileManifest, progress)
}

// InstallProgress reports how an install is going.
type InstallProgress struct {
	Stage      string  `json:"stage"`
	Percent    float64 `json:"percent"`
	Detail     string  `json:"detail"`
	BytesDone  int64   `json:"bytesDone"`
	BytesTotal int64   `json:"bytesTotal"`
}

// Options configures an install.
type Options struct {
	// GameDir is the Minecraft game directory the jar goes into.
	GameDir string
	// Manifest is the verified client release manifest.
	Manifest *manifest.Manifest
	// LauncherVersion is written into the record for support.
	LauncherVersion string
	// Progress receives throttled snapshots.
	Progress func(InstallProgress)
	// AllowInsecure permits plain http (tests).
	AllowInsecure bool
	// Logger records what happened.
	Logger *logx.Logger
	// TempDir overrides where the package is downloaded; tests use it.
	TempDir string
}

// Install downloads, verifies and installs the client package the manifest
// describes.
//
// It is idempotent: an installed client whose version and jar digest already
// match the manifest is left alone, which is what "do not download again what is
// already verified" means in practice.
func Install(ctx context.Context, opt Options) (*State, error) {
	if strings.TrimSpace(opt.GameDir) == "" {
		return nil, errors.New("client install: no game directory")
	}
	if opt.Logger == nil {
		opt.Logger = logx.Discard()
	}
	if opt.Progress == nil {
		opt.Progress = func(InstallProgress) {}
	}
	m := opt.Manifest
	if m == nil {
		return nil, errors.New("client install: no manifest")
	}
	if m.NormalizedComponent() != config.ComponentClient {
		return nil, fmt.Errorf("client install: the manifest describes a %q package", m.NormalizedComponent())
	}

	gameDir := opt.GameDir
	if err := paths.EnsureDir(filepath.Join(gameDir, config.ClientMetadataDir)); err != nil {
		return nil, err
	}
	if err := paths.EnsureDir(ModsDir(gameDir)); err != nil {
		return nil, err
	}

	current, err := Status(gameDir)
	if err != nil {
		opt.Logger.Printf("client: the existing record is unreadable: %v", err)
		current = &State{}
	}
	wanted := strings.TrimPrefix(strings.TrimSpace(m.Version), "v")
	if current.Installed && current.Healthy && current.Version == wanted {
		opt.Logger.Printf("client: %s is already installed and matches the manifest", current.Version)
		opt.Progress(InstallProgress{Stage: "client", Percent: 100, Detail: "client " + current.Version + " is up to date"})
		return current, nil
	}

	tempDir := strings.TrimSpace(opt.TempDir)
	if tempDir == "" {
		dir, mkErr := os.MkdirTemp("", "nebula-client-")
		if mkErr != nil {
			return nil, mkErr
		}
		tempDir = dir
		defer func() { _ = os.RemoveAll(tempDir) }()
	}
	packagePath := filepath.Join(tempDir, "nebula-client-"+wanted+".zip")

	opt.Progress(InstallProgress{Stage: "client", Percent: 5, Detail: "downloading client " + wanted})
	if _, err := release.DownloadWith(ctx, m, packagePath, release.DownloadOptions{
		AllowInsecure: opt.AllowInsecure,
		Progress: func(p download.Progress) {
			percent := 5.0
			if p.Percent > 0 {
				percent = 5 + p.Percent*0.45
			}
			opt.Progress(InstallProgress{
				Stage:      "client",
				Percent:    percent,
				Detail:     "downloading client " + wanted,
				BytesDone:  p.BytesDone,
				BytesTotal: p.BytesTotal,
			})
		},
	}); err != nil {
		return nil, fmt.Errorf("client download: %w", err)
	}

	staging := filepath.Join(gameDir, config.ClientStagingDir)
	if err := os.RemoveAll(staging); err != nil {
		return nil, fmt.Errorf("client install: cannot reset the staging folder: %w", err)
	}
	defer func() { _ = os.RemoveAll(staging) }()

	opt.Progress(InstallProgress{Stage: "client", Percent: 55, Detail: "unpacking client " + wanted})
	if _, err := archive.ExtractZip(ctx, packagePath, staging, archive.DefaultLimits(), func(p archive.Progress) {
		percent := 55.0
		if p.Entries > 0 {
			percent = 55 + 15*float64(p.Done)/float64(p.Entries)
		}
		opt.Progress(InstallProgress{Stage: "client", Percent: percent, Detail: "unpacking"})
	}); err != nil {
		return nil, fmt.Errorf("client install: %w", err)
	}

	fileManifest, err := install.ReadFileManifestAt(filepath.Join(staging, config.ClientFilesInPackage))
	if err != nil {
		return nil, fmt.Errorf("client install: %w", err)
	}
	if fileManifest == nil {
		return nil, fmt.Errorf("client install: the package has no %s", config.ClientFilesInPackage)
	}

	opt.Progress(InstallProgress{Stage: "client", Percent: 72, Detail: "verifying the client package"})
	report, err := install.VerifyManifest(ctx, staging, fileManifest, nil)
	if err != nil {
		return nil, fmt.Errorf("client install: %w", err)
	}
	if report.Status != install.StatusOK {
		return nil, fmt.Errorf("client install: the package failed verification: %s", report.Detail)
	}

	jar, err := singleJar(fileManifest)
	if err != nil {
		return nil, err
	}
	stagedJar, err := paths.SafeJoin(staging, jar.Path)
	if err != nil {
		return nil, err
	}
	st, err := os.Stat(stagedJar)
	if err != nil {
		return nil, fmt.Errorf("client install: the package has no %s: %w", jar.Path, err)
	}

	// Only now, with a verified file in hand, does anything in the game
	// directory change.
	opt.Progress(InstallProgress{Stage: "client", Percent: 86, Detail: "installing the client"})
	if err := removeOtherJars(gameDir, filepath.Base(jar.Path), opt.Logger); err != nil {
		return nil, err
	}
	target := filepath.Join(ModsDir(gameDir), filepath.Base(jar.Path))
	if err := moveFile(stagedJar, target); err != nil {
		return nil, fmt.Errorf("client install: cannot place %s: %w", target, err)
	}

	if err := install.WriteFileManifest(FilesPath(gameDir), fileManifest); err != nil {
		return nil, fmt.Errorf("client install: cannot write the checksum manifest: %w", err)
	}
	record := Record{
		Product:         config.ProductName + " Client",
		Version:         wanted,
		Channel:         m.Channel,
		SHA256:          m.Package.NormalizedSHA256(),
		Jar:             "mods/" + filepath.Base(jar.Path),
		JarSize:         st.Size(),
		JarSHA256:       jar.SHA256,
		InstalledAt:     time.Now().UTC(),
		LauncherVersion: opt.LauncherVersion,
	}
	if err := WriteRecord(gameDir, record); err != nil {
		return nil, fmt.Errorf("client install: the jar is in place but the record could not be written: %w", err)
	}
	opt.Progress(InstallProgress{Stage: "client", Percent: 100, Detail: "client " + record.Version + " installed"})
	opt.Logger.Printf("client: installed %s (%s, sha256 %s)", record.Version, record.Jar, record.JarSHA256)

	return &State{
		Installed:   true,
		Version:     record.Version,
		Channel:     record.Channel,
		Jar:         target,
		JarSHA256:   record.JarSHA256,
		Healthy:     true,
		Detail:      "client " + record.Version + " installed",
		InstalledAt: record.InstalledAt,
	}, nil
}

// singleJar returns the one mods/*.jar entry a client package must contain.
func singleJar(fileManifest *install.FileManifest) (install.FileEntry, error) {
	var jars []install.FileEntry
	for _, entry := range fileManifest.Files {
		cleaned := strings.ToLower(strings.ReplaceAll(entry.Path, "\\", "/"))
		if strings.HasPrefix(cleaned, "mods/") && strings.HasSuffix(cleaned, ".jar") {
			jars = append(jars, entry)
		}
	}
	switch len(jars) {
	case 1:
		return jars[0], nil
	case 0:
		return install.FileEntry{}, errors.New("client install: the package has no mods/*.jar")
	default:
		names := make([]string, 0, len(jars))
		for _, jar := range jars {
			names = append(names, jar.Path)
		}
		sort.Strings(names)
		return install.FileEntry{}, fmt.Errorf("client install: the package has %d jars: %s",
			len(jars), strings.Join(names, ", "))
	}
}

// removeOtherJars deletes Nebula mod jars the new version replaces. It only ever
// touches files whose name matches the client's own pattern: another mod's jar,
// a world, a config or a screenshot is never a candidate.
func removeOtherJars(gameDir, keep string, logger *logx.Logger) error {
	entries, err := os.ReadDir(ModsDir(gameDir))
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return nil
		}
		return err
	}
	for _, entry := range entries {
		name := entry.Name()
		if entry.IsDir() || strings.EqualFold(name, keep) {
			continue
		}
		if !strings.HasPrefix(name, config.ClientModPrefix) || !strings.HasSuffix(strings.ToLower(name), ".jar") {
			continue
		}
		full := filepath.Join(ModsDir(gameDir), name)
		if err := os.Remove(full); err != nil {
			return fmt.Errorf("client install: cannot replace the old %s: %w", name, err)
		}
		logger.Printf("client: removed the previous %s", name)
	}
	return nil
}

// moveFile renames src onto dst, falling back to a copy across volumes.
func moveFile(src, dst string) error {
	if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
		return err
	}
	if err := os.Rename(src, dst); err == nil {
		return nil
	}
	if err := os.Remove(dst); err != nil && !errors.Is(err, os.ErrNotExist) {
		return err
	}
	if err := os.Rename(src, dst); err != nil {
		if copyErr := copyFile(src, dst); copyErr != nil {
			return fmt.Errorf("%v (copy fallback: %v)", err, copyErr)
		}
		return os.Remove(src)
	}
	return nil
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
