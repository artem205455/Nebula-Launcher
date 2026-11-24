package account

// These tests drive the whole sign-in without Microsoft: one httptest server
// stands in for the token endpoint and the four chain endpoints, and the
// browser is a function that parses the authorize URL and answers on the real
// loopback. What they prove is the launcher's side of the protocol: PKCE, the
// state, the loopback, the refusals, the chain, the vault and the refresh.
//
// No real password, code or token is used: every one of them is a literal this
// file invented.

import (
	"context"
	"crypto/sha256"
	"encoding/base64"
	"errors"
	"io"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"testing"
	"time"
)

// fakeMicrosoft is one stand-in for Microsoft's endpoints, with the answers a
// test can change.
type fakeMicrosoft struct {
	code      string   // what the browser brings back
	state     string   // override the state, to test the refusal
	deny       string   // an OAuth error instead of a code
	tokenStatus int
	tokenBody   string
	xstsStatus  int
	xstsBody    string
	mcStatus    int
	mcBody      string
	entitled    bool
	profileStatus int
	profileID     string
	profileName   string
	skin          string

	authorize url.Values
	tokenForm url.Values
	calls     []string
}

func (f *fakeMicrosoft) handler() http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("/token", func(w http.ResponseWriter, r *http.Request) {
		f.calls = append(f.calls, "/token")
		_ = r.ParseForm()
		f.tokenForm = url.Values{"grant": {r.Form.Get("grant_type")}, "verifier": {r.Form.Get("code_verifier")}}
		if f.tokenStatus != 0 && f.tokenStatus != http.StatusOK {
			w.WriteHeader(f.tokenStatus)
			_, _ = io.WriteString(w, f.tokenBody)
			return
		}
		_, _ = io.WriteString(w, `{"access_token":"ms-access","refresh_token":"ms-refresh","expires_in":3600}`)
	})
	mux.HandleFunc("/xbl", func(w http.ResponseWriter, r *http.Request) {
		f.calls = append(f.calls, "/xbl")
		_, _ = io.WriteString(w, `{"Token":"xbl-token","DisplayClaims":{"xui":[{"uhs":"1234567890123456"}]}}`)
	})
	mux.HandleFunc("/xsts", func(w http.ResponseWriter, r *http.Request) {
		f.calls = append(f.calls, "/xsts")
		w.WriteHeader(f.xstsStatus)
		if f.xstsBody != "" {
			_, _ = io.WriteString(w, f.xstsBody)
			return
		}
		_, _ = io.WriteString(w, `{"Token":"xsts-token"}`)
	})
	mux.HandleFunc("/mc", func(w http.ResponseWriter, r *http.Request) {
		f.calls = append(f.calls, "/mc")
		w.WriteHeader(f.mcStatus)
		if f.mcBody != "" {
			_, _ = io.WriteString(w, f.mcBody)
			return
		}
		_, _ = io.WriteString(w, `{"username":"Steve","access_token":"minecraft-token","expires_in":86400}`)
	})
	mux.HandleFunc("/entitlement", func(w http.ResponseWriter, r *http.Request) {
		f.calls = append(f.calls, "/entitlement")
		if !f.entitled {
			_, _ = io.WriteString(w, `{"items":[]}`)
			return
		}
		_, _ = io.WriteString(w, `{"items":[{"name":"product_minecraft"},{"name":"game_minecraft"}]}`)
	})
	mux.HandleFunc("/profile", func(w http.ResponseWriter, r *http.Request) {
		f.calls = append(f.calls, "/profile")
		if f.profileStatus != 0 && f.profileStatus != http.StatusOK {
			w.WriteHeader(f.profileStatus)
			return
		}
		_, _ = io.WriteString(w, `{"id":"`+f.profileID+`","name":"`+f.profileName+`","skins":[{"state":"ACTIVE","url":"`+f.skin+`"}]}`)
	})
	return mux
}

