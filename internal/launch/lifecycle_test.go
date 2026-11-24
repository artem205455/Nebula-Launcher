package launch

import (
	"context"
	"os/exec"
	"testing"
	"time"

	"github.com/nebula-client/launcher/internal/logx"
)

// TestTheGameOutlivesTheLauncher is the regression for the reported bug: the
// launcher used to run `ctx.Done() -> Stop()`, so cancelling the run context —
// which is exactly what closing the launcher does — killed Minecraft.
func TestTheGameOutlivesTheLauncher(t *testing.T) {
	if _, err := exec.LookPath("sleep"); err != nil {
		t.Skip("sleep is not available on this platform")
	}

	ctx, cancel := context.WithCancel(context.Background())
	process, err := Start(ctx, Spec{Java: "sleep", Args: []string{"30"}}, logx.Discard())
	if err != nil {
		t.Fatalf("Start: %v", err)
	}
	t.Cleanup(func() {
		_ = process.Stop()
		process.Wait()
	})

	// The launcher closing cancels this context. The game must not notice.
	cancel()
	time.Sleep(150 * time.Millisecond)
	if !process.Running() {
		t.Fatal("cancelling the run context stopped the game")
	}

	// Detaching stops the output copy so the launcher can exit; the game
	// keeps its own process.
	process.Detach()
	time.Sleep(150 * time.Millisecond)
	if !process.Running() {
		t.Fatal("detaching stopped the game")
	}

	// Only an explicit Stop ends it.
	if err := process.Stop(); err != nil {
		t.Fatalf("Stop: %v", err)
	}
	process.Wait()
	if process.Running() {
		t.Fatal("Stop did not stop the game")
	}
}

// TestDetachIsSafeTwice keeps the exit path idempotent: shutdown may run after
// a detach that already happened.
func TestDetachIsSafeTwice(t *testing.T) {
	var process *Process
	process.Detach() // a nil process must not panic

	if _, err := exec.LookPath("sleep"); err != nil {
		t.Skip("sleep is not available on this platform")
	}
	p, err := Start(context.Background(), Spec{Java: "sleep", Args: []string{"30"}}, logx.Discard())
	if err != nil {
		t.Fatalf("Start: %v", err)
	}
	t.Cleanup(func() {
		_ = p.Stop()
		p.Wait()
	})
	p.Detach()
	p.Detach()
	if !p.Running() {
		t.Fatal("the second detach stopped the game")
	}
}
