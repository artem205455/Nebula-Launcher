package brandicon

// These tests check the icon by its content, not by its presence: a Wails
// default W is a perfectly valid ICO with every frame, so "the file exists" and
// "a resource exists" both pass on the wrong logo. What is asserted here is
// that each frame's pixels are a downscale of the PNG that was handed in, and
// that those exact frames reached the executable.

import (
	"bytes"
	"encoding/binary"
	"image"
	"image/color"
	"image/png"
	"os"
	"path/filepath"
	"testing"
)

// writeLogo writes a square PNG shaped like the mark: a transparent edge and a
// filled disc, with a colour the test varies to make a second, different logo.
func writeLogo(t *testing.T, dir string, size int, red uint8) string {
	t.Helper()
	img := image.NewNRGBA(image.Rect(0, 0, size, size))
	centre := float64(size) / 2
	radius := centre * 0.9
	for y := 0; y < size; y++ {
		for x := 0; x < size; x++ {
			dx := float64(x) + 0.5 - centre
			dy := float64(y) + 0.5 - centre
			if dx*dx+dy*dy > radius*radius {
				continue // transparent edge
			}
			img.SetNRGBA(x, y, color.NRGBA{R: red, G: 140, B: 255, A: 255})
		}
	}
	path := filepath.Join(dir, "logo.png")
	file, err := os.Create(path)
	if err != nil {
		t.Fatalf("create %s: %v", path, err)
	}
	if err := png.Encode(file, img); err != nil {
		t.Fatalf("encode %s: %v", path, err)
	}
	if err := file.Close(); err != nil {
		t.Fatalf("close %s: %v", path, err)
	}
	return path
}

func TestBuildWritesEveryFrameOfTheLogo(t *testing.T) {
	dir := t.TempDir()
	src := writeLogo(t, dir, 512, 30)
	ico := filepath.Join(dir, "icon.ico")

	if err := Build(src, ico); err != nil {
		t.Fatalf("Build: %v", err)
	}
	info, err := os.Stat(ico)
	if err != nil {
		t.Fatalf("the icon was not written: %v", err)
	}
	if info.Size() == 0 {
		t.Fatal("the icon is empty")
	}

	frames, err := Read(ico)
	if err != nil {
		t.Fatalf("Read: %v", err)
	}
	if len(frames) != len(Sizes) {
		t.Fatalf("%d frames, want %d", len(frames), len(Sizes))
	}
	for i, frame := range frames {
		if frame.Size != Sizes[i] {
			t.Fatalf("frame %d is %dpx, want %dpx", i, frame.Size, Sizes[i])
		}
	}

	// The pixels of the largest frame are a downscale of the source, so the
	// icon is the logo and not some other square picture.
	decoded, err := os.Open(src)
	if err != nil {
		t.Fatalf("open the source: %v", err)
	}
	source, err := png.Decode(decoded)
	_ = decoded.Close()
	if err != nil {
		t.Fatalf("decode the source: %v", err)
	}
	want := Resize(toNRGBA(source), 256)
	if err := sameImage(frames[len(frames)-1].Image, want); err != nil {
		t.Fatalf("the 256px frame: %v", err)
	}

	if err := Verify(ico, src); err != nil {
		t.Fatalf("Verify: %v", err)
	}
}

func TestVerifyRefusesADifferentLogo(t *testing.T) {
	dir := t.TempDir()
	src := writeLogo(t, dir, 512, 30)
	ico := filepath.Join(dir, "icon.ico")
	if err := Build(src, ico); err != nil {
		t.Fatalf("Build: %v", err)
	}

	// A valid, square, self-consistent icon — but not the logo that was asked
	// for. This is exactly the Wails default W: present, well formed, wrong.
	other := writeLogo(t, t.TempDir(), 512, 255)
	if err := Verify(ico, other); err == nil {
		t.Fatal("an icon that is not the logo must be refused")
	}
}

func TestBuildRefusesAStretchedOrSmallLogo(t *testing.T) {
	dir := t.TempDir()
	stretched := filepath.Join(dir, "wide.png")
	img := image.NewNRGBA(image.Rect(0, 0, 512, 256))
	file, err := os.Create(stretched)
	if err != nil {
		t.Fatalf("create: %v", err)
	}
	if err := png.Encode(file, img); err != nil {
		t.Fatalf("encode: %v", err)
	}
	_ = file.Close()
	if err := Build(stretched, filepath.Join(dir, "a.ico")); err == nil {
		t.Fatal("a non-square logo must be refused")
	}

	small := writeLogo(t, dir, 128, 30)
	if err := Build(small, filepath.Join(dir, "b.ico")); err == nil {
		t.Fatal("a logo smaller than 256px must be refused")
	}
}

