package launch

import (
	"strings"
	"testing"
)

func TestOfflineUUIDIsStableAndVersioned(t *testing.T) {
	first := OfflineUUID("Player")
	second := OfflineUUID("Player")
	if first != second {
		t.Fatal("the offline UUID must be deterministic")
	}
	if OfflineUUID("Player") == OfflineUUID("Alex") {
		t.Fatal("different names must get different UUIDs")
	}
	if len(first) != 36 {
		t.Fatalf("UUID %q has length %d, want 36", first, len(first))
	}
	for _, index := range []int{8, 13, 18, 23} {
		if first[index] != '-' {
			t.Fatalf("UUID %q is missing a dash at %d", first, index)
		}
	}
	if first[14] != '3' {
		t.Fatalf("UUID %q is not a version 3 UUID", first)
	}
	if !strings.ContainsRune("89ab", rune(first[19])) {
		t.Fatalf("UUID %q has an invalid variant character %q", first, first[19])
	}
}
