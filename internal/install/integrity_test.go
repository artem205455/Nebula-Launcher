package install

import (
	"context"
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/nebula-client/launcher/internal/verify"
)

func writeFile(t *testing.T, path, content string) {
	t.Helper()
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		t.Fatalf("mkdir: %v", err)
	}
	if err := os.WriteFile(path, []byte(content), 0o644); err != nil {
		t.Fatalf("write: %v", err)
	}
}

// fixture builds a small but real installation: the record, the client jar, the
// checksum manifest and the two files it lists.
func fixture(t *testing.T) (dir string, manifestPath string) {
	t.Helper()
	dir = t.TempDir()
	jar := filepath.Join(dir, "mods", "NebulaClient-1.0.0.jar")
	writeFile(t, jar, "not really a jar, but a real file with a digest")
	writeFile(t, filepath.Join(dir, "Nebula.exe"), "launcher placeholder")

	if err := WriteMarker(dir, Marker{
		Product:     "Nebula Client",
		Version:     "1.0.0",
		Channel:     "stable",
		Entrypoint:  "Nebula.exe",
		InstalledAt: time.Date(2026, 11, 21, 12, 0, 0, 0, time.UTC),
	}); err != nil {
		t.Fatalf("WriteMarker: %v", err)
	}

	sum, err := hashFile(jar)
	if err != nil {
		t.Fatalf("hash: %v", err)
	}
	exeSum, err := hashFile(filepath.Join(dir, "Nebula.exe"))
	if err != nil {
		t.Fatalf("hash: %v", err)
	}
	info, err := os.Stat(jar)
	if err != nil {
		t.Fatalf("stat: %v", err)
	}
	exeInfo, err := os.Stat(filepath.Join(dir, "Nebula.exe"))
	if err != nil {
		t.Fatalf("stat: %v", err)
	}

	manifestPath = filepath.Join(dir, "nebula-files.json")
	document := FileManifest{
		Schema:  1,
		Client:  "1.0.0",
		Channel: "stable",
		Files: []FileEntry{
			{Path: "mods/NebulaClient-1.0.0.jar", Size: info.Size(), SHA256: sum},
			{Path: "Nebula.exe", Size: exeInfo.Size(), SHA256: exeSum},
		},
	}
	data, err := json.MarshalIndent(document, "", "  ")
	if err != nil {
		t.Fatalf("marshal: %v", err)
	}
	if err := os.WriteFile(manifestPath, data, 0o644); err != nil {
		t.Fatalf("write manifest: %v", err)
	}
	return dir, manifestPath
}

func hashFile(path string) (string, error) {
	return verify.SHA256File(path)
}

func TestVerifyFilesAcceptsAGoodInstallation(t *testing.T) {
	dir, _ := fixture(t)
	report, err := VerifyFiles(context.Background(), dir, nil)
	if err != nil {
		t.Fatalf("VerifyFiles: %v", err)
	}
	if report.Status != StatusOK {
		t.Fatalf("status = %s (%s), want ok", report.Status, report.Detail)
	}
	if report.Checked != 2 || report.Mismatched != 0 {
		t.Fatalf("checked = %d, mismatched = %d", report.Checked, report.Mismatched)
	}
}

func TestVerifyFilesDetectsATamperedFile(t *testing.T) {
	dir, _ := fixture(t)
	writeFile(t, filepath.Join(dir, "mods", "NebulaClient-1.0.0.jar"), "something else entirely")

	report, err := VerifyFiles(context.Background(), dir, nil)
	if err != nil {
		t.Fatalf("VerifyFiles: %v", err)
	}
	if report.Status != StatusMismatch {
		t.Fatalf("status = %s, want mismatch", report.Status)
	}
	if len(report.Problems) == 0 || !strings.Contains(report.Problems[0], "mods/NebulaClient-1.0.0.jar") {
		t.Fatalf("the tampered file must be named, got %v", report.Problems)
	}
}

