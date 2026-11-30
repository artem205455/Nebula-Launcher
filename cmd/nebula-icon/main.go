// Command nebula-icon turns the official Nebula PNG into the icons the build
// embeds, and checks what it produced.
//
// The logo is never redrawn: frontend/dist/logo.png is the mark, every frame of
// the ICO is that picture scaled down, and build/appicon.png is the same
// picture on the 1024×1024 canvas Wails expects. `wails build` runs this
// command through wails.json's preBuildHooks, because Wails writes
// build/windows/icon.ico only when the file is absent — and when it is absent
// it draws its own mark, which is how Nebula.exe ended up with the Wails W.
//
//	go run ./cmd/nebula-icon -src frontend/dist/logo.png -out build/windows/icon.ico -appicon build/appicon.png
//	go run ./cmd/nebula-icon -verify -src frontend/dist/logo.png -out build/windows/icon.ico
//	go run ./cmd/nebula-icon -verify-appicon -src frontend/dist/logo.png -out build/appicon.png
//	go run ./cmd/nebula-icon -verify-pe build/bin/Nebula.exe -ico build/windows/icon.ico
//
// These four commands are the ones .github/workflows/ci.yml, release.yml and
// release-preflight.yml run, and wails.json's preBuildHook is the first of
// them: a local Windows build and a release build are the same picture, made
// by the same code from the same PNG.
package main

import (
	"bytes"
	"flag"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"os"
	"path/filepath"

	"github.com/nebula-client/launcher/internal/brandicon"
)

// appIconSize is the square Wails reads build/appicon.png from.
const appIconSize = 1024

func main() {
	src := flag.String("src", filepath.Join("frontend", "dist", "logo.png"), "the official Nebula PNG")
	out := flag.String("out", filepath.Join("build", "windows", "icon.ico"), "the ICO to write, or to check")
	appIcon := flag.String("appicon", filepath.Join("build", "appicon.png"), "the PNG Wails reads, or an empty value to skip it")
	verify := flag.Bool("verify", false, "check the ICO against the PNG instead of writing it")
	verifyPE := flag.String("verify-pe", "", "check that this executable carries the ICO's frames")
	verifyAppIcon := flag.Bool("verify-appicon", false, "check that the PNG the build reads is the mark on its canvas")
	icoPath := flag.String("ico", filepath.Join("build", "windows", "icon.ico"), "the ICO -verify-pe checks")
	flag.Parse()

	if *verifyPE != "" {
		if err := brandicon.VerifyPE(*verifyPE, *icoPath); err != nil {
			fmt.Fprintf(os.Stderr, "nebula-icon: %v\n", err)
			os.Exit(1)
		}
		fmt.Printf("nebula-icon: %s carries every frame of %s\n", *verifyPE, *icoPath)
		return
	}
	if *verifyAppIcon {
		if err := verifyAppIconPNG(*src, *out); err != nil {
			fmt.Fprintf(os.Stderr, "nebula-icon: %v\n", err)
			os.Exit(1)
		}
		fmt.Printf("nebula-icon: %s is %s on the %d×%d canvas\n", *out, *src, appIconSize, appIconSize)
		return
	}
	if err := run(*src, *out, *appIcon, *verify); err != nil {
		fmt.Fprintf(os.Stderr, "nebula-icon: %v\n", err)
		os.Exit(1)
	}
}

func run(src, out, appIcon string, verify bool) error {
	if verify {
		if err := brandicon.Verify(out, src); err != nil {
			return err
		}
		fmt.Printf("nebula-icon: %s is %s at %v\n", out, src, brandicon.Sizes)
		return nil
	}
	if err := brandicon.Build(src, out); err != nil {
		return err
	}
	fmt.Printf("nebula-icon: wrote %s from %s (%v)\n", out, src, brandicon.Sizes)
	if appIcon == "" {
		return nil
	}
	if err := writeAppIcon(src, appIcon); err != nil {
		return err
	}
	fmt.Printf("nebula-icon: wrote %s from %s (%d×%d)\n", appIcon, src, appIconSize, appIconSize)
	return nil
}

