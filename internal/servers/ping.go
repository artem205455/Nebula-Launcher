package servers

import (
	"bytes"
	"context"
	"encoding/binary"
	"encoding/json"
	"errors"
	"io"
	"net"
	"strconv"
	"strings"
	"time"
)

// protocolVersion is what the handshake announces. Every server since 1.7
// answers a status query whatever number is sent, and 1.8.9 is the version
// Nebula runs, so that is the number this launcher claims.
const protocolVersion = 47

// maxPacketBytes caps one answer. A status packet is a few kilobytes; a host
// that sends megabytes is not a Minecraft server.
const maxPacketBytes = 2 << 20

// maxMOTDRunes is how much of the description the page shows.
const maxMOTDRunes = 120

// Status is one server's state as the page shows it.
//
// Checked says a query was made; Online says the server answered it. A server
// that refused the connection is Checked and not Online, with Error saying so —
// which is a measurement, not a guess about somebody else's machine.
type Status struct {
	Address   string `json:"address"`
	Checked   bool   `json:"checked"`
	Online    bool   `json:"online"`
	Players   int    `json:"players"`
	Max       int    `json:"max"`
	Version   string `json:"version"`
	Protocol  int    `json:"protocol"`
	MOTD      string `json:"motd"`
	LatencyMS int64  `json:"latencyMs"`
	Error     string `json:"error"`
	CheckedAt string `json:"checkedAt"`
}

// Check asks one server for its status with the Server List Ping every
// Minecraft server answers: a handshake that names the host and the port, a
// one-byte status request, and a JSON answer.
//
// The query is bounded by timeout and by the caller's context, and nothing it
// produces outlives the call.
func Check(ctx context.Context, address string, timeout time.Duration) Status {
	out := Status{Address: strings.TrimSpace(address)}
	normalized, err := Normalize(out.Address)
	if err != nil {
		out.Error = err.Error()
		return out
	}
	out.Address = normalized
	out.Checked = true
	started := time.Now()
	out.CheckedAt = started.UTC().Format(time.RFC3339)

	if timeout <= 0 {
		timeout = 3 * time.Second
	}
	host, portText, splitErr := net.SplitHostPort(normalized)
	if splitErr != nil {
		out.Error = ErrAddress.Error()
		return out
	}
	port, convErr := strconv.Atoi(portText)
	if convErr != nil {
		out.Error = ErrAddress.Error()
		return out
	}

	dialer := net.Dialer{Timeout: timeout}
	conn, dialErr := dialer.DialContext(ctx, "tcp", normalized)
	if dialErr != nil {
		out.Error = "the server did not accept a connection"
		return out
	}
	defer func() { _ = conn.Close() }()
	_ = conn.SetDeadline(time.Now().Add(timeout))

	if writeErr := writeHandshake(conn, host, port); writeErr != nil {
		out.Error = "the connection closed before the query was sent"
		return out
	}
	if _, writeErr := conn.Write([]byte{0x01, 0x00}); writeErr != nil {
		out.Error = "the connection closed before the query was sent"
		return out
	}

	packet, readErr := readPacket(conn)
	if readErr != nil {
		out.Error = "the server did not answer the status request"
		return out
	}
	payload, payloadErr := packetString(packet)
	if payloadErr != nil {
		out.Error = "the server's answer is not a status packet"
		return out
	}
	var answer statusAnswer
	if unmarshalErr := json.Unmarshal(payload, &answer); unmarshalErr != nil {
		out.Error = "the server's answer is not JSON"
		return out
	}

	out.Online = true
	out.Version = strings.TrimSpace(answer.Version.Name)
	out.Protocol = answer.Version.Protocol
	out.Players = answer.Players.Online
	out.Max = answer.Players.Max
	out.MOTD = motd(answer.Description)
	out.LatencyMS = time.Since(started).Milliseconds()
	return out
}

// statusAnswer is the JSON a server answers the status request with. Only the
// fields the page shows are read; the rest of the document is ignored.
type statusAnswer struct {
	Version struct {
		Name     string `json:"name"`
		Protocol int    `json:"protocol"`
	} `json:"version"`
	Players struct {
		Max    int `json:"max"`
		Online int `json:"online"`
	} `json:"players"`
	Description json.RawMessage `json:"description"`
}

// chatComponent is a description written as a chat object rather than a string.
type chatComponent struct {
	Text      string          `json:"text"`
	Translate string          `json:"translate"`
	Extra     []chatComponent `json:"extra"`
}

// motd is the description as one line: a plain string, or a chat object
// flattened and stripped of its formatting codes.
func motd(raw json.RawMessage) string {
	if len(raw) == 0 {
		return ""
	}
	var plain string
	if err := json.Unmarshal(raw, &plain); err == nil {
		return cleanMOTD(plain)
	}
	var component chatComponent
	if err := json.Unmarshal(raw, &component); err != nil {
		return ""
	}
	return cleanMOTD(flatten(component, 0))
}

