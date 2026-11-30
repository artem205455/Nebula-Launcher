package servers

import (
	"bytes"
	"context"
	"net"
	"strings"
	"testing"
	"time"
)

// serve runs one fake server for one query: the handler receives the accepted
// connection and answers it.
func serve(t *testing.T, handler func(net.Conn)) (string, func()) {
	t.Helper()
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatalf("listen: %v", err)
	}
	done := make(chan struct{})
	go func() {
		defer close(done)
		conn, acceptErr := listener.Accept()
		if acceptErr != nil {
			return
		}
		defer func() { _ = conn.Close() }()
		handler(conn)
	}()
	return listener.Addr().String(), func() {
		_ = listener.Close()
		<-done
	}
}

// answer is a handler that reads the handshake and the status request, then
// writes one status packet carrying payload.
func answer(payload string) func(net.Conn) {
	return func(conn net.Conn) {
		_ = conn.SetDeadline(time.Now().Add(2 * time.Second))
		if _, err := readPacket(conn); err != nil {
			return
		}
		if _, err := readPacket(conn); err != nil {
			return
		}
		var body bytes.Buffer
		body.WriteByte(0x00)
		if err := writeString(&body, payload); err != nil {
			return
		}
		var framed bytes.Buffer
		if err := writeVarInt(&framed, int32(body.Len())); err != nil {
			return
		}
		framed.Write(body.Bytes())
		_, _ = conn.Write(framed.Bytes())
	}
}

// TestCheckReportsWhatTheServerSaid proves the query is a real one: the fake
// speaks the protocol back, and the numbers on the page are the server's own.
func TestCheckReportsWhatTheServerSaid(t *testing.T) {
	payload := `{"version":{"name":"1.8.9","protocol":47},` +
		`"players":{"max":20,"online":3},` +
		`"description":"§aNebula §ftest"}`
	address, stop := serve(t, answer(payload))
	defer stop()

	status := Check(context.Background(), address, 2*time.Second)
	if !status.Checked {
		t.Fatalf("the check was not recorded: %+v", status)
	}
	if !status.Online {
		t.Fatalf("an answering server is not online: %+v", status)
	}
	if status.Players != 3 || status.Max != 20 {
		t.Fatalf("players are %d/%d, the server said 3/20", status.Players, status.Max)
	}
	if status.Version != "1.8.9" {
		t.Fatalf("the version is %q", status.Version)
	}
	if status.MOTD != "Nebula test" {
		t.Fatalf("the description is %q, the formatting codes were not stripped", status.MOTD)
	}
	if status.Error != "" {
		t.Fatalf("a successful check carries the error %q", status.Error)
	}
	if status.CheckedAt == "" {
		t.Fatal("the check carries no time")
	}
}

// TestCheckReadsAChatObjectDescription proves a description written as a chat
// object is flattened instead of being dropped.
func TestCheckReadsAChatObjectDescription(t *testing.T) {
	payload := `{"version":{"name":"1.8.9","protocol":47},"players":{"max":1,"online":0},` +
		`"description":{"text":"Hello","extra":[{"text":" world"}]}}`
	address, stop := serve(t, answer(payload))
	defer stop()

	status := Check(context.Background(), address, 2*time.Second)
	if !status.Online {
		t.Fatalf("the server is not online: %+v", status)
	}
	if status.MOTD != "Hello world" {
		t.Fatalf("the description is %q", status.MOTD)
	}
}

// TestCheckSaysWhenItCouldNotCheck proves a server that hangs up is reported as
// unchecked, with the reason, and with no numbers the launcher did not read.
func TestCheckSaysWhenItCouldNotCheck(t *testing.T) {
	address, stop := serve(t, func(conn net.Conn) {
		// The connection is closed by the caller of this handler, which is
		// what a server that is not listening properly looks like.
	})
	defer stop()

	status := Check(context.Background(), address, 2*time.Second)
	if !status.Checked {
		t.Fatalf("the attempt was not recorded: %+v", status)
	}
	if status.Online {
		t.Fatalf("a server that hung up is reported online: %+v", status)
	}
	if status.Error == "" {
		t.Fatal("a failed check carries no reason")
	}
	if status.Players != 0 || status.Max != 0 || status.Version != "" {
		t.Fatalf("a failed check invented a status: %+v", status)
	}
}

// TestCheckRefusesAMalformedAnswer proves a packet that is not a status packet
// is a refusal rather than a panic or a guess.
func TestCheckRefusesAMalformedAnswer(t *testing.T) {
	address, stop := serve(t, func(conn net.Conn) {
		_ = conn.SetDeadline(time.Now().Add(2 * time.Second))
		if _, err := readPacket(conn); err != nil {
			return
		}
		if _, err := readPacket(conn); err != nil {
			return
		}
		// Five bytes were announced and three were written.
		_, _ = conn.Write([]byte{0x05, 0x00, 0x01})
	})
	defer stop()

	status := Check(context.Background(), address, 2*time.Second)
	if status.Online {
		t.Fatalf("a truncated answer is reported online: %+v", status)
	}
	if status.Error == "" {
		t.Fatal("a malformed answer carries no reason")
	}
}

// TestCheckRefusesAnAddressItCannotUse proves nothing is dialled for an address
// that is not one.
func TestCheckRefusesAnAddressItCannotUse(t *testing.T) {
	status := Check(context.Background(), "   ", time.Second)
	if status.Checked {
		t.Fatalf("an empty address was dialled: %+v", status)
	}
	if !strings.Contains(status.Error, "address") {
		t.Fatalf("the refusal is %q", status.Error)
	}
}

// TestVarIntRoundTrips pins the encoding both sides of the query depend on.
func TestVarIntRoundTrips(t *testing.T) {
	for _, value := range []int32{0, 1, 47, 127, 128, 25565, 1 << 20} {
		var buffer bytes.Buffer
		if err := writeVarInt(&buffer, value); err != nil {
			t.Fatalf("write %d: %v", value, err)
		}
		got, used, err := readVarIntAt(buffer.Bytes(), 0)
		if err != nil {
			t.Fatalf("read %d: %v", value, err)
		}
		if got != value || used != buffer.Len() {
			t.Fatalf("%d became %d in %d bytes", value, got, used)
		}
	}
}
