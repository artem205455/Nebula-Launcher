// Command Nebula is the Nebula Client launcher: a small Wails application that
// checks a Nebula installation, prepares Minecraft 1.8.9 Forge and starts it with
// the client mod loaded.
//
// Installing, updating the payload and repairing a broken installation are the
// installer's job; this executable owns the run. The contract between the two is
// written down once, in docs/CONTRACT.md, and every file name here comes from it.
package main

import (
	"embed"
	"log"

	"github.com/nebula-client/launcher/internal/config"
	"github.com/nebula-client/launcher/internal/platform"
	"github.com/wailsapp/wails/v2"
	"github.com/wailsapp/wails/v2/pkg/options"
	"github.com/wailsapp/wails/v2/pkg/options/assetserver"
)

// The frontend is hand written HTML/CSS/JS with no build step, so `wails build`
// only has to embed it. A launcher that needs Node to be assembled is a launcher
// nobody can audit.
//
//go:embed all:frontend/dist
var assets embed.FS

func main() {
	// A hand-built 32-bit binary would start and then fail on the x64-only Java
	// runtime. The shipped build is windows/amd64; this is the local-build net.
	if err := platform.Supported(); err != nil {
		log.Fatalf("nebula launcher: %v", err)
	}

	app := NewApp()

	err := wails.Run(&options.App{
		Title:            config.ProductName,
		Width:            config.WindowWidth,
		Height:           config.WindowHeight,
		MinWidth:         config.MinWidth,
		MinHeight:        config.MinHeight,
		Frameless:        true,
		// #0A0E16 — the same background as the installer and the site.
		BackgroundColour: &options.RGBA{R: 10, G: 14, B: 22, A: 255},
		AssetServer: &assetserver.Options{
			Assets: assets,
		},
		OnStartup:  app.startup,
		OnShutdown: app.shutdown,
		Bind: []interface{}{
			app,
		},
	})
	if err != nil {
		log.Fatalf("nebula launcher: %v", err)
	}
}