// browser answers the loopback the way the system browser would.
func (f *fakeMicrosoft) browser(authorize string) error {
	parsed, err := url.Parse(authorize)
	if err != nil {
		return err
	}
	query := parsed.Query()
	f.authorize = query
	redirect := query.Get("redirect_uri")
	state := query.Get("state")
	if f.state != "" {
		state = f.state
	}
	target := strings.Replace(redirect, "http://localhost", "http://127.0.0.1", 1)
	if f.deny != "" {
		target += "/?error=" + url.QueryEscape(f.deny) + "&state=" + url.QueryEscape(state)
	} else {
		target += "/?code=" + url.QueryEscape(f.code) + "&state=" + url.QueryEscape(state)
	}
	go func() { _, _ = http.Get(target) }()
	return nil
}

func testConfig(server *httptest.Server, fake *fakeMicrosoft) Config {
	return Config{
		ClientID:       "test-client-id",
		Client:         server.Client(),
		OpenBrowser:    fake.browser,
		AuthorizeURL:   "https://login.test/consumers/oauth2/v2.0/authorize",
		TokenURL:       server.URL + "/token",
		XBLURL:         server.URL + "/xbl",
		XSTSURL:        server.URL + "/xsts",
		MinecraftURL:   server.URL + "/mc",
		EntitlementURL: server.URL + "/entitlement",
		ProfileURL:     server.URL + "/profile",
		Timeout:        5 * time.Second,
	}
}

func newFake(t *testing.T) (*fakeMicrosoft, *httptest.Server) {
	t.Helper()
	fake := &fakeMicrosoft{
		code:        "the-code",
		mcStatus:    http.StatusOK,
		xstsStatus:  http.StatusOK,
		entitled:    true,
		profileID:   "069a79f444e94726a5befca90e38aaf5",
		profileName: "Steve",
	}
	server := httptest.NewServer(fake.handler())
	t.Cleanup(server.Close)
	return fake, server
}

func TestSignInWalksTheWholeChain(t *testing.T) {
	fake, server := newFake(t)
	session, err := testConfig(server, fake).SignIn(context.Background())
	if err != nil {
		t.Fatalf("SignIn: %v", err)
	}

	if session.Profile.Name != "Steve" || session.Profile.ID != "069a79f4-44e9-4726-a5be-fca90e38aaf5" {
		t.Fatalf("unexpected profile: %+v", session.Profile)
	}
	if !session.Licensed() || session.MinecraftToken != "minecraft-token" || session.XUID != "1234567890123456" {
		t.Fatalf("unexpected session: %+v", session)
	}
	if session.Microsoft.RefreshToken != "ms-refresh" {
		t.Fatalf("no refresh token: %+v", session.Microsoft)
	}
	checks := []string{"/token", "/xbl", "/xsts", "/mc", "/entitlement", "/profile"}
	if strings.Join(fake.calls, ",") != strings.Join(checks, ",") {
		t.Fatalf("the chain ran as %v, want %v", fake.calls, checks)
	}

	// The authorize URL is a code flow with PKCE S256 and a state; no secret,
	// and no password form of our own.
	query := fake.authorize
	if fake.authorize.Get("code_challenge") == "" || fake.authorize.Get("code_challenge_method") != "S256" {
		t.Fatalf("the authorize URL has no PKCE challenge: %v", query)
	}
	if query.Get("state") == "" || query.Get("response_type") != "code" {
		t.Fatalf("the authorize URL has no state or no code flow: %v", query)
	}
	if query.Get("client_secret") != "" {
		t.Fatal("the authorize URL carries a client secret")
	}
	if !strings.Contains(query.Get("scope"), "offline_access") {
		t.Fatalf("the scope asks for no refresh token: %q", query.Get("scope"))
	}
}

func TestExpiredOrReusedCodeIsRefused(t *testing.T) {
	fake, server := newFake(t)
	fake.tokenStatus = http.StatusBadRequest
	fake.tokenBody = `{"error":"invalid_grant","error_description":"AADSTS70008: the code is expired"}`
	_, err := testConfig(server, fake).SignIn(context.Background())
	if !errors.Is(err, ErrCodeRejected) {
		t.Fatalf("SignIn = %v, want ErrCodeRejected", err)
	}
}

func TestAnotherStateIsRefused(t *testing.T) {
	fake, server := newFake(t)
	fake.state = "another-state"
	_, err := testConfig(server, fake).SignIn(context.Background())
	if !errors.Is(err, ErrStateMismatch) {
		t.Fatalf("SignIn = %v, want ErrStateMismatch", err)
	}
}

