package skins

// The digest of one picture, for the tests that read a file: a skin is read
// only with the digest the answer named, so a test says what it expects.

import (
	"crypto/sha256"
	"encoding/hex"
)

// digestOf is the lowercase hex SHA-256 of these bytes.
func digestOf(file []byte) string {
	sum := sha256.Sum256(file)
	return hex.EncodeToString(sum[:])
}
