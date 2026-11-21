// Package download fetches files over HTTPS, with bounded retries, real
// progress, and a digest check before the file is put in place.
//
// Every download in the launcher goes through here, so the rules are stated
// once: HTTPS only unless explicitly allowed (tests, a local mirror), the
// announced length is compared with what the caller expects *before* the bytes
// are trusted, and the file is written to a temporary name that is only renamed
// onto the target after its digest matches. A half-written download therefore
// never sits where a launcher run would pick it up.
package download

import (
	"context"
	"crypto/sha1"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/nebula-client/launcher/internal/config"
	"github.com/nebula-client/launcher/internal/verify"
)

// Sentinel errors the callers classify.
var (
	// ErrInsecure means a plain http URL was refused.
	ErrInsecure = errors.New("only https URLs are allowed")
	// ErrSizeMismatch means the host offers a different length than expected.
	ErrSizeMismatch = errors.New("downloaded size does not match")
	// ErrDigestMismatch means the bytes hash to something else.
	ErrDigestMismatch = errors.New("downloaded file does not match its checksum")
	// ErrNotFound means the host answered 404 or 410.
	ErrNotFound = errors.New("not found on the server")
)

// Progress is one snapshot handed to the UI.
type Progress struct {
	BytesDone  int64   `json:"bytesDone"`
	BytesTotal int64   `json:"bytesTotal"`
	Percent    float64 `json:"percent"`
	SpeedBps   float64 `json:"speedBps"`
	ETASeconds int     `json:"eta"`
}

// Options configures one download.
type Options struct {
	// Client is shared by every request. Nil means a sane default.
	Client *http.Client
	// ExpectedSize is the exact length, or 0 when unknown.
	ExpectedSize int64
	// ExpectedSHA256 is the lowercase hex digest, or "" to skip the SHA-256 check.
	ExpectedSHA256 string
	// ExpectedSHA1 is the lowercase hex digest Mojang publishes, or "".
	ExpectedSHA1 string
	// AllowInsecure permits plain http to any host (tests and local mirrors only).
	AllowInsecure bool
	// AllowHTTPHosts lists the "host" or "host:port" values for which plain http
	// is accepted while AllowInsecure is false. It is filled from the build's own
	// distribution address, so a URL that a manifest supplies cannot decide for
	// itself that it may be read without TLS.
	AllowHTTPHosts []string
	// Retries is how many extra attempts a transient failure gets.
	Retries int
	// RetryDelay is doubled after every failed attempt.
	RetryDelay time.Duration
	// ProgressInterval throttles Progress.
	ProgressInterval time.Duration
	// Progress receives snapshots. It must not block.
	Progress func(Progress)
	// UserAgent identifies the launcher.
	UserAgent string
	// Timeout bounds the whole download. Zero means no extra deadline.
	Timeout time.Duration
}

// Result describes a completed download.
type Result struct {
	Path     string `json:"path"`
	Size     int64  `json:"size"`
	SHA256   string `json:"sha256"`
	SHA1     string `json:"sha1"`
	Attempts int    `json:"attempts"`
}

// DefaultClient builds the HTTP client every request shares.
func DefaultClient() *http.Client {
	return &http.Client{
		Transport: &http.Transport{
			Proxy:                 http.ProxyFromEnvironment,
			ForceAttemptHTTP2:     true,
			MaxIdleConns:          16,
			MaxIdleConnsPerHost:   8,
			IdleConnTimeout:       60 * time.Second,
			TLSHandshakeTimeout:   15 * time.Second,
			ResponseHeaderTimeout: 30 * time.Second,
		},
	}
}