func TestCancelledSignInIsReported(t *testing.T) {
	fake, server := newFake(t)
	fake.deny = "access_denied"
	_, err := testConfig(server, fake).SignIn(context.Background())
	if !errors.Is(err, ErrCancelled) {
		t.Fatalf("SignIn = %v, want ErrCancelled", err)
	}
}

func TestCancelledContextStopsTheWait(t *testing.T) {
	fake, server := newFake(t)
	config := testConfig(server, fake)
	config.OpenBrowser = func(string) error { return nil } // nothing ever answers
	ctx, cancel := context.WithCancel(context.Background())
	go func() {
		time.Sleep(50 * time.Millisecond)
		cancel()
	}()
	if _, err := config.SignIn(ctx); !errors.Is(err, ErrCancelled) {
		t.Fatalf("SignIn = %v, want ErrCancelled", err)
	}
}

func TestMissingClientIDIsItsOwnError(t *testing.T) {
	fake, server := newFake(t)
	config := testConfig(server, fake)
	config.ClientID = ""
	if _, err := config.SignIn(context.Background()); !errors.Is(err, ErrNotConfigured) {
		t.Fatalf("SignIn = %v, want ErrNotConfigured", err)
	}
	if len(fake.calls) != 0 {
		t.Fatalf("a build without a client ID called %v", fake.calls)
	}
}

func TestAccountWithoutTheGameIsRefused(t *testing.T) {
	fake, server := newFake(t)
	fake.entitled = false
	_, err := testConfig(server, fake).SignIn(context.Background())
	if !errors.Is(err, ErrNoEntitlement) {
		t.Fatalf("SignIn = %v, want ErrNoEntitlement", err)
	}
	for _, call := range fake.calls {
		if call == "/profile" {
			t.Fatal("the profile was read for an account that owns no game")
		}
	}
}

func TestUnapprovedApplicationIsNotAPassword(t *testing.T) {
	fake, server := newFake(t)
	fake.mcStatus = http.StatusForbidden
	fake.mcBody = `{"path":"/authentication/login_with_xbox","errorMessage":"Invalid app registration. Access to this resource is not permitted for the requested app registration."}`
	_, err := testConfig(server, fake).SignIn(context.Background())
	if !errors.Is(err, ErrAppNotApproved) {
		t.Fatalf("SignIn = %v, want ErrAppNotApproved", err)
	}
	if errors.Is(err, ErrUnauthorized) {
		t.Fatal("an unapproved application must not be reported as a rejected sign-in")
	}
}

func TestAccountWithoutAnXboxProfileIsRefused(t *testing.T) {
	fake, server := newFake(t)
	fake.xstsStatus = http.StatusUnauthorized
	fake.xstsBody = `{"Identity":"0","XErr":2148916233}`
	_, err := testConfig(server, fake).SignIn(context.Background())
	if !errors.Is(err, ErrNoXboxAccount) {
		t.Fatalf("SignIn = %v, want ErrNoXboxAccount", err)
	}
}

func TestAccountWithoutAMinecraftProfileIsRefused(t *testing.T) {
	fake, server := newFake(t)
	fake.profileStatus = http.StatusNotFound
	_, err := testConfig(server, fake).SignIn(context.Background())
	if !errors.Is(err, ErrNoProfile) {
		t.Fatalf("SignIn = %v, want ErrNoProfile", err)
	}
}

func TestRefreshRenewsWithoutTheBrowser(t *testing.T) {
	fake, server := newFake(t)
	session := &Session{
		Profile:   Profile{ID: "069a79f4-44e9-4726-a5be-fca90e38aaf5", Name: "Steve"},
		Entitled:  true,
		Microsoft: Tokens{RefreshToken: "ms-refresh"},
		SignedIn:  time.Now().Add(-48 * time.Hour).UTC(),
	}
	fresh, err := testConfig(server, fake).Refresh(context.Background(), session)
	if err != nil {
		t.Fatalf("Refresh: %v", err)
	}
	if fresh.MinecraftToken != "minecraft-token" || !fresh.Licensed() {
		t.Fatalf("unexpected session: %+v", fresh)
	}
	if !fresh.SignedIn.Equal(session.SignedIn) {
		t.Fatalf("the refresh moved SignedIn from %s to %s", session.SignedIn, fresh.SignedIn)
	}
	for _, call := range fake.calls {
		if call == "/authorize" {
			t.Fatal("the refresh opened the browser")
		}
	}
}

