package skins

// The loopback listener §6.2 calls the launcher's own `return` address.
//
// The launcher listens on this machine and nowhere else: the listener binds
// 127.0.0.1, so the service has an address to send the browser back to and no
// other machine can reach the page. The token pair does not arrive here — the
// launcher polls for it (§6.3) — so this listener carries no secret at all,
// and a page it serves says nothing about the session.

import (
	"context"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"strconv"
	"sync"
	"time"
)

// CallbackPath is the path of the `return` address.
const CallbackPath = "/nebula"

// callbackPage is what the browser shows once the site has confirmed the code.
// One small page, no script and no external resource: the palette the launcher
// itself uses, and a sentence that sends the player back to it.
const callbackPage = `<!doctype html>
<html lang="ru"><meta charset="utf-8"><title>Nebula</title>
<style>
body{background:#0a0e16;color:#edf2f8;font:15px "Segoe UI",Arial,sans-serif;
display:grid;place-items:center;height:100vh;margin:0;text-align:center}
h1{font-weight:300;letter-spacing:.24em;font-size:26px}
p{color:#9aa7b8;max-width:34em;line-height:1.6;margin:4px 0}
</style>
<h1>NEBULA</h1>
<p>Подключение к Nebula Skins завершено. Вернитесь в лаунчер — скин появится в разделе «Скины».</p>
<p>The connection to Nebula Skins finished. You can close this page and return to the launcher.</p>
</html>`

// errNoPort is a loopback listener that has no port to report, which cannot
// happen with a real one and must not be a panic.
var errNoPort = errors.New("skins: the loopback listener has no port")

// Callback is the listener the `return` address names.
type Callback struct {
	listener net.Listener
	server   *http.Server
	url      string
	once     sync.Once
}

// OpenCallback binds a loopback listener and returns the address to send to
// the service. The caller closes it when the attempt is over.
func OpenCallback() (*Callback, error) {
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		return nil, fmt.Errorf("%w: cannot listen on 127.0.0.1: %v", ErrNetwork, err)
	}
	address, ok := listener.Addr().(*net.TCPAddr)
	if !ok {
		_ = listener.Close()
		return nil, errNoPort
	}

	callback := &Callback{listener: listener}
	// "localhost" is the one host the contract names for this address, and the
	// listener answers on it alone: the port is the one this attempt got.
	callback.url = "http://localhost:" + strconv.Itoa(address.Port) + CallbackPath

	mux := http.NewServeMux()
	mux.HandleFunc(CallbackPath, callback.handle)
	callback.server = &http.Server{
		Handler:           mux,
		ReadHeaderTimeout: 10 * time.Second,
	}
	go func() { _ = callback.server.Serve(listener) }()
	return callback, nil
}

// URL is the address the service is given as `return`.
func (c *Callback) URL() string {
	if c == nil {
		return ""
	}
	return c.url
}

// handle answers the browser. The page says the connection finished here, and
// the launcher's own poll is what actually finishes it: nothing is trusted
// from a page that any local process could open.
func (c *Callback) handle(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Content-Type", "text/html; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	_, _ = io.WriteString(w, callbackPage)
}

// Close stops the listener. It is safe to call more than once.
func (c *Callback) Close() {
	if c == nil {
		return
	}
	c.once.Do(func() {
		ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
		defer cancel()
		_ = c.server.Shutdown(ctx)
		_ = c.listener.Close()
	})
}
