package skins

import (
	"context"
	"errors"
	"image"
	"image/color"
	"image/png"
	"bytes"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/nebula-client/launcher/internal/account"
	"github.com/nebula-client/launcher/internal/config"
)

// protector stands in for DPAPI: it scrambles the bytes so a test can prove
// that a token is not readable in the vault's file. Never used outside a test.
type protector struct{}

func (protector) Protect(data []byte) ([]byte, error) {
	out := make([]byte, len(data))
	for i, b := range data {
		out[i] = b ^ 0x5a
	}
	return out, nil
}

func (protector) Unprotect(data []byte) ([]byte, error) {
	return protector{}.Protect(data)
}

func testProtector() account.Protector {
	value := protector{}
	return account.Protector{Protect: value.Protect, Unprotect: value.Unprotect}
}

// api is the Skins service in a test, with the three answers the flow needs.
type api struct {
	*httptest.Server
	mu      sync.Mutex
	linked  bool
	uploads int
	deletes int
	polls   int
	logouts int
	state   string
}

func newAPI(t *testing.T) *api {
	t.Helper()
	server := &api{state: "state-1"}
	mux := http.NewServeMux()
	mux.HandleFunc("/v1/link/start", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		w.WriteHeader(http.StatusCreated)
		_, _ = w.Write([]byte(`{"state":"state-1","code":"NBL-AAAA-AAAA","url":"https://skins.example/link","expiresIn":600}`))
	})
	mux.HandleFunc("/v1/link/state-1", func(w http.ResponseWriter, r *http.Request) {
		server.mu.Lock()
		server.polls++
		linked := server.linked
		server.mu.Unlock()
		w.Header().Set("Content-Type", "application/json")
		if !linked {
			_, _ = w.Write([]byte(`{"status":"pending"}`))
			return
		}
		_, _ = w.Write([]byte(`{"status":"confirmed","user":{"uuid":"7c9e6679-7425-40de-944b-e07fc1f90ae7","name":"Kirill","accountType":"microsoft","skin":null},"tokens":{"access":"nb_at_first","refresh":"nb_rt_first","expiresIn":3600}}`))
	})
	mux.HandleFunc("/v1/me", func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("Authorization") != "Bearer nb_at_first" && r.Header.Get("Authorization") != "Bearer nb_at_second" {
			w.WriteHeader(http.StatusUnauthorized)
			_, _ = w.Write([]byte(`{"error":"unauthorized"}`))
			return
		}
		// §6.5: the profile is the answer's `user`, and the token that
		// proved the request is its `tokens`.
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{"user":{"uuid":"7c9e6679-7425-40de-944b-e07fc1f90ae7","name":"Kirill","accountType":"microsoft","skin":{"url":"https://skins.example/skin.png","sha256":"aa","model":"slim","width":64,"height":64,"updatedAt":"2026-11-24T18:00:00Z"}},"tokens":{"expiresAt":"2026-11-24T19:03:11Z"}}`))
	})
	mux.HandleFunc("/v1/logout", func(w http.ResponseWriter, r *http.Request) {
		server.mu.Lock()
		server.logouts++
		server.mu.Unlock()
		w.WriteHeader(http.StatusNoContent)
	})
	mux.HandleFunc("/v1/tokens/refresh", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{"access":"nb_at_second","refresh":"nb_rt_second","expiresIn":3600}`))
	})
	mux.HandleFunc("/v1/me/skin", func(w http.ResponseWriter, r *http.Request) {
		server.mu.Lock()
		defer server.mu.Unlock()
		if r.Method == http.MethodDelete {
			server.deletes++
			_, _ = w.Write([]byte(`{"skin":null}`))
			return
		}
		server.uploads++
		_, _ = w.Write([]byte(`{"skin":{"url":"https://skins.example/skin.png","sha256":"bb","model":"slim","width":64,"height":64,"updatedAt":"2026-11-24T19:00:00Z"},"changed":true}`))
	})
	mux.HandleFunc("/v1/me/skins", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{"skins":[{"url":"https://skins.example/skin.png","sha256":"bb","model":"slim","width":64,"height":64,"updatedAt":"2026-11-24T19:00:00Z","current":true},{"url":"https://skins.example/a.png","sha256":"aa","model":"classic","width":64,"height":64,"updatedAt":"2026-11-24T18:00:00Z"}]}`))
	})
	server.Server = httptest.NewServer(mux)
	t.Cleanup(server.Close)
	return server
}

// skin is one 64×64 PNG for a test.
func skin(t *testing.T) []byte {
	t.Helper()
	pixels := image.NewNRGBA(image.Rect(0, 0, 64, 64))
	for y := 0; y < 64; y++ {
		for x := 0; x < 64; x++ {
			pixels.SetNRGBA(x, y, color.NRGBA{R: 0x30, G: 0x60, B: 0x90, A: 0xff})
		}
	}
	var buffer bytes.Buffer
	if err := png.Encode(&buffer, pixels); err != nil {
		t.Fatalf("png.Encode: %v", err)
	}
	return buffer.Bytes()
}

// open builds a service over one temporary vault.
func open(t *testing.T, server *api) (*Service, *Store) {
	t.Helper()
	store, err := OpenStore(filepath.Join(t.TempDir(), "skins.dat"), testProtector())
	if err != nil {
		t.Fatalf("OpenStore: %v", err)
	}
	service := New(Config{BaseURL: server.URL, Store: store, Client: server.Client()})
	return service, store
}

// TestTheLinkEndsWithAProtectedSession is §6.2 and §6.3: one attempt, one
// confirmed answer, the pair in the vault and not in the file's readable bytes.
func TestTheLinkEndsWithAProtectedSession(t *testing.T) {
	ctx := context.Background()
	server := newAPI(t)
	service, store := open(t, server)

	link, err := service.StartLink(ctx, "7c9e6679-7425-40de-944b-e07fc1f90ae7", "Kirill", "http://localhost:39090/nebula")
	if err != nil {
		t.Fatalf("StartLink: %v", err)
	}
	if link.Code != "NBL-AAAA-AAAA" || link.State == "" {
		t.Fatalf("unexpected link: %+v", link)
	}
	if _, _, ok := store.Identity(); ok {
		t.Fatal("the vault holds an identity before the site confirmed")
	}

	pending, err := service.PollLink(ctx, link.State)
	if err != nil || pending.Status != "pending" {
		t.Fatalf("PollLink = %+v, %v; want pending", pending, err)
	}
	server.mu.Lock()
	server.linked = true
	server.mu.Unlock()

	confirmed, err := service.PollLink(ctx, link.State)
	if err != nil {
		t.Fatalf("PollLink: %v", err)
	}
	if confirmed.Status != "confirmed" || confirmed.User == nil || confirmed.Tokens == nil {
		t.Fatalf("unexpected poll: %+v", confirmed)
	}
	uuid, name, ok := store.Identity()
	if !ok || uuid != confirmed.User.UUID || name != "Kirill" {
		t.Fatalf("the vault holds %q, %q, %v", uuid, name, ok)
	}
	if access, _, ok := store.Token(); !ok || access != "nb_at_first" {
		t.Fatalf("the vault holds %q, %v", access, ok)
	}

	// The pair is protected: the file on disk does not carry it in the clear.
	data, err := os.ReadFile(store.Path())
	if err != nil {
		t.Fatalf("read the vault: %v", err)
	}
	if bytes.Contains(data, []byte("nb_at_first")) || bytes.Contains(data, []byte("nb_rt_first")) {
		t.Fatal("the vault holds a readable token")
	}
}

// TestAnExpiredAccessTokenIsRenewed proves the rotation: a call the service
// refused is run once more after the pair is renewed, and the new pair is kept.
func TestAnExpiredAccessTokenIsRenewed(t *testing.T) {
	ctx := context.Background()
	server := newAPI(t)
	service, store := open(t, server)

	if err := store.Save("7c9e6679-7425-40de-944b-e07fc1f90ae7", "Kirill",
		Tokens{Access: "nb_at_gone", Refresh: "nb_rt_first", ExpiresIn: 3600}, time.Now()); err != nil {
		t.Fatalf("Save: %v", err)
	}
	profile, err := service.Me(ctx)
	if err != nil {
		t.Fatalf("Me: %v", err)
	}
	if profile.Name != "Kirill" || profile.Skin == nil || profile.Skin.Model != "slim" {
		t.Fatalf("unexpected profile: %+v", profile)
	}
	if access, _, ok := store.Token(); !ok || access != "nb_at_second" {
		t.Fatalf("the renewed pair was not kept: %q", access)
	}
}

// TestUploadDeleteAndHistory is the window's own three calls.
func TestUploadDeleteAndHistory(t *testing.T) {
	ctx := context.Background()
	server := newAPI(t)
	service, store := open(t, server)
	if err := store.Save("7c9e6679-7425-40de-944b-e07fc1f90ae7", "Kirill",
		Tokens{Access: "nb_at_first", Refresh: "nb_rt_first", ExpiresIn: 3600}, time.Now()); err != nil {
		t.Fatalf("Save: %v", err)
	}

	uploaded, changed, err := service.Upload(ctx, ModelSlim, skin(t))
	if err != nil {
		t.Fatalf("Upload: %v", err)
	}
	if !changed || uploaded.Model != "slim" || uploaded.SHA256 != "bb" {
		t.Fatalf("unexpected upload: %+v, changed=%v", uploaded, changed)
	}
	if history, err := service.History(ctx); err != nil || len(history) != 2 {
		t.Fatalf("History = %v, %v; want 2", history, err)
	} else if !history[0].Current || history[0].Model != "slim" {
		t.Fatalf("the newest entry is %+v", history[0])
	}
	if err := service.Delete(ctx); err != nil {
		t.Fatalf("Delete: %v", err)
	}
	server.mu.Lock()
	uploads, deletes := server.uploads, server.deletes
	server.mu.Unlock()
	if uploads != 1 || deletes != 1 {
		t.Fatalf("the API saw %d uploads and %d deletes", uploads, deletes)
	}

	// A model that is neither of the two is refused before anything is sent,
	// and an empty file with it.
	if _, _, err := service.Upload(ctx, "wide", skin(t)); !errors.Is(err, ErrRejected) {
		t.Fatalf("a wrong model = %v, want ErrRejected", err)
	}
	if _, _, err := service.Upload(ctx, ModelClassic, nil); !errors.Is(err, ErrRejected) {
		t.Fatalf("an empty file = %v, want ErrRejected", err)
	}
	server.mu.Lock()
	if server.uploads != 1 {
		t.Fatalf("a refused upload reached the API (%d)", server.uploads)
	}
	server.mu.Unlock()
}

func TestSignOutRemovesTheVault(t *testing.T) {
	ctx := context.Background()
	server := newAPI(t)
	service, store := open(t, server)
	if err := store.Save("7c9e6679-7425-40de-944b-e07fc1f90ae7", "Kirill",
		Tokens{Access: "nb_at_first", Refresh: "nb_rt_first", ExpiresIn: 3600}, time.Now()); err != nil {
		t.Fatalf("Save: %v", err)
	}
	if _, _, ok := store.Identity(); !ok {
		t.Fatal("the vault lost the identity it just kept")
	}

	if err := service.SignOut(); err != nil {
		t.Fatalf("SignOut: %v", err)
	}
	// §6.5: the family is revoked on the service, so the pair cannot be
	// used anywhere after the launcher forgets it.
	server.mu.Lock()
	logouts := server.logouts
	server.mu.Unlock()
	if logouts != 1 {
		t.Fatalf("the service saw %d logouts, want 1", logouts)
	}
	if _, _, ok := store.Identity(); ok {
		t.Fatal("the identity survived the sign-out")
	}
	if _, err := os.Stat(store.Path()); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("the vault's file survived the sign-out: %v", err)
	}
	// A call that needs a token is the window's "connect first", not a panic.
	if _, err := service.Me(ctx); !errors.Is(err, ErrNoSession) {
		t.Fatalf("Me without a session = %v, want ErrNoSession", err)
	}
}

// TestAnUnreachableServiceIsNotASuccess is the network case: a closed port is
// ErrNetwork, and the message carries no token.
func TestAnUnreachableServiceIsNotASuccess(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(http.ResponseWriter, *http.Request) {}))
	address := server.URL
	server.Close()

	store, err := OpenStore(filepath.Join(t.TempDir(), "skins.dat"), testProtector())
	if err != nil {
		t.Fatalf("OpenStore: %v", err)
	}
	if err := store.Save("7c9e6679-7425-40de-944b-e07fc1f90ae7", "Kirill",
		Tokens{Access: "nb_at_first", Refresh: "nb_rt_first", ExpiresIn: 3600}, time.Now()); err != nil {
		t.Fatalf("Save: %v", err)
	}
	service := New(Config{BaseURL: address, Store: store})
	if _, err := service.Me(context.Background()); !errors.Is(err, ErrNetwork) {
		t.Fatalf("Me = %v, want ErrNetwork", err)
	}
	if strings.Contains(errString(service), "nb_") {
		t.Fatal("an error message carries a token")
	}
}

func errString(service *Service) string {
	_, err := service.Me(context.Background())
	if err == nil {
		return ""
	}
	return err.Error()
}

// TestAnAddressThatIsNotHttpsIsRefused is the transport rule: the pair is
// never sent over plain http to a host that is not this machine.
func TestAnAddressThatIsNotHttpsIsRefused(t *testing.T) {
	for _, raw := range []string{
		"http://skins.example.test",
		"ftp://skins.example.test",
		"not an address",
	} {
		service := New(Config{BaseURL: raw})
		if service.Available() {
			t.Fatalf("%q must not be usable", raw)
		}
		if _, err := service.Me(context.Background()); err == nil {
			t.Fatalf("%q answered", raw)
		}
	}
	// An empty value is not an address at all: it is the build's own default,
	// which a launcher uses when -ldflags sets nothing. A build that carries
	// one is usable, and a build that carries none is not.
	fallback := New(Config{BaseURL: ""})
	carriesDefault := strings.TrimSpace(config.SkinsBaseURL) != ""
	if fallback.Available() != carriesDefault {
		t.Fatalf("the build's own address %q decides availability, and Available() = %t",
			config.SkinsBaseURL, fallback.Available())
	}
	for _, raw := range []string{"https://skins.example.test", "http://127.0.0.1:39082", "http://localhost:39082"} {
		if !New(Config{BaseURL: raw}).Available() {
			t.Fatalf("%q must be usable", raw)
		}
	}
}

// TestTheAccountAnswerIsWrapped is §6.5: GET /v1/me answers the profile as its
// `user`, so a body that carries a profile at the top level is not a profile
// and is refused rather than rendered with no name and no skin.
func TestTheAccountAnswerIsWrapped(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{"uuid":"7c9e6679-7425-40de-944b-e07fc1f90ae7","name":"Kirill","accountType":"microsoft","skin":null}`))
	}))
	defer server.Close()

	store, err := OpenStore(filepath.Join(t.TempDir(), "skins.dat"), testProtector())
	if err != nil {
		t.Fatalf("OpenStore: %v", err)
	}
	if err := store.Save("7c9e6679-7425-40de-944b-e07fc1f90ae7", "Kirill",
		Tokens{Access: "nb_at_first", Refresh: "nb_rt_first", ExpiresIn: 3600}, time.Now()); err != nil {
		t.Fatalf("Save: %v", err)
	}
	service := New(Config{BaseURL: server.URL, Store: store, Client: server.Client()})
	if profile, err := service.Me(context.Background()); !errors.Is(err, ErrBadAnswer) {
		t.Fatalf("Me = %+v, %v; want ErrBadAnswer", profile, err)
	}
}