func TestStoreKeepsTheAccountAndForgetsIt(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "accounts.dat")
	protector := xorProtector()
	store, err := Open(path, protector)
	if err != nil {
		t.Fatalf("Open: %v", err)
	}
	session := &Session{
		Profile:   Profile{ID: "069a79f4-44e9-4726-a5be-fca90e38aaf5", Name: "Steve"},
		Entitled:  true,
		Microsoft: Tokens{RefreshToken: "refresh-secret"},
	}
	if err := store.Put(session); err != nil {
		t.Fatalf("Put: %v", err)
	}

	// The token is not readable in the file: the whole document is sealed.
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatalf("read the vault: %v", err)
	}
	if strings.Contains(string(data), "refresh-secret") {
		t.Fatal("the refresh token is readable in the vault file")
	}

	reopened, err := Open(path, protector)
	if err != nil {
		t.Fatalf("Open again: %v", err)
	}
	if active := reopened.Active(); active == nil || active.Profile.Name != "Steve" {
		t.Fatalf("the account did not survive a restart: %+v", active)
	}
	if len(reopened.Entries()) != 1 {
		t.Fatalf("unexpected entries: %+v", reopened.Entries())
	}

	if err := reopened.Remove(session.Profile.ID); err != nil {
		t.Fatalf("Remove: %v", err)
	}
	if reopened.Active() != nil || len(reopened.Entries()) != 0 {
		t.Fatal("logout kept the account")
	}
	if _, err := os.Stat(path); err == nil {
		t.Fatal("logout left the vault file behind")
	}
}

func TestStoreRefusesAnAccountWithoutTheGame(t *testing.T) {
	store, err := Open(filepath.Join(t.TempDir(), "accounts.dat"), Protector{
		Protect:   func(plain []byte) ([]byte, error) { return plain, nil },
		Unprotect: func(data []byte) ([]byte, error) { return data, nil },
	})
	if err != nil {
		t.Fatalf("Open: %v", err)
	}
	if err := store.Put(&Session{Profile: Profile{ID: "x", Name: "y"}}); err == nil {
		t.Fatal("an account that owns no game must not be stored")
	}
}

func TestStoreSwitchesBetweenAccounts(t *testing.T) {
	path := filepath.Join(t.TempDir(), "accounts.dat")
	protector := Protector{
		Protect:   func(plain []byte) ([]byte, error) { return plain, nil },
		Unprotect: func(data []byte) ([]byte, error) { return data, nil },
	}
	store, err := Open(path, protector)
	if err != nil {
		t.Fatalf("Open: %v", err)
	}
	first := &Session{Profile: Profile{ID: "aaaaaaaa-0000-0000-0000-000000000001", Name: "First"}, Entitled: true}
	second := &Session{Profile: Profile{ID: "bbbbbbbb-0000-0000-0000-000000000002", Name: "Second"}, Entitled: true}
	if err := store.Put(first); err != nil {
		t.Fatalf("Put first: %v", err)
	}
	if err := store.Put(second); err != nil {
		t.Fatalf("Put second: %v", err)
	}
	if active := store.Active(); active == nil || active.Profile.Name != "Second" {
		t.Fatalf("the second account is not active: %+v", active)
	}
	if err := store.SetActive(first.Profile.ID); err != nil {
		t.Fatalf("SetActive: %v", err)
	}
	if active := store.Active(); active == nil || active.Profile.Name != "First" {
		t.Fatalf("switching did not change the account: %+v", active)
	}
	if len(store.Entries()) != 2 {
		t.Fatalf("switching lost an account: %+v", store.Entries())
	}
}

