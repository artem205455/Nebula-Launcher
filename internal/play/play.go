// Package play is the launcher's one-click play: the five steps that take a
// machine with nothing installed to a running Minecraft, in one order, behind
// one progress bar.
//
// The steps are not implemented here. Each one is an existing component —
// internal/java finds or downloads Java 8, internal/client installs and verifies
// the mod, internal/mc prepares Minecraft and Forge, internal/launch starts the
// process — handed in as a function. What this package owns is what those
// components do not: the order, the one bar, the download speed, and the fact
// that a cancelled run stops *between* steps instead of half way through one.
//
//	1. java       find Java 8; download it on Windows when the machine has none
//	2. client     install or update the Nebula client mod
//	3. integrity  hash the installed client against its checksum manifest
//	4. prepare    Minecraft, Forge, libraries, natives, assets, arguments
//	5. launch     start javaw.exe and hand the process back
//
// The second press of Play runs the same five steps. Nothing here caches
// anything: the components themselves skip what is on disk and already verified
// (client.Install, mc.Preparer.Prepare, java.Discover), which is why the second
// press is measured in milliseconds — without a line of "already prepared"
// state here that could hide a file the player deleted.
package play

import (
	"context"
	"errors"
	"fmt"
	"math"
	"sync"
	"time"

	"github.com/nebula-client/launcher/internal/client"
	"github.com/nebula-client/launcher/internal/install"
	"github.com/nebula-client/launcher/internal/java"
	"github.com/nebula-client/launcher/internal/launch"
	"github.com/nebula-client/launcher/internal/logx"
	"github.com/nebula-client/launcher/internal/mc"
)

// Stage names. They are the snapshot's stage field, and the UI translates them
// by exactly these names.
const (
	StageJava      = "java"
	StageClient    = "client"
	StageIntegrity = "integrity"
	StagePrepare   = "prepare"
	StageLaunch    = "launch"
)

// CodeCancelled is the code the UI explains when the player stopped the run.
const CodeCancelled = "cancelled"

// Step is one step's own progress: how far that step has got, between 0 and
// 100 percent of itself, and how many bytes it is downloading when it is
// downloading anything at all.
type Step struct {
	Percent    float64 `json:"percent"`
	Detail     string  `json:"detail"`
	BytesDone  int64   `json:"bytesDone"`
	BytesTotal int64   `json:"bytesTotal"`
}

// Progress is one snapshot of the whole run: which step is running, how much of
// the whole run is done, and — while a download is in flight — its speed and
// the time the bytes it is still waiting for will take.
type Progress struct {
	Stage      string  `json:"stage"`
	Percent    float64 `json:"percent"`
	Detail     string  `json:"detail"`
	BytesDone  int64   `json:"bytesDone"`
	BytesTotal int64   `json:"bytesTotal"`
	SpeedBPS   float64 `json:"speedBps"`
	ETASeconds int     `json:"etaSeconds"`
}

// Steps are the five things a launch does, in the order Run calls them.
//
// Integrity may be nil — an unchecked build, or a machine with no checksum
// manifest — and SkipIntegrity switches it off for one run. Every other step is
// required, and Run says which one is missing instead of panicking on it.
type Steps struct {
	// Java returns a Java 8 runtime, downloading one when the machine has none.
	Java func(ctx context.Context, report func(Step)) (*java.Runtime, error)
	// Client installs or updates the client mod and returns what is installed.
	Client func(ctx context.Context, report func(Step)) (*client.State, error)
	// Integrity hashes the installed client against its checksum manifest.
	Integrity func(ctx context.Context, report func(Step)) (*install.Report, error)
	// Minecraft prepares Minecraft, Forge, the libraries, the natives and the
	// assets, and returns the merged profile and the classpath.
	Minecraft func(ctx context.Context, report func(Step)) (*mc.Prepared, error)
	// Launch builds the argument list and starts the game.
	Launch func(ctx context.Context, prepared *mc.Prepared, javaRuntime *java.Runtime, report func(Step)) (*launch.Process, error)
}

// missing names the first required step that was not provided.
func (s Steps) missing() string {
	switch {
	case s.Java == nil:
		return "java"
	case s.Client == nil:
		return "client"
	case s.Minecraft == nil:
		return "minecraft"
	case s.Launch == nil:
		return "launch"
	}
	return ""
}

// Result is what the steps produced, in one place: the runtime that was found
// or downloaded, the installed client, its integrity report, the prepared
// profile and the running process.
type Result struct {
	Java     *java.Runtime
	Client   *client.State
	Report   *install.Report
	Prepared *mc.Prepared
	Process  *launch.Process
}

// Error is a step that failed: Stage names the step, and Err is the
// component's own error, which is what the log says and the banner quotes.
type Error struct {
	Stage string
	Err   error
}

// Error is the step's own sentence, without the stage in front of it: the
// banner already shows the stage's sentence from Code, and "client: …" in front
// of it would say it twice. The log line carries the stage as the code.
func (e *Error) Error() string {
	if e == nil {
		return ""
	}
	if e.Err == nil {
		return e.Stage + ": failed"
	}
	return e.Err.Error()
}

