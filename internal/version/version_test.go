package version

import "testing"

func TestParse(t *testing.T) {
	cases := []struct {
		in    string
		ok    bool
		major int
		pre   string
	}{
		{in: "1.0.0", ok: true, major: 1},
		{in: "v1.4.2", ok: true, major: 1},
		{in: "2.10.3", ok: true, major: 2},
		{in: "1.0.0-rc1", ok: true, major: 1, pre: "rc1"},
		{in: "1.0", ok: false},
		{in: "", ok: false},
		{in: "x.y.z", ok: false},
		{in: "1.0.0-", ok: false},
	}
	for _, tc := range cases {
		got, err := Parse(tc.in)
		if tc.ok && err != nil {
			t.Fatalf("Parse(%q) failed: %v", tc.in, err)
		}
		if !tc.ok {
			if err == nil {
				t.Fatalf("Parse(%q) should have failed", tc.in)
			}
			continue
		}
		if got.Major != tc.major {
			t.Fatalf("Parse(%q) major = %d, want %d", tc.in, got.Major, tc.major)
		}
		if got.Prerelease != tc.pre {
			t.Fatalf("Parse(%q) prerelease = %q, want %q", tc.in, got.Prerelease, tc.pre)
		}
	}
}

func TestCompare(t *testing.T) {
	must := func(s string) Version {
		v, err := Parse(s)
		if err != nil {
			t.Fatalf("Parse(%q): %v", s, err)
		}
		return v
	}
	if Compare(must("1.0.0"), must("1.0.0")) != 0 {
		t.Fatal("equal versions must compare equal")
	}
	if Compare(must("1.0.1"), must("1.0.0")) != 1 {
		t.Fatal("1.0.1 must be newer than 1.0.0")
	}
	if Compare(must("1.0.0"), must("1.10.0")) != -1 {
		t.Fatal("1.0.0 must be older than 1.10.0")
	}
	if Compare(must("1.0.0-rc1"), must("1.0.0")) != -1 {
		t.Fatal("a prerelease must sort before its release")
	}
}

func TestNewerAndAtLeast(t *testing.T) {
	if !Newer("1.1.0", "1.0.0") {
		t.Fatal("1.1.0 is newer than 1.0.0")
	}
	if Newer("1.0.0", "1.0.0") {
		t.Fatal("1.0.0 is not newer than itself")
	}
	if Newer("1.0.0", "1.1.0") {
		t.Fatal("an older version must not be reported as newer")
	}
	// An unparsable side must never unlock anything.
	if Newer("nonsense", "1.0.0") {
		t.Fatal("an unparsable candidate must not be newer")
	}
	if !AtLeast("1.2.0", "1.0.0") {
		t.Fatal("1.2.0 is at least 1.0.0")
	}
	if AtLeast("0.9.0", "1.0.0") {
		t.Fatal("0.9.0 is not at least 1.0.0")
	}
	if AtLeast("1.0.0", "garbage") {
		t.Fatal("an unparsable requirement must not be satisfied")
	}
}
