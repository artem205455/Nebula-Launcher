package platform

import (
	"runtime"
	"strings"
	"testing"
)

func TestSupportedWindowsIsX64Only(t *testing.T) {
	if err := Check("windows", "amd64"); err != nil {
		t.Fatalf("windows/amd64 must be supported: %v", err)
	}
	for _, arch := range []string{"386", "arm", "arm64"} {
		err := Check("windows", arch)
		if err == nil || !strings.Contains(err.Error(), "Windows 10 x86 (32-bit) is not supported") {
			t.Fatalf("windows/%s must be refused with the x86 explanation, got %v", arch, err)
		}
	}
	for _, goos := range []string{"linux", "darwin"} {
		if err := Check(goos, "amd64"); err != nil {
			t.Fatalf("%s/amd64 must be allowed for tests: %v", goos, err)
		}
	}
}

func TestThisBuildIsSupported(t *testing.T) {
	if runtime.GOOS == "windows" {
		if err := Supported(); err != nil {
			t.Fatalf("this Windows build is not one the product supports: %v", err)
		}
	}
}
