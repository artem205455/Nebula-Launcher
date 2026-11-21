package release

import (
	"context"
	"crypto/ed25519"
	"crypto/rand"
	"encoding/base64"
	"encoding/json"
	"errors"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"github.com/nebula-client/launcher/internal/manifest"
)

// signedManifest builds a manifest signed by a fresh key and returns it with the
// public key.
func signedManifest(t *testing.T, version string) (*manifest.Manifest, ed25519.PublicKey) {
	t.Helper()
	pub, priv, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatalf("keygen: %v", err)
	}
	m := &manifest.Manifest{
		Schema:     manifest.SupportedSchema,
		Channel:    "stable",
		Version:    version,
		ReleasedAt: time.Date(2026, 11, 21, 12, 0, 0, 0, time.UTC),
		Entrypoint: "Nebula.exe",
		Package: manifest.Package{
			URL:    "https://example.invalid/nebula-client-" + version + ".zip",
			Size:   4096,
			SHA256: strings.Repeat("b", 64),
			Format: "zip",
		},
	}
	payload, err := m.SigningPayload()
	if err != nil {
		t.Fatalf("SigningPayload: %v", err)
	}
	m.Signature = base64.StdEncoding.EncodeToString(ed25519.Sign(priv, payload))
	return m, pub
}

func serve(t *testing.T, body []byte) *httptest.Server {
	t.Helper()
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		_, _ = w.Write(body)
	}))
	t.Cleanup(server.Close)
	return server
}

func TestFetchVerifiesTheSignature(t *testing.T) {
	m, pub := signedManifest(t, "1.1.0")
	data, err := json.Marshal(m)
	if err != nil {
		t.Fatalf("marshal: %v", err)
	}
	server := serve(t, data)

	got, err := Fetch(context.Background(), Options{
		ManifestURL:   server.URL,
		PublicKey:     pub,
		AllowInsecure: true,
	})
	if err != nil {
		t.Fatalf("Fetch: %v", err)
	}
	if got.Version != "1.1.0" {
		t.Fatalf("version = %q, want 1.1.0", got.Version)
	}
}

func TestFetchRefusesTheWrongKey(t *testing.T) {
	m, _ := signedManifest(t, "1.1.0")
	data, err := json.Marshal(m)
	if err != nil {
		t.Fatalf("marshal: %v", err)
	}
	server := serve(t, data)
	otherPub, _, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatalf("keygen: %v", err)
	}

	_, err = Fetch(context.Background(), Options{
		ManifestURL:   server.URL,
		PublicKey:     otherPub,
		AllowInsecure: true,
	})
	if err == nil {
		t.Fatal("a manifest signed by another key must be refused")
	}
	if !errors.Is(err, ErrSignature) {
		t.Fatalf("expected ErrSignature, got %v", err)
	}
}

func TestFetchRefusesATamperedDocument(t *testing.T) {
	m, pub := signedManifest(t, "1.1.0")
	m.Version = "9.9.9"
	data, err := json.Marshal(m)
	if err != nil {
		t.Fatalf("marshal: %v", err)
	}
	server := serve(t, data)

	_, err = Fetch(context.Background(), Options{
		ManifestURL:   server.URL,
		PublicKey:     pub,
		AllowInsecure: true,
	})
	if err == nil {
		t.Fatal("a modified manifest must be refused")
	}
}

func TestSignatureCannotBeSkippedInAReleaseBuild(t *testing.T) {
	m, _ := signedManifest(t, "1.1.0")
	// DevMode is false in a test build, so this is the release rule.
	if err := Verify(m, Options{SkipSignature: true}); err == nil {
		t.Fatal("SkipSignature must be refused outside a dev build")
	}
}

func TestVerifyWithAnEmptyKeyringIsAClearError(t *testing.T) {
	m, _ := signedManifest(t, "1.1.0")
	m.KeyID = "nebula-release-1"
	err := Verify(m, Options{})
	if err == nil {
		t.Fatal("an unconfigured keyring must refuse the manifest")
	}
	if !errors.Is(err, ErrNotConfigured) {
		t.Fatalf("expected ErrNotConfigured, got %v", err)
	}
}
