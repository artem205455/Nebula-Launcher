package account

import (
	"context"
	"crypto/subtle"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"strings"
	"time"
)

// callbackPage is what the browser shows once Microsoft has answered. It is one
// small page with no script and no external resource.
const callbackPage = `<!doctype html>
<html lang="en"><meta charset="utf-8"><title>Nebula</title>
<style>
body{background:#0a0e16;color:#edf2f8;font:15px "Segoe UI",Arial,sans-serif;
display:grid;place-items:center;height:100vh;margin:0;text-align:center}
h1{font-weight:300;letter-spacing:.24em;font-size:26px}
p{color:#9aa7b8}
</style>
<h1>NEBULA</h1><p>The sign-in finished. You can close this page and return to the launcher.</p>
</html>`

// authorizeURL builds the page the system browser opens: the code flow with
// PKCE (S256), the state the answer must carry, and select_account, so an
// already signed-in browser asks the player which account to use.
func (c Config) authorizeURL(redirect, state, challenge string) string {
	params := url.Values{}
	params.Set("client_id", c.ClientID)
	params.Set("response_type", "code")
	params.Set("redirect_uri", redirect)
	params.Set("response_mode", "query")
	params.Set("scope", c.Scope)
	params.Set("state", state)
	params.Set("code_challenge", challenge)
	params.Set("code_challenge_method", "S256")
	params.Set("prompt", "select_account")
	return c.AuthorizeURL + "?" + params.Encode()
}

// callbackAnswer is one answer from the loopback server.
type callbackAnswer struct {
	code  string
	state string
	err   error
}

// callbackServer is the loopback listener the browser answers on. It binds
// 127.0.0.1 only, so no other machine can reach it, and it is closed as soon as
// one answer has arrived: a code can never be used twice through it.
type callbackServer struct {
	listener net.Listener
	server   *http.Server
	answers  chan callbackAnswer
	redirect string
}

func newCallbackServer(port int) (*callbackServer, string, error) {
	listener, err := net.Listen("tcp", fmt.Sprintf("127.0.0.1:%d", port))
	if err != nil {
		return nil, "", fmt.Errorf("cannot listen on 127.0.0.1: %w", err)
	}
	address, ok := listener.Addr().(*net.TCPAddr)
	if !ok {
		_ = listener.Close()
		return nil, "", errors.New("the loopback listener has no port")
	}
	// The listener binds 127.0.0.1; the redirect URI says "localhost",
	// because Microsoft's loopback exception is registered on that name and
	// ignores the port for a native application.
	redirect := fmt.Sprintf("http://localhost:%d", address.Port)
	s := &callbackServer{
		listener: listener,
		answers:  make(chan callbackAnswer, 1),
		redirect: redirect,
	}
	mux := http.NewServeMux()
	mux.HandleFunc("/", s.handle)
	s.server = &http.Server{Handler: mux, ReadHeaderTimeout: 10 * time.Second}
	go func() { _ = s.server.Serve(listener) }()
	return s, redirect, nil
}

func (s *callbackServer) handle(w http.ResponseWriter, r *http.Request) {
	query := r.URL.Query()
	if query.Get("code") == "" && query.Get("error") == "" {
		// A favicon or a preflight is not an answer; it must not take the
		// one slot the real answer needs.
		w.WriteHeader(http.StatusNoContent)
		return
	}

	answer := callbackAnswer{code: query.Get("code"), state: query.Get("state")}
	if problem := query.Get("error"); problem != "" {
		description := query.Get("error_description")
		switch problem {
		case "access_denied", "consent_required", "interaction_required", "login_required":
			answer.err = ErrCancelled
		default:
			answer.err = fmt.Errorf("%w: %s %s", ErrUnauthorized, problem, description)
		}
	}
	w.Header().Set("Content-Type", "text/html; charset=utf-8")
	_, _ = io.WriteString(w, callbackPage)
	select {
	case s.answers <- answer:
	default:
	}
}

