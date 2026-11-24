package play

// These are integration tests of the sequence, not of one function: each test
// runs the whole runner and asserts what it did — the order of the steps, what
// each step was handed, the single progress bar, what a Cancel stops, and what a
// second press reuses.
//
// TestRunInstallsAndReusesTheClient uses the real internal/client for two of
// the five steps: a real package over a real HTTP server, a real archive, a real
// SHA-256, the real record and the real checksum manifest. Only Java, Minecraft
// and the process are fakes, because those three need a Java 8 runtime, a GPU
// and a game. What it proves is exactly what a user tests by hand on Windows:
// the first press installs the client once, and the second press downloads
// nothing at all.

import (
	"archive/zip"
	"context"
	"encoding/json"
	"errors"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/nebula-client/launcher/internal/client"
	"github.com/nebula-client/launcher/internal/install"
	"github.com/nebula-client/launcher/internal/java"
	"github.com/nebula-client/launcher/internal/launch"
	"github.com/nebula-client/launcher/internal/manifest"
	"github.com/nebula-client/launcher/internal/mc"
	"github.com/nebula-client/launcher/internal/verify"
)

// journal records the run: which step ran, in which order, and every progress
// snapshot the bar received.
type journal struct {
	mu       sync.Mutex
	order    []string
	snapshots []Progress
}

func (j *journal) ran(stage string) {
	j.mu.Lock()
	j.order = append(j.order, stage)
	j.mu.Unlock()
}

func (j *journal) record(p Progress) {
	j.mu.Lock()
	j.snapshots = append(j.snapshots, p)
	j.mu.Unlock()
}

func (j *journal) steps() []string {
	j.mu.Lock()
	defer j.mu.Unlock()
	return append([]string(nil), j.order...)
}

func (j *journal) progress() []Progress {
	j.mu.Lock()
	defer j.mu.Unlock()
	return append([]Progress(nil), j.snapshots...)
}

// fakeJava is the step the tests use where a Java 8 runtime would be found.
func fakeJava(version string) func(context.Context, func(Step)) (*java.Runtime, error) {
	return func(context.Context, func(Step)) (*java.Runtime, error) {
		return &java.Runtime{Version: version, Major: java.RequiredMajor, Source: "managed"}, nil
	}
}

// fakeMinecraft is the step the tests use where Minecraft would be prepared.
func fakeMinecraft() func(context.Context, func(Step)) (*mc.Prepared, error) {
	return func(_ context.Context, report func(Step)) (*mc.Prepared, error) {
		report(Step{Percent: 100, Detail: "ready"})
		return &mc.Prepared{AssetIndex: "1.8", Libraries: 46, Assets: 709}, nil
	}
}

// notCalled fails the test if a step that must not run, runs.
func notCalled(t *testing.T, stage string) {
	t.Helper()
	t.Fatalf("%s must not run after the run stopped", stage)
}

// checks asserts the order the steps ran in.
func checks(t *testing.T, got, want []string) {
	t.Helper()
	if len(got) != len(want) {
		t.Fatalf("the steps ran as %v, want %v", got, want)
	}
	for i := range want {
		if got[i] != want[i] {
			t.Fatalf("the steps ran as %v, want %v", got, want)
		}
	}
}

// barIsMonotonic asserts that the one bar only ever moves forward, that it
// finishes at 100%, and that a stage is never reported after a later one.
func barIsMonotonic(t *testing.T, snapshots []Progress) {
	t.Helper()
	if len(snapshots) == 0 {
		t.Fatal("the run reported no progress at all")
	}
	rank := map[string]int{
		StageJava:      0,
		StageClient:    1,
		StageIntegrity: 2,
		StagePrepare:   3,
		StageLaunch:    4,
	}
	last := -1.0
	lastStage := 0
	for _, snapshot := range snapshots {
		if snapshot.Percent < last {
			t.Fatalf("the bar went back from %.1f%% to %.1f%%", last, snapshot.Percent)
		}
		last = snapshot.Percent
		stage, known := rank[snapshot.Stage]
		if !known {
			t.Fatalf("unexpected stage %q", snapshot.Stage)
		}
		if stage < lastStage {
			t.Fatalf("stage %q was reported after a later one", snapshot.Stage)
		}
		lastStage = stage
	}
	if snapshots[len(snapshots)-1].Percent != 100 {
		t.Fatalf("the bar finished at %.1f%%, want 100%%", snapshots[len(snapshots)-1].Percent)
	}
}

