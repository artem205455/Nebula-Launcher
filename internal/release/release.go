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
	// ManifestURL is the signed manifest's location.
	ManifestURL string
	// Client is shared by every request.
	Client *http.Client
	// PublicKey overrides the embedded keyring. Tests use this; production
	// leaves it nil.
	PublicKey ed25519.PublicKey
	// SkipSignature disables verification. Refused outside a dev build.
	SkipSignature bool
	// AllowInsecure permits plain http (tests).
	AllowInsecure bool
}

// Fetch downloads, parses and authenticates the release manifest.
func Fetch(ctx context.Context, opt Options) (*manifest.Manifest, error) {
	url := strings.TrimSpace(opt.ManifestURL)
	if url == "" {
		url = config.ManifestURL
	}
	client := opt.Client
	if client == nil {
		client = download.DefaultClient()
	}
	body, err := download.Bytes(ctx, url, config.MaxManifestBytes, client, opt.AllowInsecure)
	if err != nil {
		return nil, fmt.Errorf("%w: %v", ErrNetwork, err)
	}
	m, err := manifest.Parse(body)
	if err != nil {
		return nil, fmt.Errorf("%w: %v", ErrManifest, err)
	}
	if err := Verify(m, opt); err != nil {
		return nil, err
	}
	return m, nil
}

// Verify checks the Ed25519 signature over the manifest's canonical payload.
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
	payload, err := m.SigningPayload()
	if err != nil {
		return fmt.Errorf("%w: %v", ErrSignature, err)
	}
	pub := opt.PublicKey
	if pub == nil {
		pub, err = keys.Resolve(m.KeyID)
		if err != nil {
			return fmt.Errorf("%w: %v", ErrNotConfigured, err)
		}
	}
	if err := verify.Ed25519(pub, payload, m.Signature); err != nil {
		return fmt.Errorf("%w: %v", ErrSignature, err)
	}
	return nil
}

// Download fetches the manifest's package into dst, checking the size and the
// SHA-256 the signed manifest states.
func Download(ctx context.Context, m *manifest.Manifest, dst string, progress func(download.Progress)) (*download.Result, error) {
	if m == nil {
		return nil, fmt.Errorf("%w: no manifest", ErrManifest)
	}
	if m.Package.Encrypted {
		return nil, fmt.Errorf("%w: this release is sealed and the launcher cannot open it; "+
			"install it with Nebula Installer", ErrManifest)
	}
	res, err := download.Fetch(ctx, m.Package.URL, dst, download.Options{
		ExpectedSize:   m.Package.Size,
		ExpectedSHA256: m.Package.NormalizedSHA256(),
		Timeout:        config.DownloadTimeout,
		Progress:       progress,
	})
	if err != nil {
		if errors.Is(err, download.ErrDigestMismatch) || errors.Is(err, download.ErrSizeMismatch) {
			return nil, fmt.Errorf("the downloaded package does not match the manifest: %w", err)
		}
		return nil, fmt.Errorf("%w: %v", ErrNetwork, err)
	}
	return res, nil
}
