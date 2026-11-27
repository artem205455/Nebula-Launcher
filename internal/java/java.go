// Package java finds, validates and — when the machine has none — downloads the
// Java runtime Minecraft 1.8.9 needs.
//
// 1.8.9 was compiled against Java 8 and Forge's launchwrapper does not run on a
// newer runtime, so the launcher does not accept "a java is on the PATH" as an
// answer: it checks the major version, and a 17 on the machine simply means the
// runtime has to be downloaded. That download is the official Eclipse Temurin 8
// JRE, taken from the Adoptium API together with the SHA-256 of the package.
package java

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"runtime"
	"strconv"
	"strings"

	"github.com/nebula-client/launcher/internal/archive"
	"github.com/nebula-client/launcher/internal/config"
	"github.com/nebula-client/launcher/internal/download"
	"github.com/nebula-client/launcher/internal/paths"
)

// Runtime is a Java installation the launcher is willing to start.
type Runtime struct {
	// Path is the executable (java.exe on Windows).
	Path string `json:"path"`
	// Version is the version string Java reported, e.g. "1.8.0_402".
	Version string `json:"version"`
	// Major is that version's major number: 8 for 1.8.x, 17 for 17.x.
	Major int `json:"major"`
	// Bits is 64 when java -version reported a 64-Bit VM, 0 when it did not
	// say. A 32-bit VM cannot take the launcher's 2048 MB default heap.
	Bits int `json:"bits"`
	// Source says where it came from: "managed", "downloaded", "setting",
	// "java_home" or "path".
	Source string `json:"source"`
}

// RequiredMajor is the only major version Minecraft 1.8.9 works with.
const RequiredMajor = 8

// versionRe matches the version string in `java -version` output.
var versionRe = regexp.MustCompile(`version "([^"]+)"`)

// Executable is the console Java binary.
func (r *Runtime) Executable() string { return r.Path }

// WindowedExecutable is the binary to start the game with: javaw.exe on Windows,
// which shows no console window, and the same binary everywhere else.
func (r *Runtime) WindowedExecutable() string {
	dir := filepath.Dir(r.Path)
	name := filepath.Base(r.Path)
	if strings.EqualFold(name, "javaw.exe") {
		return r.Path
	}
	candidate := filepath.Join(dir, "javaw.exe")
	if st, err := os.Stat(candidate); err == nil && !st.IsDir() {
		return candidate
	}
	return r.Path
}

// Describe is the one-line summary the UI shows.
func (r *Runtime) Describe() string {
	if r == nil {
		return "no runtime"
	}
	return fmt.Sprintf("Java %s (%s)", r.Version, r.Source)
}

// ParseVersion reads the version string out of `java -version` output and
// returns it with its major number.
//
// Java 8 prints "java version \"1.8.0_402\"" (major 8), Java 9+ prints
// "openjdk version \"17.0.9\"" (major 17) — both go through here, because the
// whole point is to reject the second kind.
func ParseVersion(output string) (string, int, error) {
	match := versionRe.FindStringSubmatch(output)
	if match == nil {
		return "", 0, fmt.Errorf("no version string in %q", firstLine(output))
	}
	raw := strings.TrimSpace(match[1])
	if raw == "" {
		return "", 0, errors.New("Java reported an empty version")
	}
	parts := strings.FieldsFunc(raw, func(r rune) bool { return r == '.' || r == '_' || r == '-' || r == '+' })
	if len(parts) == 0 {
		return "", 0, fmt.Errorf("cannot parse the Java version %q", raw)
	}
	major, err := strconv.Atoi(parts[0])
	if err != nil {
		return "", 0, fmt.Errorf("cannot parse the Java version %q", raw)
	}
	if major == 1 && len(parts) > 1 {
		second, convErr := strconv.Atoi(parts[1])
		if convErr != nil {
			return "", 0, fmt.Errorf("cannot parse the Java version %q", raw)
		}
		major = second
	}
	return raw, major, nil
}

// Validate runs an executable and reports what it is. The major version is
// checked against RequiredMajor by the caller, so a 17 can be reported as "found,
// but not usable" instead of vanishing.
func Validate(executable string) (*Runtime, error) {
	path := strings.TrimSpace(executable)
	if path == "" {
		return nil, errors.New("no java executable")
	}
	if st, err := os.Stat(path); err != nil || st.IsDir() {
		return nil, fmt.Errorf("%s is not a usable java executable", path)
	}
	cmd := exec.Command(path, "-version")
	cmd.Env = append(os.Environ(), "JAVA_TOOL_OPTIONS=")
	hideWindow(cmd)
	out, err := cmd.CombinedOutput()
	text := string(out)
	if err != nil && strings.TrimSpace(text) == "" {
		return nil, fmt.Errorf("%s did not answer -version: %w", path, err)
	}
	version, major, parseErr := ParseVersion(text)
	if parseErr != nil {
		return nil, parseErr
	}
	return &Runtime{Path: path, Version: version, Major: major, Bits: bitness(text, runtime.GOARCH),
		Source: "unknown"}, nil
}