func TestRunWalksTheStepsInOrder(t *testing.T) {
	log := &journal{}
	runtime := &java.Runtime{Version: "1.8.0_402", Major: 8, Source: "managed"}
	prepared := &mc.Prepared{AssetIndex: "1.8"}
	process := &launch.Process{}

	runner := &Runner{
		Progress: log.record,
		Steps: Steps{
			Java: func(_ context.Context, report func(Step)) (*java.Runtime, error) {
				log.ran(StageJava)
				report(Step{Percent: 50, Detail: "asking Adoptium"})
				return runtime, nil
			},
			Client: func(_ context.Context, report func(Step)) (*client.State, error) {
				log.ran(StageClient)
				report(Step{Percent: 50, Detail: "downloading client 1.0.0"})
				return &client.State{Installed: true, Healthy: true, Version: "1.0.0", Detail: "client 1.0.0 installed"}, nil
			},
			Integrity: func(_ context.Context, report func(Step)) (*install.Report, error) {
				log.ran(StageIntegrity)
				return &install.Report{Status: install.StatusOK, Detail: "all 1 files match"}, nil
			},
			Minecraft: func(_ context.Context, _ func(Step)) (*mc.Prepared, error) {
				log.ran(StagePrepare)
				return prepared, nil
			},
			Launch: func(_ context.Context, gotPrepared *mc.Prepared, gotRuntime *java.Runtime, _ func(Step)) (*launch.Process, error) {
				log.ran(StageLaunch)
				// The launch is not a fifth independent step: it is handed
				// what the first and the fourth produced.
				if gotRuntime != runtime {
					t.Fatalf("the launch was handed %+v, want the runtime java produced", gotRuntime)
				}
				if gotPrepared != prepared {
					t.Fatalf("the launch was handed %+v, want the profile Minecraft prepared", gotPrepared)
				}
				return process, nil
			},
		},
	}

	result, err := runner.Run(context.Background())
	if err != nil {
		t.Fatalf("Run: %v", err)
	}
	checks(t, log.steps(), []string{StageJava, StageClient, StageIntegrity, StagePrepare, StageLaunch})
	if result.Java != runtime || result.Prepared != prepared || result.Process != process {
		t.Fatalf("unexpected result: %+v", result)
	}
	if result.Client == nil || result.Client.Version != "1.0.0" {
		t.Fatalf("unexpected client: %+v", result.Client)
	}
	barIsMonotonic(t, log.progress())
}

func TestRunSkipsTheIntegrityCheckWhenThePlayerChoseToStartAnyway(t *testing.T) {
	log := &journal{}
	runner := &Runner{
		SkipIntegrity: true,
		Progress:      log.record,
		Steps: Steps{
			Java: fakeJava("1.8.0_402"),
			Client: func(context.Context, func(Step)) (*client.State, error) {
				return &client.State{Installed: true, Healthy: true, Version: "1.0.0"}, nil
			},
			Integrity: func(context.Context, func(Step)) (*install.Report, error) {
				notCalled(t, StageIntegrity)
				return nil, nil
			},
			Minecraft: fakeMinecraft(),
			Launch: func(context.Context, *mc.Prepared, *java.Runtime, func(Step)) (*launch.Process, error) {
				return &launch.Process{}, nil
			},
		},
	}
	if _, err := runner.Run(context.Background()); err != nil {
		t.Fatalf("Run: %v", err)
	}
	barIsMonotonic(t, log.progress())
}

func TestRunReportsTheStepThatFailed(t *testing.T) {
	log := &journal{}
	cause := errors.New("no client release was published")
	runner := &Runner{
		Progress: log.record,
		Steps: Steps{
			Java: fakeJava("1.8.0_402"),
			Client: func(context.Context, func(Step)) (*client.State, error) {
				log.ran(StageClient)
				return nil, cause
			},
			Integrity: func(context.Context, func(Step)) (*install.Report, error) {
				notCalled(t, StageIntegrity)
				return nil, nil
			},
			Minecraft: func(context.Context, func(Step)) (*mc.Prepared, error) {
				notCalled(t, StagePrepare)
				return nil, nil
			},
			Launch: func(context.Context, *mc.Prepared, *java.Runtime, func(Step)) (*launch.Process, error) {
				notCalled(t, StageLaunch)
				return nil, nil
			},
		},
	}
	_, err := runner.Run(context.Background())
	if err == nil {
		t.Fatal("a failing step must fail the run")
	}
	if code := Code(err); code != StageClient {
		t.Fatalf("the failure is reported as %q, want %q", code, StageClient)
	}
	if !errors.Is(err, cause) {
		t.Fatalf("the step's own error is lost: %v", err)
	}
	if !contains(err.Error(), cause.Error()) {
		t.Fatalf("the step's own sentence is lost: %q", err)
	}
	if contains(err.Error(), StageClient+":") {
		t.Fatalf("the message repeats the step the banner already names: %q", err)
	}
	checks(t, log.steps(), []string{StageClient})
}

