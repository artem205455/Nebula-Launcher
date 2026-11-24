package mc

import (
	"context"
	"archive/zip"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"path"
	"strings"
	"sync"
	"sync/atomic"

	"github.com/nebula-client/launcher/internal/config"
	"github.com/nebula-client/launcher/internal/download"
	"github.com/nebula-client/launcher/internal/logx"
	"github.com/nebula-client/launcher/internal/paths"
)

// Progress is one snapshot of game preparation.
type Progress struct {
	Stage      string  `json:"stage"`
	Percent    float64 `json:"percent"`
	Detail     string  `json:"detail"`
	BytesDone  int64   `json:"bytesDone"`
	BytesTotal int64   `json:"bytesTotal"`
}

// Prepared is what a launch needs once the files are on disk.
type Prepared struct {
	// Version is the Forge profile merged with its 1.8.9 parent.
	Version *Version `json:"-"`
	// Classpath is the full classpath, absolute and already joined.
	Classpath string `json:"-"`
	// Libraries and Assets are how many files were checked.
	Libraries int `json:"libraries"`
	Assets    int `json:"assets"`
	// AssetIndex is the index id the game is started with (e.g. "1.8").
	AssetIndex string `json:"assetIndex"`
	// Downloaded counts the files this run had to fetch.
	Downloaded int `json:"downloaded"`
}

// Preparer fills an installation with everything Minecraft 1.8.9 Forge needs.
type Preparer struct {
	// InstallDir is the folder that holds libraries/, assets/, versions/.
	InstallDir string
	// Logger receives one line per meaningful step.
	Logger *logx.Logger
	// Progress receives throttled snapshots.
	Progress func(Progress)
	// AllowInsecure permits plain http (tests only).
	AllowInsecure bool
}

// stage weights, so the bar moves at a believable speed.
type stageRange struct {
	name   string
	weight float64
}

var prepareStages = []stageRange{
	{"version", 2},
	{"forge", 3},
	{"libraries", 40},
	{"natives", 5},
	{"assets", 50},
}

// tracker turns stage-local fractions into one monotonic percentage.
//
// The asset stage reports from eight workers at once, so both entry points
// take the lock, and the snapshot is published after unlocking.
type tracker struct {
	stages []stageRange
	total  float64
	base   float64
	own    float64
	out    func(Progress)
	last   float64
	mu     sync.Mutex
}

func newTracker(out func(Progress)) *tracker {
	t := &tracker{stages: prepareStages, out: out}
	for _, s := range t.stages {
		t.total += s.weight
	}
	return t
}

func (t *tracker) stage(name string) {
	t.mu.Lock()
	defer t.mu.Unlock()
	base := 0.0
	for _, s := range t.stages {
		if s.name == name {
			t.base = base
			t.own = s.weight
			return
		}
		base += s.weight
	}
	t.base = 0
	t.own = 0
}

// report publishes the stage's current position: the files it has finished out
// of the files it has to do. A stage that reports no count yet sits at its own
// start rather than jumping to its end.
func (t *tracker) report(detail string, done, total int64) {
	if t.out == nil {
		return
	}
	t.mu.Lock()
	if t.total <= 0 {
		t.mu.Unlock()
		return
	}
	fraction := 0.0
	if total > 0 {
		fraction = float64(done) / float64(total)
		if fraction > 1 {
			fraction = 1
		}
	}
	percent := (t.base + t.own*fraction) / t.total * 100
	if percent < t.last {
		percent = t.last
	}
	t.last = percent
	snapshot := Progress{Stage: "prepare", Percent: percent, Detail: detail, BytesDone: done, BytesTotal: total}
	t.mu.Unlock()
	t.out(snapshot)
}

