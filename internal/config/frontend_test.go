package config

// These tests bind the window to the launcher: index.html and app.js are hand
// written, so a renamed element, a control that calls a method nobody bound, or
// a section that quietly disappeared would otherwise surface only on a user's
// machine. They are not a screenshot test: what they prove is that every
// control is wired to a real method, and that every element the script uses
// exists exactly once.

import (
	"go/ast"
	"go/parser"
	"go/token"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"testing"
)

var (
	htmlID        = regexp.MustCompile(`id="([^"]+)"`)
	// jsLookup is a bare id and only a bare id. The script also selects groups
	// of controls with $$("#container [data-x]"); the id in such a selector is
	// the container, which the same test checks by itself, and the rest of the
	// selector is not one.
	jsLookup      = regexp.MustCompile(`\$\("#([A-Za-z0-9_.-]+)"\)`)
	htmlIconUse   = regexp.MustCompile(`href="#i-([a-z-]+)"`)
	jsIcon        = regexp.MustCompile(`icon\("([a-z-]+)"\)`)
	jsRowIcon     = regexp.MustCompile(`versionsRow\("([a-z-]+)"`)
	jsBackendCall = regexp.MustCompile(`call\("([A-Za-z]+)"`)
	externalURL   = regexp.MustCompile(`https?://`)
)

// readFrontend reads one of the three files the window is made of.
func readFrontend(t *testing.T, name string) string {
	t.Helper()
	data, err := os.ReadFile(filepath.Join("..", "..", "frontend", "dist", name))
	if err != nil {
		t.Fatalf("frontend/dist/%s: %v", name, err)
	}
	return string(data)
}

// TestTheWindowHasEveryPage pins the navigation: seven sections, each one a
// page in the document, so a tab cannot point at a page that does not exist.
// The sidebar shows the five a player uses — Home, Versions, Servers, Skins,
// Settings — and the two that explain the product hang off it.
func TestTheWindowHasEveryPage(t *testing.T) {
	html := readFrontend(t, "index.html")
	for _, page := range []string{"home", "versions", "servers", "skins", "settings", "news", "about"} {
		if !strings.Contains(html, `data-page="`+page+`"`) {
			t.Fatalf("index.html has no %q page", page)
		}
		if !strings.Contains(html, `id="page-`+page+`"`) {
			t.Fatalf("index.html has no element #page-%s", page)
		}
	}
	// The sidebar's own five, so a page that exists but cannot be reached is a
	// page the player does not have.
	for _, page := range []string{"home", "versions", "servers", "skins", "settings"} {
		if !strings.Contains(html, `class="nav-item is-active" type="button" role="tab" data-page="`+page+`"`) &&
			!strings.Contains(html, `class="nav-item" type="button" role="tab" data-page="`+page+`"`) {
			t.Fatalf("the sidebar has no %q tab", page)
		}
	}
	// Settings are a rail of categories, and every one of them has a panel.
	for _, tab := range []string{"game", "performance", "launch", "interface", "account", "launcher", "advanced"} {
		if !strings.Contains(html, `data-settings-tab="`+tab+`"`) {
			t.Fatalf("index.html has no %q settings category", tab)
		}
		if !strings.Contains(html, `data-settings-panel="`+tab+`"`) {
			t.Fatalf("index.html has no %q settings panel", tab)
		}
	}
}

// TestEveryElementTheScriptUsesExists reads every #id the script looks up and
// proves the document defines it exactly once.
func TestEveryElementTheScriptUsesExists(t *testing.T) {
	html := readFrontend(t, "index.html")
	js := readFrontend(t, "app.js")

	ids := map[string]bool{}
	for _, match := range htmlID.FindAllStringSubmatch(html, -1) {
		if ids[match[1]] {
			t.Fatalf("index.html defines id %q twice", match[1])
		}
		ids[match[1]] = true
	}
	if len(ids) < 40 {
		t.Fatalf("index.html defines only %d ids; that is not the launcher's window", len(ids))
	}

	for _, match := range jsLookup.FindAllStringSubmatch(js, -1) {
		if !ids[match[1]] {
			t.Fatalf("app.js looks up #%s, which index.html does not define", match[1])
		}
	}

	// The icon sprite: every mark the script or the document uses is a symbol
	// in the sprite, so no button renders as an empty box.
	symbols := map[string]bool{}
	for name := range ids {
		if strings.HasPrefix(name, "i-") {
			symbols[name] = true
		}
	}
	for _, match := range htmlIconUse.FindAllStringSubmatch(html, -1) {
		if !symbols["i-"+match[1]] {
			t.Fatalf("index.html uses the icon %q, which the sprite does not define", match[1])
		}
	}
	for _, pattern := range []*regexp.Regexp{jsIcon, jsRowIcon} {
		for _, match := range pattern.FindAllStringSubmatch(js, -1) {
			if !symbols["i-"+match[1]] {
				t.Fatalf("app.js draws the icon %q, which the sprite does not define", match[1])
			}
		}
	}
}