// TestASkinFileIsReadFromTheServicesOwnAddress is §6.4 and the local run: the
// file is read from the address the API answered with, and a public plain http
// address is refused, so no token is ever sent over plain http to a host.
func TestASkinFileIsReadFromTheServicesOwnAddress(t *testing.T) {
	file := encodeSkin(t, 64, 64)
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "image/png")
		_, _ = w.Write(file)
	}))
	defer server.Close()

	service := New(Config{BaseURL: server.URL, Client: server.Client()})
	read, err := service.SkinPNG(context.Background(), server.URL+"/skins/aa.png", digestOf(file))
	if err != nil {
		t.Fatalf("SkinPNG: %v", err)
	}
	if !bytes.Equal(read, file) {
		t.Fatal("the file did not survive the read")
	}
	if _, err := service.SkinPNG(context.Background(), "http://skins.example.test/skin.png", digestOf(file)); !errors.Is(err, ErrRejected) {
		t.Fatalf("a public plain http file = %v, want ErrRejected", err)
	}
	if _, err := service.SkinPNG(context.Background(), server.URL+"/skins/aa.png", strings.Repeat("0", 64)); !errors.Is(err, ErrRejected) {
		t.Fatalf("a substituted digest = %v, want ErrRejected", err)
	}
	if _, err := service.SkinPNG(context.Background(), server.URL+"/skins/aa.png", ""); !errors.Is(err, ErrRejected) {
		t.Fatalf("a file without a digest = %v, want ErrRejected", err)
	}
}