// Prepare downloads and verifies everything the game needs, then returns the
// merged version profile and the classpath.
//
// It is safe to run on every start: files that are already present and correct
// are not touched, and a wrong file is replaced rather than used.
func (p *Preparer) Prepare(ctx context.Context) (*Prepared, error) {
	if strings.TrimSpace(p.InstallDir) == "" {
		return nil, errors.New("prepare: no install folder")
	}
	if p.Progress == nil {
		p.Progress = func(Progress) {}
	}
	if p.Logger == nil {
		p.Logger = logx.Discard()
	}
	tr := newTracker(p.Progress)
	prepared := &Prepared{}

	if err := EnsureLayout(p.InstallDir); err != nil {
		return nil, err
	}

	// --- 1. Mojang's own 1.8.9 metadata and client jar ----------------------
	tr.stage("version")
	tr.report("Minecraft "+config.MinecraftVersion, 0, 0)
	vanilla, err := p.ensureVanilla(ctx)
	if err != nil {
		return nil, err
	}

	// --- 2. the Forge profile ----------------------------------------------
	tr.stage("forge")
	tr.report("Forge "+config.ForgeVersion, 0, 0)
	forge, err := p.ensureForge(ctx)
	if err != nil {
		return nil, err
	}
	merged := Merge(forge, vanilla)

	// --- 3. libraries ------------------------------------------------------
	tr.stage("libraries")
	classpath, libraries, fetched, err := p.ensureLibraries(ctx, merged, tr)
	if err != nil {
		return nil, err
	}
	prepared.Downloaded += fetched
	prepared.Libraries = libraries

	// --- 4. natives --------------------------------------------------------
	tr.stage("natives")
	if err := p.ensureNatives(ctx, merged); err != nil {
		return nil, err
	}

	// --- 5. assets ---------------------------------------------------------
	tr.stage("assets")
	indexID, assets, fetched, err := p.ensureAssets(ctx, merged, tr)
	if err != nil {
		return nil, err
	}
	prepared.Downloaded += fetched
	prepared.Assets = assets
	prepared.AssetIndex = indexID

	jarID := strings.TrimSpace(merged.Jar)
	if jarID == "" {
		jarID = config.MinecraftVersion
	}
	clientJar := ClientJarPath(p.InstallDir, jarID)
	natives := NativesDir(p.InstallDir, config.VersionDir)

	prepared.Version = merged
	prepared.Classpath = strings.Join(append(classpath, clientJar, natives), ClasspathSeparator())

	p.Logger.Printf("prepare: %d libraries, %d assets, %d downloaded, assets index %s",
		prepared.Libraries, prepared.Assets, prepared.Downloaded, prepared.AssetIndex)
	p.Progress(Progress{Stage: "prepare", Percent: 100, Detail: "ready"})
	return prepared, nil
}

// ensureVanilla guarantees versions/1.8.9/1.8.9.json and the vanilla client jar.
func (p *Preparer) ensureVanilla(ctx context.Context) (*Version, error) {
	jsonPath := VersionJSONPath(p.InstallDir, config.MinecraftVersion)
	jarPath := ClientJarPath(p.InstallDir, config.MinecraftVersion)

	// The local copy is used when it parses; otherwise Mojang's metadata is the
	// source of truth and is fetched again.
	if version, err := LoadVersion(p.InstallDir, config.MinecraftVersion); err == nil {
		if st, statErr := os.Stat(jarPath); statErr == nil && st.Size() > 0 {
			return version, nil
		}
		return version, p.downloadVanillaJar(ctx, version, jarPath)
	}

	data, err := p.get(ctx, config.MojangVersionManifest, config.MaxVersionJSONBytes)
	if err != nil {
		return nil, fmt.Errorf("cannot read the Minecraft version list: %w", err)
	}
	var list VersionManifest
	if err := json.Unmarshal(data, &list); err != nil {
		return nil, fmt.Errorf("the Minecraft version list is not valid JSON: %w", err)
	}
	var entry *ManifestEntry
	for i := range list.Versions {
		if list.Versions[i].ID == config.MinecraftVersion {
			entry = &list.Versions[i]
			break
		}
	}
	if entry == nil {
		return nil, fmt.Errorf("Mojang does not list Minecraft %s", config.MinecraftVersion)
	}

	doc, err := p.get(ctx, entry.URL, config.MaxVersionJSONBytes)
	if err != nil {
		return nil, fmt.Errorf("cannot read the Minecraft %s metadata: %w", config.MinecraftVersion, err)
	}
	if entry.SHA1 != "" {
		if sum := sha1Hex(doc); !equalHex(sum, entry.SHA1) {
			return nil, fmt.Errorf("the Minecraft %s metadata does not match its published checksum", config.MinecraftVersion)
		}
	}
	version, err := ParseVersion(doc)
	if err != nil {
		return nil, err
	}
	if err := os.MkdirAll(VersionDir(p.InstallDir, config.MinecraftVersion), 0o755); err != nil {
		return nil, err
	}
	if err := os.WriteFile(jsonPath, doc, 0o644); err != nil {
		return nil, err
	}
	p.Logger.Printf("prepare: wrote %s", jsonPath)
	return version, p.downloadVanillaJar(ctx, version, jarPath)
}

