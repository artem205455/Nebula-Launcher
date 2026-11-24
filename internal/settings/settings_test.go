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
