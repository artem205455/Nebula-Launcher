package config

import (
	"bytes"
	"encoding/json"
	"image"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

// TestTheIconHookRunsFromTheProjectRoot pins the one thing that made Nebula.exe
// wear the Wails W: a preBuildHook that changed directory above the project,
// so the icon command never ran and Wails drew its own mark in the absence of
// an ICO.
func TestTheIconHookRunsFromTheProjectRoot(t *testing.T) {
	raw, err := os.ReadFile(filepath.Join("..", "..", "wails.json"))
	if err != nil {
		t.Fatalf("wails.json: %v", err)
	}
	var doc struct {
		PreBuildHooks map[string]string `json:"preBuildHooks"`
	}
	if err := json.Unmarshal(raw, &doc); err != nil {
		t.Fatalf("wails.json is not valid JSON: %v", err)
	}
	hook, ok := doc.PreBuildHooks["windows/*"]
	if !ok {
		t.Fatal("wails.json has no windows preBuildHook: Wails would draw its own icon")
	}
	for _, want := range []string{
		"./cmd/nebula-icon",
		"-src frontend/dist/logo.png",
		"-out build/windows/icon.ico",
		"-appicon build/appicon.png",
	} {
		if !strings.Contains(hook, want) {
			t.Fatalf("the hook does not name %q:\n%s", want, hook)
		}
	}
	if strings.Contains(hook, "-C ..") || strings.Contains(hook, "../..") {
		t.Fatalf("the hook changes directory above the project, so it cannot run:\n%s", hook)
	}
}

// TestTheLogoIsAMarkTheBuildCanUse pins the file the hook reads: it is a PNG,
// and it is the same file the window shows.
func TestTheLogoIsAMarkTheBuildCanUse(t *testing.T) {
	path := filepath.Join("..", "..", "frontend", "dist", "logo.png")
	raw, err := os.ReadFile(path)
	if err != nil {
		t.Fatalf("frontend/dist/logo.png: %v", err)
	}
	if len(raw) < 64 {
		t.Fatalf("frontend/dist/logo.png is only %d bytes", len(raw))
	}
	img, format, err := image.DecodeConfig(bytes.NewReader(raw))
	if err != nil || format != "png" {
		t.Fatalf("frontend/dist/logo.png is not a PNG: %v", err)
	}
	if img.Width < 64 || img.Height < 64 {
		t.Fatalf("the mark is %d×%d, too small for an ICO", img.Width, img.Height)
	}
	if img.Width != img.Height {
		t.Fatalf("the mark is %d×%d, and Wails reads a square appicon", img.Width, img.Height)
	}
}

// TestTheWindowDoesNotReferenceTheWailsMark pins that nothing in the built
// frontend asks for the Wails icon: the only mark is the Nebula one.
func TestTheWindowDoesNotReferenceTheWailsMark(t *testing.T) {
	entries, err := os.ReadDir(filepath.Join("..", "..", "frontend", "dist"))
	if err != nil {
		t.Fatalf("frontend/dist: %v", err)
	}
	for _, entry := range entries {
		if entry.IsDir() || !strings.HasSuffix(entry.Name(), ".html") {
			continue
		}
		raw, err := os.ReadFile(filepath.Join("..", "..", "frontend", "dist", entry.Name()))
		if err != nil {
			t.Fatalf("read %s: %v", entry.Name(), err)
		}
		text := strings.ToLower(string(raw))
		if strings.Contains(text, "wails.io") && strings.Contains(text, "logo") {
			t.Fatalf("%s still points at the Wails mark", entry.Name())
		}
	}
}