func (p *Preparer) downloadVanillaJar(ctx context.Context, version *Version, jarPath string) error {
	if version.Downloads == nil || version.Downloads.Client == nil {
		return errors.New("the Minecraft metadata names no client jar")
	}
	artifact := version.Downloads.Client
	if strings.TrimSpace(artifact.URL) == "" {
		return errors.New("the Minecraft client jar has no download URL")
	}
	fetched, err := p.ensureFile(ctx, artifact.URL, jarPath, artifact.Size, artifact.SHA1, true)
	if err != nil {
		return fmt.Errorf("Minecraft client jar: %w", err)
	}
	if fetched {
		p.Logger.Printf("prepare: downloaded the Minecraft %s client jar", config.MinecraftVersion)
	}
	return nil
}

// ensureForge guarantees versions/1.8.9-forge/1.8.9-forge.json.
//
// The profile is not invented here: the official Forge installer carries the
// version.json Forge itself publishes — under install_profile.json's versionInfo
// for the 1.8.9 generation — so that document is what gets written, with its id
// set to the folder name the launcher uses, so every reader (the launcher,
// launchwrapper, FML) agrees on the name.
func (p *Preparer) ensureForge(ctx context.Context) (*Version, error) {
	jsonPath := VersionJSONPath(p.InstallDir, config.VersionDir)
	if version, err := LoadVersion(p.InstallDir, config.VersionDir); err == nil {
		if strings.TrimSpace(version.InheritsFrom) == "" {
			version.InheritsFrom = config.MinecraftVersion
		}
		return version, nil
	}

	p.Logger.Printf("prepare: fetching the Forge %s installer metadata", config.ForgeVersion)
	installer := filepathJoin(os.TempDir(), "nebula-forge-"+config.ForgeFullVersion+"-installer.jar")
	defer func() { _ = os.Remove(installer) }()

	if _, err := download.Fetch(ctx, config.ForgeInstallerURL, installer, download.Options{
		AllowInsecure: p.AllowInsecure,
		ExpectedSize:  0,
		Timeout:       config.DownloadTimeout,
	}); err != nil {
		return nil, fmt.Errorf("cannot download the Forge installer: %w", err)
	}

	doc, err := readZipEntry(installer, "version.json")
	if err != nil {
		// Older installers, 1.8.9 among them, carry the same document under
		// install_profile.json's versionInfo instead.
		profile, profileErr := readZipEntry(installer, "install_profile.json")
		if profileErr != nil {
			return nil, fmt.Errorf("the Forge installer has neither version.json nor install_profile.json: %w", err)
		}
		var wrapper struct {
			VersionInfo json.RawMessage `json:"versionInfo"`
		}
		if unmarshalErr := json.Unmarshal(profile, &wrapper); unmarshalErr != nil {
			return nil, fmt.Errorf("the Forge install_profile.json is not valid JSON: %w", unmarshalErr)
		}
		if len(wrapper.VersionInfo) == 0 {
			return nil, errors.New("the Forge install_profile.json carries no versionInfo")
		}
		doc = wrapper.VersionInfo
	}
	version, err := ParseVersion(doc)
	if err != nil {
		return nil, err
	}
	version.ID = config.VersionDir
	if strings.TrimSpace(version.InheritsFrom) == "" {
		version.InheritsFrom = config.MinecraftVersion
	}
	written, err := json.MarshalIndent(version, "", "  ")
	if err != nil {
		return nil, err
	}
	if err := os.MkdirAll(VersionDir(p.InstallDir, config.VersionDir), 0o755); err != nil {
		return nil, err
	}
	if err := os.WriteFile(jsonPath, append(written, '\n'), 0o644); err != nil {
		return nil, err
	}
	p.Logger.Printf("prepare: wrote %s", jsonPath)
	return version, nil
}

