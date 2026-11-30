package mc

import "testing"

// TestTheTwoModesAreDistinct pins the choice the window offers: Forge alone,
// and Forge with OptiFine, and nothing else.
func TestTheTwoModesAreDistinct(t *testing.T) {
	forge := ModeForge
	both := ModeForgeOptiFine

	if forge.OptiFine() {
		t.Fatal("Forge alone must not install OptiFine")
	}
	if !both.OptiFine() {
		t.Fatal("Forge + OptiFine must install OptiFine")
	}
	if forge.Label() != "Forge" || both.Label() != "Forge + OptiFine" {
		t.Fatalf("labels = %q / %q", forge.Label(), both.Label())
	}
	if !forge.Valid() || !both.Valid() {
		t.Fatal("both modes must be valid")
	}
	if Mode("forge-optifine-extra").Valid() {
		t.Fatal("a third mode must not be valid")
	}
}

// TestWhatTheWindowSendsIsReadBack pins the strings a front end sends: the two
// labels, the two values, and an empty value that means Forge alone.
func TestWhatTheWindowSendsIsReadBack(t *testing.T) {
	cases := []struct {
		in   string
		want Mode
		ok   bool
	}{
		{"", ModeForge, true},
		{"forge", ModeForge, true},
		{"Forge", ModeForge, true},
		{"  FORGE  ", ModeForge, true},
		{"forge-optifine", ModeForgeOptiFine, true},
		{"Forge + OptiFine", ModeForgeOptiFine, true},
		{"forge+optifine", ModeForgeOptiFine, true},
		{"forg", ModeForge, false},
		{"forge optifine", ModeForge, false},
	}
	for _, tc := range cases {
		got, ok := ParseMode(tc.in)
		if ok != tc.ok || (ok && got != tc.want) {
			t.Fatalf("ParseMode(%q) = %q / %t, want %q / %t", tc.in, got, ok, tc.want, tc.ok)
		}
	}

	if got, ok := ModeOf(ModeForgeOptiFine); !ok || got != ModeForgeOptiFine {
		t.Fatalf("ModeOf = %q / %t", got, ok)
	}
}
