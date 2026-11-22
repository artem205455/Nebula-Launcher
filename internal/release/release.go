// Package release reads the signed release manifest and downloads a package.
//
// It is the client half of the contract Nebula Installer publishes: the same
// manifest document, the same canonical signing payload, the same Ed25519 key id.
// A launcher update and an installer install are therefore the same decision made
// twice, and neither trusts anything the other would not.
package release

import (
	"context"
	"crypto/ed25519"
	"errors"
	"fmt"
	"net/http"
	"strings"

	"github.com/nebula-client/launcher/internal/config"
	"github.com/nebula-client/launcher/internal/download"
	"github.com/nebula-client/launcher/internal/keys"
	"github.com/nebula-client/launcher/internal/manifest"
	"github.com/nebula-client/launcher/internal/verify"
)

// Sentinel errors the UI classifies.
var (
	// ErrNotConfigured means this build has no public key to verify with.
	ErrNotConfigured = errors.New("this launcher build cannot verify releases")
	// ErrSignature means the manifest did not authenticate.
	ErrSignature = errors.New("the release signature could not be verified")
	// ErrManifest means the document was unusable.
	ErrManifest = errors.New("the release manifest is not usable")
	// ErrNetwork means the host could not be reached.
	ErrNetwork = errors.New("the release server could not be reached")
)

// Options configures a manifest fetch.
type Options struct {
	// Component is the only component this fetch accepts: "launcher" for this
	// executable's own updates, "client" for the mod. A manifest for the other
	// component is refused, so one release can never be applied as the other.
	Component string
	// ManifestURL is the signed manifest's location.
	ManifestURL string
	// Client is shared by every request.
	Client *http.Client
	// PublicKey overrides the embedded keyring. Tests use this; production
	// leaves it nil.
	PublicKey ed25519.PublicKey
	// KeyID is the key id this component's manifests must name. An empty value
	// accepts whatever the manifest names, which only the embedded keyring makes
	// safe — production always sets it.
	KeyID string
	// SkipSignature disables verification. Refused outside a dev build.
	SkipSignature bool
	// AllowInsecure permits plain http to any host (tests).
	AllowInsecure bool
	// AllowHTTPHosts lists the "host:port" values for which plain http is
	// accepted. Empty means config.PlainHTTPHosts(), the hosts of the manifest
	// URLs this build was given; nothing a manifest names can extend that.
	AllowHTTPHosts []string
}

// DefaultURL is where a component's stable manifest lives when the caller does
// not say otherwise.
func DefaultURL(component string) string {
	if strings.EqualFold(strings.TrimSpace(component), config.ComponentClient) {
		return config.ClientManifestURL
	}
	return config.LauncherManifestURL
}

// Fetch downloads, parses and authenticates a release manifest.
func Fetch(ctx context.Context, opt Options) (*manifest.Manifest, error) {
	url := strings.TrimSpace(opt.ManifestURL)
	if url == "" {
		url = DefaultURL(opt.Component)
	}
	// The address is baked in from a repository variable, so it can carry a
	// zero-width character that is invisible everywhere and would turn every
	// request into a 404. Remove only the characters that cannot be part of a URL.
	url, _ = config.CleanURL(url)
	hosts := plainHTTPHosts(opt.AllowHTTPHosts)
	client := opt.Client
	if client == nil {
		client = download.DefaultClient()
	}
	body, err := download.BytesWithPolicy(ctx, url, config.MaxManifestBytes, client, opt.AllowInsecure, hosts)
	if err != nil {
		return nil, fmt.Errorf("%w: %v", ErrNetwork, err)
	}
	m, err := manifest.ParseWithPolicy(body, manifest.Policy{
		AllowHTTPHosts: hosts,
		// AllowInsecure already permits any plain http download for tests and
		// local mirrors, so the manifest's scheme check follows it. A release
		// build never sets it.
		AllowAnyHTTP: opt.AllowInsecure,
	})
	if err != nil {
		return nil, fmt.Errorf("%w: %v", ErrManifest, err)
	}
	want := strings.ToLower(strings.TrimSpace(opt.Component))
	if want != "" && m.NormalizedComponent() != want {
		return nil, fmt.Errorf("%w: the published manifest describes a %q package, not a %q",
			ErrManifest, m.NormalizedComponent(), want)
	}
	if err := Verify(m, opt); err != nil {
		return nil, err
	}
	return m, nil
}