// ensureLibraries downloads every allowed library and returns the classpath
// entries in the order launchwrapper needs them.
func (p *Preparer) ensureLibraries(ctx context.Context, version *Version, tr *tracker) ([]string, int, int, error) {
	osName, osArch := OSName(), OSArch()
	var (
		entries   []string
		total     int64
		done      int64
		fetched   int
		kept      int
		firstErr  error
	)

	candidates := make([]Library, 0, len(version.Libraries))
	for _, lib := range version.Libraries {
		if !lib.Allowed(osName, osArch) {
			continue
		}
		if _, err := lib.ArtifactPath(); err != nil {
			p.Logger.Printf("prepare: skipping library %q: %v", lib.Name, err)
			continue
		}
		candidates = append(candidates, lib)
	}
	total = int64(len(candidates))

	for _, lib := range candidates {
		if err := ctx.Err(); err != nil {
			return nil, 0, fetched, err
		}
		tr.report(lib.Name, done, total)
		rel, err := lib.ArtifactPath()
		if err != nil {
			continue
		}
		dst, err := paths.SafeJoin(LibrariesDir(p.InstallDir), rel)
		if err != nil {
			firstErr = err
			break
		}
		urls, err := lib.URLs()
		if err != nil {
			firstErr = err
			break
		}
		var (
			wasFetched bool
			fetchErr   error
		)
		for _, url := range urls {
			fetchedNow, err := p.ensureFile(ctx, url, dst, 0, lib.ArtifactSHA1(), true)
			if err == nil {
				wasFetched, fetchErr = fetchedNow, nil
				break
			}
			fetchErr = err
			// Only a missing artefact is worth asking another repository about;
			// a digest mismatch or a network failure is the answer already.
			if !errors.Is(err, download.ErrNotFound) {
				break
			}
			p.Logger.Printf("prepare: %s is not at %s, trying the next repository", lib.Name, url)
		}
		if fetchErr != nil {
			firstErr = fmt.Errorf("library %s: %w", lib.Name, fetchErr)
			break
		}
		if wasFetched {
			fetched++
		} else {
			kept++
		}
		entries = append(entries, dst)
		done++
	}
	if firstErr != nil {
		return nil, 0, fetched, firstErr
	}
	tr.report("libraries", done, total)
	p.Logger.Printf("prepare: libraries ready (%d kept, %d downloaded)", kept, fetched)
	return entries, len(entries), fetched, nil
}

// ensureNatives unpacks the native jars a legacy version loads from disk.
func (p *Preparer) ensureNatives(ctx context.Context, version *Version) error {
	osName := OSName()
	dest := NativesDir(p.InstallDir, config.VersionDir)
	if err := paths.EnsureDir(dest); err != nil {
		return err
	}
	extracted := 0
	for _, lib := range version.Libraries {
		if !lib.Allowed(osName, OSArch()) {
			continue
		}
		artifact, err := lib.NativeArtifact(osName)
		if err != nil {
			p.Logger.Printf("prepare: natives for %q: %v", lib.Name, err)
			continue
		}
		if artifact == nil {
			continue
		}
		jar := filepathJoin(os.TempDir(), "nebula-native-"+strings.ReplaceAll(lib.Name, ":", "-")+".jar")
		nativeURLs := []string{secureURL(artifact.URL)}
		if len(artifact.Path) > 0 {
			nativeURLs = append(nativeURLs, secureURL(strings.TrimSuffix(config.ForgeMaven, "/")+"/"+artifact.Path))
		}
		var nativeErr error
		for _, url := range nativeURLs {
			if _, err := download.Fetch(ctx, url, jar, download.Options{
				ExpectedSize:  artifact.Size,
				ExpectedSHA1:  artifact.SHA1,
				AllowInsecure: p.AllowInsecure,
				Timeout:       config.DownloadTimeout,
			}); err != nil {
				nativeErr = err
				if !errors.Is(err, download.ErrNotFound) {
					break
				}
				continue
			}
			nativeErr = nil
			break
		}
		if nativeErr != nil {
			return fmt.Errorf("native library %s: %w", lib.Name, nativeErr)
		}
		count, err := extractNativeJar(jar, dest, lib.Extract)
		_ = os.Remove(jar)
		if err != nil {
			return fmt.Errorf("native library %s: %w", lib.Name, err)
		}
		extracted += count
	}
	if extracted > 0 {
		p.Logger.Printf("prepare: %d native files unpacked into %s", extracted, dest)
	}
	return nil
}