func TestVerifyPEFindsTheFramesInsideAnExecutable(t *testing.T) {
	dir := t.TempDir()
	src := writeLogo(t, dir, 512, 30)
	ico := filepath.Join(dir, "icon.ico")
	if err := Build(src, ico); err != nil {
		t.Fatalf("Build: %v", err)
	}
	frames, err := Read(ico)
	if err != nil {
		t.Fatalf("Read: %v", err)
	}

	// A PE file with padding and the resource section's own copy of the frames.
	var exe bytes.Buffer
	exe.WriteString("MZ")
	exe.Write(make([]byte, 128))
	for _, frame := range frames {
		exe.Write(frame.Bytes)
	}
	exePath := filepath.Join(dir, "Nebula.exe")
	if err := os.WriteFile(exePath, exe.Bytes(), 0o644); err != nil {
		t.Fatalf("write the executable: %v", err)
	}
	if err := VerifyPE(exePath, ico); err != nil {
		t.Fatalf("VerifyPE: %v", err)
	}

	// An executable built without the icon — the Wails default — carries none
	// of its frames.
	bare := filepath.Join(dir, "Bare.exe")
	if err := os.WriteFile(bare, bytes.Repeat([]byte("MZ"), 512), 0o644); err != nil {
		t.Fatalf("write the bare executable: %v", err)
	}
	if err := VerifyPE(bare, ico); err == nil {
		t.Fatal("an executable without the icon's frames must be refused")
	}
}

// Wails emits PNG-compressed ICO frames with the colour metadata unset. The
// directory still points to PNG images whose sizes and pixels must be verified.

// Wails also writes PNG-compressed ICO entries with planes=0 and bpp=32.
func TestReadAcceptsPNGFramesWithZeroPlanesAnd32BPP(t *testing.T) {
	dir := t.TempDir()
	src := writeLogo(t, dir, 512, 30)
	ico := filepath.Join(dir, "icon.ico")
	if err := Build(src, ico); err != nil {
		t.Fatalf("Build: %v", err)
	}

	data, err := os.ReadFile(ico)
	if err != nil {
		t.Fatalf("read the icon: %v", err)
	}
	count := int(binary.LittleEndian.Uint16(data[4:6]))
	for i := 0; i < count; i++ {
		entry := 6 + i*16
		binary.LittleEndian.PutUint16(data[entry+4:entry+6], 0)
		binary.LittleEndian.PutUint16(data[entry+6:entry+8], 32)
	}
	if err := os.WriteFile(ico, data, 0o644); err != nil {
		t.Fatalf("write the Wails-style directory: %v", err)
	}

	frames, err := Read(ico)
	if err != nil {
		t.Fatalf("Read: %v", err)
	}
	if len(frames) != len(Sizes) {
		t.Fatalf("Read returned %d frames, want %d", len(frames), len(Sizes))
	}
}

func TestReadAcceptsPNGFramesWithUnspecifiedColourMetadata(t *testing.T) {
	dir := t.TempDir()
	src := writeLogo(t, dir, 512, 30)
	ico := filepath.Join(dir, "icon.ico")
	if err := Build(src, ico); err != nil {
		t.Fatalf("Build: %v", err)
	}

	data, err := os.ReadFile(ico)
	if err != nil {
		t.Fatalf("read the icon: %v", err)
	}
	count := int(binary.LittleEndian.Uint16(data[4:6]))
	for i := 0; i < count; i++ {
		entry := 6 + i*16
		binary.LittleEndian.PutUint16(data[entry+4:entry+6], 0)
		binary.LittleEndian.PutUint16(data[entry+6:entry+8], 0)
	}
	if err := os.WriteFile(ico, data, 0o644); err != nil {
		t.Fatalf("write the PNG-style directory: %v", err)
	}

	frames, err := Read(ico)
	if err != nil {
		t.Fatalf("Read: %v", err)
	}
	if len(frames) != len(Sizes) {
		t.Fatalf("Read returned %d frames, want %d", len(frames), len(Sizes))
	}
}
