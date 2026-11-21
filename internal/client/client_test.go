package client

import (
	"archive/zip"
	"context"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	"github.com/nebula-client/launcher/internal/install"
	"github.com/nebula-client/launcher/internal/manifest"
	"github.com/nebula-client/launcher/internal/verify"
)

// buildPackage writes a client package with the layout the client's build
// produces: mods/NebulaClient-<version>.jar plus nebula-files.json.
func buildPackage(t *testing.T, version string) (zipPath, jarDigest string, jarSize int64) {
	t.Helper()
	dir := t.TempDir()
	jarRel := "mods/" + JarName(version)
	jarPath := filepath.Join(dir, filepath.FromSlash(jarRel))
	if err := os.MkdirAll(filepath.Dir(jarPath), 0o755); err != nil {
		t.Fatalf("mkdir: %v", err)
	}
	if err := os.WriteFile(jarPath, []byte("pretend this is the mod jar for "+version), 0o644); err != nil {
		t.Fatalf("write jar: %v", err)
	}
	jarDigest, err := verify.SHA256File(jarPath)
	if err != nil {
		t.Fatalf("hash jar: %v", err)
	}
	info, err := os.Stat(jarPath)
	if err != nil {
		t.Fatalf("stat jar: %v", err)
	}
	jarSize = info.Size()

	document := install.FileManifest{
		Schema:  1,
		Client:  version,
		Channel: "stable",
		Files: []install.FileEntry{
			{Path: jarRel, Size: jarSize, SHA256: jarDigest},
		},
	}
	encoded, err := json.MarshalIndent(document, "", "  ")
	if err != nil {
		t.Fatalf("marshal: %v", err)
	}
	manifestPath := filepath.Join(dir, "nebula-files.json")
	if err := os.WriteFile(manifestPath, encoded, 0o644); err != nil {
		t.Fatalf("write manifest: %v", err)
	}

	zipPath = filepath.Join(t.TempDir(), "nebula-client-"+version+".zip")
	file, err := os.Create(zipPath)
	if err != nil {
		t.Fatalf("create zip: %v", err)
	}
	writer := zip.NewWriter(file)
	for _, entry := range []struct{ name, path string }{
		{"nebula-files.json", manifestPath},
		{jarRel, jarPath},
	} {
		w, err := writer.Create(entry.name)
		if err != nil {
			t.Fatalf("zip entry %q: %v", entry.name, err)
		}
		data, err := os.ReadFile(entry.path)
		if err != nil {
			t.Fatalf("read %q: %v", entry.path, err)
		}
		if _, err := w.Write(data); err != nil {
			t.Fatalf("write entry %q: %v", entry.name, err)
		}
	}
	if err := writer.Close(); err != nil {
		t.Fatalf("close zip: %v", err)
	}
	if err := file.Close(); err != nil {
		t.Fatalf("close file: %v", err)
	}
	return zipPath, jarDigest, jarSize
}

// servePackage serves one archive and counts requests.
func servePackage(t *testing.T, zipPath string) (*httptest.Server, *int32) {
	t.Helper()
	data, err := os.ReadFile(zipPath)
	if err != nil {
		t.Fatalf("read package: %v", err)
	}
	var hits int32
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		atomic.AddInt32(&hits, 1)
		w.Header().Set("Content-Length", itoa(len(data)))
		_, _ = w.Write(data)
	}))
	t.Cleanup(server.Close)
	return server, &hits
}

func itoa(n int) string {
	if n == 0 {
		return "0"
	}
	var digits []byte
	for n > 0 {
		digits = append([]byte{byte('0' + n%10)}, digits...)
		n /= 10
	}
	return string(digits)
}

func clientRelease(t *testing.T, url, version, sha string, size int64) *manifest.Manifest {
	t.Helper()
	return &manifest.Manifest{
		Schema:     manifest.SupportedSchema,
		Component:  manifest.ComponentClient,
		Channel:    "stable",
		Version:    version,
		ReleasedAt: time.Date(2026, 11, 21, 12, 0, 0, 0, time.UTC),
		Package: manifest.Package{
			URL:    url,
			Size:   size,
			SHA256: sha,
			Format: "zip",
		},
	}
}