// TestEveryControlCallsABoundMethod proves that the window's controls are
// wired to real methods of the launcher and that no feature was dropped from
// the window: a button whose method is not bound is a button that throws, and a
// method the window never calls is a feature the player cannot reach.
func TestEveryControlCallsABoundMethod(t *testing.T) {
	js := readFrontend(t, "app.js")
	methods := boundMethods(t)

	called := map[string]bool{}
	for _, match := range jsBackendCall.FindAllStringSubmatch(js, -1) {
		called[match[1]] = true
		if !methods[match[1]] {
			t.Fatalf("app.js calls %s, which is not a method of *App in app.go", match[1])
		}
	}

	// The whole lifecycle, not a subset of it. A redesign that drops one of
	// these from the window has dropped a feature.
	required := []string{
		"Bootstrap", "Refresh", "Start", "Cancel", "ForceStart",
		"InstallClient", "UpdateLauncher", "CheckIntegrity",
		"CheckClientUpdates", "CheckLauncherUpdates",
		"SignIn", "CancelSignIn", "SignOut", "SwitchAccount", "RefreshAccount",
		"SetMemory", "SetGameDir", "SetLanguage", "PickGameDir",
		"OpenFolder", "Minimise", "ToggleMaximise", "QuitApp",
		// The installation, the game window and the favourites: the three
		// pages that were added with this window.
		"SetMode", "SetWindow", "SetJVMArgs", "SetAnimations",
		"OpenOptiFinePage", "PickOptiFineFile", "PrepareProfile", "RemoveProfile",
		"ServersAdd", "ServersRemove", "ServersRefresh",
		// The launcher's own connection to Nebula Skins.
		"SkinsConnect", "SkinsCancel", "SkinsDisconnect", "SkinsRefresh",
		"UploadSkin", "DeleteSkin",
	}
	for _, name := range required {
		if !methods[name] {
			t.Fatalf("app.go does not bind %s", name)
		}
		if !called[name] {
			t.Fatalf("the window never calls %s, so that control was lost", name)
		}
	}
}

// boundMethods lists the exported methods of *App in app.go.
func boundMethods(t *testing.T) map[string]bool {
	t.Helper()
	file, err := parser.ParseFile(token.NewFileSet(), filepath.Join("..", "..", "app.go"), nil, 0)
	if err != nil {
		t.Fatalf("app.go: %v", err)
	}
	methods := map[string]bool{}
	for _, decl := range file.Decls {
		fn, ok := decl.(*ast.FuncDecl)
		if !ok || fn.Recv == nil || len(fn.Recv.List) != 1 {
			continue
		}
		pointer, ok := fn.Recv.List[0].Type.(*ast.StarExpr)
		if !ok {
			continue
		}
		receiver, ok := pointer.X.(*ast.Ident)
		if !ok || receiver.Name != "App" || !fn.Name.IsExported() {
			continue
		}
		methods[fn.Name.Name] = true
	}
	if len(methods) < 20 {
		t.Fatalf("app.go binds only %d methods; that is not the launcher", len(methods))
	}
	return methods
}

// TestTheWindowUsesTheRealLogoOnly pins the mark and the palette: the original
// PNG everywhere (titlebar, sidebar, hero, favicon), no violet SVG, no external
// stylesheet, and the brand colours the installer and the site use.
func TestTheWindowUsesTheRealLogoOnly(t *testing.T) {
	html := readFrontend(t, "index.html")
	js := readFrontend(t, "app.js")
	css := readFrontend(t, "styles.css")

	for name, page := range map[string]string{"index.html": html, "app.js": js, "styles.css": css} {
		if strings.Contains(page, "logo.svg") {
			t.Fatalf("%s still uses the violet logo.svg; the launcher ships logo.png only", name)
		}
		// Bootstrap itself, not the launcher's own Bootstrap() method: a
		// framework's stylesheet or bundle is what this refuses.
		lowered := strings.ToLower(page)
		if strings.Contains(lowered, "bootstrap.min") || strings.Contains(lowered, "bootstrap@") ||
			strings.Contains(lowered, "bootstrap.bundle") {
			t.Fatalf("%s pulls in Bootstrap; the window is hand written", name)
		}
	}
	if !strings.Contains(html, `href="logo.png"`) {
		t.Fatal("index.html does not use logo.png as its icon")
	}
	if got := strings.Count(html, `src="logo.png"`); got < 3 {
		t.Fatalf("index.html uses the logo %d times; the titlebar, the sidebar and the hero carry it", got)
	}
	for _, want := range []string{
		"--bg: #0a0e16",
		"--panel: #101722",
		"--text: #edf2f8",
		"--muted: #9aa7b8",
		"--blue: #168cff",
		"--blue-bright: #35b8ff",
		"--line: rgba(173, 198, 228, 0.14)",
	} {
		if !strings.Contains(css, want) {
			t.Fatalf("styles.css does not define %q", want)
		}
	}
	if strings.Contains(css, "#8b5cf6") || strings.Contains(css, "#a855f7") {
		t.Fatal("styles.css still carries the violet palette")
	}
}

// TestTheWindowWorksOffline proves the window needs no network and honours
// reduced motion: a launcher that loads a stylesheet from a CDN is a launcher
// that shows an unstyled window on a machine with no connection.
func TestTheWindowWorksOffline(t *testing.T) {
	for _, name := range []string{"index.html", "app.js", "styles.css"} {
		if match := externalURL.FindString(readFrontend(t, name)); match != "" {
			t.Fatalf("%s loads %s; the window must not need the network", name, match)
		}
	}
	css := readFrontend(t, "styles.css")
	if !strings.Contains(css, "prefers-reduced-motion") {
		t.Fatal("styles.css does not honour prefers-reduced-motion")
	}
}