// bitness reads the virtual machine Java reported out of `java -version` output:
// 64 for a "64-Bit" VM, 32 for a "32-Bit" one or for a 32-bit build of this
// launcher, and 0 when the output did not say.
//
// It takes the output and the build's own architecture as arguments so the rule
// can be exercised without a JVM. The earlier test for this re-implemented the
// predicate inline instead of calling it, so it passed whatever this code did.
func bitness(output, goarch string) int {
	lower := strings.ToLower(output)
	if strings.Contains(lower, "64-bit") {
		return 64
	}
	if strings.Contains(lower, "32-bit") || goarch == "386" {
		return 32
	}
	return 0
}

// usable is the one statement of what makes a runtime able to start Minecraft
// 1.8.9 here: Java 8, and 64 bits for the launcher's 2048 MB default heap.
//
// Discover and Download both call it. Download used to check only the major
// version, so it could accept a runtime that the next launch then refused: the
// player paid for the download and still could not play.
func usable(rt *Runtime) error {
	if rt == nil {
		return errors.New("no runtime")
	}
	if rt.Major != RequiredMajor {
		return fmt.Errorf("Java %s is version %d, %d is required",
			rt.Version, rt.Major, RequiredMajor)
	}
	if rt.Bits != 64 {
		return fmt.Errorf("%s is not a 64-bit Java; a 64-bit Java 8 is required", rt.Version)
	}
	return nil
}

// Discover finds a Java 8 runtime without a network.
//
// The order is deliberate: what the player configured, then the runtime the
// launcher manages itself, then JAVA_HOME, then the PATH. A candidate that is not
// Java 8 is not returned; it is reported in the error, because "you have Java 17"
// is the answer to a support question.
func Discover(preferred string) (*Runtime, error) {
	var notes []string

	try := func(path, source string) *Runtime {
		if strings.TrimSpace(path) == "" {
			return nil
		}
		rt, err := Validate(path)
		if err != nil {
			notes = append(notes, fmt.Sprintf("%s: %v", source, err))
			return nil
		}
		if err := usable(rt); err != nil {
			// The rejection is reported rather than swallowed: "you have Java
			// 17" is the answer to a support question, and a user-supplied
			// javaPath cannot bypass the 64-bit rule.
			notes = append(notes, fmt.Sprintf("%s: %v", source, err))
			return nil
		}
		rt.Source = source
		return rt
	}

	if rt := try(preferred, "setting"); rt != nil {
		return rt, nil
	}
	if rt := try(findManaged(), "managed"); rt != nil {
		return rt, nil
	}
	if home := strings.TrimSpace(os.Getenv("JAVA_HOME")); home != "" {
		if rt := try(filepath.Join(home, "bin", javaExe()), "java_home"); rt != nil {
			return rt, nil
		}
	}
	if path, err := exec.LookPath(javaExe()); err == nil {
		if rt := try(path, "path"); rt != nil {
			return rt, nil
		}
	}
	// The detail goes into the log; the player reads MissingError's own
	// sentence, and the launcher downloads the runtime itself.
	return nil, &MissingError{Notes: notes}
}

// InstallProgress reports how a runtime download is going.
type InstallProgress struct {
	Stage      string  `json:"stage"`
	Percent    float64 `json:"percent"`
	Detail     string  `json:"detail"`
	BytesDone  int64   `json:"bytesDone"`
	BytesTotal int64   `json:"bytesTotal"`
}

// adoptiumPackage is the part of the Adoptium API answer the launcher uses.
type adoptiumPackage struct {
	Binary struct {
		Package struct {
			Link     string `json:"link"`
			Checksum string `json:"checksum"`
			Name     string `json:"name"`
			Size     int64  `json:"size"`
		} `json:"package"`
		OS           string `json:"os"`
		Architecture string `json:"architecture"`
		ImageType    string `json:"image_type"`
	} `json:"binary"`
	ReleaseName string `json:"release_name"`
	Version     struct {
		Semver string `json:"semver"`
		Major  int    `json:"major"`
	} `json:"version"`
}