func (e *Error) Unwrap() error {
	if e == nil {
		return nil
	}
	return e.Err
}

// Code maps a run's failure to the code the UI explains: CodeCancelled when
// the player stopped the run, the step's own name when a step failed, and
// "unknown" for anything else, which the UI shows as the message itself.
func Code(err error) string {
	if err == nil {
		return ""
	}
	if errors.Is(err, context.Canceled) {
		return CodeCancelled
	}
	var stepErr *Error
	if errors.As(err, &stepErr) {
		if stepErr.Stage != "" {
			return stepErr.Stage
		}
	}
	return "unknown"
}

// ladder is the run's bar: each step's share of one hundred percent. It is not
// a measurement — the numbers are the rough size of the work on a first start,
// where the assets are about half of the bytes — and their only job is that the
// bar moves steadily instead of sitting at zero and then jumping.
var ladder = []struct {
	stage  string
	weight float64
}{
	{StageJava, 20},
	{StageClient, 22},
	{StageIntegrity, 6},
	{StagePrepare, 46},
	{StageLaunch, 6},
}

// Runner runs one play: the five steps in order, one bar, one error.
type Runner struct {
	// Steps are the components the run is made of.
	Steps Steps
	// Logger receives one line per step.
	Logger *logx.Logger
	// Progress receives snapshots as they happen; it must not block.
	Progress func(Progress)
	// SkipIntegrity is the player's "start anyway": the checksum pass is not
	// run, and the bar crosses its share without work instead of jumping.
	SkipIntegrity bool
	// Now is the clock the speed is measured with; tests replace it.
	Now func() time.Time
}

// Run performs the run and returns what the steps produced.
//
// It stops between steps as soon as the run is cancelled, so Cancel never
// leaves the sequence half way through the next step. A step that is already
// running is the component's own concern: every one of them writes through a
// temporary file, so an interrupted download is replaced on the next run
// instead of being picked up as a real file.
func (r *Runner) Run(ctx context.Context) (*Result, error) {
	if r == nil {
		return nil, errors.New("play: no runner")
	}
	if missing := r.Steps.missing(); missing != "" {
		return nil, fmt.Errorf("play: the %s step is missing", missing)
	}
	logger := r.Logger
	if logger == nil {
		logger = logx.Discard()
	}
	if r.Progress == nil {
		r.Progress = func(Progress) {}
	}
	clock := r.Now
	if clock == nil {
		clock = time.Now
	}
	tr := newTracker(r.Progress, clock)
	result := &Result{}

	// --- 1. Java 8 -----------------------------------------------------------
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	tr.stage(StageJava)
	logger.Printf("play: 1/5 Java 8")
	javaRuntime, err := r.Steps.Java(ctx, tr.report)
	if err != nil {
		return nil, failed(ctx, StageJava, err)
	}
	if javaRuntime == nil {
		return nil, failed(ctx, StageJava, errors.New("no Java 8 runtime was found"))
	}
	result.Java = javaRuntime
	tr.complete("Java " + javaRuntime.Version + " is ready")

	// --- 2. the client -------------------------------------------------------
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	tr.stage(StageClient)
	logger.Printf("play: 2/5 the client")
	status, err := r.Steps.Client(ctx, tr.report)
	if err != nil {
		return nil, failed(ctx, StageClient, err)
	}
	if status == nil {
		return nil, failed(ctx, StageClient, errors.New("the client step reported nothing"))
	}
	result.Client = status
	detail := status.Detail
	if detail == "" {
		detail = "client " + status.Version + " is ready"
	}
	tr.complete(detail)

	// --- 3. the client's own files -------------------------------------------
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	tr.stage(StageIntegrity)
	switch {
	case r.SkipIntegrity:
		logger.Printf("play: 3/5 integrity skipped by the player's setting")
		tr.complete("the integrity check was skipped")
	case r.Steps.Integrity == nil:
		logger.Printf("play: 3/5 integrity is not available in this build")
		tr.complete("the integrity check is not available")
	default:
		logger.Printf("play: 3/5 the client's files")
		report, verifyErr := r.Steps.Integrity(ctx, tr.report)
		if verifyErr != nil {
			return nil, failed(ctx, StageIntegrity, verifyErr)
		}
		result.Report = report
		if report != nil && report.Status == install.StatusMismatch {
			// The player's own answer is the next press, which is what
			// "start anyway" does: the run stops here instead of starting a
			// client whose files nobody has vouched for.
			return nil, &Error{
				Stage: StageIntegrity,
				Err:   fmt.Errorf("%s — press Play again to start anyway", report.Detail),
			}
		}
		verified := "the client files match"
		if report != nil && report.Detail != "" {
			verified = report.Detail
		}
		tr.complete(verified)
	}

	// --- 4. Minecraft --------------------------------------------------------
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	tr.stage(StagePrepare)
	logger.Printf("play: 4/5 Minecraft")
	prepared, err := r.Steps.Minecraft(ctx, tr.report)
	if err != nil {
		return nil, failed(ctx, StagePrepare, err)
	}
	if prepared == nil {
		return nil, failed(ctx, StagePrepare, errors.New("Minecraft was not prepared"))
	}
	result.Prepared = prepared
	tr.complete("Minecraft is ready")

	// --- 5. the game ---------------------------------------------------------
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	tr.stage(StageLaunch)
	logger.Printf("play: 5/5 the game")
	process, err := r.Steps.Launch(ctx, prepared, javaRuntime, tr.report)
	if err != nil {
		return nil, failed(ctx, StageLaunch, err)
	}
	if process == nil {
		return nil, failed(ctx, StageLaunch, errors.New("Minecraft was not started"))
	}
	result.Process = process
	tr.complete("Minecraft is running")
	logger.Printf("play: started pid=%d", process.PID())
	return result, nil
}