// flatten joins a chat component and its children, to a bounded depth: a
// description that nests deeper than this is not one a server sends.
func flatten(component chatComponent, depth int) string {
	if depth > 8 {
		return ""
	}
	var out strings.Builder
	out.WriteString(component.Text)
	out.WriteString(component.Translate)
	for _, child := range component.Extra {
		out.WriteString(flatten(child, depth+1))
	}
	return out.String()
}

// cleanMOTD removes the section-sign colour codes, turns a line break into a
// space and shortens the result.
func cleanMOTD(text string) string {
	var out strings.Builder
	skip := false
	for _, r := range text {
		if skip {
			skip = false
			continue
		}
		if r == '§' {
			// The character after § is the code, whatever it is.
			skip = true
			continue
		}
		if r == '\n' || r == '\r' || r == '\t' {
			out.WriteByte(' ')
			continue
		}
		out.WriteRune(r)
	}
	return clip(strings.Join(strings.Fields(out.String()), " "), maxMOTDRunes)
}

// writeHandshake writes the handshake packet: packet id 0, the protocol, the
// host the player typed, the port, and next state 1 (status).
func writeHandshake(w io.Writer, host string, port int) error {
	var body bytes.Buffer
	body.WriteByte(0x00)
	if err := writeVarInt(&body, protocolVersion); err != nil {
		return err
	}
	if err := writeString(&body, host); err != nil {
		return err
	}
	var raw [2]byte
	binary.BigEndian.PutUint16(raw[:], uint16(port))
	body.Write(raw[:])
	if err := writeVarInt(&body, 1); err != nil {
		return err
	}

	var framed bytes.Buffer
	if err := writeVarInt(&framed, int32(body.Len())); err != nil {
		return err
	}
	framed.Write(body.Bytes())
	_, err := w.Write(framed.Bytes())
	return err
}

// writeVarInt writes one Minecraft varint: seven bits per byte, the top bit
// meaning "another byte follows".
func writeVarInt(w io.Writer, value int32) error {
	unsigned := uint32(value)
	for {
		part := byte(unsigned & 0x7F)
		unsigned >>= 7
		if unsigned != 0 {
			part |= 0x80
		}
		if _, err := w.Write([]byte{part}); err != nil {
			return err
		}
		if unsigned == 0 {
			return nil
		}
	}
}

// writeString writes a varint length and then the bytes.
func writeString(w io.Writer, value string) error {
	if err := writeVarInt(w, int32(len(value))); err != nil {
		return err
	}
	_, err := io.WriteString(w, value)
	return err
}

// readPacket reads one framed packet: its length, then the packet itself.
func readPacket(r io.Reader) ([]byte, error) {
	length, err := readVarInt(r)
	if err != nil {
		return nil, err
	}
	if length <= 0 || length > maxPacketBytes {
		return nil, errors.New("servers: the answer has no usable length")
	}
	packet := make([]byte, length)
	if _, err := io.ReadFull(r, packet); err != nil {
		return nil, err
	}
	return packet, nil
}

// readVarInt reads one varint from a stream.
func readVarInt(r io.Reader) (int32, error) {
	var raw [5]byte
	for index := 0; index < len(raw); index++ {
		if _, err := io.ReadFull(r, raw[index:index+1]); err != nil {
			return 0, err
		}
		if raw[index]&0x80 == 0 {
			value, _, err := readVarIntAt(raw[:index+1], 0)
			return value, err
		}
	}
	return 0, errors.New("servers: the length prefix is too long")
}

// readVarIntAt reads one varint from a buffer, and answers how many bytes it
// used, so the status packet can be walked without copying it.
func readVarIntAt(buffer []byte, offset int) (int32, int, error) {
	var value uint32
	var shift uint
	for index := 0; index < 5; index++ {
		if offset+index >= len(buffer) {
			return 0, 0, errors.New("servers: the answer is truncated")
		}
		part := buffer[offset+index]
		value |= uint32(part&0x7F) << shift
		if part&0x80 == 0 {
			return int32(value), index + 1, nil
		}
		shift += 7
	}
	return 0, 0, errors.New("servers: the answer is malformed")
}

// packetString reads the JSON out of a status packet: the packet id, then the
// string's own length, then the string.
func packetString(packet []byte) ([]byte, error) {
	id, used, err := readVarIntAt(packet, 0)
	if err != nil {
		return nil, err
	}
	if id != 0x00 {
		return nil, errors.New("servers: the answer is not a status packet")
	}
	length, usedLength, err := readVarIntAt(packet, used)
	if err != nil {
		return nil, err
	}
	start := used + usedLength
	if length < 0 || start+int(length) > len(packet) {
		return nil, errors.New("servers: the answer is truncated")
	}
	return packet[start : start+int(length)], nil
}
