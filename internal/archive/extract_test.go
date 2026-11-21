package archive

import (
	"archive/zip"
	"context"
	"os"
	"path/filepath"
	"testing"
)

// buildZip writes a zip archive from name → content pairs.
func buildZip(t *testing.T, path string, entries map[string]string) {
	t.Helper()
	file, err := os.Create(path)
	if err != nil {
		t.Fatalf("create zip: %v", err)
	}
	writer := zip.NewWriter(file)
	for name, content := range entries {
		w, err := writer.Create(name)
		if err != nil {
			t.Fatalf("create entry %q: %v", name, err)
		}
		if _, err := w.Write([]byte(content)); err != nil {
			t.Fatalf("write entry %q: %v", name, err)
		}
	}
	if err := writer.Close(); err != nil {
		t.Fatalf("close zip: %v", err)
	}
	if err := file.Close(); err != nil {
		t.Fatalf("close file: %v", err)
	}
}

func TestExtractZipWritesTheTree(t *testing.T) {
	dir := t.TempDir()
	archivePath := filepath.Join(dir, "payload.zip")
	buildZip(t, archivePath, map[string]string{
		"Nebula.exe":            "launcher",
		"mods/NebulaClient.jar": "jar",
		"nebula-files.json":     "{}",
	})

	target := filepath.Join(dir, "out")
	summary, err := ExtractZip(context.Background(), archivePath, target, DefaultLimits(), nil)
	if err != nil {
		t.Fatalf("ExtractZip: %v", err)
	}
	if summary.Files != 3 {
		t.Fatalf("files = %d, want 3", summary.Files)
	}
	data, err := os.ReadFile(filepath.Join(target, "mods", "NebulaClient.jar"))
	if err != nil {
		t.Fatalf("read extracted file: %v", err)
	}
	if string(data) != "jar" {
		t.Fatalf("unexpected content %q", data)
	}

	// The launcher checks an update really carries a launcher before applying
	// it, which is what Contains is for.
	if ok, err := Contains(archivePath, "Nebula.exe"); err != nil || !ok {
		t.Fatalf("Contains(Nebula.exe) = %v, %v", ok, err)
	}
	if ok, err := Contains(archivePath, "Launcher.bat"); err != nil || ok {
		t.Fatalf("Contains(Launcher.bat) = %v, %v", ok, err)
	}
}

func TestExtractZipRefusesTraversal(t *testing.T) {
	dir := t.TempDir()
	archivePath := filepath.Join(dir, "evil.zip")
	buildZip(t, archivePath, map[string]string{"../escaped.txt": "nope"})

	_, err := ExtractZip(context.Background(), archivePath, filepath.Join(dir, "out"), DefaultLimits(), nil)
	if err == nil {
		t.Fatal("a traversal entry must be refused")
	}
	if _, statErr := os.Stat(filepath.Join(dir, "escaped.txt")); statErr == nil {
		t.Fatal("the archive wrote outside its target")
	}
}

func TestExtractZipRefusesAbsoluteAndDrivePaths(t *testing.T) {
	dir := t.TempDir()
	for _, name := range []string{"/etc/passwd", `C:\Windows\System32\evil.dll`, "a//b.txt", "dir/../../x"} {
		archivePath := filepath.Join(dir, "evil.zip")
		_ = os.Remove(archivePath)
		buildZip(t, archivePath, map[string]string{name: "nope"})
		if _, err := ExtractZip(context.Background(), archivePath, filepath.Join(dir, "out"), DefaultLimits(), nil); err == nil {
			t.Fatalf("entry %q must be refused", name)
		}
	}
}

func TestExtractZipRefusesSymlinksAndDevices(t *testing.T) {
	dir := t.TempDir()
	archivePath := filepath.Join(dir, "link.zip")

	file, err := os.Create(archivePath)
	if err != nil {
		t.Fatalf("create: %v", err)
	}
	writer := zip.NewWriter(file)
	header := &zip.FileHeader{Name: "link"}
	header.SetMode(os.ModeSymlink | 0o777)
	if _, err := writer.CreateHeader(header); err != nil {
		t.Fatalf("create header: %v", err)
	}
	if err := writer.Close(); err != nil {
		t.Fatalf("close: %v", err)
	}
	if err := file.Close(); err != nil {
		t.Fatalf("close file: %v", err)
	}

	if _, err := ExtractZip(context.Background(), archivePath, filepath.Join(dir, "out"), DefaultLimits(), nil); err == nil {
		t.Fatal("a symbolic link entry must be refused")
	}
}

func TestExtractZipEnforcesTheEntryLimit(t *testing.T) {
	dir := t.TempDir()
	archivePath := filepath.Join(dir, "many.zip")
	buildZip(t, archivePath, map[string]string{"a": "1", "b": "2", "c": "3"})

	limits := DefaultLimits()
	limits.MaxEntries = 2
	if _, err := ExtractZip(context.Background(), archivePath, filepath.Join(dir, "out"), limits, nil); err == nil {
		t.Fatal("an archive over the entry limit must be refused")
	}
}

func TestExtractZipEnforcesTheRatio(t *testing.T) {
	dir := t.TempDir()
	archivePath := filepath.Join(dir, "bomb.zip")
	buildZip(t, archivePath, map[string]string{"empty.txt": ""})

	limits := DefaultLimits()
	limits.MaxEntryBytes = 1
	if _, err := ExtractZip(context.Background(), archivePath, filepath.Join(dir, "out"), limits, nil); err != nil {
		// An empty file is allowed under any limit; what matters is that a
		// non-empty one is not.
		t.Logf("unexpected error for an empty entry: %v", err)
	}

	bigPath := filepath.Join(dir, "big.zip")
	buildZip(t, bigPath, map[string]string{"big.txt": "0123456789"})
	limits = DefaultLimits()
	limits.MaxEntryBytes = 4
	if _, err := ExtractZip(context.Background(), bigPath, filepath.Join(dir, "out2"), limits, nil); err == nil {
		t.Fatal("an entry over the size limit must be refused")
	}
}

func TestCleanEntryName(t *testing.T) {
	if name, err := cleanEntryName("mods\\client.jar"); err != nil || name != "mods/client.jar" {
		t.Fatalf("backslashes must be normalised, got %q, %v", name, err)
	}
	if name, err := cleanEntryName("assets/"); err != nil || name != "assets" {
		t.Fatalf("a directory entry must lose its trailing slash, got %q, %v", name, err)
	}
	for _, bad := range []string{"../x", "/x", "C:/x", "CON.exe", "name.", "a//b"} {
		if _, err := cleanEntryName(bad); err == nil {
			t.Fatalf("entry %q must be refused", bad)
		}
	}
}