// TestASkinFileMustBeThePNGOnThisService is what the address in an answer is
// allowed to be: another host is never asked at all, a redirect is refused
// rather than followed, and a body that is not a PNG or is larger than a skin
// is refused before the window sees it.
func TestASkinFileMustBeThePNGOnThisService(t *testing.T) {
	file := encodeSkin(t, 64, 64)
	requests := 0
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		requests++
		switch r.URL.Path {
		case "/skins/redirect.png":
			http.Redirect(w, r, "https://evil.example/skin.png", http.StatusFound)
		case "/skins/large.png":
			w.Header().Set("Content-Type", "image/png")
			_, _ = w.Write(append(append([]byte{}, file...), make([]byte, MaxSkinBytes)...))
		case "/skins/page.png":
			_, _ = w.Write([]byte("<!doctype html>"))
		case "/skins/other.png":
			w.Header().Set("Content-Type", "image/png")
			_, _ = w.Write(encodeSkin(t, 64, 32))
		default:
			w.Header().Set("Content-Type", "image/png")
			_, _ = w.Write(file)
		}
	}))
	defer server.Close()

	service := New(Config{BaseURL: server.URL, Client: server.Client()})
	for _, path := range []string{"/skins/redirect.png", "/skins/large.png", "/skins/page.png"} {
		if _, err := service.SkinPNG(context.Background(), server.URL+path, digestOf(file)); !errors.Is(err, ErrRejected) {
			t.Fatalf("%s = %v, want ErrRejected", path, err)
		}
	}

	before := requests
	if _, err := service.SkinPNG(context.Background(), "https://evil.example/skin.png", digestOf(file)); !errors.Is(err, ErrRejected) {
		t.Fatalf("another host = %v, want ErrRejected", err)
	}
	if requests != before {
		t.Fatal("another host was asked")
	}

	if _, err := service.SkinPNG(context.Background(), server.URL+"/skins/aa.png", digestOf(file)); err != nil {
		t.Fatalf("the service's own file: %v", err)
	}

	// A file that is the same address, a real PNG and small enough, but not
	// the image the answer named, is a substitution and is refused.
	if _, err := service.SkinPNG(context.Background(), server.URL+"/skins/other.png", digestOf(file)); !errors.Is(err, ErrRejected) {
		t.Fatalf("a substituted file = %v, want ErrRejected", err)
	}
}


