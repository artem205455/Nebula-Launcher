package mc

import (
	"path/filepath"
	"testing"
)

// TestRemovableProfileIsOnlyTheVersionFolder pins what removing the
// installation may delete: the one folder the preparation wrote, one level
// below versions/, and nothing else in the game folder.
func TestRemovableProfileIsOnlyTheVersionFolder(t *testing.T) {
	root := t.TempDir()

	target, err := RemovableProfile(root)
	if err != nil {
		t.Fatalf("RemovableProfile(%q): %v", root, err)
	}
	want := filepath.Join(root, "versions", "1.8.9-forge")
	if target != want {
		t.Fatalf("RemovableProfile = %q, want %q", target, want)
	}
	if got := filepath.Dir(target); got != filepath.Join(root, "versions") {
		t.Fatalf("the profile's parent is %q, want versions/", got)
	}
	if got := filepath.Dir(filepath.Dir(target)); got != root {
		t.Fatalf("the profile is not a folder inside the game folder: %q", got)
	}
	// Nothing above the profile is ever the target: a world, a mod and the
	// client's settings all live beside versions/, not inside it.
	for _, keep := range []string{"saves", "mods", "screenshots", "config"} {
		if target == filepath.Join(root, keep) {
			t.Fatalf("the profile is %q", keep)
		}
	}
}

// TestRemovableProfileRefusesWhatItCannotBound proves a game folder the
// launcher cannot place is a refusal rather than a deletion.
func TestRemovableProfileRefusesWhatItCannotBound(t *testing.T) {
	for _, gameDir := range []string{"", "   ", "relative/game", ".", "..", `\versions`} {
		target, err := RemovableProfile(gameDir)
		if err == nil {
			t.Fatalf("RemovableProfile(%q) = %q, want a refusal", gameDir, target)
		}
		if target != "" {
			t.Fatalf("RemovableProfile(%q) answered %q along with the refusal", gameDir, target)
		}
	}
}

// TestRemovableProfileLivesUnderOneVersionFolder proves the answer never names
// the versions folder itself: deleting it would take every other installation
// with it.
func TestRemovableProfileLivesUnderOneVersionFolder(t *testing.T) {
	root := t.TempDir()
	target, err := RemovableProfile(root)
	if err != nil {
		t.Fatalf("RemovableProfile: %v", err)
	}
	if target == filepath.Join(root, "versions") {
		t.Fatal("the profile is the versions folder itself")
	}
	if target == root {
		t.Fatal("the profile is the game folder itself")
	}
}
