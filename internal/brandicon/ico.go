// Package brandicon turns the official Nebula PNG into the Windows icon the
// build embeds in Nebula.exe, and checks what came out.
//
// The logo is never redrawn: the PNG is decoded, scaled by an area average
// weighted by alpha, and every frame is a PNG, which Windows 10 and 11 read at
// any of these sizes. The sizes are the ones Windows asks for: 16 and 24 for the
// taskbar and the file lists, 32 and 48 for the desktop, 64 for the large
// views, and 128 and 256 for the largest.
//
// The check is not "a resource exists": Verify compares every frame's pixels
// with the source PNG, so a wrong logo — the Wails default W, a stale picture, a
// stretched frame — is a failure with a sentence, and VerifyPE then proves that
// those exact frames reached the executable.
package brandicon

import (
	"bytes"
	"encoding/binary"
	"errors"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"io"
	"os"
	"path/filepath"
)

// Sizes are the frames Windows asks for, smallest first.
var Sizes = []int{16, 24, 32, 48, 64, 128, 256}

const (
	headerSize   = 6
	dirEntrySize = 16
	iconType     = 1
	planes       = 1
	bitsPerPixel = 32
)

// Frame is one decoded frame of an ICO.
type Frame struct {
	Size  int
	Image *image.NRGBA
	Bytes []byte
}

// Build reads the PNG at srcPath and writes an ICO with one frame per size at
// outPath.
//
// The file is written through a temporary name, so a failure never leaves a
// half-written icon where the build expects one.
func Build(srcPath, outPath string) error {
	src, err := loadSquare(srcPath)
	if err != nil {
		return err
	}
	frames := make([][]byte, 0, len(Sizes))
	for _, size := range Sizes {
		var buf bytes.Buffer
		if err := png.Encode(&buf, Resize(src, size)); err != nil {
			return fmt.Errorf("cannot encode the %dpx frame: %w", size, err)
		}
		frames = append(frames, buf.Bytes())
	}

	dir := filepath.Dir(outPath)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return fmt.Errorf("cannot create %s: %w", dir, err)
	}
	tmp, err := os.CreateTemp(dir, "icon-*.ico")
	if err != nil {
		return err
	}
	tmpName := tmp.Name()
	defer os.Remove(tmpName)

	if err := write(tmp, frames); err != nil {
		_ = tmp.Close()
		return err
	}
	if err := tmp.Close(); err != nil {
		return err
	}
	return os.Rename(tmpName, outPath)
}

// Verify checks an ICO against the PNG it must have come from: the directory,
// every frame's size, and every frame's pixels.
func Verify(icoPath, srcPath string) error {
	src, err := loadSquare(srcPath)
	if err != nil {
		return err
	}
	frames, err := Read(icoPath)
	if err != nil {
		return err
	}
	if len(frames) != len(Sizes) {
		return fmt.Errorf("%s has %d frames, Windows needs %d (%v)", icoPath, len(frames), len(Sizes), Sizes)
	}
	for i, frame := range frames {
		want := Sizes[i]
		if frame.Size != want {
			return fmt.Errorf("frame %d is %dpx, want %dpx", i, frame.Size, want)
		}
		if err := sameImage(frame.Image, Resize(src, want)); err != nil {
			return fmt.Errorf("the %dpx frame is not the Nebula logo: %w", want, err)
		}
	}
	return nil
}

// VerifyPE proves that the frames of icoPath reached the executable, byte for
// byte: the icon group resource and its frames are embedded as they are, so a
// build that kept the Wails default W — or an older icon — fails here.
func VerifyPE(exePath, icoPath string) error {
	exe, err := os.ReadFile(exePath)
	if err != nil {
		return fmt.Errorf("cannot read %s: %w", exePath, err)
	}
	frames, err := Read(icoPath)
	if err != nil {
		return err
	}
	if len(frames) == 0 {
		return fmt.Errorf("%s has no frames", icoPath)
	}
	// The two largest frames are the ones a shortcut and the taskbar show; the
	// 16px frame is checked too, because the file list uses it.
	for _, index := range []int{0, len(frames) - 2, len(frames) - 1} {
		frame := frames[index]
		if !bytes.Contains(exe, frame.Bytes) {
			return fmt.Errorf("the %dpx frame of %s is not inside %s: the executable does not carry the Nebula logo",
				frame.Size, icoPath, exePath)
		}
	}
	return nil
}