// failed wraps a step's error with the step that failed, unless the run itself
// was cancelled: a component that obeys Cancel is not a broken step, and the UI
// says "the launch was cancelled" for it.
func failed(ctx context.Context, stage string, err error) error {
	if err == nil {
		err = errors.New("the step produced nothing")
	}
	if ctxErr := ctx.Err(); ctxErr != nil {
		return ctxErr
	}
	if errors.Is(err, context.Canceled) {
		return err
	}
	return &Error{Stage: stage, Err: err}
}

// tracker turns each step's own percentage into the run's single bar, measures
// the download speed from the bytes the steps report, and never lets the bar
// move backwards.
//
// Two of the components report from several goroutines at once — the integrity
// pass hashes four files at a time, the asset pass downloads eight objects at a
// time — so every entry point takes the lock, and the snapshot is published
// after unlocking: a slow UI callback must not stall a download worker.
type tracker struct {
	mu    sync.Mutex
	out   func(Progress)
	now   func() time.Time
	stage string
	base  float64
	own   float64
	last  float64

	speed     float64
	bytesAt   int64
	sampledAt time.Time
}

func newTracker(out func(Progress), now func() time.Time) *tracker {
	return &tracker{out: out, now: now}
}

// stage moves the bar to the start of one stage, whose own percentage is
// therefore 0 again.
func (t *tracker) stage(name string) {
	t.mu.Lock()
	defer t.mu.Unlock()
	base := 0.0
	for _, rung := range ladder {
		if rung.stage == name {
			t.stage, t.base, t.own = name, base, rung.weight
			return
		}
		base += rung.weight
	}
	t.stage, t.base, t.own = name, base, 0
}

// report is one step's own snapshot, mapped into the run's bar.
func (t *tracker) report(s Step) {
	t.mu.Lock()
	percent := t.percent(s.Percent)
	if percent < t.last {
		percent = t.last
	}
	t.last = percent

	now := t.now()
	speed := t.observe(s.BytesDone, now)
	// A step that reports no length — unpacking, hashing, starting the game —
	// shows no speed: the bytes it is not moving say nothing about the
	// download that has just ended.
	shown, eta := 0.0, 0
	if s.BytesTotal > 0 {
		shown = speed
		if speed > 0 && s.BytesTotal > s.BytesDone {
			eta = int(math.Round(float64(s.BytesTotal-s.BytesDone) / speed))
		}
	}
	snapshot := Progress{
		Stage:      t.stage,
		Percent:    percent,
		Detail:     s.Detail,
		BytesDone:  s.BytesDone,
		BytesTotal: s.BytesTotal,
		SpeedBPS:   shown,
		ETASeconds: eta,
	}
	t.mu.Unlock()
	t.out(snapshot)
}

// complete lands the bar exactly at the end of the current stage, which is
// where the stage after it starts.
func (t *tracker) complete(detail string) {
	t.mu.Lock()
	percent := t.base + t.own
	if percent < t.last {
		percent = t.last
	}
	t.last = percent
	snapshot := Progress{Stage: t.stage, Percent: percent, Detail: detail}
	t.mu.Unlock()
	t.out(snapshot)
}

// percent is a step's own progress in the run's scale. The caller holds the
// lock.
func (t *tracker) percent(part float64) float64 {
	if part < 0 {
		part = 0
	}
	if part > 100 {
		part = 100
	}
	return t.base + t.own*part/100
}

// observe measures the speed from the bytes the steps report. The caller holds
// the lock.
//
// A step that restarts its own byte count — a new file, a new package — resets
// the sample instead of producing a negative speed, and the value is smoothed
// so the UI does not flicker between one snapshot and the next.
func (t *tracker) observe(done int64, now time.Time) float64 {
	if t.sampledAt.IsZero() {
		t.sampledAt, t.bytesAt = now, done
		return t.speed
	}
	delta := done - t.bytesAt
	elapsed := now.Sub(t.sampledAt).Seconds()
	t.sampledAt, t.bytesAt = now, done
	if elapsed <= 0 || delta <= 0 {
		return t.speed
	}
	instant := float64(delta) / elapsed
	if t.speed == 0 {
		t.speed = instant
	} else {
		t.speed = 0.6*t.speed + 0.4*instant
	}
	return t.speed
}
