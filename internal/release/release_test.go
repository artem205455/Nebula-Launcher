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

	"github.com/nebula-client/launcher/internal/keys"
	"github.com/nebula-client/launcher/internal/manifest"
)

// signedManifest builds a manifest for one component, signed by a fresh key.
func signedManifest(t *testing.T, component, version string) (*manifest.Manifest, ed25519.PublicKey) {
	t.Helper()
	pub, priv, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatalf("keygen: %v", err)
	}
	m := &manifest.Manifest{
		Schema:     manifest.SupportedSchema,
		Component:  component,
		Channel:    "stable",
		Version:    version,
		ReleasedAt: time.Date(2026, 11, 21, 12, 0, 0, 0, time.UTC),
		Package: manifest.Package{
			URL:    "https://example.invalid/nebula-" + component + "-" + version + ".zip",
			Size:   4096,
			SHA256: strings.Repeat("b", 64),
			Format: "zip",
		},
	}
	if component == manifest.ComponentLauncher {
		m.Entrypoint = "Nebula.exe"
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

func TestFetchAcceptsItsOwnComponent(t *testing.T) {
	m, pub := signedManifest(t, manifest.ComponentClient, "1.1.0")
	data, err := json.Marshal(m)
	if err != nil {
		t.Fatalf("marshal: %v", err)
	}
	server := serve(t, data)

	got, err := Fetch(context.Background(), Options{
		Component:     manifest.ComponentClient,
		ManifestURL:   server.URL,
		PublicKey:     pub,
		AllowInsecure: true,
	})
	if err != nil {
		t.Fatalf("Fetch: %v", err)
	}
	if got.Version != "1.1.0" || got.NormalizedComponent() != manifest.ComponentClient {
		t.Fatalf("unexpected manifest: %s/%s", got.Version, got.Component)
	}
}

func TestFetchRefusesTheOtherComponent(t *testing.T) {
	// A correctly signed client manifest must not be usable as a launcher update.
	m, pub := signedManifest(t, manifest.ComponentClient, "1.1.0")
	data, err := json.Marshal(m)
	if err != nil {
		t.Fatalf("marshal: %v", err)
	}
	server := serve(t, data)

	_, err = Fetch(context.Background(), Options{
		Component:     manifest.ComponentLauncher,
		ManifestURL:   server.URL,
		PublicKey:     pub,
		AllowInsecure: true,
	})
	if err == nil {
		t.Fatal("a client manifest must not be accepted as a launcher release")
	}
	if !errors.Is(err, ErrManifest) {
		t.Fatalf("expected ErrManifest, got %v", err)
	}
}

func TestFetchRefusesTheWrongKey(t *testing.T) {
	m, _ := signedManifest(t, manifest.ComponentLauncher, "1.1.0")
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
		Component:     manifest.ComponentLauncher,
		ManifestURL:   server.URL,
		PublicKey:     otherPub,
		AllowInsecure: true,
	})
	if !errors.Is(err, ErrSignature) {
		t.Fatalf("expected ErrSignature, got %v", err)
	}
}

func TestFetchRefusesATamperedDocument(t *testing.T) {
	m, pub := signedManifest(t, manifest.ComponentLauncher, "1.1.0")
	m.Version = "9.9.9"
	data, err := json.Marshal(m)
	if err != nil {
		t.Fatalf("marshal: %v", err)
	}
	server := serve(t, data)

	_, err = Fetch(context.Background(), Options{
		Component:     manifest.ComponentLauncher,
		ManifestURL:   server.URL,
		PublicKey:     pub,
		AllowInsecure: true,
	})
	if err == nil {
		t.Fatal("a modified manifest must be refused")
	}
}

func TestSignatureCannotBeSkippedInAReleaseBuild(t *testing.T) {
	m, _ := signedManifest(t, manifest.ComponentLauncher, "1.1.0")
	if err := Verify(m, Options{SkipSignature: true}); err == nil {
		t.Fatal("SkipSignature must be refused outside a dev build")
	}
}

func TestVerifyRefusesTheOtherComponentsKey(t *testing.T) {
	m, pub := signedManifest(t, manifest.ComponentLauncher, "1.1.0")
	m.KeyID = keys.ClientKeyID
	// Re-sign is not needed: the key id check fires before the signature check,
	// which is the point — a launcher manifest must never claim the client key.
	err := Verify(m, Options{Component: manifest.ComponentLauncher, KeyID: keys.LauncherKeyID, PublicKey: pub})
	if !errors.Is(err, ErrSignature) {
		t.Fatalf("expected ErrSignature for a mismatched key id, got %v", err)
	}
}

