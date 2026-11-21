// Package version parses and compares the release versions the manifest, the
// install record and the launcher itself use.
//
// It is deliberately not a full semver library: the project publishes
// MAJOR.MINOR.PATCH with an optional -prerelease suffix, and that is all it has
// to understand. Anything else is rejected rather than guessed at, because a
// version that cannot be parsed must never be treated as "newer".
package version

import (
	"errors"
	"fmt"
	"strconv"
	"strings"
)

// Version is a parsed release version.
type Version struct {
	Major      int
	Minor      int
	Patch      int
	Prerelease string
}

// Parse reads "1.4.2" or "1.4.2-rc1". A leading "v" is tolerated because git
// tags carry one.
func Parse(s string) (Version, error) {
	raw := strings.TrimSpace(s)
	raw = strings.TrimPrefix(raw, "v")
	if raw == "" {
		return Version{}, errors.New("version is empty")
	}
	var v Version
	core := raw
	if i := strings.IndexByte(raw, '-'); i >= 0 {
		core = raw[:i]
		v.Prerelease = raw[i+1:]
		if v.Prerelease == "" {
			return Version{}, fmt.Errorf("version %q has an empty prerelease", s)
		}
	}
	if i := strings.IndexByte(core, '+'); i >= 0 {
		core = core[:i]
	}
	parts := strings.Split(core, ".")
	if len(parts) != 3 {
		return Version{}, fmt.Errorf("version %q must have three parts, e.g. 1.4.2", s)
	}
	numbers := make([]int, 3)
	for i, part := range parts {
		n, err := strconv.Atoi(part)
		if err != nil {
			return Version{}, fmt.Errorf("version %q has a non-numeric part %q", s, part)
		}
		if n < 0 {
			return Version{}, fmt.Errorf("version %q has a negative part", s)
		}
		numbers[i] = n
	}
	v.Major, v.Minor, v.Patch = numbers[0], numbers[1], numbers[2]
	return v, nil
}

// String renders the version the way it is published.
func (v Version) String() string {
	out := fmt.Sprintf("%d.%d.%d", v.Major, v.Minor, v.Patch)
	if v.Prerelease != "" {
		out += "-" + v.Prerelease
	}
	return out
}

// Compare returns -1, 0 or 1. A prerelease sorts before the release it belongs
// to, which is what makes "1.1.0-rc1 is not yet 1.1.0" true everywhere.
func Compare(a, b Version) int {
	if c := compareInt(a.Major, b.Major); c != 0 {
		return c
	}
	if c := compareInt(a.Minor, b.Minor); c != 0 {
		return c
	}
	if c := compareInt(a.Patch, b.Patch); c != 0 {
		return c
	}
	switch {
	case a.Prerelease == "" && b.Prerelease == "":
		return 0
	case a.Prerelease == "":
		return 1
	case b.Prerelease == "":
		return -1
	default:
		return strings.Compare(a.Prerelease, b.Prerelease)
	}
}

func compareInt(a, b int) int {
	switch {
	case a < b:
		return -1
	case a > b:
		return 1
	default:
		return 0
	}
}

// AtLeast reports whether current is the same as or newer than required. An
// unparsable either side answers false, so a bad version never unlocks a gate.
func AtLeast(current, required string) bool {
	c, err := Parse(current)
	if err != nil {
		return false
	}
	r, err := Parse(required)
	if err != nil {
		return false
	}
	return Compare(c, r) >= 0
}

// Newer reports whether candidate is strictly newer than installed.
func Newer(candidate, installed string) bool {
	c, err := Parse(candidate)
	if err != nil {
		return false
	}
	i, err := Parse(installed)
	if err != nil {
		return false
	}
	return Compare(c, i) > 0
}