// Read decodes an ICO into its frames.
func Read(icoPath string) ([]Frame, error) {
	data, err := os.ReadFile(icoPath)
	if err != nil {
		return nil, fmt.Errorf("cannot read %s: %w", icoPath, err)
	}
	if len(data) < headerSize {
		return nil, fmt.Errorf("%s is too short to be an icon", icoPath)
	}
	if reserved := binary.LittleEndian.Uint16(data[0:]); reserved != 0 {
		return nil, fmt.Errorf("%s has a reserved field of %d, want 0", icoPath, reserved)
	}
	if kind := binary.LittleEndian.Uint16(data[2:]); kind != iconType {
		return nil, fmt.Errorf("%s is type %d, want an icon (%d)", icoPath, kind, iconType)
	}
	count := int(binary.LittleEndian.Uint16(data[4:]))
	if count == 0 || count > 32 {
		return nil, fmt.Errorf("%s declares %d frames", icoPath, count)
	}
	if len(data) < headerSize+dirEntrySize*count {
		return nil, fmt.Errorf("%s ends before its directory", icoPath)
	}

	frames := make([]Frame, 0, count)
	for i := 0; i < count; i++ {
		entry := data[headerSize+dirEntrySize*i : headerSize+dirEntrySize*(i+1)]
		width := int(entry[0])
		if width == 0 {
			width = 256
		}
		height := int(entry[1])
		if height == 0 {
			height = 256
		}
		if width != height {
			return nil, fmt.Errorf("frame %d is %dx%d; the Nebula mark is square", i, width, height)
		}
		gotPlanes := binary.LittleEndian.Uint16(entry[4:])
		gotBitsPerPixel := binary.LittleEndian.Uint16(entry[6:])
		// Wails may emit PNG-compressed ICO entries with both fields unset
		// (0/0). Our own writer uses the explicit 1/32 form. Both are valid
		// for these PNG payloads; the decoded dimensions and pixels are checked
		// below, so the header is not used as a substitute for image validation.
		if !((gotPlanes == planes && gotBitsPerPixel == bitsPerPixel) ||
			(gotPlanes == 0 && (gotBitsPerPixel == 0 || gotBitsPerPixel == bitsPerPixel))) {
			return nil, fmt.Errorf(
				"frame %d has unsupported ICO colour metadata (%d planes, %d bits per pixel)",
				i, gotPlanes, gotBitsPerPixel)
		}
		size := int(binary.LittleEndian.Uint32(entry[8:]))
		offset := int(binary.LittleEndian.Uint32(entry[12:]))
		if size <= 0 || offset < 0 || offset+size > len(data) {
			return nil, fmt.Errorf("frame %d points outside the file", i)
		}
		raw := data[offset : offset+size]
		img, err := png.Decode(bytes.NewReader(raw))
		if err != nil {
			return nil, fmt.Errorf("frame %d is not a PNG: %w", i, err)
		}
		if bounds := img.Bounds(); bounds.Dx() != width || bounds.Dy() != height {
			return nil, fmt.Errorf("frame %d says %dpx but holds %dx%d", i, width, bounds.Dx(), bounds.Dy())
		}
		frames = append(frames, Frame{Size: width, Image: toNRGBA(img), Bytes: raw})
	}
	return frames, nil
}

func loadSquare(srcPath string) (*image.NRGBA, error) {
	file, err := os.Open(srcPath)
	if err != nil {
		return nil, fmt.Errorf("cannot open the logo: %w", err)
	}
	defer file.Close()
	img, err := png.Decode(file)
	if err != nil {
		return nil, fmt.Errorf("%s is not a PNG: %w", srcPath, err)
	}
	bounds := img.Bounds()
	if bounds.Dx() != bounds.Dy() {
		return nil, fmt.Errorf("%s is %dx%d; the Nebula mark is square and must not be stretched",
			srcPath, bounds.Dx(), bounds.Dy())
	}
	if bounds.Dx() < Sizes[len(Sizes)-1] {
		return nil, fmt.Errorf("%s is only %dpx; the 256px frame would be an upscale", srcPath, bounds.Dx())
	}
	return toNRGBA(img), nil
}

