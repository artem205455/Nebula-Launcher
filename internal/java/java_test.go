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

// TestBitnessReadsTheVMsOwnWords calls the production predicate. The earlier
// version of this test re-implemented the rule inline, so it stayed green while
// Validate could have disagreed with it.
func TestBitnessReadsTheVMsOwnWords(t *testing.T) {
	cases := []struct {
		name   string
		out    string
		goarch string
		bits   int
	}{
		{
			name:   "64-bit JVM",
			out:    "openjdk version \"1.8.0_402\"\nOpenJDK 64-Bit Server VM (build 25.402-b06, mixed mode)\n",
			goarch: "amd64",
			bits:   64,
		},
		{
			name:   "32-bit JVM",
			out:    "java version \"1.8.0_402\"\nClient VM (build 25.402-b06, mixed mode)\n32-Bit VM\n",
			goarch: "amd64",
			bits:   32,
		},
		{
			name:   "bitness not stated",
			out:    "java version \"1.8.0_402\"\nSome VM (build 25.402-b06)\n",
			goarch: "amd64",
			bits:   0,
		},
		{
			name:   "a 32-bit build cannot trust a silent JVM",
			out:    "java version \"1.8.0_402\"\nSome VM (build 25.402-b06)\n",
			goarch: "386",
			bits:   32,
		},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			if got := bitness(tc.out, tc.goarch); got != tc.bits {
				t.Fatalf("bitness = %d, want %d", got, tc.bits)
			}
		})
	}
}

// TestUsableIsTheOneRuleForEveryCaller pins the requirement Discover and
// Download share. Download used to check only the major version, so it could
// accept a runtime that the next launch refused.
func TestUsableIsTheOneRuleForEveryCaller(t *testing.T) {
	cases := []struct {
		name    string
		rt      *Runtime
		wantErr bool
	}{
		{name: "Java 8, 64-bit", rt: &Runtime{Version: "1.8.0_402", Major: 8, Bits: 64}},
		{name: "Java 17", rt: &Runtime{Version: "17.0.9", Major: 17, Bits: 64}, wantErr: true},
		{name: "32-bit Java 8", rt: &Runtime{Version: "1.8.0_402", Major: 8, Bits: 32}, wantErr: true},
		{name: "bitness unknown", rt: &Runtime{Version: "1.8.0_402", Major: 8}, wantErr: true},
		{name: "no runtime", rt: nil, wantErr: true},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			err := usable(tc.rt)
			if tc.wantErr != (err != nil) {
				t.Fatalf("usable = %v, want an error: %v", err, tc.wantErr)
			}
		})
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
