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

func launcherManifest() *Manifest {
	return &Manifest{
		Schema:     SupportedSchema,
		Component:  ComponentLauncher,
		Channel:    "stable",
		Version:    "1.0.0",
		ReleasedAt: time.Date(2026, 11, 21, 12, 0, 0, 0, time.UTC),
		Notes:      "launcher release",
		Entrypoint: "Nebula.exe",
		Package: Package{
			URL:    "https://example.invalid/nebula-launcher-1.0.0.zip",
			Size:   4096,
			SHA256: strings.Repeat("a", 64),
			Format: "zip",
		},
	}
}

func clientManifest() *Manifest {
	m := launcherManifest()
	m.Component = ComponentClient
	m.Entrypoint = ""
	m.Package.URL = "https://example.invalid/nebula-client-1.0.0.zip"
	return m
}

func TestSigningPayloadIsCanonical(t *testing.T) {
	m := launcherManifest()
	m.Signature = "ignored"
	m.KeyID = "launcher-release-1"

	payload, err := m.SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	if strings.Contains(string(payload), "signature") || strings.Contains(string(payload), "key_id") {
		t.Fatalf("signed payload carries signature fields: %s", payload)
	}
	if !strings.Contains(string(payload), `"component":"launcher"`) {
		t.Fatalf("signed payload carries no component: %s", payload)
	}
	second, err := m.SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	if string(payload) != string(second) {
		t.Fatal("SigningPayload must be deterministic")
	}

	upper := launcherManifest()
	upper.Package.SHA256 = strings.Repeat("A", 64)
	upperPayload, err := upper.SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	lowerPayload, err := launcherManifest().SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	if string(upperPayload) != string(lowerPayload) {
		t.Fatal("the package digest must be normalised before signing")
	}

	otherPayload, err := clientManifest().SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	if string(otherPayload) == string(lowerPayload) {
		t.Fatal("a client manifest must not sign to the same bytes as a launcher one")
	}
}

func TestSignatureRoundTrip(t *testing.T) {
	for name, m := range map[string]*Manifest{"launcher": launcherManifest(), "client": clientManifest()} {
		pub, priv, err := ed25519.GenerateKey(rand.Reader)
		if err != nil {
			t.Fatalf("keygen: %v", err)
		}
		payload, err := m.SigningPayload()
		if err != nil {
			t.Fatalf("%s SigningPayload: %v", name, err)
		}
		m.Signature = base64.StdEncoding.EncodeToString(ed25519.Sign(priv, payload))
		if err := m.Validate(); err != nil {
			t.Fatalf("%s: a correctly signed manifest must validate: %v", name, err)
		}
		if err := verify.Ed25519(pub, payload, m.Signature); err != nil {
			t.Fatalf("%s verify: %v", name, err)
		}
		tampered := *m
		tampered.Version = "1.0.1"
		tamperedPayload, err := tampered.SigningPayload()
		if err != nil {
			t.Fatalf("%s SigningPayload: %v", name, err)
		}
		if err := verify.Ed25519(pub, tamperedPayload, m.Signature); err == nil {
			t.Fatalf("%s: a modified manifest must not verify", name)
		}
	}
}

func TestParseRejectsBrokenDocuments(t *testing.T) {
	m := launcherManifest()
	_, priv, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatalf("keygen: %v", err)
	}
	payload, err := m.SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	m.Signature = base64.StdEncoding.EncodeToString(ed25519.Sign(priv, payload))
	data, err := json.Marshal(m)
	if err != nil {
		t.Fatalf("marshal: %v", err)
	}
	if _, err := Parse(data); err != nil {
		t.Fatalf("Parse rejected a good manifest: %v", err)
	}

	unsigned := *m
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

func TestComponentIsSignedAndValidated(t *testing.T) {
	if err := launcherManifest().ValidateContent(); err != nil {
		t.Fatalf("a launcher manifest must be valid: %v", err)
	}
	if err := clientManifest().ValidateContent(); err != nil {
		t.Fatalf("a client manifest must be valid: %v", err)
	}
	unknown := launcherManifest()
	unknown.Component = "installer"
	if err := unknown.ValidateContent(); err == nil {
		t.Fatal("an unknown component must be refused")
	}
	missing := launcherManifest()
	missing.Component = ""
	if err := missing.ValidateContent(); err == nil {
		t.Fatal("a manifest without a component must be refused")
	}
	clientWithEntrypoint := clientManifest()
	clientWithEntrypoint.Entrypoint = "Nebula.exe"
	if err := clientWithEntrypoint.ValidateContent(); err == nil {
		t.Fatal("a client package must not name an entrypoint")
	}
	launcherWithoutEntrypoint := launcherManifest()
	launcherWithoutEntrypoint.Entrypoint = ""
	if err := launcherWithoutEntrypoint.ValidateContent(); err == nil {
		t.Fatal("a launcher manifest must name an entrypoint")
	}
}

func TestEntrypointMustBeAPlainExe(t *testing.T) {
	for _, name := range []string{"Nebula.exe", "nebula launcher.exe"} {
		m := launcherManifest()
		m.Entrypoint = name
		if err := m.ValidateContent(); err != nil {
			t.Fatalf("entrypoint %q should be accepted: %v", name, err)
		}
	}
	for _, name := range []string{"", "mods/Nebula.exe", `C:\Nebula.exe`, "../Nebula.exe", "Nebula.jar", "CON.exe", "Nebula.exe."} {
		m := launcherManifest()
		m.Entrypoint = name
		if err := m.ValidateContent(); err == nil {
			t.Fatalf("entrypoint %q should be refused", name)
		}
	}
}

func TestPackageMustBeHTTPS(t *testing.T) {
	m := launcherManifest()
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
	for _, schema := range []int{1, 3} {
		m := launcherManifest()
		m.Schema = schema
		if err := m.ValidateContent(); err == nil {
			t.Fatalf("schema %d must be refused rather than guessed at", schema)
		}
	}
}

// TestPlainHTTPPackageURLNeedsTheConfiguredHost is the rule that keeps a signed
// manifest from choosing its own transport: plain http is accepted only for a
// host this build already knows, and an exact host:port at that.
func TestPlainHTTPPackageURLNeedsTheConfiguredHost(t *testing.T) {
	m := launcherManifest()
	m.Package.URL = "http://151.115.98.31:39081/launcher/stable/nebula-launcher-1.0.0.zip"

	if err := m.ValidateContent(); err == nil {
		t.Fatal("a plain http package URL must be refused without a policy")
	}
	policy := Policy{AllowHTTPHosts: []string{"151.115.98.31:39081"}}
	if err := m.ValidateContentWithPolicy(policy); err != nil {
		t.Fatalf("the build's own distribution host must be accepted: %v", err)
	}
	for _, host := range []string{"151.115.98.31:39080", "elsewhere.test", "151.115.98.31"} {
		if err := m.ValidateContentWithPolicy(Policy{AllowHTTPHosts: []string{host}}); err == nil {
			t.Fatalf("a policy allowing %q must not accept %q", host, m.Package.URL)
		}
	}

	// AllowAnyHTTP is the dev and test escape hatch; it must be the only way to
	// accept an arbitrary http host.
	if err := m.ValidateContentWithPolicy(Policy{AllowAnyHTTP: true}); err != nil {
		t.Fatalf("AllowAnyHTTP must accept a plain http URL: %v", err)
	}

	m.Package.URL = "https://example.invalid/nebula-launcher-1.0.0.zip"
	if err := m.ValidateContentWithPolicy(Policy{}); err != nil {
		t.Fatalf("https must always be accepted: %v", err)
	}
}