func TestRunStopsBetweenStepsWhenCancelled(t *testing.T) {
	log := &journal{}
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	runner := &Runner{
		Progress: log.record,
		Steps: Steps{
			Java: fakeJava("1.8.0_402"),
			Client: func(context.Context, func(Step)) (*client.State, error) {
				log.ran(StageClient)
				// The player presses Cancel while the client is
				// checked: the step itself succeeds, and the run must stop
				// before Minecraft is touched.
				cancel()
				return &client.State{Installed: true, Healthy: true, Version: "1.0.0"}, nil
			},
			Integrity: func(context.Context, func(Step)) (*install.Report, error) {
				notCalled(t, StageIntegrity)
				return nil, nil
			},
			Minecraft: func(context.Context, func(Step)) (*mc.Prepared, error) {
				notCalled(t, StagePrepare)
				return nil, nil
			},
			Launch: func(context.Context, *mc.Prepared, *java.Runtime, func(Step)) (*launch.Process, error) {
				notCalled(t, StageLaunch)
				return nil, nil
			},
		},
	}

	if _, err := runner.Run(ctx); err == nil {
		t.Fatal("a cancelled run must not report success")
	} else {
		if code := Code(err); code != CodeCancelled {
			t.Fatalf("the cancellation is reported as %q, want %q", code, CodeCancelled)
		}
		if !errors.Is(err, context.Canceled) {
			t.Fatalf("the cancellation is not reported as a cancellation: %v", err)
		}
	}
	checks(t, log.steps(), []string{StageClient})
}

func TestRunReportsAnIntegrityMismatch(t *testing.T) {
	log := &journal{}
	runner := &Runner{
		Progress: log.record,
		Steps: Steps{
			Java: fakeJava("1.8.0_402"),
			Client: func(context.Context, func(Step)) (*client.State, error) {
				return &client.State{Installed: true, Healthy: true, Version: "1.0.0"}, nil
			},
			Integrity: func(context.Context, func(Step)) (*install.Report, error) {
				log.ran(StageIntegrity)
				return &install.Report{
					Status: install.StatusMismatch,
					Detail: "mods/NebulaClient-1.0.0.jar does not match its checksum",
				}, nil
			},
			Minecraft: func(context.Context, func(Step)) (*mc.Prepared, error) {
				notCalled(t, StagePrepare)
				return nil, nil
			},
			Launch: func(context.Context, *mc.Prepared, *java.Runtime, func(Step)) (*launch.Process, error) {
				notCalled(t, StageLaunch)
				return nil, nil
			},
		},
	}
	_, err := runner.Run(context.Background())
	if err == nil {
		t.Fatal("a client whose files changed must not be started silently")
	}
	if code := Code(err); code != StageIntegrity {
		t.Fatalf("the failure is reported as %q, want %q", code, StageIntegrity)
	}
	if !contains(err.Error(), "press Play again") {
		t.Fatalf("the message does not tell the player what to do: %q", err)
	}
	checks(t, log.steps(), []string{StageIntegrity})
}

func TestRunReportsTheDownloadSpeedAndTheTimeLeft(t *testing.T) {
	const mib = 1 << 20
	now := time.Date(2026, 11, 21, 12, 0, 0, 0, time.UTC)
	log := &journal{}

	runner := &Runner{
		Progress: log.record,
		Now:      func() time.Time { return now },
		Steps: Steps{
			Java: fakeJava("1.8.0_402"),
			Client: func(_ context.Context, report func(Step)) (*client.State, error) {
				now = now.Add(time.Second)
				report(Step{Percent: 50, Detail: "downloading client 1.0.0", BytesDone: 1 * mib, BytesTotal: 4 * mib})
				now = now.Add(time.Second)
				report(Step{Percent: 100, Detail: "unpacking", BytesDone: 2 * mib, BytesTotal: 4 * mib})
				return &client.State{Installed: true, Healthy: true, Version: "1.0.0"}, nil
			},
			Integrity: func(context.Context, func(Step)) (*install.Report, error) {
				return &install.Report{Status: install.StatusOK, Detail: "all 1 files match"}, nil
			},
			Minecraft: fakeMinecraft(),
			Launch: func(context.Context, *mc.Prepared, *java.Runtime, func(Step)) (*launch.Process, error) {
				return &launch.Process{}, nil
			},
		},
	}
	if _, err := runner.Run(context.Background()); err != nil {
		t.Fatalf("Run: %v", err)
	}

	var last *Progress
	snapshots := log.progress()
	for i := range snapshots {
		if snapshots[i].BytesDone == 2*mib {
			last = &snapshots[i]
		}
	}
	if last == nil {
		t.Fatal("the run did not report 2 MiB downloaded")
	}
	// 1 MiB per second, smoothed over two samples.
	const want = float64(mib)
	if last.SpeedBPS < want*0.9 || last.SpeedBPS > want*1.1 {
		t.Fatalf("the speed is %.0f B/s, want about %.0f B/s", last.SpeedBPS, want)
	}
	if last.ETASeconds != 2 {
		t.Fatalf("the time left is %d s, want 2 s", last.ETASeconds)
	}
	barIsMonotonic(t, log.progress())
}

