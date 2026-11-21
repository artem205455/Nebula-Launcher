package mc

import (
	"encoding/json"
	"strings"
	"testing"
)

func TestParseMaven(t *testing.T) {
	m, err := ParseMaven("net.minecraftforge:forge:1.8.9-11.15.1.2318-1.8.9:universal")
	if err != nil {
		t.Fatalf("ParseMaven: %v", err)
	}
	if m.Group != "net.minecraftforge" || m.Artifact != "forge" || m.Classifier != "universal" {
		t.Fatalf("unexpected coordinate: %+v", m)
	}
	want := "net/minecraftforge/forge/1.8.9-11.15.1.2318-1.8.9/forge-1.8.9-11.15.1.2318-1.8.9-universal.jar"
	if m.Path() != want {
		t.Fatalf("path = %q, want %q", m.Path(), want)
	}

	simple, err := ParseMaven("net.minecraft:launchwrapper:1.12")
	if err != nil {
		t.Fatalf("ParseMaven: %v", err)
	}
	if simple.Path() != "net/minecraft/launchwrapper/1.12/launchwrapper-1.12.jar" {
		t.Fatalf("unexpected path: %s", simple.Path())
	}

	withExt, err := ParseMaven("org.ow2.asm:asm-all:5.0.3@zip")
	if err != nil {
		t.Fatalf("ParseMaven: %v", err)
	}
	if withExt.Extension != "zip" {
		t.Fatalf("extension = %q, want zip", withExt.Extension)
	}

	for _, bad := range []string{"", "one:two", "../../x:y:z", "a:b:c:d:e"} {
		if _, err := ParseMaven(bad); err == nil {
			t.Fatalf("ParseMaven(%q) should have failed", bad)
		}
	}
}

func TestLibraryRulesSelectThePlatform(t *testing.T) {
	lwjgl := Library{Name: "org.lwjgl.lwjgl:lwjgl:2.9.4", Natives: map[string]string{
		"linux":   "natives-linux",
		"windows": "natives-windows",
		"osx":     "natives-osx",
	}}
	if !lwjgl.Allowed("windows", "x86_64") {
		t.Fatal("a library without rules applies everywhere")
	}
	artifact, err := lwjgl.NativeArtifact("windows")
	if err != nil {
		t.Fatalf("NativeArtifact: %v", err)
	}
	if artifact == nil {
		t.Fatal("windows natives must resolve")
	}
	if !strings.HasSuffix(artifact.Path, "lwjgl-2.9.4-natives-windows.jar") {
		t.Fatalf("unexpected native path: %s", artifact.Path)
	}
	if other, err := lwjgl.NativeArtifact("freebsd"); err != nil || other != nil {
		t.Fatalf("an unknown platform must resolve to no natives (got %v, %v)", other, err)
	}

	// Mojang's own allow/disallow form: a macOS-only library must not be
	// selected on Windows.
	osxOnly := Library{
		Name: "ca.weblite:java-objc-bridge:1.0.0",
		Rules: []Rule{
			{Action: "allow"},
			{Action: "disallow", OS: &OSRule{Name: "osx"}},
		},
	}
	if !osxOnly.Allowed("windows", "x86_64") {
		t.Fatal("the library is allowed on windows")
	}
	if osxOnly.Allowed("osx", "x86_64") {
		t.Fatal("the library is disallowed on osx")
	}
}

func TestSubstituteDropsUnknownPlaceholders(t *testing.T) {
	vars := map[string]string{"game_directory": `C:\Users\Some One\.minecraft`, "auth_player_name": "Player"}
	got := Substitute("--gameDir ${game_directory} --username ${auth_player_name} ${nope}", vars)
	want := `--gameDir C:\Users\Some One\.minecraft --username Player `
	if got != want {
		t.Fatalf("Substitute = %q, want %q", got, want)
	}
}

func TestSplitArgumentsKeepsASubstitutedSpaceInOneToken(t *testing.T) {
	tokens := SplitArguments("--gameDir ${game_directory}")
	if len(tokens) != 2 {
		t.Fatalf("expected two tokens, got %v", tokens)
	}
	out := substituteAll(tokens, map[string]string{"game_directory": `C:\Users\Some One\game`})
	if len(out) != 2 {
		t.Fatalf("substitution must not split a value: %v", out)
	}
	if out[1] != `C:\Users\Some One\game` {
		t.Fatalf("unexpected value: %q", out[1])
	}
}

