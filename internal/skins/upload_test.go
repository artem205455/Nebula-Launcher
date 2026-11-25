package skins

// The file the window hands over: one PNG, checked here before the service
// sees it (docs/CONTRACT-SKINS.md §4).

import (
	"bytes"
	"encoding/base64"
	"encoding/binary"
	"errors"
	"hash/crc32"
	"image"
	"image/color"
	"image/png"
	"strings"
	"testing"
)

// encodeSkin is one PNG of the given size for a test.
func encodeSkin(t *testing.T, width, height int) []byte {
	t.Helper()
	pixels := image.NewNRGBA(image.Rect(0, 0, width, height))
	for y := 0; y < height; y++ {
		for x := 0; x < width; x++ {
			pixels.SetNRGBA(x, y, color.NRGBA{R: 0x30, G: 0x60, B: 0x90, A: 0xff})
		}
	}
	var buffer bytes.Buffer
	if err := png.Encode(&buffer, pixels); err != nil {
		t.Fatalf("png.Encode: %v", err)
	}
	return buffer.Bytes()
}

// TestTheDataURLRoundTrips proves the bytes the window hands over are the
// bytes the service receives: the preview and the upload carry one file.
func TestTheDataURLRoundTrips(t *testing.T) {
	for _, height := range []int{64, 32} {
		file := encodeSkin(t, 64, height)
		dataURL := DataURL(file)
		if !strings.HasPrefix(dataURL, DataURLPrefix) {
			t.Fatalf("the data URL does not start with %q", DataURLPrefix)
		}
		back, err := DecodeDataURL(dataURL)
		if err != nil {
			t.Fatalf("DecodeDataURL: %v", err)
		}
		if !bytes.Equal(back, file) {
			t.Fatal("the bytes did not survive the data URL")
		}
	}
	if DataURL(nil) != "" {
		t.Fatal("an empty file must not become a data URL")
	}
}

// TestAForeignDataURLIsRefused is the boundary rule: the window may hand over
// a PNG and nothing else, whatever the prefix claims.
func TestAForeignDataURLIsRefused(t *testing.T) {
	file := encodeSkin(t, 64, 64)
	encoded := base64.StdEncoding.EncodeToString(file)

	for name, raw := range map[string]string{
		"a jpeg":            "data:image/jpeg;base64," + encoded,
		"no prefix":         encoded,
		"a file path":       `C:\Users\you\skin.png`,
		"an http address":   "http://skins.example/skin.png",
		"an empty file":     DataURLPrefix,
		"not base64":        DataURLPrefix + "%%%",
		"a truncated image": DataURLPrefix + base64.StdEncoding.EncodeToString(file[:len(file)/2]),
		"nothing at all":    "",
	} {
		if _, err := DecodeDataURL(raw); !errors.Is(err, ErrRejected) {
			t.Fatalf("%s = %v, want ErrRejected", name, err)
		}
	}
}

// TestAWrongSizeIsRefused is §4: a skin is 64×64 or the legacy 64×32, and a
// preview that accepted anything else would draw a broken model.
func TestAWrongSizeIsRefused(t *testing.T) {
	for _, size := range [][2]int{{32, 32}, {128, 128}, {64, 31}, {65, 64}, {1, 1}} {
		raw := DataURL(encodeSkin(t, size[0], size[1]))
		if _, err := DecodeDataURL(raw); !errors.Is(err, ErrRejected) {
			t.Fatalf("a %dx%d image = %v, want ErrRejected", size[0], size[1], err)
		}
	}
}

// TestAFileAboveTheLimitIsRefused is §4's 64 KiB: a file over it is refused
// before anything is sent, and the message carries the limit.
func TestAFileAboveTheLimitIsRefused(t *testing.T) {
	// A 64×64 PNG of real pixels is a few kilobytes, so the file is made
	// larger by one text chunk: it is still the same valid 64×64 image, and
	// the only rule it breaks is the size.
	file := withComment(t, encodeSkin(t, 64, 64), MaxSkinBytes)
	if len(file) <= MaxSkinBytes {
		t.Fatalf("the file is %d bytes; the test needs one above the limit", len(file))
	}
	_, err := DecodeDataURL(DataURL(file))
	if !errors.Is(err, ErrRejected) || !strings.Contains(err.Error(), "at most") {
		t.Fatalf("DecodeDataURL = %v, want a size refusal", err)
	}
	// Without the chunk the same image is accepted, so the refusal above is
	// the size and not the format.
	if _, err := DecodeDataURL(DataURL(encodeSkin(t, 64, 64))); err != nil {
		t.Fatalf("the small file was refused: %v", err)
	}
}

// withComment inserts one tEXt chunk after the header, which is how a valid
// PNG of a small image is made longer than the limit.
func withComment(t *testing.T, file []byte, size int) []byte {
	t.Helper()
	const signature = 8
	if len(file) < signature+12 {
		t.Fatal("the PNG is too short to carry a header")
	}
	header := int(binary.BigEndian.Uint32(file[signature : signature+4]))
	afterHeader := signature + 12 + header
	if afterHeader > len(file) {
		t.Fatalf("the PNG's header claims %d bytes, and the file is %d", header, len(file))
	}

	payload := append([]byte("Comment\x00"), bytes.Repeat([]byte("n"), size)...)
	chunk := make([]byte, 0, 12+len(payload))
	var length [4]byte
	binary.BigEndian.PutUint32(length[:], uint32(len(payload)))
	chunk = append(chunk, length[:]...)
	chunk = append(chunk, []byte("tEXt")...)
	chunk = append(chunk, payload...)
	var crc [4]byte
	binary.BigEndian.PutUint32(crc[:], crc32.ChecksumIEEE(append([]byte("tEXt"), payload...)))
	chunk = append(chunk, crc[:]...)

	out := make([]byte, 0, len(file)+len(chunk))
	out = append(out, file[:afterHeader]...)
	out = append(out, chunk...)
	out = append(out, file[afterHeader:]...)
	return out
}