// TestRunInstallsAndReusesTheClient presses Play twice against a real client
// package served over HTTP, with the real client.Install and the real
// client.Verify, and asserts what a player notices: the first press downloads
// the package once, the second press downloads nothing, and both presses walk
// the whole sequence.
func TestRunInstallsAndReusesTheClient(t *testing.T) {
	zipPath, digest, size := buildClientPackage(t, "1.0.0")
	server, hits := servePackage(t, zipPath)
	gameDir := t.TempDir()
	release := &manifest.Manifest{
		Schema:     manifest.SupportedSchema,
		Component:  manifest.ComponentClient,
		Channel:    "stable",
		Version:    "1.0.0",
		ReleasedAt: time.Date(2026, 11, 21, 12, 0, 0, 0, time.UTC),
		Package: manifest.Package{
			URL:    server.URL,
			Size:   size,
			SHA256: digest,
			Format: "zip",
		},
	}

	log := &journal{}
	launches := 0
	runner := &Runner{
		Progress: log.record,
		Steps: Steps{
			Java: fakeJava("1.8.0_402"),
			Client: func(ctx context.Context, report func(Step)) (*client.State, error) {
				log.ran(StageClient)
				return client.Install(ctx, client.Options{
					GameDir:         gameDir,
					Manifest:        release,
					LauncherVersion: "1.0.0",
					AllowInsecure:   true,
					Progress: func(p client.InstallProgress) {
						report(Step{
							Percent:    p.Percent,
							Detail:     p.Detail,
							BytesDone:  p.BytesDone,
							BytesTotal: p.BytesTotal,
						})
					},
				})
			},
			Integrity: func(ctx context.Context, report func(Step)) (*install.Report, error) {
				log.ran(StageIntegrity)
				return client.Verify(ctx, gameDir, func(p install.Progress) {
					percent := 0.0
					if p.Total > 0 {
						percent = float64(p.Done) / float64(p.Total) * 100
					}
					report(Step{Percent: percent, Detail: p.File})
				})
			},
			Minecraft: func(context.Context, func(Step)) (*mc.Prepared, error) {
				log.ran(StagePrepare)
				return &mc.Prepared{AssetIndex: "1.8"}, nil
			},
			Launch: func(context.Context, *mc.Prepared, *java.Runtime, func(Step)) (*launch.Process, error) {
				log.ran(StageLaunch)
				launches++
				return &launch.Process{}, nil
			},
		},
	}

	first, err := runner.Run(context.Background())
	if err != nil {
		t.Fatalf("the first press failed: %v", err)
	}
	checks(t, log.steps(), []string{StageClient, StageIntegrity, StagePrepare, StageLaunch})
	if got := atomic.LoadInt32(hits); got != 1 {
		t.Fatalf("the first press downloaded the client %d times, want 1", got)
	}
	if first.Client == nil || first.Client.Version != "1.0.0" || !first.Client.Healthy {
		t.Fatalf("the client is not installed after the first press: %+v", first.Client)
	}
	if first.Report == nil || first.Report.Status != install.StatusOK {
		t.Fatalf("the client does not verify after the first press: %+v", first.Report)
	}
	if _, err := os.Stat(filepath.Join(gameDir, "mods", client.JarName("1.0.0"))); err != nil {
		t.Fatalf("the jar is not in mods/: %v", err)
	}
	barIsMonotonic(t, log.progress())

	// The second press starts a new run, and therefore a new bar.
	log.mu.Lock()
	log.order = nil
	log.snapshots = nil
	log.mu.Unlock()
	second, err := runner.Run(context.Background())
	if err != nil {
		t.Fatalf("the second press failed: %v", err)
	}
	checks(t, log.steps(), []string{StageClient, StageIntegrity, StagePrepare, StageLaunch})
	if got := atomic.LoadInt32(hits); got != 1 {
		t.Fatalf("the second press downloaded the client again (%d downloads)", got)
	}
	if second.Client == nil || second.Client.Version != first.Client.Version {
		t.Fatalf("the second press reports %+v, the first %+v", second.Client, first.Client)
	}
	if launches != 2 {
		t.Fatalf("the game was started %d times, want twice", launches)
	}
	barIsMonotonic(t, log.progress())
}