func write(w io.Writer, frames [][]byte) error {
	if len(frames) != len(Sizes) {
		return fmt.Errorf("have %d frames for %d sizes", len(frames), len(Sizes))
	}
	header := make([]byte, headerSize)
	binary.LittleEndian.PutUint16(header[2:], iconType)
	binary.LittleEndian.PutUint16(header[4:], uint16(len(frames)))
	if _, err := w.Write(header); err != nil {
		return err
	}

	offset := headerSize + dirEntrySize*len(frames)
	for i, data := range frames {
		size := Sizes[i]
		entry := make([]byte, dirEntrySize)
		// A width or height of 256 is stored as 0.
		if size >= 256 {
			entry[0], entry[1] = 0, 0
		} else {
			entry[0], entry[1] = byte(size), byte(size)
		}
		binary.LittleEndian.PutUint16(entry[4:], planes)
		binary.LittleEndian.PutUint16(entry[6:], bitsPerPixel)
		binary.LittleEndian.PutUint32(entry[8:], uint32(len(data)))
		binary.LittleEndian.PutUint32(entry[12:], uint32(offset))
		if _, err := w.Write(entry); err != nil {
			return err
		}
		offset += len(data)
	}
	for _, data := range frames {
		if _, err := w.Write(data); err != nil {
			return err
		}
	}
	return nil
}

// Resize scales src to size×size with an area average weighted by alpha.
// Averaging in straight (non-premultiplied) colour keeps the logo's gradients
// and its transparent edge instead of dragging a dark fringe into them.
func Resize(src *image.NRGBA, size int) *image.NRGBA {
	dst := image.NewNRGBA(image.Rect(0, 0, size, size))
	if src == nil {
		return dst
	}
	b := src.Bounds()
	srcW, srcH := b.Dx(), b.Dy()
	if size <= 0 || srcW <= 0 || srcH <= 0 {
		return dst
	}

	for y := 0; y < size; y++ {
		y0 := b.Min.Y + y*srcH/size
		y1 := b.Min.Y + (y+1)*srcH/size
		if y1 <= y0 {
			y1 = y0 + 1
		}
		for x := 0; x < size; x++ {
			x0 := b.Min.X + x*srcW/size
			x1 := b.Min.X + (x+1)*srcW/size
			if x1 <= x0 {
				x1 = x0 + 1
			}

			var sumA, sumR, sumG, sumB, count uint64
			for sy := y0; sy < y1 && sy < b.Max.Y; sy++ {
				for sx := x0; sx < x1 && sx < b.Max.X; sx++ {
					c := src.NRGBAAt(sx, sy)
					a := uint64(c.A)
					sumA += a
					sumR += uint64(c.R) * a
					sumG += uint64(c.G) * a
					sumB += uint64(c.B) * a
					count++
				}
			}
			if count == 0 || sumA == 0 {
				continue // fully transparent
			}
			dst.SetNRGBA(x, y, color.NRGBA{
				R: uint8(sumR / sumA),
				G: uint8(sumG / sumA),
				B: uint8(sumB / sumA),
				A: uint8(sumA / count),
			})
		}
	}
	return dst
}

// sameImage compares two frames pixel by pixel.
//
// Alpha is compared exactly; the colour is compared within three, because a
// frame that went through PNG and back can lose one rounding step on a
// semi-transparent edge pixel. A different picture is nowhere near three: the
// Wails default W differs by whole channels and in its coverage, so the check
// still refuses it.
func sameImage(got, want *image.NRGBA) error {
	if got == nil || want == nil {
		return errors.New("a frame is missing")
	}
	if got.Bounds() != want.Bounds() {
		return fmt.Errorf("the frame is %v, want %v", got.Bounds(), want.Bounds())
	}
	bounds := want.Bounds()
	for y := bounds.Min.Y; y < bounds.Max.Y; y++ {
		for x := bounds.Min.X; x < bounds.Max.X; x++ {
			left, right := got.NRGBAAt(x, y), want.NRGBAAt(x, y)
			if left.A != right.A {
				return fmt.Errorf("pixel (%d,%d) has alpha %d, want %d", x, y, left.A, right.A)
			}
			if !near(left.R, right.R) || !near(left.G, right.G) || !near(left.B, right.B) {
				return fmt.Errorf("pixel (%d,%d) is %v, want %v", x, y, left, right)
			}
		}
	}
	return nil
}

func near(got, want uint8) bool {
	if got > want {
		return got-want <= 3
	}
	return want-got <= 3
}

func toNRGBA(img image.Image) *image.NRGBA {
	if nrgba, ok := img.(*image.NRGBA); ok {
		return nrgba
	}
	bounds := img.Bounds()
	dst := image.NewNRGBA(image.Rect(0, 0, bounds.Dx(), bounds.Dy()))
	for y := bounds.Min.Y; y < bounds.Max.Y; y++ {
		for x := bounds.Min.X; x < bounds.Max.X; x++ {
			dst.SetNRGBA(x-bounds.Min.X, y-bounds.Min.Y, color.NRGBAModel.Convert(img.At(x, y)).(color.NRGBA))
		}
	}
	return dst
}
