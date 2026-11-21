// Package launch starts Minecraft and keeps track of the process.
//
// The game is a child of the launcher: its standard output is copied into the
// launcher's log line by line, its exit code is reported, and closing the
// launcher stops it. Nothing is left running behind a closed window.
package launch

import (
	"bufio"
	"context"
	"crypto/md5"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"os/exec"
	"strings"
	"sync"
	"time"

	"github.com/nebula-client/launcher/internal/logx"
)

// Spec is one process to start.
type Spec struct {
	// Java is the executable to run (javaw.exe for the game).
	Java string
	// Args is the full argument list after the executable.
	Args []string
	// Dir is the working directory, which is the game directory.
	Dir string
}

// Process is a running game.
type Process struct {
	cmd    *exec.Cmd
	logger *logx.Logger

	mu       sync.Mutex
	exitErr  error
	finished bool
	done     chan struct{}
	started  time.Time
}

// Start launches the game and returns as soon as the process exists. Its
// lifetime is watched in the background, so the caller can report "running" and
// react to the exit later.
func Start(ctx context.Context, spec Spec, logger *logx.Logger) (*Process, error) {
	if strings.TrimSpace(spec.Java) == "" {
		return nil, errors.New("launch: no executable")
	}
	if logger == nil {
		logger = logx.Discard()
	}
	cmd := exec.Command(spec.Java, spec.Args...)
	cmd.Dir = spec.Dir
	hideWindow(cmd)

	stdout, err := cmd.StdoutPipe()
	if err != nil {
		return nil, err
	}
	stderr, err := cmd.StderrPipe()
	if err != nil {
		return nil, err
	}
	if err := cmd.Start(); err != nil {
		return nil, fmt.Errorf("cannot start Minecraft: %w", err)
	}

	p := &Process{cmd: cmd, logger: logger, done: make(chan struct{}), started: time.Now()}
	logger.Printf("launch: pid=%d exe=%s args=%d dir=%s", cmd.Process.Pid, spec.Java, len(spec.Args), spec.Dir)

	var readers sync.WaitGroup
	readers.Add(2)
	go func() {
		defer readers.Done()
		streamLines("out", stdout, logger)
	}()
	go func() {
		defer readers.Done()
		streamLines("err", stderr, logger)
	}()

	go func() {
		readers.Wait()
		err := cmd.Wait()
		p.mu.Lock()
		p.exitErr = err
		p.finished = true
		p.mu.Unlock()
		logger.Printf("launch: exited after %s err=%v", time.Since(p.started).Round(time.Second), err)
		close(p.done)
	}()

	// A cancelled run stops the game, so the launcher's Cancel button means
	// something after the process exists too.
	go func() {
		select {
		case <-ctx.Done():
			_ = p.Stop()
		case <-p.done:
		}
	}()

	return p, nil
}

// Wait blocks until the game exits and reports its error.
func (p *Process) Wait() error {
	if p == nil {
		return nil
	}
	<-p.done
	p.mu.Lock()
	defer p.mu.Unlock()
	return p.exitErr
}

// Done is closed when the game exits.
func (p *Process) Done() <-chan struct{} {
	if p == nil {
		return nil
	}
	return p.done
}

// Running reports whether the process is still alive.
func (p *Process) Running() bool {
	if p == nil {
		return false
	}
	p.mu.Lock()
	defer p.mu.Unlock()
	return !p.finished
}

// ExitError is the error the game exited with, or nil while it runs.
func (p *Process) ExitError() error {
	if p == nil {
		return nil
	}
	p.mu.Lock()
	defer p.mu.Unlock()
	return p.exitErr
}

// Uptime is how long the game has been running.
func (p *Process) Uptime() time.Duration {
	if p == nil {
		return 0
	}
	return time.Since(p.started)
}

// PID is the operating system's process id, or 0.
func (p *Process) PID() int {
	if p == nil || p.cmd == nil || p.cmd.Process == nil {
		return 0
	}
	return p.cmd.Process.Pid
}

// Stop asks the game to quit, then kills it if it does not.
func (p *Process) Stop() error {
	if p == nil || p.cmd == nil || p.cmd.Process == nil {
		return nil
	}
	p.mu.Lock()
	finished := p.finished
	p.mu.Unlock()
	if finished {
		return nil
	}
	if err := p.cmd.Process.Kill(); err != nil && !errors.Is(err, exec.ErrNotFound) {
		return err
	}
	return nil
}

// streamLines copies a pipe into the log, one line per call, and drops an
// absurdly long line instead of growing without bound.
func streamLines(stream string, r io.Reader, logger *logx.Logger) {
	scanner := bufio.NewScanner(r)
	scanner.Buffer(make([]byte, 0, 64<<10), 1<<20)
	for scanner.Scan() {
		logger.Printf("minecraft[%s] %s", stream, scanner.Text())
	}
}

// OfflineUUID is the UUID an offline (unauthenticated) session gets: the MD5 of
// "OfflinePlayer:<name>" with the version and variant bits set, formatted with
// dashes. It is what the vanilla launcher does, so a world created offline keeps
// the same player file.
func OfflineUUID(name string) string {
	sum := md5.Sum([]byte("OfflinePlayer:" + name))
	sum[6] = (sum[6] & 0x0f) | 0x30 // version 3
	sum[8] = (sum[8] & 0x3f) | 0x80 // RFC 4122 variant
	hexed := hex.EncodeToString(sum[:])
	return fmt.Sprintf("%s-%s-%s-%s-%s", hexed[0:8], hexed[8:12], hexed[12:16], hexed[16:20], hexed[20:32])
}
