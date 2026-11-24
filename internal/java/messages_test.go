package java

import (
	"errors"
	"strings"
	"testing"
)

// TestExplainSpeaksToThePlayer keeps the window from showing Discover's English
// detail: "path: Java 17.0.9 is version 17, 8 is required" is for the log.
func TestExplainSpeaksToThePlayer(t *testing.T) {
	missing := &MissingError{Notes: []string{"path: Java 17.0.9 is version 17, 8 is required"}}
	for _, err := range []error{missing, &MissingError{}} {
		message := Explain(err)
		if !strings.Contains(message, "Java 8") {
			t.Errorf("Explain(%v) = %q, want a sentence about Java 8", err, message)
		}
		if strings.Contains(message, "no Java 8 runtime was found") {
			t.Errorf("Explain leaked the English detail: %q", message)
		}
	}
	if got := Explain(missing); !strings.Contains(got, "Java 17.0.9") {
		t.Errorf("the player is not told what was found: %q", got)
	}
	if got := Explain(errors.New("cannot download the Java runtime: timeout")); !strings.Contains(got, "скачать") {
		t.Errorf("Explain(download) = %q, want what to do next", got)
	}
	if got := Explain(nil); got != "" {
		t.Errorf("Explain(nil) = %q, want an empty string", got)
	}
}

func TestMissingErrorIsDetectable(t *testing.T) {
	missing := &MissingError{Notes: []string{"java_home: Java 17.0.9 is version 17, 8 is required"}}
	if !IsMissing(missing) {
		t.Fatal("IsMissing did not recognise a missing runtime")
	}
	if IsMissing(errors.New("something else")) {
		t.Fatal("IsMissing matched an unrelated error")
	}
	if !strings.Contains(missing.Error(), "no Java 8 runtime was found") {
		t.Errorf("the log line lost its detail: %q", missing.Error())
	}
	if !strings.Contains(missing.UserMessage(), "Java 17.0.9") {
		t.Errorf("the window is not told what was found: %q", missing.UserMessage())
	}
}
