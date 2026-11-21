package java

import (
	"strings"
	"testing"
)

func TestParseVersion(t *testing.T) {
	cases := []struct {
		output string
		want   string
		major  int
		ok     bool
	}{
		{
			output: "java version \"1.8.0_402\"\nJava(TM) SE Runtime Environment (build 1.8.0_402-b06)\n",
			want:   "1.8.0_402",
			major:  8,
			ok:     true,
		},
		{
			output: "openjdk version \"17.0.9\" 2023-10-17\nOpenJDK Runtime Environment\n",
			want:   "17.0.9",
			major:  17,
			ok:     true,
		},
		{
			output: "openjdk version \"21\" 2023-09-19 LTS\n",
			want:   "21",
			major:  21,
			ok:     true,
		},
		{output: "Picked up JAVA_TOOL_OPTIONS: -Xmx1G\n", ok: false},
		{output: "", ok: false},
	}
	for _, tc := range cases {
		version, major, err := ParseVersion(tc.output)
		if !tc.ok {
			if err == nil {
				t.Fatalf("ParseVersion(%q) should have failed", tc.output)
			}
			continue
		}
		if err != nil {
			t.Fatalf("ParseVersion(%q): %v", tc.output, err)
		}
		if version != tc.want || major != tc.major {
			t.Fatalf("ParseVersion(%q) = %q/%d, want %q/%d", tc.output, version, major, tc.want, tc.major)
		}
	}
}

func TestValidateRejectsMissingExecutables(t *testing.T) {
	if _, err := Validate(""); err == nil {
		t.Fatal("an empty path must be refused")
	}
	if _, err := Validate("/definitely/not/a/java"); err == nil {
		t.Fatal("a missing executable must be refused")
	}
}

func TestRuntimeWindowedExecutableFallsBack(t *testing.T) {
	rt := &Runtime{Path: "/opt/java/bin/java", Version: "1.8.0_402", Major: 8}
	// No javaw.exe next to it, so the same binary is used.
	if got := rt.WindowedExecutable(); got != "/opt/java/bin/java" {
		t.Fatalf("WindowedExecutable = %q", got)
	}
	if !strings.Contains(rt.Describe(), "1.8.0_402") {
		t.Fatalf("unexpected description %q", rt.Describe())
	}
	var missing *Runtime
	if missing.Describe() != "no runtime" {
		t.Fatal("a nil runtime must describe itself as missing")
	}
}