func TestVerifyFilesDetectsAMissingFile(t *testing.T) {
	dir, _ := fixture(t)
	if err := os.Remove(filepath.Join(dir, "Nebula.exe")); err != nil {
		t.Fatalf("remove: %v", err)
	}
	report, err := VerifyFiles(context.Background(), dir, nil)
	if err != nil {
		t.Fatalf("VerifyFiles: %v", err)
	}
	if report.Status != StatusMismatch || report.Missing != 1 {
		t.Fatalf("status = %s, missing = %d", report.Status, report.Missing)
	}
}

func TestVerifyFilesRefusesAnEntryOutsideTheInstallation(t *testing.T) {
	dir, manifestPath := fixture(t)
	document := FileManifest{
		Schema: 1,
		Files:  []FileEntry{{Path: "../outside.txt", Size: 1, SHA256: strings.Repeat("a", 64)}},
	}
	data, err := json.Marshal(document)
	if err != nil {
		t.Fatalf("marshal: %v", err)
	}
	if err := os.WriteFile(manifestPath, data, 0o644); err != nil {
		t.Fatalf("write: %v", err)
	}

	report, err := VerifyFiles(context.Background(), dir, nil)
	if err != nil {
		t.Fatalf("VerifyFiles: %v", err)
	}
	if report.Status != StatusMismatch {
		t.Fatalf("status = %s, want mismatch", report.Status)
	}
	if !strings.Contains(report.Problems[0], "outside the installation") {
		t.Fatalf("unexpected problem: %s", report.Problems[0])
	}
}

func TestVerifyFilesWithoutARecordIsNotInstalled(t *testing.T) {
	dir := t.TempDir()
	report, err := VerifyFiles(context.Background(), dir, nil)
	if err != nil {
		t.Fatalf("VerifyFiles: %v", err)
	}
	if report.Status != StatusNotInstalled {
		t.Fatalf("status = %s, want not-installed", report.Status)
	}
}

func TestModJarRequiresExactlyOneNebulaJar(t *testing.T) {
	dir := t.TempDir()
	if _, err := ModJar(dir); err == nil {
		t.Fatal("a folder without mods/ must report an error")
	}
	writeFile(t, filepath.Join(dir, "mods", "NebulaClient-1.0.0.jar"), "one")
	found, err := ModJar(dir)
	if err != nil {
		t.Fatalf("ModJar: %v", err)
	}
	if filepath.Base(found) != "NebulaClient-1.0.0.jar" {
		t.Fatalf("unexpected jar: %s", found)
	}
	// Two Nebula jars are a half-finished update, not a choice to make silently.
	writeFile(t, filepath.Join(dir, "mods", "NebulaClient-1.1.0.jar"), "two")
	if _, err := ModJar(dir); err == nil {
		t.Fatal("two Nebula jars must be reported rather than picked from")
	}
}

func TestMarkerRoundTrip(t *testing.T) {
	dir := t.TempDir()
	if marker, err := ReadMarker(dir); err != nil || marker != nil {
		t.Fatalf("a missing record must read as (nil, nil), got (%v, %v)", marker, err)
	}
	want := Marker{Version: "1.2.3", Channel: "stable", Entrypoint: "Nebula.exe"}
	if err := WriteMarker(dir, want); err != nil {
		t.Fatalf("WriteMarker: %v", err)
	}
	got, err := ReadMarker(dir)
	if err != nil {
		t.Fatalf("ReadMarker: %v", err)
	}
	if got == nil || got.Version != want.Version || got.Entrypoint != want.Entrypoint {
		t.Fatalf("unexpected record: %+v", got)
	}
	if err := WriteMarker(dir, Marker{Channel: "stable"}); err != nil {
		t.Fatalf("WriteMarker: %v", err)
	}
	if _, err := ReadMarker(dir); err == nil {
		t.Fatal("a record without a version must be reported as corrupt")
	}
}

func TestFileManifestRejectsUnknownSchema(t *testing.T) {
	dir := t.TempDir()
	writeFile(t, filepath.Join(dir, "nebula-files.json"), `{"schema":9,"files":[]}`)
	if _, err := ReadFileManifest(dir); err == nil {
		t.Fatal("a newer manifest schema must be refused")
	}
}