// Verify checks the Ed25519 signature over the manifest's canonical payload, and
// that the manifest names the key this component is signed with.
func Verify(m *manifest.Manifest, opt Options) error {
	if m == nil {
		return fmt.Errorf("%w: no manifest", ErrManifest)
	}
	if opt.SkipSignature {
		if !config.DevMode && !opt.AllowInsecure {
			return fmt.Errorf("%w: signature verification cannot be disabled in a release build", ErrSignature)
		}
		return nil
	}
	expected := strings.TrimSpace(opt.KeyID)
	named := strings.TrimSpace(m.KeyID)
	if expected != "" && named != "" && !strings.EqualFold(named, expected) {
		return fmt.Errorf("%w: the manifest is signed with key %q, this component expects %q",
			ErrSignature, named, expected)
	}
	payload, err := m.SigningPayload()
	if err != nil {
		return fmt.Errorf("%w: %v", ErrSignature, err)
	}
	pub := opt.PublicKey
	if pub == nil {
		pub, err = keys.Resolve(named)
		if err != nil {
			return fmt.Errorf("%w: %v", ErrNotConfigured, err)
		}
	}
	if err := verify.Ed25519(pub, payload, m.Signature); err != nil {
		return fmt.Errorf("%w: %v", ErrSignature, err)
	}
	return nil
}

// DownloadOptions configures a package download.
type DownloadOptions struct {
	// Progress receives download snapshots.
	Progress func(download.Progress)
	// AllowInsecure permits plain http to any host (tests).
	AllowInsecure bool
	// AllowHTTPHosts lists the "host:port" values for which plain http is
	// accepted. Empty means config.PlainHTTPHosts().
	AllowHTTPHosts []string
	// Client is shared by the request.
	Client *http.Client
}

// plainHTTPHosts resolves the allow list for a call: the caller's own list when
// it has one, otherwise the hosts this build's manifest URLs name.
func plainHTTPHosts(requested []string) []string {
	if requested != nil {
		return requested
	}
	return config.PlainHTTPHosts()
}

// Download fetches the manifest's package into dst, checking the size and the
// SHA-256 the signed manifest states.
func Download(ctx context.Context, m *manifest.Manifest, dst string, progress func(download.Progress)) (*download.Result, error) {
	return DownloadWith(ctx, m, dst, DownloadOptions{Progress: progress})
}

// DownloadWith is Download with the options the client installer needs.
func DownloadWith(ctx context.Context, m *manifest.Manifest, dst string, opt DownloadOptions) (*download.Result, error) {
	if m == nil {
		return nil, fmt.Errorf("%w: no manifest", ErrManifest)
	}
	if m.Package.Encrypted {
		return nil, fmt.Errorf("%w: this release is sealed and the launcher cannot open it", ErrManifest)
	}
	res, err := download.Fetch(ctx, m.Package.URL, dst, download.Options{
		Client:         opt.Client,
		ExpectedSize:   m.Package.Size,
		ExpectedSHA256: m.Package.NormalizedSHA256(),
		AllowInsecure:  opt.AllowInsecure,
		AllowHTTPHosts: plainHTTPHosts(opt.AllowHTTPHosts),
		Timeout:        config.DownloadTimeout,
		Progress:       opt.Progress,
	})
	if err != nil {
		if errors.Is(err, download.ErrDigestMismatch) || errors.Is(err, download.ErrSizeMismatch) {
			return nil, fmt.Errorf("the downloaded package does not match the manifest: %w", err)
		}
		return nil, fmt.Errorf("%w: %v", ErrNetwork, err)
	}
	return res, nil
}