// buildClientPackage writes the package the client's build produces:
// mods/NebulaClient-<version>.jar and nebula-files.json inside one zip.
func buildClientPackage(t *testing.T, version string) (zipPath, digest string, size int64) {
	t.Helper()
	dir := t.TempDir()
	jarRel := "mods/" + client.JarName(version)
	jarPath := filepath.Join(dir, filepath.FromSlash(jarRel))
	if err := os.MkdirAll(filepath.Dir(jarPath), 0o755); err != nil {
		t.Fatalf("mkdir: %v", err)
	}
	if err := os.WriteFile(jarPath, []byte("pretend this is the mod jar for "+version), 0o644); err != nil {
		t.Fatalf("write the jar: %v", err)
	}
	jarDigest, err := verify.SHA256File(jarPath)
	if err != nil {
		t.Fatalf("hash the jar: %v", err)
	}
	info, err := os.Stat(jarPath)
	if err != nil {
		t.Fatalf("stat the jar: %v", err)
	}

	document := install.FileManifest{
		Schema:  1,
		Client:  version,
		Channel: "stable",
		Files: []install.FileEntry{
			{Path: jarRel, Size: info.Size(), SHA256: jarDigest},
		},
	}
	encoded, err := json.MarshalIndent(document, "", "  ")
	if err != nil {
		t.Fatalf("marshal: %v", err)
	}
	manifestPath := filepath.Join(dir, "nebula-files.json")
	if err := os.WriteFile(manifestPath, encoded, 0o644); err != nil {
		t.Fatalf("write the checksum manifest: %v", err)
	}

	zipPath = filepath.Join(t.TempDir(), "nebula-client-"+version+".zip")
	file, err := os.Create(zipPath)
	if err != nil {
		t.Fatalf("create the zip: %v", err)
	}
	writer := zip.NewWriter(file)
	for _, entry := range []struct{ name, path string }{
		{"nebula-files.json", manifestPath},
		{jarRel, jarPath},
	} {
		w, err := writer.Create(entry.name)
		if err != nil {
			t.Fatalf("zip entry %q: %v", entry.name, err)
		}
		data, err := os.ReadFile(entry.path)
		if err != nil {
			t.Fatalf("read %q: %v", entry.path, err)
		}
		if _, err := w.Write(data); err != nil {
			t.Fatalf("write the entry %q: %v", entry.name, err)
		}
	}
	if err := writer.Close(); err != nil {
		t.Fatalf("close the zip: %v", err)
	}
	if err := file.Close(); err != nil {
		t.Fatalf("close the file: %v", err)
	}

	digest, err = verify.SHA256File(zipPath)
	if err != nil {
		t.Fatalf("hash the package: %v", err)
	}
	info, err = os.Stat(zipPath)
	if err != nil {
		t.Fatalf("stat the package: %v", err)
	}
	return zipPath, digest, info.Size()
}

// servePackage serves one archive for every path and counts the requests.
func servePackage(t *testing.T, zipPath string) (*httptest.Server, *int32) {
	t.Helper()
	data, err := os.ReadFile(zipPath)
	if err != nil {
		t.Fatalf("read the package: %v", err)
	}
	var hits int32
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		atomic.AddInt32(&hits, 1)
		w.Header().Set("Content-Length", itoa(len(data)))
		_, _ = w.Write(data)
	}))
	t.Cleanup(server.Close)
	return server, &hits
}

func contains(haystack, needle string) bool {
	if needle == "" {
		return true
	}
	for i := 0; i+len(needle) <= len(haystack); i++ {
		if haystack[i:i+len(needle)] == needle {
			return true
		}
	}
	return false
}

func itoa(n int) string {
	if n == 0 {
		return "0"
	}
	var digits []byte
	for n > 0 {
		digits = append([]byte{byte('0' + n%10)}, digits...)
		n /= 10
	}
	return string(digits)
}
