package download

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func serverFor(t *testing.T, body []byte, status int) *httptest.Server {
	t.Helper()
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/file" {
			http.NotFound(w, r)
			return
		}
		if status != http.StatusOK {
			w.WriteHeader(status)
			return
		}
		w.Header().Set("Content-Length", itoa(len(body)))
		_, _ = w.Write(body)
	}))
	t.Cleanup(server.Close)
	return server
}

func itoa(n int) string {
	if n == 0 {
		return "0"
	}
	digits := ""
	for n > 0 {
		digits = string(rune('0'+n%10)) + digits
		n /= 10
	}
	return digits
}

func digest(body []byte) string {
	sum := sha256.Sum256(body)
	return hex.EncodeToString(sum[:])
}

func TestFetchVerifiesTheDigest(t *testing.T) {
	body := []byte("nebula payload")
	server := serverFor(t, body, http.StatusOK)
	dst := filepath.Join(t.TempDir(), "file.bin")

	result, err := Fetch(context.Background(), server.URL+"/file", dst, Options{
		AllowInsecure:  true,
		ExpectedSize:   int64(len(body)),
		ExpectedSHA256: digest(body),
		Retries:        0,
	})
	if err != nil {
		t.Fatalf("Fetch: %v", err)
	}
	if result.Size != int64(len(body)) {
		t.Fatalf("size = %d, want %d", result.Size, len(body))
	}
	data, err := os.ReadFile(dst)
	if err != nil {
		t.Fatalf("read: %v", err)
	}
	if string(data) != string(body) {
		t.Fatalf("unexpected content %q", data)
	}
	if _, err := os.Stat(dst + ".part"); !os.IsNotExist(err) {
		t.Fatal("the partial file must not survive a successful download")
	}
}

func TestFetchRefusesAWrongDigestAndLeavesNothing(t *testing.T) {
	body := []byte("tampered")
	server := serverFor(t, body, http.StatusOK)
	dst := filepath.Join(t.TempDir(), "file.bin")

	_, err := Fetch(context.Background(), server.URL+"/file", dst, Options{
		AllowInsecure:  true,
		ExpectedSHA256: digest([]byte("something else")),
		Retries:        0,
	})
	if err == nil {
		t.Fatal("a wrong digest must fail the download")
	}
	if _, statErr := os.Stat(dst); !os.IsNotExist(statErr) {
		t.Fatal("a file that failed its digest must not be left behind")
	}
}

func TestFetchRefusesASizeMismatchBeforeCopying(t *testing.T) {
	body := []byte("12345")
	server := serverFor(t, body, http.StatusOK)
	dst := filepath.Join(t.TempDir(), "file.bin")

	_, err := Fetch(context.Background(), server.URL+"/file", dst, Options{
		AllowInsecure: true,
		ExpectedSize:  int64(len(body)) + 1,
		Retries:       0,
	})
	if err == nil {
		t.Fatal("a different announced length must fail the download")
	}
}

func TestFetchRefusesPlainHTTP(t *testing.T) {
	dst := filepath.Join(t.TempDir(), "file.bin")
	_, err := Fetch(context.Background(), "http://example.invalid/file", dst, Options{Retries: 0})
	if err == nil {
		t.Fatal("plain http must be refused")
	}
}

func TestFetchReportsNotFound(t *testing.T) {
	server := serverFor(t, nil, http.StatusNotFound)
	dst := filepath.Join(t.TempDir(), "file.bin")
	_, err := Fetch(context.Background(), server.URL+"/file", dst, Options{AllowInsecure: true, Retries: 0})
	if err == nil {
		t.Fatal("a 404 must fail the download")
	}
}

func TestFetchRetriesTransientFailures(t *testing.T) {
	var calls int
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		calls++
		if calls < 3 {
			w.WriteHeader(http.StatusInternalServerError)
			return
		}
		w.Header().Set("Content-Length", "2")
		_, _ = w.Write([]byte("ok"))
	}))
	t.Cleanup(server.Close)

	dst := filepath.Join(t.TempDir(), "file.bin")
	_, err := Fetch(context.Background(), server.URL, dst, Options{
		AllowInsecure: true,
		Retries:       2,
		RetryDelay:    time.Millisecond,
	})
	if err != nil {
		t.Fatalf("Fetch with retries: %v", err)
	}
	if calls != 3 {
		t.Fatalf("expected 3 attempts, got %d", calls)
	}
}

func TestBytesRespectsTheLimit(t *testing.T) {
	server := serverFor(t, []byte("0123456789"), http.StatusOK)
	client := DefaultClient()
	if _, err := Bytes(context.Background(), server.URL+"/file", 4, client, true); err == nil {
		t.Fatal("a document over the cap must be refused")
	}
	body, err := Bytes(context.Background(), server.URL+"/file", 64, client, true)
	if err != nil {
		t.Fatalf("Bytes: %v", err)
	}
	if string(body) != "0123456789" {
		t.Fatalf("unexpected body %q", body)
	}
}

// TestPlainHTTPIsAllowedOnlyForTheConfiguredHost pins the allow list: a build
// that was given an http distribution host can fetch from that host and from
// nowhere else.
func TestPlainHTTPIsAllowedOnlyForTheConfiguredHost(t *testing.T) {
	server := serverFor(t, []byte("manifest"), http.StatusOK)
	host := strings.TrimPrefix(server.URL, "http://")
	if host == server.URL {
		t.Fatalf("unexpected test server URL %q", server.URL)
	}
	client := DefaultClient()

	if _, err := BytesWithPolicy(context.Background(), server.URL+"/file", 64, client, false, []string{host}); err != nil {
		t.Fatalf("the configured host must be accepted: %v", err)
	}
	if _, err := BytesWithPolicy(context.Background(), server.URL+"/file", 64, client, false, []string{"151.115.98.31:39080"}); !errors.Is(err, ErrInsecure) {
		t.Fatalf("got %v, want ErrInsecure", err)
	}
	if _, err := Fetch(context.Background(), server.URL+"/file", filepath.Join(t.TempDir(), "f"), Options{
		AllowHTTPHosts: []string{"151.115.98.31:39081"},
		Retries:        0,
	}); !errors.Is(err, ErrInsecure) {
		t.Fatalf("got %v, want ErrInsecure", err)
	}
	if _, err := Fetch(context.Background(), server.URL+"/file", filepath.Join(t.TempDir(), "f"), Options{
		AllowHTTPHosts: []string{host},
		Retries:        0,
	}); err != nil {
		t.Fatalf("the configured host must be accepted: %v", err)
	}
}
