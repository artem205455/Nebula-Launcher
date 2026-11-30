package optifine

import (
	"archive/zip"
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// optiFineJar builds a jar that looks like OptiFine's own: its package and a
// class, and no Minecraft class.
func optiFineJar(t *testing.T) []byte {
	t.Helper()
	var buf bytes.Buffer
	writer := zip.NewWriter(&buf)
	for _, name := range []string{"net/optifine/Config.class", "META-INF/MANIFEST.MF"} {
		entry, err := writer.Create(name)
		if err != nil {
			t.Fatalf("zip: %v", err)
		}
		if _, err := entry.Write([]byte("bytes")); err != nil {
			t.Fatalf("zip: %v", err)
		}
	}
	if err := writer.Close(); err != nil {
		t.Fatalf("zip: %v", err)
	}
	return buf.Bytes()
}

// gameJar builds a jar that carries the game: installing it as a mod would
// replace Minecraft, which Forge must never accept.
func gameJar(t *testing.T) []byte {
	t.Helper()
	var buf bytes.Buffer
	writer := zip.NewWriter(&buf)
	entry, err := writer.Create("net/minecraft/client/Minecraft.class")
	if err != nil {
		t.Fatalf("zip: %v", err)
	}
	if _, err := entry.Write([]byte("bytes")); err != nil {
		t.Fatalf("zip: %v", err)
	}
	if err := writer.Close(); err != nil {
		t.Fatalf("zip: %v", err)
	}
	return buf.Bytes()
}

func writeSource(t *testing.T, dir, name string, raw []byte) string {
	t.Helper()
	path := filepath.Join(dir, name)
	if err := os.WriteFile(path, raw, 0o644); err != nil {
		t.Fatalf("write %s: %v", name, err)
	}
	return path
}

// TestResolveFindsTheBuildForTheVersion pins the two answers: the table for a
// version this launcher knows, and the player's own file when it is newer.
func TestResolveFindsTheBuildForTheVersion(t *testing.T) {
	build, err := Resolve("1.8.9", "")
	if err != nil {
		t.Fatalf("Resolve: %v", err)
	}
	if build.File != "OptiFine_1.8.9_HD_U_M5.jar" || build.Version != "M5" {
		t.Fatalf("build = %+v", build)
	}
	if build.PageURL != PageURL {
		t.Fatalf("page = %q, want the official page", build.PageURL)
	}

	if _, err := Resolve("1.16.5", ""); !errors.Is(err, ErrNoBuild) {
		t.Fatalf("an unknown version answered %v, want ErrNoBuild", err)
	}
	if _, err := Resolve("", ""); !errors.Is(err, ErrNoBuild) {
		t.Fatalf("an empty version answered %v, want ErrNoBuild", err)
	}

	dir := t.TempDir()
	newer := writeSource(t, dir, "OptiFine_1.8.9_HD_U_M6.jar", nil)
	build, err = Resolve("1.8.9", newer)
	if err != nil {
		t.Fatalf("Resolve: %v", err)
	}
	if build.Version != "M6" || build.File != "OptiFine_1.8.9_HD_U_M6.jar" {
		t.Fatalf("build = %+v", build)
	}

	other := writeSource(t, dir, "OptiFine_1.16.5_HD_U_G9.jar", nil)
	if _, err := Resolve("1.8.9", other); !errors.Is(err, ErrSourceVersion) {
		t.Fatalf("a file for another version answered %v, want ErrSourceVersion", err)
	}
	notOptiFine := writeSource(t, dir, "optifine.zip", nil)
	if _, err := Resolve("1.8.9", notOptiFine); !errors.Is(err, ErrSourceNotOptiFine) {
		t.Fatalf("a file that is not named like OptiFine answered %v", err)
	}
}

// TestInstallCopiesOnceAndNeverAgain pins the promise that a verified install
// is not downloaded or copied twice.
func TestInstallCopiesOnceAndNeverAgain(t *testing.T) {
	dir := t.TempDir()
	mods := filepath.Join(dir, "mods")
	record := filepath.Join(dir, ".nebula", RecordFile)
	source := writeSource(t, dir, "OptiFine_1.8.9_HD_U_M5.jar", optiFineJar(t))

	opts := Options{
		MinecraftVersion: "1.8.9",
		ModsDir:          mods,
		RecordPath:       record,
		SourcePath:       source,
		Now:              func() time.Time { return time.Date(2026, 11, 30, 12, 0, 0, 0, time.UTC) },
	}
	result, err := Install(context.Background(), opts)
	if err != nil {
		t.Fatalf("Install: %v", err)
	}
	if !result.Copied {
		t.Fatal("the first install must copy the file")
	}
	if _, err := os.Stat(filepath.Join(mods, "OptiFine_1.8.9_HD_U_M5.jar")); err != nil {
		t.Fatalf("the jar is not in mods/: %v", err)
	}
	installed, ok := Installed(record, mods)
	if !ok || installed.Version != "M5" {
		t.Fatalf("the record does not prove the install: %+v", installed)
	}

	// The second run is given no file at all: a verified install is enough.
	opts.SourcePath = ""
	again, err := Install(context.Background(), opts)
	if err != nil {
		t.Fatalf("a second install must not need the file: %v", err)
	}
	if again.Copied {
		t.Fatal("the second install copied the file again")
	}

	// A file that changed is not an install any more, and the next run must
	// need the source rather than trusting the record.
	target := filepath.Join(mods, "OptiFine_1.8.9_HD_U_M5.jar")
	if err := os.WriteFile(target, []byte("tampered"), 0o644); err != nil {
		t.Fatalf("write: %v", err)
	}
	if _, ok := Installed(record, mods); ok {
		t.Fatal("a tampered jar must not be reported as installed")
	}
	if _, err := Install(context.Background(), opts); !errors.Is(err, ErrSourceRequired) {
		t.Fatalf("a tampered install answered %v, want ErrSourceRequired", err)
	}
}

// TestInstallRefusesWhatIsNotTheRightFile pins the refusals: no source, the
// wrong file, a changed digest and the game's own jar.
func TestInstallRefusesWhatIsNotTheRightFile(t *testing.T) {
	dir := t.TempDir()
	mods := filepath.Join(dir, "mods")
	record := filepath.Join(dir, ".nebula", RecordFile)

	base := Options{MinecraftVersion: "1.8.9", ModsDir: mods, RecordPath: record}
	if _, err := Install(context.Background(), base); !errors.Is(err, ErrSourceRequired) {
		t.Fatalf("a call without a file answered %v, want ErrSourceRequired", err)
	}
	if _, err := Install(context.Background(), Options{MinecraftVersion: "1.8.9"}); !errors.Is(err, ErrNoModsDir) {
		t.Fatalf("a call without a mods folder answered %v, want ErrNoModsDir", err)
	}

	game := writeSource(t, dir, "OptiFine_1.8.9_HD_U_M5.jar", gameJar(t))
	base.SourcePath = game
	if _, err := Install(context.Background(), base); !errors.Is(err, ErrSourceNotOptiFine) {
		t.Fatalf("the game's own jar answered %v, want ErrSourceNotOptiFine", err)
	}
	if _, err := os.Stat(filepath.Join(mods, "OptiFine_1.8.9_HD_U_M5.jar")); err == nil {
		t.Fatal("a refused file must not be written into mods/")
	}

	// A digest this launcher knows is a check; a file that does not match it
	// is refused, and the bytes that changed are what says so.
	original := catalog
	t.Cleanup(func() { catalog = original })
	sum := sha256.Sum256(optiFineJar(t))
	catalog = []Build{{
		MinecraftVersion: "1.8.9",
		Version:          "M5",
		File:             "OptiFine_1.8.9_HD_U_M5.jar",
		SHA256:           hex.EncodeToString(sum[:]),
		PageURL:          PageURL,
	}}
	wrong := writeSource(t, dir, "OptiFine_1.8.9_HD_U_M5.jar", optiFineJarWithExtraByte(t))
	base.SourcePath = wrong
	if _, err := Install(context.Background(), base); !errors.Is(err, ErrDigest) {
		t.Fatalf("a changed file answered %v, want ErrDigest", err)
	}

	good := writeSource(t, dir, "OptiFine_1.8.9_HD_U_M5.jar", optiFineJar(t))
	base.SourcePath = good
	if _, err := Install(context.Background(), base); err != nil {
		t.Fatalf("the matching file must install: %v", err)
	}
}

// optiFineJarWithExtraByte is the same jar with one byte appended: a file that
// is not the one the digest names.
func optiFineJarWithExtraByte(t *testing.T) []byte {
	t.Helper()
	return append(optiFineJar(t), 0x00)
}

// TestRemoveTakesOutOnlyWhatTheLauncherPutThere pins the boundary: the record
// names one file, and a file the player added by hand is not that file.
func TestRemoveTakesOutOnlyWhatTheLauncherPutThere(t *testing.T) {
	dir := t.TempDir()
	mods := filepath.Join(dir, "mods")
	record := filepath.Join(dir, ".nebula", RecordFile)
	source := writeSource(t, dir, "OptiFine_1.8.9_HD_U_M5.jar", optiFineJar(t))

	if _, err := Install(context.Background(), Options{
		MinecraftVersion: "1.8.9",
		ModsDir:          mods,
		RecordPath:       record,
		SourcePath:       source,
	}); err != nil {
		t.Fatalf("Install: %v", err)
	}
	hand := filepath.Join(mods, "OptiFine_1.8.9_HD_U_L5.jar")
	if err := os.WriteFile(hand, optiFineJar(t), 0o644); err != nil {
		t.Fatalf("write: %v", err)
	}

	removed, err := Remove(record, mods)
	if err != nil {
		t.Fatalf("Remove: %v", err)
	}
	if !removed {
		t.Fatal("the installed file must be removed")
	}
	if _, err := os.Stat(hand); err != nil {
		t.Fatalf("a file the launcher did not install was removed: %v", err)
	}
	if _, ok := Installed(record, mods); ok {
		t.Fatal("the record must be gone")
	}
	if removed, err := Remove(record, mods); err != nil || removed {
		t.Fatalf("a second remove answered %t / %v", removed, err)
	}
}

// TestEveryBuildIsForTheVersionItNames pins the shipped table: a row that
// disagrees with its own file name would install the wrong OptiFine.
func TestEveryBuildIsForTheVersionItNames(t *testing.T) {
	if len(Catalog()) == 0 {
		t.Fatal("the catalog is empty: no version could resolve")
	}
	for _, build := range Catalog() {
		version, fileVersion, ok := parseName(build.File)
		if !ok {
			t.Fatalf("%q is not an official OptiFine file name", build.File)
		}
		if version != build.MinecraftVersion {
			t.Fatalf("%q names Minecraft %s, the row says %s", build.File, version, build.MinecraftVersion)
		}
		if !strings.EqualFold(fileVersion, build.Version) {
			t.Fatalf("%q names build %s, the row says %s", build.File, fileVersion, build.Version)
		}
		if build.PageURL != PageURL {
			t.Fatalf("%q does not name the official page", build.File)
		}
	}
}
