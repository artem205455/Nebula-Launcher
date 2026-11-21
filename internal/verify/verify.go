// Package verify hashes files and checks signatures. It is intentionally thin:
// crypto/sha256, crypto/sha1 and crypto/ed25519 only, so every check here can be
// reproduced by hand with standard tools.
package verify

import (
	"crypto/ed25519"
	"crypto/sha1"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"os"
	"strings"
)

// SHA256File returns the lowercase hex SHA-256 of a file.
func SHA256File(path string) (string, error) {
	f, err := os.Open(path)
	if err != nil {
		return "", err
	}
	defer f.Close()
	return SHA256Reader(f)
}

// SHA1File returns the lowercase hex SHA-1 of a file. Mojang publishes SHA-1 for
// its own artefacts, so a Mojang download is checked against a Mojang digest.
func SHA1File(path string) (string, error) {
	f, err := os.Open(path)
	if err != nil {
		return "", err
	}
	defer f.Close()
	h := sha1.New()
	if _, err := io.Copy(h, f); err != nil {
		return "", err
	}
	return hex.EncodeToString(h.Sum(nil)), nil
}

// SHA256Reader hashes everything the reader yields.
func SHA256Reader(r io.Reader) (string, error) {
	h := sha256.New()
	if _, err := io.Copy(h, r); err != nil {
		return "", err
	}
	return hex.EncodeToString(h.Sum(nil)), nil
}

// SHA256Bytes is the digest of a byte slice, as lowercase hex.
func SHA256Bytes(b []byte) string {
	sum := sha256.Sum256(b)
	return hex.EncodeToString(sum[:])
}

// SHA1Bytes is the SHA-1 of a byte slice, as lowercase hex. Mojang publishes
// SHA-1 for its metadata documents, so that is what they are checked with.
func SHA1Bytes(b []byte) string {
	sum := sha1.Sum(b)
	return hex.EncodeToString(sum[:])
}

// EqualHex compares two hex digests, ignoring case and surrounding space.
func EqualHex(a, b string) bool {
	return strings.EqualFold(strings.TrimSpace(a), strings.TrimSpace(b))
}

// Ed25519 verifies a base64 detached signature over payload.
func Ed25519(pub ed25519.PublicKey, payload []byte, signatureB64 string) error {
	sig := strings.TrimSpace(signatureB64)
	if sig == "" {
		return errors.New("signature is empty")
	}
	raw, err := base64.StdEncoding.DecodeString(sig)
	if err != nil {
		return fmt.Errorf("signature is not valid base64: %w", err)
	}
	if len(raw) != ed25519.SignatureSize {
		return fmt.Errorf("signature has %d bytes, want %d", len(raw), ed25519.SignatureSize)
	}
	if len(pub) != ed25519.PublicKeySize {
		return fmt.Errorf("public key has %d bytes, want %d", len(pub), ed25519.PublicKeySize)
	}
	if !ed25519.Verify(pub, payload, raw) {
		return errors.New("signature does not match the manifest")
	}
	return nil
}