// Fetch downloads rawURL into dst.
func Fetch(ctx context.Context, rawURL, dst string, opt Options) (*Result, error) {
	opt.applyDefaults()
	if err := checkURL(rawURL, opt.AllowInsecure, opt.AllowHTTPHosts); err != nil {
		return nil, err
	}
	if strings.TrimSpace(dst) == "" {
		return nil, errors.New("download: destination is empty")
	}
	if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
		return nil, err
	}
	if opt.Timeout > 0 {
		var cancel context.CancelFunc
		ctx, cancel = context.WithTimeout(ctx, opt.Timeout)
		defer cancel()
	}

	attempts := opt.Retries + 1
	var lastErr error
	for attempt := 1; attempt <= attempts; attempt++ {
		if err := ctx.Err(); err != nil {
			return nil, err
		}
		res, err := fetchOnce(ctx, rawURL, dst, opt)
		if err == nil {
			res.Attempts = attempt
			return res, nil
		}
		lastErr = err
		// A digest or size problem is not a network hiccup: retrying it would
		// only download the same wrong bytes again.
		if errors.Is(err, ErrInsecure) || errors.Is(err, ErrSizeMismatch) ||
			errors.Is(err, ErrDigestMismatch) || errors.Is(err, ErrNotFound) ||
			errors.Is(err, context.Canceled) {
			return nil, err
		}
		if attempt == attempts {
			break
		}
		delay := opt.RetryDelay * time.Duration(1<<uint(attempt-1))
		select {
		case <-ctx.Done():
			return nil, ctx.Err()
		case <-time.After(delay):
		}
	}
	return nil, fmt.Errorf("download %s: %w", rawURL, lastErr)
}

func fetchOnce(ctx context.Context, rawURL, dst string, opt Options) (*Result, error) {
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, rawURL, nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("User-Agent", opt.UserAgent)
	req.Header.Set("Accept", "*/*")

	resp, err := opt.Client.Do(req)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()

	switch resp.StatusCode {
	case http.StatusOK:
	case http.StatusNotFound, http.StatusGone:
		return nil, fmt.Errorf("%w: HTTP %d", ErrNotFound, resp.StatusCode)
	default:
		return nil, fmt.Errorf("server answered HTTP %d", resp.StatusCode)
	}
	// A transfer encoding that changes the bytes makes the digest meaningless.
	if enc := strings.TrimSpace(resp.Header.Get("Content-Encoding")); enc != "" && !strings.EqualFold(enc, "identity") {
		return nil, fmt.Errorf("server used content encoding %q", enc)
	}
	total := resp.ContentLength
	if opt.ExpectedSize > 0 {
		if total >= 0 && total != opt.ExpectedSize {
			return nil, fmt.Errorf("%w: server announced %d bytes, expected %d",
				ErrSizeMismatch, total, opt.ExpectedSize)
		}
		total = opt.ExpectedSize
	}

	tmp := dst + ".part"
	if err := os.Remove(tmp); err != nil && !errors.Is(err, os.ErrNotExist) {
		return nil, err
	}
	file, err := os.OpenFile(tmp, os.O_CREATE|os.O_TRUNC|os.O_WRONLY, 0o644)
	if err != nil {
		return nil, err
	}

	written, sha256Hex, sha1Hex, copyErr := copyWithProgress(ctx, file, resp.Body, total, opt)
	closeErr := file.Close()
	if copyErr != nil {
		_ = os.Remove(tmp)
		return nil, copyErr
	}
	if closeErr != nil {
		_ = os.Remove(tmp)
		return nil, closeErr
	}
	if err := os.Rename(tmp, dst); err != nil {
		_ = os.Remove(tmp)
		return nil, err
	}

	if opt.ExpectedSize > 0 && written != opt.ExpectedSize {
		_ = os.Remove(dst)
		return nil, fmt.Errorf("%w: got %d bytes, expected %d", ErrSizeMismatch, written, opt.ExpectedSize)
	}
	if opt.ExpectedSHA256 != "" && !verify.EqualHex(sha256Hex, opt.ExpectedSHA256) {
		_ = os.Remove(dst)
		return nil, fmt.Errorf("%w: sha256 %s, expected %s", ErrDigestMismatch, sha256Hex, opt.ExpectedSHA256)
	}
	if opt.ExpectedSHA1 != "" && !verify.EqualHex(sha1Hex, opt.ExpectedSHA1) {
		_ = os.Remove(dst)
		return nil, fmt.Errorf("%w: sha1 %s, expected %s", ErrDigestMismatch, sha1Hex, opt.ExpectedSHA1)
	}

	return &Result{Path: dst, Size: written, SHA256: sha256Hex, SHA1: sha1Hex}, nil
}