// TestASkinFileStaysUnderTheAPIPath is the other half of the same rule: the
// address must be under the base the launcher was built with, so an answer
// cannot walk it to another path on the service's own host, and a dot segment
// cannot leave that path. Nothing is requested for an address that is refused.
func TestASkinFileStaysUnderTheAPIPath(t *testing.T) {
	file := encodeSkin(t, 64, 64)
	requests := 0
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		requests++
		w.Header().Set("Content-Type", "image/png")
		_, _ = w.Write(file)
	}))
	defer server.Close()

	service := New(Config{BaseURL: server.URL + "/api/skins", Client: server.Client()})
	for _, path := range []string{
		"/other/skin.png",
		"/api/skinsx/skin.png",
		"/api/skins/../admin.png",
		"/api/skins/%2e%2e/admin.png",
		"/api/skins/..%2fadmin.png",
	} {
		if _, err := service.SkinPNG(context.Background(), server.URL+path, digestOf(file)); !errors.Is(err, ErrRejected) {
			t.Fatalf("%s = %v, want ErrRejected", path, err)
		}
	}
	if requests != 0 {
		t.Fatalf("%d request(s) were made for an address outside the API's path", requests)
	}

	if _, err := service.SkinPNG(context.Background(), server.URL+"/api/skins/skins/aa.png", digestOf(file)); err != nil {
		t.Fatalf("a file under the API's path: %v", err)
	}
}