// wait blocks until the browser answers, the player cancels, or the sign-in
// times out.
func (s *callbackServer) wait(ctx context.Context, want string, timeout time.Duration) (string, error) {
	timer := time.NewTimer(timeout)
	defer timer.Stop()
	for {
		select {
		case <-ctx.Done():
			return "", ErrCancelled
		case <-timer.C:
			return "", fmt.Errorf("%w: the browser did not answer within %s", ErrCancelled, timeout)
		case answer := <-s.answers:
			if answer.err != nil {
				return "", answer.err
			}
			if subtle.ConstantTimeCompare([]byte(answer.state), []byte(want)) != 1 {
				return "", ErrStateMismatch
			}
			if strings.TrimSpace(answer.code) == "" {
				return "", ErrCodeRejected
			}
			return answer.code, nil
		}
	}
}

func (s *callbackServer) close() {
	if s == nil {
		return
	}
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
	defer cancel()
	_ = s.server.Shutdown(ctx)
	_ = s.listener.Close()
}

// tokenResponse is Microsoft's answer on the token endpoint.
type tokenResponse struct {
	AccessToken      string `json:"access_token"`
	RefreshToken     string `json:"refresh_token"`
	ExpiresIn        int    `json:"expires_in"`
	Error            string `json:"error"`
	ErrorDescription string `json:"error_description"`
}

// exchange turns an authorization code into tokens. The verifier is what proves
// the code was issued to this launch: without it the code is useless to anyone
// who intercepts it.
func (c Config) exchange(ctx context.Context, redirect, code, verifier string) (Tokens, error) {
	form := url.Values{}
	form.Set("client_id", c.ClientID)
	form.Set("grant_type", "authorization_code")
	form.Set("code", code)
	form.Set("redirect_uri", redirect)
	form.Set("scope", c.Scope)
	form.Set("code_verifier", verifier)
	return c.token(ctx, form)
}

// refresh renews an access token without the player. Microsoft rotates refresh
// tokens, and does not always return a new one, so the old one is kept.
func (c Config) refresh(ctx context.Context, refreshToken string) (Tokens, error) {
	form := url.Values{}
	form.Set("client_id", c.ClientID)
	form.Set("grant_type", "refresh_token")
	form.Set("refresh_token", refreshToken)
	form.Set("scope", c.Scope)
	tokens, err := c.token(ctx, form)
	if err != nil {
		return Tokens{}, err
	}
	if strings.TrimSpace(tokens.RefreshToken) == "" {
		tokens.RefreshToken = refreshToken
	}
	return tokens, nil
}

func (c Config) token(ctx context.Context, form url.Values) (Tokens, error) {
	req, err := http.NewRequestWithContext(ctx, http.MethodPost, c.TokenURL, strings.NewReader(form.Encode()))
	if err != nil {
		return Tokens{}, err
	}
	req.Header.Set("Content-Type", "application/x-www-form-urlencoded")
	req.Header.Set("Accept", "application/json")
	resp, err := c.Client.Do(req)
	if err != nil {
		return Tokens{}, err
	}
	defer resp.Body.Close()
	body, err := io.ReadAll(io.LimitReader(resp.Body, 1<<20))
	if err != nil {
		return Tokens{}, err
	}
	var answer tokenResponse
	if err := json.Unmarshal(body, &answer); err != nil && resp.StatusCode == http.StatusOK {
		return Tokens{}, fmt.Errorf("%w: the token answer is not JSON", ErrBadResponse)
	}
	if resp.StatusCode != http.StatusOK {
		switch answer.Error {
		case "invalid_grant":
			// An expired code, a code already used, or a refresh token the
			// player revoked: the answer is "sign in again", not "retry".
			return Tokens{}, fmt.Errorf("%w: %s", ErrCodeRejected, answer.ErrorDescription)
		case "invalid_client", "unauthorized_client":
			return Tokens{}, fmt.Errorf("%w: %s", ErrNotConfigured, answer.ErrorDescription)
		}
		return Tokens{}, fmt.Errorf("%w: %s %s", ErrUnauthorized, answer.Error, answer.ErrorDescription)
	}
	if strings.TrimSpace(answer.AccessToken) == "" {
		return Tokens{}, fmt.Errorf("%w: the token answer carries no access token", ErrBadResponse)
	}
	return Tokens{
		AccessToken:  answer.AccessToken,
		RefreshToken: answer.RefreshToken,
		Expires:      time.Now().Add(time.Duration(answer.ExpiresIn) * time.Second),
	}, nil
}
