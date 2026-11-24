// Command nebula-icon turns the official Nebula PNG into the Windows icon the
// build embeds in Nebula.exe, and checks the icon it produced.
//
// The logo is never redrawn: frontend/dist/logo.png is the mark, and every
// frame of the ICO is that picture scaled down. `wails build` runs the first
// form through wails.json's preBuildHooks, because Wails itself only writes
// build/windows/icon.ico when the file is absent — and when it is absent it
// draws its own mark, which is how Nebula.exe ended up with the Wails W.
//
//	go run ./cmd/nebula-icon -src frontend/dist/logo.png -out build/windows/icon.ico
//	go run ./cmd/nebula-icon -verify -src frontend/dist/logo.png -out build/windows/icon.ico
//	go run ./cmd/nebula-icon -verify-pe build/bin/Nebula.exe -ico build/windows/icon.ico
package main

import (
	"flag"
	"fmt"
	"os"
	"path/filepath"

	"github.com/nebula-client/launcher/internal/brandicon"
)

func main() {
	src := flag.String("src", filepath.Join("frontend", "dist", "logo.png"), "the official Nebula PNG")
	out := flag.String("out", filepath.Join("build", "windows", "icon.ico"), "the ICO to write, or to check")
	verify := flag.Bool("verify", false, "check the ICO against the PNG instead of writing it")
	verifyPE := flag.String("verify-pe", "", "check that this executable carries the ICO's frames")
	ico := flag.String("ico", filepath.Join("build", "windows", "icon.ico"), "the ICO -verify-pe checks")
	flag.Parse()

	if err := run(*src, *out, *verify, *verifyPE, *ico); err != nil {
		fmt.Fprintf(os.Stderr, "nebula-icon: %v\n", err)
		os.Exit(1)
	}
}

func run(src, out string, verify bool, verifyPE, ico string) error {
	switch {
	case verifyPE != "":
		if err := brandicon.VerifyPE(verifyPE, ico); err != nil {
			return err
		}
		fmt.Printf("nebula-icon: %s carries every frame of %s\n", verifyPE, ico)
		return nil
	case verify:
		if err := brandicon.Verify(out, src); err != nil {
			return err
		}
		fmt.Printf("nebula-icon: %s is %s at %v\n", out, src, brandicon.Sizes)
		return nil
	default:
		if err := brandicon.Build(src, out); err != nil {
			return err
		}
		fmt.Printf("nebula-icon: wrote %s from %s (%v)\n", out, src, brandicon.Sizes)
		return nil
	}
}