// ensureAssets downloads the asset index and every object it lists.
func (p *Preparer) ensureAssets(ctx context.Context, version *Version, tr *tracker) (string, int, int, error) {
	indexID := strings.TrimSpace(version.Assets)
	if version.AssetIndex != nil && strings.TrimSpace(version.AssetIndex.ID) != "" {
		indexID = version.AssetIndex.ID
	}
	if indexID == "" {
		indexID = config.MinecraftVersion
	}
	indexPath := IndexPath(p.InstallDir, indexID)

	var raw []byte
	if data, err := os.ReadFile(indexPath); err == nil {
		raw = data
	} else {
		if version.AssetIndex == nil || strings.TrimSpace(version.AssetIndex.URL) == "" {
			return "", 0, 0, errors.New("the Minecraft metadata names no asset index")
		}
		data, err := p.get(ctx, version.AssetIndex.URL, 64<<20)
		if err != nil {
			return "", 0, 0, fmt.Errorf("cannot read the asset index: %w", err)
		}
		if version.AssetIndex.SHA1 != "" && !equalHex(sha1Hex(data), version.AssetIndex.SHA1) {
			return "", 0, 0, errors.New("the asset index does not match its published checksum")
		}
		if err := os.MkdirAll(IndexesDir(p.InstallDir), 0o755); err != nil {
			return "", 0, 0, err
		}
		if err := os.WriteFile(indexPath, data, 0o644); err != nil {
			return "", 0, 0, err
		}
		raw = data
		p.Logger.Printf("prepare: wrote %s", indexPath)
	}

	index, err := ParseAssetIndex(raw)
	if err != nil {
		return "", 0, 0, err
	}
	if len(index.Objects) == 0 {
		return indexID, 0, 0, nil
	}

	type job struct {
		name   string
		object AssetObject
		target string
	}
	jobs := make([]job, 0, len(index.Objects))
	for name, object := range index.Objects {
		if !object.Valid() {
			p.Logger.Printf("prepare: asset %q has an unusable hash, skipped", name)
			continue
		}
		target, err := ObjectPath(p.InstallDir, object.Hash)
		if err != nil {
			continue
		}
		jobs = append(jobs, job{name: name, object: object, target: target})
	}

	var (
		done    int64
		total   = int64(len(jobs))
		fetched int64
		wg      sync.WaitGroup
		errMu   sync.Mutex
		firstEr error
	)
	work := make(chan job)

	workers := config.AssetWorkers
	if workers < 1 {
		workers = 1
	}
	if workers > len(jobs) {
		workers = len(jobs)
	}
	worker := func() {
		defer wg.Done()
		for item := range work {
			if ctx.Err() != nil {
				return
			}
			wasFetched, err := p.ensureAsset(ctx, item.object, item.target)
			if err != nil {
				errMu.Lock()
				if firstEr == nil {
					firstEr = err
				}
				errMu.Unlock()
				continue
			}
			if wasFetched {
				atomic.AddInt64(&fetched, 1)
			}
			n := atomic.AddInt64(&done, 1)
			tr.report("assets", n, total)
		}
	}
	wg.Add(workers)
	for i := 0; i < workers; i++ {
		go worker()
	}
	for _, item := range jobs {
		if ctx.Err() != nil {
			break
		}
		work <- item
	}
	close(work)
	wg.Wait()

	if err := ctx.Err(); err != nil {
		return indexID, int(done), int(fetched), err
	}
	errMu.Lock()
	firstErr := firstEr
	errMu.Unlock()
	if firstErr != nil {
		return indexID, int(done), int(fetched), firstErr
	}
	p.Logger.Printf("prepare: assets ready (%d objects)", len(jobs))
	return indexID, len(jobs), int(fetched), nil
}

