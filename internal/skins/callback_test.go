package skins

// The `return` address of §6.2 and §9.12: this machine's own listener, with a
// port this attempt has, and a page that carries no session.

import (
	"io"
	"net/http"
	"strconv"
	"strings"
	"testing"
)

// TestTheCallbackIsALoopbackListener proves the address the service is given is
// one this machine listens on, and that the page it serves says only that the
// connection finished.
func TestTheCallbackIsALoopbackListener(t *testing.T) {
	callback, err := OpenCallback()
	if err != nil {
		t.Fatalf("OpenCallback: %v", err)
	}

	address := callback.URL()
	if !strings.HasPrefix(address, "http://localhost:") || !strings.HasSuffix(address, CallbackPath) {
		t.Fatalf("the callback is %q, want http://localhost:<port>%s", address, CallbackPath)
	}
	port := strings.TrimSuffix(strings.TrimPrefix(address, "http://localhost:"), CallbackPath)
	number, err := strconv.Atoi(port)
	if err != nil || number < 1 || number > 65535 {
		t.Fatalf("the callback carries no usable port: %q", address)
	}

	page, status, contentType := fetchCallback(t, address)
	if status != http.StatusOK {
		t.Fatalf("the callback page answered %d", status)
	}
	if !strings.HasPrefix(contentType, "text/html") {
		t.Fatalf("the callback page is %q", contentType)
	}
	if !strings.Contains(page, "NEBULA") || !strings.Contains(page, "Nebula Skins") {
		t.Fatalf("unexpected callback page: %q", page)
	}
	// The page points the player at the launcher: it never carries a pair, a
	// code or a token, because any local page can open this address.
	for _, secret := range []string{"nb_at_", "nb_rt_", "NBL-", "access_token", "refresh_token"} {
		if strings.Contains(page, secret) {
			t.Fatalf("the callback page carries %q", secret)
		}
	}

	// A path the contract does not name is not a second answer.
	if _, status, _ := fetchCallback(t, strings.TrimSuffix(address, CallbackPath)+"/other"); status == http.StatusOK {
		t.Fatal("the listener answered a path it does not serve")
	}

	callback.Close()
	if _, status, _ := fetchCallback(t, address); status != 0 {
		t.Fatalf("the listener answered %d after being closed", status)
	}
	// Closing twice is not a panic: the attempt may end on a cancel and on a
	// refusal at once.
	callback.Close()
}

// TestTwoAttemptsGetTheirOwnPorts proves one attempt's address is not another
// attempt's: a code typed for the first is never sent back to the second.
func TestTwoAttemptsGetTheirOwnPorts(t *testing.T) {
	first, err := OpenCallback()
	if err != nil {
		t.Fatalf("OpenCallback: %v", err)
	}
	defer first.Close()
	second, err := OpenCallback()
	if err != nil {
		t.Fatalf("OpenCallback: %v", err)
	}
	defer second.Close()
	if first.URL() == second.URL() {
		t.Fatalf("both attempts listen on %q", first.URL())
	}
}

// fetchCallback reads one page from the listener. A listener that is gone
// answers 0, which the closed case asserts.
func fetchCallback(t *testing.T, address string) (string, int, string) {
	t.Helper()
	response, err := http.Get(address)
	if err != nil {
		return "", 0, ""
	}
	defer response.Body.Close()
	page, err := io.ReadAll(io.LimitReader(response.Body, 1<<16))
	if err != nil {
		t.Fatalf("read the callback page: %v", err)
	}
	return string(page), response.StatusCode, response.Header.Get("Content-Type")
}