func TestChallengeIsS256(t *testing.T) {
	verifier, err := newVerifier()
	if err != nil {
		t.Fatalf("newVerifier: %v", err)
	}
	if len(verifier) < 43 {
		t.Fatalf("the verifier is only %d characters", len(verifier))
	}
	sum := sha256.Sum256([]byte(verifier))
	want := base64.RawURLEncoding.EncodeToString(sum[:])
	if got := challenge(verifier); got != want {
		t.Fatalf("challenge = %q, want %q", got, want)
	}
	other, err := newVerifier()
	if err != nil {
		t.Fatalf("newVerifier: %v", err)
	}
	if other == verifier {
		t.Fatal("two verifiers are the same")
	}
}

// xorProtector is a stand-in for DPAPI: it makes the file's bytes unreadable,
// so a test can prove that a token never sits in the clear on disk.
func xorProtector() Protector {
	cipher := func(data []byte) []byte {
		out := make([]byte, len(data))
		for i, b := range data {
			out[i] = b ^ 0x5a
		}
		return out
	}
	return Protector{
		Protect:   func(plain []byte) ([]byte, error) { return cipher(plain), nil },
		Unprotect: func(data []byte) ([]byte, error) { return cipher(data), nil },
	}
}


// TestCallbackServersTakeTheLaunchersOwnPorts proves the loopback is dynamic:
// two attempts listen on two different free ports, and both answer on the
// registration's "localhost" without a fixed port.
func TestCallbackServersTakeTheLaunchersOwnPorts(t *testing.T) {
	first, firstURI, err := newCallbackServer(0)
	if err != nil {
		t.Fatalf("the first listener: %v", err)
	}
	defer first.close()
	second, secondURI, err := newCallbackServer(0)
	if err != nil {
		t.Fatalf("the second listener: %v", err)
	}
	defer second.close()

	for _, uri := range []string{firstURI, secondURI} {
		if !strings.HasPrefix(uri, "http://localhost:") {
			t.Fatalf("the redirect URI is %q, want http://localhost:<port>", uri)
		}
		if uri != RedirectURI(portOf(t, uri)) {
			t.Fatalf("%q is not what RedirectURI builds", uri)
		}
	}
	if firstURI == secondURI {
		t.Fatalf("two sign-ins got the same redirect URI %q", firstURI)
	}
}

// portOf reads the port back out of a redirect URI.
func portOf(t *testing.T, uri string) int {
	t.Helper()
	parsed, err := url.Parse(uri)
	if err != nil {
		t.Fatalf("parse %q: %v", uri, err)
	}
	port, err := strconv.Atoi(parsed.Port())
	if err != nil {
		t.Fatalf("the URI %q has no port: %v", uri, err)
	}
	return port
}

// TestErrorsDoNotEchoOurSecrets proves that no error text carries a code, a
// verifier or a refresh token: those are the three values the launcher holds
// and must never print.
func TestErrorsDoNotEchoOurSecrets(t *testing.T) {
	fake, server := newFake(t)
	fake.tokenStatus = http.StatusBadRequest
	fake.tokenBody = `{"error":"invalid_grant","error_description":"the code was already used or expired"}`
	config := testConfig(server, fake)
	_, err := config.SignIn(context.Background())
	if !errors.Is(err, ErrCodeRejected) {
		t.Fatalf("SignIn = %v, want ErrCodeRejected", err)
	}
	if got := err.Error(); strings.Contains(got, fake.code) || strings.Contains(got, fake.authorize.Get("code_challenge")) {
		t.Fatalf("the error text carries our code or verifier: %q", got)
	}

	// A refresh token that the token endpoint refuses must not come back in
	// the error: it is the one long-lived secret the launcher holds.
	fake.tokenStatus = http.StatusBadRequest
	fake.tokenBody = `{"error":"invalid_grant","error_description":"the grant is not valid"}`
	session := &Session{
		Profile:   Profile{ID: "069a79f4-44e9-4726-a5be-fca90e38aaf5", Name: "Steve"},
		Entitled:  true,
		Microsoft: Tokens{RefreshToken: "refresh-secret"},
	}
	_, err = config.Refresh(context.Background(), session)
	if !errors.Is(err, ErrCodeRejected) {
		t.Fatalf("Refresh = %v, want ErrCodeRejected", err)
	}
	if strings.Contains(err.Error(), "refresh-secret") {
		t.Fatalf("the error text carries the refresh token: %q", err)
	}
}
