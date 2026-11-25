package skins

// What the window and the service exchange about one skin file.
//
// The window reads the PNG from the player's disk itself — the launcher has no
// file picker for it, and a path would be a path the window could point
// anywhere — and hands the bytes over as a data URL. The bytes are checked
// here before the service sees them: the same rules as docs/CONTRACT-SKINS.md
// §4, so a wrong file is a sentence the window can show at once rather than a
// round trip and a refusal.

import (
	"bytes"
	"encoding/base64"
	"fmt"
	"image/png"
	"strings"
)

// DataURLPrefix is what a skin the window hands over starts with.
const DataURLPrefix = "data:image/png;base64,"

// DataURL is one PNG as the window can draw it without a request of its own:
// the bytes travel inside the URL, so the page stays offline and no address of
// the service ever reaches it.
func DataURL(file []byte) string {
	if len(file) == 0 {
		return ""
	}
	return DataURLPrefix + base64.StdEncoding.EncodeToString(file)
}

// DecodeDataURL reads the PNG the window handed over. It refuses a data URL
// that is not a PNG, an empty file, a file above the API's limit, and an image
// that is not 64×64 or the legacy 64×32 (§4). It never trusts the window's
// word about any of them.
func DecodeDataURL(raw string) ([]byte, error) {
	raw = strings.TrimSpace(raw)
	if !strings.HasPrefix(raw, DataURLPrefix) {
		return nil, fmt.Errorf("%w: the file is not a PNG", ErrRejected)
	}
	encoded := strings.TrimSpace(raw[len(DataURLPrefix):])
	if encoded == "" {
		return nil, fmt.Errorf("%w: the file is empty", ErrRejected)
	}
	file, err := base64.StdEncoding.DecodeString(encoded)
	if err != nil {
		return nil, fmt.Errorf("%w: the file is not base64: %v", ErrRejected, err)
	}
	if len(file) == 0 {
		return nil, fmt.Errorf("%w: the file is empty", ErrRejected)
	}
	if len(file) > MaxSkinBytes {
		return nil, fmt.Errorf("%w: the PNG must be at most %d bytes", ErrRejected, MaxSkinBytes)
	}
	// DecodeConfig reads the header only, so an image whose header claims a
	// huge size is refused before its pixels are allocated.
	config, err := png.DecodeConfig(bytes.NewReader(file))
	if err != nil {
		return nil, fmt.Errorf("%w: the file cannot be decoded: %v", ErrRejected, err)
	}
	if !validSkinSize(config.Width, config.Height) {
		return nil, fmt.Errorf("%w: the image is %dx%d, and a skin is 64x64 or 64x32",
			ErrRejected, config.Width, config.Height)
	}
	// The header is not the file: a truncated PNG carries a valid header and
	// nothing behind it. The whole image is decoded once the dimensions are
	// known to be small, so a file that was cut in half is refused here and
	// not by the service a round trip later.
	if _, err := png.Decode(bytes.NewReader(file)); err != nil {
		return nil, fmt.Errorf("%w: the file cannot be decoded: %v", ErrRejected, err)
	}
	return file, nil
}

// validSkinSize reports whether one decoded texture is the shape a preview can
// draw: the same two the API accepts.
func validSkinSize(width, height int) bool {
	return width == 64 && (height == 64 || height == 32)
}