func TestInstallThenSkipThenVerify(t *testing.T) {
	zipPath, jarDigest, jarSize := buildPackage(t, "1.0.0")
	server, hits := servePackage(t, zipPath)
	sum, err := verify.SHA256File(zipPath)
	if err != nil {
		t.Fatalf("hash package: %v", err)
	}
	info, err := os.Stat(zipPath)
	if err != nil {
		t.Fatalf("stat package: %v", err)
	}
	gameDir := t.TempDir()
	release := clientRelease(t, server.URL, "1.0.0", sum, info.Size())

	status, err := Install(context.Background(), Options{
		GameDir:         gameDir,
		Manifest:        release,
		LauncherVersion: "1.0.0",
		AllowInsecure:   true,
	})
	if err != nil {
		t.Fatalf("Install: %v", err)
	}
	if !status.Installed || !status.Healthy || status.Version != "1.0.0" {
		t.Fatalf("unexpected status: %+v", status)
	}

	jarPath := filepath.Join(gameDir, "mods", JarName("1.0.0"))
	if _, err := os.Stat(jarPath); err != nil {
		t.Fatalf("the jar was not installed: %v", err)
	}
	record, err := ReadRecord(gameDir)
	if err != nil || record == nil {
		t.Fatalf("record: %v %v", record, err)
	}
	if record.Version != "1.0.0" || !verify.EqualHex(record.JarSHA256, jarDigest) || record.JarSize != jarSize {
		t.Fatalf("unexpected record: %+v", record)
	}
	if _, err := os.Stat(FilesPath(gameDir)); err != nil {
		t.Fatalf("the checksum manifest was not written: %v", err)
	}

	// The package manifest must verify against the game directory.
	report, err := Verify(context.Background(), gameDir, nil)
	if err != nil {
		t.Fatalf("Verify: %v", err)
	}
	if report.Status != install.StatusOK {
		t.Fatalf("status = %s (%s), want ok", report.Status, report.Detail)
	}

	// Installing the same release again must not download it again.
	if _, err := Install(context.Background(), Options{
		GameDir:       gameDir,
		Manifest:      release,
		AllowInsecure: true,
	}); err != nil {
		t.Fatalf("second Install: %v", err)
	}
	if got := atomic.LoadInt32(hits); got != 1 {
		t.Fatalf("the package was downloaded %d times, want 1", got)
	}

	// A tampered jar must be caught.
	if err := os.WriteFile(jarPath, []byte("something else"), 0o644); err != nil {
		t.Fatalf("tamper: %v", err)
	}
	report, err = Verify(context.Background(), gameDir, nil)
	if err != nil {
		t.Fatalf("Verify: %v", err)
	}
	if report.Status != install.StatusMismatch {
		t.Fatalf("status = %s, want mismatch", report.Status)
	}
}

func TestInstallRefusesAMismatchedPackage(t *testing.T) {
	zipPath, _, _ := buildPackage(t, "1.0.0")
	server, _ := servePackage(t, zipPath)
	gameDir := t.TempDir()

	// The digest is deliberately wrong: the download must be refused before
	// anything is unpacked.
	release := clientRelease(t, server.URL, "1.0.0", strings.Repeat("c", 64), 128)

	if _, err := Install(context.Background(), Options{
		GameDir:       gameDir,
		Manifest:      release,
		AllowInsecure: true,
	}); err == nil {
		t.Fatal("a package that does not match its manifest must be refused")
	}
	if _, err := os.Stat(filepath.Join(gameDir, "mods", JarName("1.0.0"))); err == nil {
		t.Fatal("nothing may be installed from a package that failed verification")
	}
	if _, err := os.Stat(RecordPath(gameDir)); err == nil {
		t.Fatal("a failed install must not write a record")
	}
}

func TestInstallReplacesThePreviousJarOnly(t *testing.T) {
	gameDir := t.TempDir()
	if err := os.MkdirAll(filepath.Join(gameDir, "mods"), 0o755); err != nil {
		t.Fatalf("mkdir: %v", err)
	}
	// Files that are not ours must survive the install untouched.
	keep := map[string]string{
		"mods/othermod-1.0.jar": "another mod",
		"config/nebula/settings.json": `{"schema":1}`,
		"saves/world/level.dat": "world",
		"screenshots/a.png": "png",
	}
	for name, content := range keep {
		full := filepath.Join(gameDir, filepath.FromSlash(name))
		if err := os.MkdirAll(filepath.Dir(full), 0o755); err != nil {
			t.Fatalf("mkdir: %v", err)
		}
		if err := os.WriteFile(full, []byte(content), 0o644); err != nil {
			t.Fatalf("write: %v", err)
		}
	}
	// A previous Nebula build must be replaced, not duplicated.
	old := filepath.Join(gameDir, "mods", JarName("0.9.0"))
	if err := os.WriteFile(old, []byte("old jar"), 0o644); err != nil {
		t.Fatalf("write old jar: %v", err)
	}

	zipPath, _, _ := buildPackage(t, "1.0.0")
	server, _ := servePackage(t, zipPath)
	sum, err := verify.SHA256File(zipPath)
	if err != nil {
		t.Fatalf("hash: %v", err)
	}
	info, err := os.Stat(zipPath)
	if err != nil {
		t.Fatalf("stat: %v", err)
	}
	if _, err := Install(context.Background(), Options{
		GameDir:       gameDir,
		Manifest:      clientRelease(t, server.URL, "1.0.0", sum, info.Size()),
		AllowInsecure: true,
	}); err != nil {
		t.Fatalf("Install: %v", err)
	}

	if _, err := os.Stat(old); err == nil {
		t.Fatal("the previous Nebula jar must be removed")
	}
	for name, content := range keep {
		full := filepath.Join(gameDir, filepath.FromSlash(name))
		data, err := os.ReadFile(full)
		if err != nil {
			t.Fatalf("%s was removed by the install: %v", name, err)
		}
		if string(data) != content {
			t.Fatalf("%s was modified by the install", name)
		}
	}
}

func TestStatusReportsAMissingClient(t *testing.T) {
	gameDir := t.TempDir()
	status, err := Status(gameDir)
	if err != nil {
		t.Fatalf("Status: %v", err)
	}
	if status.Installed || status.Healthy {
		t.Fatalf("a fresh game directory has no client: %+v", status)
	}
}

func TestInstallRefusesTheWrongComponent(t *testing.T) {
	gameDir := t.TempDir()
	launcherRelease := clientRelease(t, "https://example.invalid/x.zip", "1.0.0", strings.Repeat("d", 64), 10)
	launcherRelease.Component = manifest.ComponentLauncher
	launcherRelease.Entrypoint = "Nebula.exe"
	if _, err := Install(context.Background(), Options{
		GameDir:  gameDir,
		Manifest: launcherRelease,
	}); err == nil {
		t.Fatal("a launcher manifest must not be installed as a client")
	}
}