// ensureAsset makes sure one asset object is on disk. The file name is its own
// SHA-1, so a size match is enough to trust it; a mismatch forces the hash to be
// recomputed and the object fetched again.
func (p *Preparer) ensureAsset(ctx context.Context, object AssetObject, target string) (bool, error) {
	if st, err := os.Stat(target); err == nil && st.Size() == object.Size {
		return false, nil
	}
	if err := os.MkdirAll(filepathDir(target), 0o755); err != nil {
		return false, err
	}
	hash := strings.ToLower(object.Hash)
	url := strings.TrimSuffix(config.MojangResources, "/") + "/" + hash[:2] + "/" + hash
	_, err := download.Fetch(ctx, url, target, download.Options{
		ExpectedSize:  object.Size,
		ExpectedSHA1:  hash,
		AllowInsecure: p.AllowInsecure,
		Timeout:       config.DownloadTimeout,
	})
	if err != nil {
		return false, fmt.Errorf("asset %s: %w", object.Hash, err)
	}
	return true, nil
}

// ensureFile downloads url to dst unless dst already holds a good copy. It
// returns whether anything was actually downloaded.
func (p *Preparer) ensureFile(ctx context.Context, url, dst string, size int64, sha1sum string, verifyDigest bool) (bool, error) {
	if st, err := os.Stat(dst); err == nil && st.Size() > 0 {
		if size > 0 && st.Size() != size {
			// Wrong length: replace it rather than trust the name.
		} else if !verifyDigest || sha1sum == "" {
			return false, nil
		} else if sum, err := sha1File(dst); err == nil && equalHex(sum, sha1sum) {
			return false, nil
		}
	}
	if err := os.MkdirAll(filepathDir(dst), 0o755); err != nil {
		return false, err
	}
	if _, err := download.Fetch(ctx, url, dst, download.Options{
		ExpectedSize:  size,
		ExpectedSHA1:  sha1sum,
		AllowInsecure: p.AllowInsecure,
		Timeout:       config.DownloadTimeout,
	}); err != nil {
		return false, err
	}
	return true, nil
}

func (p *Preparer) get(ctx context.Context, url string, max int64) ([]byte, error) {
	client := download.DefaultClient()
	return download.Bytes(ctx, url, max, client, p.AllowInsecure)
}

// readZipEntry returns the uncompressed bytes of one entry.
func readZipEntry(zipPath, name string) ([]byte, error) {
	reader, err := zip.OpenReader(zipPath)
	if err != nil {
		return nil, err
	}
	defer reader.Close()
	for _, f := range reader.File {
		if path.Clean(f.Name) != name {
			continue
		}
		rc, err := f.Open()
		if err != nil {
			return nil, err
		}
		defer rc.Close()
		return io.ReadAll(io.LimitReader(rc, 8<<20))
	}
	// Naming a few entries makes a wrong expectation about the archive
	// self-evident in the log instead of a mystery.
	var seen []string
	for _, f := range reader.File {
		if len(seen) >= 12 {
			break
		}
		seen = append(seen, f.Name)
	}
	return nil, fmt.Errorf("%s is not in the archive (it holds: %s)", name, strings.Join(seen, ", "))
}

// extractNativeJar unpacks a native library jar, honouring its exclude list.
func extractNativeJar(jarPath, dest string, extract *Extract) (int, error) {
	reader, err := zip.OpenReader(jarPath)
	if err != nil {
		return 0, err
	}
	defer reader.Close()

	count := 0
	for _, f := range reader.File {
		if f.FileInfo().IsDir() {
			continue
		}
		rel := path.Clean(strings.TrimPrefix(strings.ReplaceAll(f.Name, "\\", "/"), "/"))
		if rel == "." || strings.HasPrefix(rel, "../") || strings.HasPrefix(rel, "META-INF/") {
			continue
		}
		if extract != nil {
			skip := false
			for _, prefix := range extract.Exclude {
				if strings.HasPrefix(rel, strings.TrimSuffix(prefix, "/")) {
					skip = true
					break
				}
			}
			if skip {
				continue
			}
		}
		target, err := paths.SafeJoin(dest, rel)
		if err != nil {
			continue
		}
		if err := os.MkdirAll(filepathDir(target), 0o755); err != nil {
			return count, err
		}
		rc, err := f.Open()
		if err != nil {
			return count, err
		}
		written, copyErr := writeFile(target, rc)
		_ = rc.Close()
		if copyErr != nil {
			return count, copyErr
		}
		if written > 0 {
			count++
		}
	}
	return count, nil
}
