package manifest

import (
	"crypto/ed25519"
	"crypto/rand"
	"encoding/base64"
	"encoding/json"
	"strings"
	"testing"
	"time"

	"github.com/nebula-client/launcher/internal/verify"
)

func sample() *Manifest {
	return &Manifest{
		Schema:      SupportedSchema,
		Channel:     "stable",
		Version:     "1.0.0",
		ReleasedAt:  time.Date(2026, 11, 21, 12, 0, 0, 0, time.UTC),
		Notes:       "first release",
		Entrypoint:  "Nebula.exe",
		Package: Package{
			URL:    "https://example.invalid/nebula-client-1.0.0.zip",
			Size:   1024,
			SHA256: strings.Repeat("a", 64),
			Format: "zip",
		},
	}
}

func TestSigningPayloadIsCanonical(t *testing.T) {
	m := sample()
	m.Signature = "ignored"
	m.KeyID = "nebula-release-1"

	payload, err := m.SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	// The signature and key id must not be part of the signed bytes, and the
	// digest must not change when they are.
	if strings.Contains(string(payload), "signature") || strings.Contains(string(payload), "key_id") {
		t.Fatalf("signed payload carries signature fields: %s", payload)
	}
	second, err := m.SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	if string(payload) != string(second) {
		t.Fatal("SigningPayload must be deterministic")
	}

	// Uppercase hex in the document must produce the same signed bytes as
	// lowercase, or the two repositories would disagree on the same release.
	upper := sample()
	upper.Package.SHA256 = strings.Repeat("A", 64)
	upperPayload, err := upper.SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	lower := sample()
	lowerPayload, err := lower.SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	if string(upperPayload) != string(lowerPayload) {
		t.Fatal("the package digest must be normalised before signing")
	}
}

func TestSignatureRoundTrip(t *testing.T) {
	pub, priv, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatalf("keygen: %v", err)
	}
	m := sample()
	payload, err := m.SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	m.Signature = base64.StdEncoding.EncodeToString(ed25519.Sign(priv, payload))

	if err := m.Validate(); err != nil {
		t.Fatalf("a correctly signed manifest must validate: %v", err)
	}
	if err := verify.Ed25519(pub, payload, m.Signature); err != nil {
		t.Fatalf("verify: %v", err)
	}

	// A single changed byte must break it.
	tampered := sample()
	tampered.Version = "1.0.1"
	tamperedPayload, err := tampered.SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	if err := verify.Ed25519(pub, tamperedPayload, m.Signature); err == nil {
		t.Fatal("a modified manifest must not verify")
	}
}

func TestParseRejectsBrokenDocuments(t *testing.T) {
	pub, priv, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatalf("keygen: %v", err)
	}
	_ = pub

	signed := sample()
	payload, err := signed.SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	signed.Signature = base64.StdEncoding.EncodeToString(ed25519.Sign(priv, payload))
	data, err := json.Marshal(signed)
	if err != nil {
		t.Fatalf("marshal: %v", err)
	}
	if _, err := Parse(data); err != nil {
		t.Fatalf("Parse rejected a good manifest: %v", err)
	}

	unsigned := *signed
	unsigned.Signature = ""
	unsignedData, err := json.Marshal(unsigned)
	if err != nil {
		t.Fatalf("marshal: %v", err)
	}
	if _, err := Parse(unsignedData); err == nil {
		t.Fatal("an unsigned manifest must be refused")
	}

	if _, err := Parse([]byte("{}")); err == nil {
		t.Fatal("an empty document must be refused")
	}
}

func TestEntrypointMustBeAPlainExe(t *testing.T) {
	good := sample()
	good.ValidateContent()
	for _, name := range []string{"Nebula.exe", "nebula launcher.exe"} {
		m := sample()
		m.Entrypoint = name
		if err := m.ValidateContent(); err != nil {
			t.Fatalf("entrypoint %q should be accepted: %v", name, err)
		}
	}
	for _, name := range []string{"", "mods/Nebula.exe", `C:\Nebula.exe`, "../Nebula.exe", "Nebula.jar", "CON.exe", "Nebula.exe."} {
		m := sample()
		m.Entrypoint = name
		if err := m.ValidateContent(); err == nil {
			t.Fatalf("entrypoint %q should be refused", name)
		}
	}
}

func TestPackageMustBeHTTPS(t *testing.T) {
	m := sample()
	m.Package.URL = "http://example.invalid/nebula.zip"
	if err := m.ValidateContent(); err == nil {
		t.Fatal("a plain http package URL must be refused")
	}
	m.Package.URL = "https://user:pass@example.invalid/nebula.zip"
	if err := m.ValidateContent(); err == nil {
		t.Fatal("a package URL with credentials must be refused")
	}
	m.Package.URL = "https://example.invalid/nebula.zip"
	m.Package.SHA256 = "not-hex"
	if err := m.ValidateContent(); err == nil {
		t.Fatal("a non-hex digest must be refused")
	}
	m.Package.SHA256 = strings.Repeat("A", 64)
	if err := m.ValidateContent(); err != nil {
		t.Fatalf("an uppercase digest is valid: %v", err)
	}
}

func TestSchemaMustMatch(t *testing.T) {
	m := sample()
	m.Schema = 2
	if err := m.ValidateContent(); err == nil {
		t.Fatal("a newer schema must be refused rather than guessed at")
	}
}