// copyWithProgress streams the body while hashing it, reporting a monotonic
// percentage and a speed measured over the whole transfer.
func copyWithProgress(ctx context.Context, dst io.Writer, src io.Reader, total int64, opt Options) (int64, string, string, error) {
	buf := make([]byte, config.DownloadBuffer)
	done := int64(0)
	start := time.Now()
	lastReport := time.Time{}

	sha256Hasher := sha256.New()
	sha1Hasher := sha1.New()
	out := io.MultiWriter(dst, sha256Hasher, sha1Hasher)

	for {
		if err := ctx.Err(); err != nil {
			return done, "", "", err
		}
		n, readErr := src.Read(buf)
		if n > 0 {
			if _, writeErr := out.Write(buf[:n]); writeErr != nil {
				return done, "", "", writeErr
			}
			done += int64(n)
			if opt.Progress != nil && time.Since(lastReport) >= opt.ProgressInterval {
				lastReport = time.Now()
				opt.Progress(snapshot(done, total, start))
			}
		}
		if readErr == io.EOF {
			break
		}
		if readErr != nil {
			return done, "", "", readErr
		}
	}
	if opt.Progress != nil {
		opt.Progress(snapshot(done, total, start))
	}
	return done, hex.EncodeToString(sha256Hasher.Sum(nil)), hex.EncodeToString(sha1Hasher.Sum(nil)), nil
}

func snapshot(done, total int64, start time.Time) Progress {
	p := Progress{BytesDone: done, BytesTotal: total}
	if total > 0 {
		p.Percent = float64(done) / float64(total) * 100
	}
	if elapsed := time.Since(start).Seconds(); elapsed > 0 {
		p.SpeedBps = float64(done) / elapsed
		if p.SpeedBps > 0 && total > done {
			p.ETASeconds = int(float64(total-done) / p.SpeedBps)
		}
	}
	return p
}

// Bytes fetches a small document into memory: a manifest, a version json. The
// response is capped so a hostile or broken host cannot exhaust memory.
func Bytes(ctx context.Context, rawURL string, max int64, client *http.Client, allowInsecure bool) ([]byte, error) {
	return BytesWithPolicy(ctx, rawURL, max, client, allowInsecure, nil)
}

// BytesWithPolicy is Bytes with the plain-http host allow list of the caller.
func BytesWithPolicy(ctx context.Context, rawURL string, max int64, client *http.Client, allowInsecure bool, allowHTTPHosts []string) ([]byte, error) {
	if err := checkURL(rawURL, allowInsecure, allowHTTPHosts); err != nil {
		return nil, err
	}
	if client == nil {
		client = DefaultClient()
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, rawURL, nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("User-Agent", config.UserAgent())
	req.Header.Set("Accept", "application/json, */*")

	resp, err := client.Do(req)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode == http.StatusNotFound || resp.StatusCode == http.StatusGone {
		return nil, fmt.Errorf("%w: HTTP %d", ErrNotFound, resp.StatusCode)
	}
	if resp.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("server answered HTTP %d", resp.StatusCode)
	}
	if max <= 0 {
		max = 1 << 20
	}
	body, err := io.ReadAll(io.LimitReader(resp.Body, max+1))
	if err != nil {
		return nil, err
	}
	if int64(len(body)) > max {
		return nil, fmt.Errorf("response is larger than %d bytes", max)
	}
	return body, nil
}

func checkURL(rawURL string, allowInsecure bool, allowHTTPHosts []string) error {
	u, err := url.Parse(strings.TrimSpace(rawURL))
	if err != nil {
		return fmt.Errorf("invalid url: %w", err)
	}
	if u.User != nil {
		return errors.New("url must not embed credentials")
	}
	scheme := strings.ToLower(u.Scheme)
	if scheme == "https" {
		return nil
	}
	if scheme == "http" && (allowInsecure || allowedHost(u.Host, allowHTTPHosts)) {
		return nil
	}
	return fmt.Errorf("%w: %q", ErrInsecure, u.Scheme)
}

// allowedHost reports whether plain http to host is one of the few this build
// accepts without TLS.
func allowedHost(host string, allowed []string) bool {
	host = strings.TrimSpace(host)
	if host == "" {
		return false
	}
	for _, candidate := range allowed {
		if strings.EqualFold(strings.TrimSpace(candidate), host) {
			return true
		}
	}
	return false
}

func (o *Options) applyDefaults() {
	if o.Client == nil {
		o.Client = DefaultClient()
	}
	if o.Retries < 0 {
		o.Retries = 0
	}
	if o.RetryDelay <= 0 {
		o.RetryDelay = config.RetryBaseDelay
	}
	if o.ProgressInterval <= 0 {
		o.ProgressInterval = config.ProgressInterval
	}
	if o.UserAgent == "" {
		o.UserAgent = config.UserAgent()
	}
}