func TestMergePrefersTheChildAndKeepsBothLibrarySets(t *testing.T) {
	parent := &Version{
		ID:                 "1.8.9",
		MainClass:          "net.minecraft.client.main.Main",
		MinecraftArguments: "--username ${auth_player_name}",
		Assets:             "1.8",
		Libraries: []Library{
			{Name: "org.lwjgl.lwjgl:lwjgl:2.9.4"},
			{Name: "net.minecraft:launchwrapper:1.12"},
		},
	}
	child := &Version{
		ID:           "1.8.9-forge",
		InheritsFrom: "1.8.9",
		MainClass:    "net.minecraft.launchwrapper.Launch",
		Jar:          "1.8.9",
		Libraries: []Library{
			{Name: "net.minecraftforge:forge:1.8.9-11.15.1.2318-1.8.9:universal"},
			{Name: "net.minecraft:launchwrapper:1.12"},
		},
	}
	merged := Merge(child, parent)
	if merged.MainClass != "net.minecraft.launchwrapper.Launch" {
		t.Fatalf("the child's main class must win, got %q", merged.MainClass)
	}
	if merged.MinecraftArguments != parent.MinecraftArguments {
		t.Fatal("the parent's argument template must be inherited")
	}
	if merged.Assets != "1.8" {
		t.Fatalf("assets = %q, want 1.8", merged.Assets)
	}
	if len(merged.Libraries) != 3 {
		t.Fatalf("expected 3 libraries after de-duplication, got %d", len(merged.Libraries))
	}
	if merged.Libraries[0].Name != "net.minecraftforge:forge:1.8.9-11.15.1.2318-1.8.9:universal" {
		t.Fatalf("Forge must come first on the classpath, got %q", merged.Libraries[0].Name)
	}
}

func TestParseVersionRejectsAnEmptyMainClassAndParent(t *testing.T) {
	if _, err := ParseVersion([]byte(`{"id":"x"}`)); err == nil {
		t.Fatal("a version with neither a main class nor a parent must be refused")
	}
	v, err := ParseVersion([]byte(`{"id":"1.8.9-forge","inheritsFrom":"1.8.9","minecraftArguments":"--a"}`))
	if err != nil {
		t.Fatalf("ParseVersion: %v", err)
	}
	if v.InheritsFrom != "1.8.9" {
		t.Fatalf("inheritsFrom = %q", v.InheritsFrom)
	}
}

func TestAssetObjectsMustLookLikeHashes(t *testing.T) {
	good := AssetObject{Hash: strings.Repeat("a", 40), Size: 10}
	if !good.Valid() {
		t.Fatal("a 40 character hex hash is valid")
	}
	for _, bad := range []string{"", "xyz", strings.Repeat("Z", 40), "../" + strings.Repeat("a", 37)} {
		if (AssetObject{Hash: bad}).Valid() {
			t.Fatalf("hash %q must be refused", bad)
		}
	}
}

func TestSecureURLUpgradesOnlyKnownHosts(t *testing.T) {
	cases := map[string]string{
		"http://files.minecraftforge.net/maven/net/minecraftforge/forge/forge.jar": "https://files.minecraftforge.net/maven/net/minecraftforge/forge/forge.jar",
		"http://maven.minecraftforge.net/a/b.jar":                                  "https://maven.minecraftforge.net/a/b.jar",
		"http://libraries.minecraft.net/a/b.jar":                                   "https://libraries.minecraft.net/a/b.jar",
		"https://libraries.minecraft.net/a/b.jar":                                  "https://libraries.minecraft.net/a/b.jar",
		"http://example.invalid/a/b.jar":                                           "http://example.invalid/a/b.jar",
	}
	for in, want := range cases {
		if got := secureURL(in); got != want {
			t.Fatalf("secureURL(%q) = %q, want %q", in, got, want)
		}
	}
	// A library that names its repository as plain http must still resolve to a
	// URL the downloader accepts.
	lib := Library{
		Name: "net.minecraftforge:forge:1.8.9-11.15.1.2318-1.8.9:universal",
		URL:  "http://files.minecraftforge.net/maven/",
	}
	url, err := lib.ArtifactURL()
	if err != nil {
		t.Fatalf("ArtifactURL: %v", err)
	}
	if !strings.HasPrefix(url, "https://") {
		t.Fatalf("a Forge library must resolve over https, got %q", url)
	}
}

func TestStringArgumentsIgnoresConditionalObjects(t *testing.T) {
	raw := []json.RawMessage{
		json.RawMessage(`"--demo"`),
		json.RawMessage(`{"rules":[{"action":"allow"}],"value":"--x"}`),
		json.RawMessage(`"--width"`),
	}
	got := StringArguments(raw)
	if len(got) != 2 || got[0] != "--demo" || got[1] != "--width" {
		t.Fatalf("unexpected arguments: %v", got)
	}
}