// renderAppIcon builds the picture Wails reads for the window, the taskbar and
// the title bar: the mark on a transparent canvas of appIconSize, sampled by
// the nearest pixel so it stays the mark and never becomes a blurred one.
//
// One renderer, used both to write the file and to check it, is what makes
// "the build ran the same command" a fact rather than a claim.
func renderAppIcon(src string) (*image.NRGBA, error) {
	raw, err := os.ReadFile(src)
	if err != nil {
		return nil, fmt.Errorf("read %s: %w", src, err)
	}
	logo, format, err := image.Decode(bytes.NewReader(raw))
	if err != nil || format != "png" {
		return nil, fmt.Errorf("%s is not a PNG", src)
	}
	canvas := image.NewNRGBA(image.Rect(0, 0, appIconSize, appIconSize))
	scaleInto(canvas, logo)
	return canvas, nil
}

// writeAppIcon writes the square PNG Wails reads.
func writeAppIcon(src, out string) error {
	canvas, err := renderAppIcon(src)
	if err != nil {
		return err
	}
	if err := os.MkdirAll(filepath.Dir(out), 0o755); err != nil {
		return fmt.Errorf("create %s: %w", filepath.Dir(out), err)
	}
	var buf bytes.Buffer
	if err := png.Encode(&buf, canvas); err != nil {
		return fmt.Errorf("encode %s: %w", out, err)
	}
	if err := os.WriteFile(out, buf.Bytes(), 0o644); err != nil {
		return fmt.Errorf("write %s: %w", out, err)
	}
	return nil
}

// verifyAppIconPNG proves the file Wails reads is the mark at the size Wails
// reads, and not some other picture: the canvas, the size and every pixel are
// compared with what renderAppIcon produces from the logo.
//
// A copy of the logo at its own size is refused here, which is the mistake a
// build makes when it copies frontend/dist/logo.png over build/appicon.png
// instead of generating it.
func verifyAppIconPNG(src, out string) error {
	want, err := renderAppIcon(src)
	if err != nil {
		return err
	}
	raw, err := os.ReadFile(out)
	if err != nil {
		return fmt.Errorf("read %s: %w", out, err)
	}
	got, err := png.Decode(bytes.NewReader(raw))
	if err != nil {
		return fmt.Errorf("%s is not a PNG: %w", out, err)
	}
	bounds := got.Bounds()
	if bounds.Dx() != appIconSize || bounds.Dy() != appIconSize {
		return fmt.Errorf("%s is %d×%d; Wails reads a %d×%d canvas, so the mark would be resampled by the build",
			out, bounds.Dx(), bounds.Dy(), appIconSize, appIconSize)
	}
	for y := 0; y < appIconSize; y++ {
		for x := 0; x < appIconSize; x++ {
			have := color.NRGBAModel.Convert(got.At(bounds.Min.X+x, bounds.Min.Y+y)).(color.NRGBA)
			expected := want.NRGBAAt(x, y)
			if have.A != expected.A ||
				!closeEnough(have.R, expected.R) ||
				!closeEnough(have.G, expected.G) ||
				!closeEnough(have.B, expected.B) {
				return fmt.Errorf("%s is not the Nebula mark: pixel (%d,%d) is %v, and %s gives %v",
					out, x, y, have, src, expected)
			}
		}
	}
	return nil
}

// closeEnough is the tolerance of a round trip through PNG, which can move a
// semi-transparent edge pixel by one step.
func closeEnough(got, want uint8) bool {
	if got > want {
		return got-want <= 2
	}
	return want-got <= 2
}

// scaleInto draws src centred on dst, sampled by the nearest pixel, which keeps
// a flat mark flat.
func scaleInto(dst *image.NRGBA, src image.Image) {
	bounds := src.Bounds()
	side := bounds.Dx()
	if bounds.Dy() > side {
		side = bounds.Dy()
	}
	if side <= 0 || bounds.Dx() <= 0 || bounds.Dy() <= 0 {
		return
	}
	offset := (appIconSize - side) / 2
	for y := 0; y < side; y++ {
		for x := 0; x < side; x++ {
			sx := bounds.Min.X + x*bounds.Dx()/side
			sy := bounds.Min.Y + y*bounds.Dy()/side
			if sx >= bounds.Max.X {
				sx = bounds.Max.X - 1
			}
			if sy >= bounds.Max.Y {
				sy = bounds.Max.Y - 1
			}
			r, g, b, a := src.At(sx, sy).RGBA()
			dst.SetNRGBA(offset+x, offset+y, color.NRGBA{
				R: uint8(r >> 8),
				G: uint8(g >> 8),
				B: uint8(b >> 8),
				A: uint8(a >> 8),
			})
		}
	}
}