func TestVerifyWithAnEmptyKeyringIsAClearError(t *testing.T) {
	// A build that has no key for a component must refuse its manifests with a
	// message about configuration, not about a bad signature. The shipped keyring
	// carries the real key, so the client entry is emptied here and restored
	// afterwards; what is under test is the refusal, not whether a key is embedded.
	previous, existed := keys.Keyring[keys.ClientKeyID]
	keys.Keyring[keys.ClientKeyID] = ""
	t.Cleanup(func() {
		if existed {
			keys.Keyring[keys.ClientKeyID] = previous
			return
		}
		delete(keys.Keyring, keys.ClientKeyID)
	})

	m, _ := signedManifest(t, manifest.ComponentClient, "1.1.0")
	m.KeyID = keys.ClientKeyID
	err := Verify(m, Options{Component: manifest.ComponentClient, KeyID: keys.ClientKeyID})
	if err == nil {
		t.Fatal("an unconfigured keyring must refuse the manifest")
	}
	if !errors.Is(err, ErrNotConfigured) {
		t.Fatalf("expected ErrNotConfigured, got %v", err)
	}
}

// TestFetchRefusesAPlainHTTPPackageFromAnotherHost is the launcher's half of the
// plain http rule: a signed manifest may name a host this build was pointed at,
// never a third one.
func TestFetchRefusesAPlainHTTPPackageFromAnotherHost(t *testing.T) {
	// A manifest for a client release whose package URL is exactly packageURL,
	// signed with a fresh key so that only the scheme can be the reason for a
	// refusal.
	document := func(t *testing.T, packageURL string) ([]byte, ed25519.PublicKey) {
		t.Helper()
		pub, priv, err := ed25519.GenerateKey(rand.Reader)
		if err != nil {
			t.Fatalf("keygen: %v", err)
		}
		m := &manifest.Manifest{
			Schema:     manifest.SupportedSchema,
			Component:  manifest.ComponentClient,
			Channel:    "stable",
			Version:    "1.2.0",
			ReleasedAt: time.Date(2026, 11, 21, 12, 0, 0, 0, time.UTC),
			Package: manifest.Package{
				URL:    packageURL,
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
		data, err := json.Marshal(m)
		if err != nil {
			t.Fatalf("marshal: %v", err)
		}
		return data, pub
	}

	// The build's own distribution host: the manifest is read and accepted.
	var body []byte
	own := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		_, _ = w.Write(body)
	}))
	t.Cleanup(own.Close)
	ownHost := strings.TrimPrefix(own.URL, "http://")
	ownDoc, ownPub := document(t, "http://"+ownHost+"/nebula-client-1.2.0.zip")
	body = ownDoc

	got, err := Fetch(context.Background(), Options{
		Component:      manifest.ComponentClient,
		ManifestURL:    own.URL,
		PublicKey:      ownPub,
		AllowHTTPHosts: []string{ownHost},
	})
	if err != nil {
		t.Fatalf("a package URL on the build's own host must be accepted: %v", err)
	}
	if got.Package.URL != "http://"+ownHost+"/nebula-client-1.2.0.zip" {
		t.Fatalf("unexpected package URL %q", got.Package.URL)
	}

	// A plain http URL on any other host: refused, even though it is signed.
	foreignDoc, foreignPub := document(t, "http://elsewhere.test/nebula-client-1.2.0.zip")
	foreign := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		_, _ = w.Write(foreignDoc)
	}))
	t.Cleanup(foreign.Close)
	foreignHost := strings.TrimPrefix(foreign.URL, "http://")

	_, err = Fetch(context.Background(), Options{
		Component:      manifest.ComponentClient,
		ManifestURL:    foreign.URL,
		PublicKey:      foreignPub,
		AllowHTTPHosts: []string{foreignHost},
	})
	if err == nil {
		t.Fatal("a plain http package URL on another host must be refused")
	}
	if !strings.Contains(err.Error(), "must use https") {
		t.Fatalf("unexpected error: %v", err)
	}
}
