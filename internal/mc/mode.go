package mc

import (
	"errors"
	"strings"
)

// Mode is the installation a player chose: Forge alone, or Forge with OptiFine
// beside it.
//
// The two are not variants of one build: OptiFine is a mod in the game's mods
// folder, and Forge alone must never have it installed, or a player who asked
// for the plain client would be running a patched one. So the mode is part of
// the installation, and it is stored with the rest of the launcher's state.
type Mode string

const (
	// ModeForge is Forge without OptiFine.
	ModeForge Mode = "forge"
	// ModeForgeOptiFine is Forge with OptiFine in mods/.
	ModeForgeOptiFine Mode = "forge-optifine"
)

// ErrMode is a mode this launcher does not have.
var ErrMode = errors.New("mc: the mode must be forge or forge-optifine")

// ParseMode reads what the window sent.
//
// The two spellings a person sees are "Forge" and "Forge + OptiFine", and both
// are accepted here, so a label that reached the backend by accident is not an
// error a player has to understand.
func ParseMode(raw string) (Mode, bool) {
	switch strings.ToLower(strings.Join(strings.Fields(strings.TrimSpace(raw)), " ")) {
	case "", "forge", "forge only", "чистый forge":
		return ModeForge, true
	case string(ModeForgeOptiFine), "forge + optifine", "forge+optifine", "forge & optifine", "optifine":
		return ModeForgeOptiFine, true
	default:
		return ModeForge, false
	}
}

// ModeOf is ParseMode for a value that is already a Mode.
func ModeOf(raw Mode) (Mode, bool) {
	return ParseMode(string(raw))
}

// OptiFine reports whether this mode installs OptiFine.
func (m Mode) OptiFine() bool {
	return m == ModeForgeOptiFine
}

// Label is what the window shows for one mode.
func (m Mode) Label() string {
	if m.OptiFine() {
		return "Forge + OptiFine"
	}
	return "Forge"
}

// Valid reports whether the value is one of the two modes.
func (m Mode) Valid() bool {
	return m == ModeForge || m == ModeForgeOptiFine
}