// Download asks Adoptium for the current Windows x64 Java 8 JRE, verifies the
// package's SHA-256, unpacks it into the launcher's runtime folder and proves the
// result actually runs.
func Download(ctx context.Context, progress func(InstallProgress)) (*Runtime, error) {
	if progress == nil {
		progress = func(InstallProgress) {}
	}
	if runtime.GOOS != "windows" {
		return nil, errors.New("the managed Java runtime is only downloaded on Windows")
	}
	if err := paths.EnsureDir(paths.RuntimeDir()); err != nil {
		return nil, err
	}

	progress(InstallProgress{Stage: "java", Percent: 2, Detail: "asking Adoptium"})
	client := download.DefaultClient()
	body, err := download.Bytes(ctx, config.AdoptiumAPI, config.MaxVersionJSONBytes, client, false)
	if err != nil {
		return nil, fmt.Errorf("cannot read the Java runtime list: %w", err)
	}
	var packages []adoptiumPackage
	if err := json.Unmarshal(body, &packages); err != nil {
		return nil, fmt.Errorf("the Java runtime list is not valid JSON: %w", err)
	}
	if len(packages) == 0 {
		return nil, errors.New("Adoptium published no Java 8 JRE for this platform")
	}
	pkg := packages[0].Binary.Package
	if strings.TrimSpace(pkg.Link) == "" {
		return nil, errors.New("the Java runtime entry has no download link")
	}
	if strings.TrimSpace(pkg.Checksum) == "" {
		return nil, errors.New("the Java runtime entry has no checksum; refusing to install it")
	}
	name := filepath.Base(strings.TrimSpace(pkg.Name))
	if name == "" || name == "." || name == ".." {
		name = "temurin8-jre.zip"
	}

	zipPath := filepath.Join(paths.RuntimeDir(), name)
	progress(InstallProgress{Stage: "java", Percent: 5, Detail: "downloading " + name})
	if _, err := download.Fetch(ctx, pkg.Link, zipPath, download.Options{
		ExpectedSize:   pkg.Size,
		ExpectedSHA256: pkg.Checksum,
		Timeout:        config.DownloadTimeout * 2,
		Progress: func(p download.Progress) {
			progress(InstallProgress{
				Stage:      "java",
				Percent:    5 + p.Percent*0.8,
				Detail:     "downloading the Java runtime",
				BytesDone:  p.BytesDone,
				BytesTotal: p.BytesTotal,
			})
		},
	}); err != nil {
		return nil, fmt.Errorf("cannot download the Java runtime: %w", err)
	}
	defer func() { _ = os.Remove(zipPath) }()

	progress(InstallProgress{Stage: "java", Percent: 88, Detail: "unpacking"})
	if _, err := archive.ExtractZip(ctx, zipPath, paths.RuntimeDir(), archive.DefaultLimits(), nil); err != nil {
		return nil, fmt.Errorf("cannot unpack the Java runtime: %w", err)
	}
	progress(InstallProgress{Stage: "java", Percent: 96, Detail: "checking"})

	found := findManaged()
	if found == "" {
		return nil, errors.New("the downloaded Java runtime has no java executable")
	}
	rt, err := Validate(found)
	if err != nil {
		return nil, err
	}
	if err := usable(rt); err != nil {
		return nil, fmt.Errorf("the downloaded runtime is unusable: %w", err)
	}
	rt.Source = "downloaded"
	progress(InstallProgress{Stage: "java", Percent: 100, Detail: "Java " + rt.Version})
	return rt, nil
}

// findManaged looks for a java executable inside the managed runtime folder.
func findManaged() string {
	root := paths.RuntimeDir()
	entries, err := os.ReadDir(root)
	if err != nil {
		return ""
	}
	for _, entry := range entries {
		if !entry.IsDir() {
			continue
		}
		base := filepath.Join(root, entry.Name())
		if found := findJavaBelow(base, 3); found != "" {
			return found
		}
	}
	return ""
}

// findJavaBelow is a bounded search for <dir>/.../bin/java.
func findJavaBelow(root string, depth int) string {
	if depth < 0 {
		return ""
	}
	direct := filepath.Join(root, "bin", javaExe())
	if st, err := os.Stat(direct); err == nil && !st.IsDir() {
		return direct
	}
	entries, err := os.ReadDir(root)
	if err != nil {
		return ""
	}
	for _, entry := range entries {
		if !entry.IsDir() {
			continue
		}
		if found := findJavaBelow(filepath.Join(root, entry.Name()), depth-1); found != "" {
			return found
		}
	}
	return ""
}

func javaExe() string {
	if runtime.GOOS == "windows" {
		return "java.exe"
	}
	return "java"
}

func firstLine(s string) string {
	if i := strings.IndexByte(s, '\n'); i >= 0 {
		return strings.TrimSpace(s[:i])
	}
	return strings.TrimSpace(s)
}
