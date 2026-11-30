package settings

import "testing"

// TestClampMemory pins the range the window offers: a value outside it is
// clamped rather than handed to the JVM, which refuses a heap it cannot take.
func TestClampMemory(t *testing.T) {
	cases := map[int]int{
		0:      DefaultMemoryMB,
		-1:     DefaultMemoryMB,
		512:    1024,
		2048:   2048,
		16384:  16384,
		32768:  16384,
		12345:  12345,
	}
	for in, want := range cases {
		if got := ClampMemory(in); got != want {
			t.Fatalf("ClampMemory(%d) = %d, want %d", in, got, want)
		}
	}
}

// TestNormalizeLanguage pins the interface language: the two the window is
// written in are kept, and anything else means "follow the system" rather than
// an interface with no strings.
func TestNormalizeLanguage(t *testing.T) {
	cases := map[string]string{
		"ru":     LanguageRussian,
		" RU ":   LanguageRussian,
		"en":     LanguageEnglish,
		"En":     LanguageEnglish,
		"":       LanguageSystem,
		"de":     LanguageSystem,
		"klingon": LanguageSystem,
	}
	for in, want := range cases {
		if got := NormalizeLanguage(in); got != want {
			t.Fatalf("NormalizeLanguage(%q) = %q, want %q", in, got, want)
		}
	}
}

// TestValidateKeepsThePlayerNameUsable pins the rule the settings row shows:
// 1.8.9 accepts no space and no control character in a player name.
func TestValidateKeepsThePlayerNameUsable(t *testing.T) {
	for _, name := range []string{"Player", "Notch_1", stringsOf('a', 16)} {
		candidate := Settings{Username: name, MemoryMB: DefaultMemoryMB}
		if err := candidate.Validate(); err != nil {
			t.Fatalf("Validate(%q) = %v, want nil", name, err)
		}
	}
	for _, name := range []string{"two words", "line\nbreak", stringsOf('a', 17)} {
		candidate := Settings{Username: name, MemoryMB: DefaultMemoryMB}
		if err := candidate.Validate(); err == nil {
			t.Fatalf("Validate(%q) = nil, want a refusal", name)
		}
	}
}

func stringsOf(r rune, n int) string {
	out := make([]rune, n)
	for i := range out {
		out[i] = r
	}
	return string(out)
}


// TestValidateJVMArgsKeepsThePlayerSwitches pins what the player's line may
// carry: the tuning switches a person writes, and nothing that decides what
// Java runs. A -cp or a -jar here would replace the classpath and the main class
// the launcher builds from the prepared version.
func TestValidateJVMArgsKeepsThePlayerSwitches(t *testing.T) {
	for _, raw := range []string{
		"",
		"-XX:+UseG1GC",
		"-Xss1024k -Dfml.ignoreInvalidMinecraftCertificates=true",
		"-XX:MaxGCPauseMillis=50",
	} {
		if err := ValidateJVMArgs(raw); err != nil {
			t.Fatalf("ValidateJVMArgs(%q) = %v, want nil", raw, err)
		}
	}

	for _, raw := range []string{
		"-cp C:\\somewhere",
		"-classpath lib",
		"--class-path=lib",
		"-jar minecraft.jar",
		"-m com.example/main",
		"--module=com.example/main",
		"-CP lib",
		"line\nbreak",
		stringsOf('-', MaxJVMArgsLength+1),
	} {
		if err := ValidateJVMArgs(raw); err == nil {
			t.Fatalf("ValidateJVMArgs(%q) = nil, want a refusal", raw)
		}
	}
}

// TestValidateRefusesTheEntryPointThroughTheWholeDocument proves the same rule
// holds when the settings are saved as a whole, which is the path the window
// uses, and that a normal line still saves.
func TestValidateRefusesTheEntryPointThroughTheWholeDocument(t *testing.T) {
	candidate := Settings{Username: "Player", MemoryMB: DefaultMemoryMB, JVMArgs: "-cp C:\\x"}
	if err := candidate.Validate(); err == nil {
		t.Fatal("a settings document with its own classpath was accepted")
	}

	fine := Settings{Username: "Player", MemoryMB: DefaultMemoryMB, JVMArgs: "-XX:+UseG1GC"}
	if err := fine.Validate(); err != nil {
		t.Fatalf("Validate = %v, want nil", err)
	}
}
