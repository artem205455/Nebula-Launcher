// Package mc prepares and describes the Minecraft 1.8.9 Forge installation the
// client runs on.
//
// Nothing here is invented: the profile comes from the official Forge installer's
// own version.json, the vanilla half comes from Mojang's published metadata, and
// every download is checked against the SHA-1 that metadata carries. The launcher
// is a client of those two sources, not a third one.
package mc

import (
	"encoding/json"
	"errors"
	"fmt"
	"net/url"
	"os"
	"path"
	"path/filepath"
	"strings"

	"github.com/nebula-client/launcher/internal/config"
	"github.com/nebula-client/launcher/internal/paths"
)

// Version is a Minecraft version document: Mojang's 1.8.9, or the Forge profile
// that inherits from it.
type Version struct {
	ID                 string     `json:"id"`
	Type               string     `json:"type"`
	InheritsFrom       string     `json:"inheritsFrom,omitempty"`
	MainClass          string     `json:"mainClass,omitempty"`
	Assets             string     `json:"assets,omitempty"`
	AssetIndex         *AssetRef  `json:"assetIndex,omitempty"`
	MinecraftArguments string     `json:"minecraftArguments,omitempty"`
	Arguments          *Arguments `json:"arguments,omitempty"`
	Libraries          []Library  `json:"libraries,omitempty"`
	Jar                string     `json:"jar,omitempty"`
	Downloads          *Downloads `json:"downloads,omitempty"`
	ReleaseTime        string     `json:"releaseTime,omitempty"`
}

// AssetRef points at an asset index document.
type AssetRef struct {
	ID        string `json:"id"`
	SHA1      string `json:"sha1,omitempty"`
	Size      int64  `json:"size,omitempty"`
	TotalSize int64  `json:"totalSize,omitempty"`
	URL       string `json:"url,omitempty"`
}

// Arguments is the 1.13+ form. 1.8.9 does not use it, so entries are kept raw
// and only plain strings are honoured; the launcher never has to understand a
// conditional argument object for this version.
type Arguments struct {
	Game []json.RawMessage `json:"game,omitempty"`
	JVM  []json.RawMessage `json:"jvm,omitempty"`
}

// Library is one dependency entry.
type Library struct {
	Name      string            `json:"name"`
	URL       string            `json:"url,omitempty"`
	Downloads *LibraryDownloads `json:"downloads,omitempty"`
	Natives   map[string]string `json:"natives,omitempty"`
	Extract   *Extract          `json:"extract,omitempty"`
	Rules     []Rule            `json:"rules,omitempty"`
	// Checksums are the SHA-1 digests a pre-1.13 Forge profile publishes for its
	// own libraries, in the order the mirrors should have them.
	Checksums []string `json:"checksums,omitempty"`
	// ClientReq and ServerReq are the pre-1.13 filter flags. A client install
	// skips a library that says clientreq:false, which is how jline is excluded.
	ClientReq *bool `json:"clientreq,omitempty"`
	ServerReq *bool `json:"serverreq,omitempty"`
}

// LibraryDownloads holds the artefacts of one library.
type LibraryDownloads struct {
	Artifact    *Artifact           `json:"artifact,omitempty"`
	Classifiers map[string]Artifact `json:"classifiers,omitempty"`
}

// Artifact is a downloadable file with the digest its publisher states.
type Artifact struct {
	Path string `json:"path,omitempty"`
	URL  string `json:"url,omitempty"`
	SHA1 string `json:"sha1,omitempty"`
	Size int64  `json:"size,omitempty"`
}

// Extract lists path prefixes a native archive must not unpack.
type Extract struct {
	Exclude []string `json:"exclude,omitempty"`
}

// Downloads holds the vanilla client and server jars.
type Downloads struct {
	Client *Artifact `json:"client,omitempty"`
	Server *Artifact `json:"server,omitempty"`
}

// Rule is a platform condition, in Mojang's allow/disallow form.
type Rule struct {
	Action   string   `json:"action"`
	OS       *OSRule  `json:"os,omitempty"`
	Features map[string]bool `json:"features,omitempty"`
}

// OSRule names the platform a rule applies to.
type OSRule struct {
	Name    string `json:"name,omitempty"`
	Arch    string `json:"arch,omitempty"`
	Version string `json:"version,omitempty"`
}

// VersionManifest is Mojang's list of published versions.
type VersionManifest struct {
	Latest struct {
		Release  string `json:"release"`
		Snapshot string `json:"snapshot"`
	} `json:"latest"`
	Versions []ManifestEntry `json:"versions"`
}

// ManifestEntry is one published version.
type ManifestEntry struct {
	ID          string `json:"id"`
	Type        string `json:"type"`
	URL         string `json:"url"`
	SHA1        string `json:"sha1"`
	ReleaseTime string `json:"releaseTime"`
}

// ParseVersion decodes a version document.
func ParseVersion(data []byte) (*Version, error) {
	if len(strings.TrimSpace(string(data))) == 0 {
		return nil, errors.New("version document is empty")
	}
	var v Version
	dec := json.NewDecoder(strings.NewReader(string(data)))
	if err := dec.Decode(&v); err != nil {
		return nil, fmt.Errorf("version document is not valid JSON: %w", err)
	}
	if strings.TrimSpace(v.MainClass) == "" && strings.TrimSpace(v.InheritsFrom) == "" {
		return nil, fmt.Errorf("version %q names neither a main class nor a parent", v.ID)
	}
	return &v, nil
}

// LoadVersion reads versions/<id>/<id>.json from root.
func LoadVersion(root, id string) (*Version, error) {
	path := VersionJSONPath(root, id)
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	return ParseVersion(data)
}

// Merge folds a child profile onto its parent. The child wins wherever it says
// anything; libraries are concatenated, child first, because launchwrapper needs
// Forge's classes ahead of vanilla's.
func Merge(child, parent *Version) *Version {
	if child == nil {
		return parent
	}
	if parent == nil {
		return child
	}
	out := *child
	if strings.TrimSpace(out.MainClass) == "" {
		out.MainClass = parent.MainClass
	}
	if strings.TrimSpace(out.MinecraftArguments) == "" {
		out.MinecraftArguments = parent.MinecraftArguments
	}
	if out.Arguments == nil {
		out.Arguments = parent.Arguments
	}
	if out.AssetIndex == nil {
		out.AssetIndex = parent.AssetIndex
	}
	if strings.TrimSpace(out.Assets) == "" {
		out.Assets = parent.Assets
	}
	if out.Downloads == nil {
		out.Downloads = parent.Downloads
	}
	if strings.TrimSpace(out.Jar) == "" {
		out.Jar = parent.Jar
	}
	seen := make(map[string]bool, len(child.Libraries)+len(parent.Libraries))
	out.Libraries = make([]Library, 0, len(child.Libraries)+len(parent.Libraries))
	for _, lib := range append(append([]Library{}, child.Libraries...), parent.Libraries...) {
		key := lib.Name
		if classifier := lib.nativeClassifier(OSName()); classifier != "" {
			key += ":" + classifier
		}
		if seen[key] {
			continue
		}
		seen[key] = true
		out.Libraries = append(out.Libraries, lib)
	}
	return &out
}

// Maven is a parsed Maven coordinate: group:artifact:version[:classifier][@ext].
type Maven struct {
	Group      string
	Artifact   string
	Version    string
	Classifier string
	Extension  string
}

// ParseMaven parses "net.minecraftforge:forge:1.8.9-11.15.1.2318-1.8.9:universal".
func ParseMaven(name string) (Maven, error) {
	raw := strings.TrimSpace(name)
	if raw == "" {
		return Maven{}, errors.New("maven coordinate is empty")
	}
	extension := "jar"
	if at := strings.LastIndexByte(raw, '@'); at >= 0 {
		extension = raw[at+1:]
		raw = raw[:at]
		if extension == "" {
			return Maven{}, fmt.Errorf("maven coordinate %q has an empty extension", name)
		}
	}
	parts := strings.Split(raw, ":")
	if len(parts) < 3 || len(parts) > 4 {
		return Maven{}, fmt.Errorf("maven coordinate %q must be group:artifact:version[:classifier]", name)
	}
	for _, part := range parts {
		if strings.TrimSpace(part) == "" {
			return Maven{}, fmt.Errorf("maven coordinate %q has an empty part", name)
		}
		if strings.ContainsAny(part, `/\`) || part == "." || part == ".." {
			return Maven{}, fmt.Errorf("maven coordinate %q has an unsafe part %q", name, part)
		}
	}
	out := Maven{Group: parts[0], Artifact: parts[1], Version: parts[2], Extension: extension}
	if len(parts) == 4 {
		out.Classifier = parts[3]
	}
	return out, nil
}

// Path is the file's path inside a Maven repository, slash separated.
func (m Maven) Path() string {
	group := strings.ReplaceAll(m.Group, ".", "/")
	file := m.Artifact + "-" + m.Version
	if m.Classifier != "" {
		file += "-" + m.Classifier
	}
	file += "." + m.Extension
	return path.Join(group, m.Artifact, m.Version, file)
}

// ArtifactPath is where the library's jar goes under libraries/.
func (l Library) ArtifactPath() (string, error) {
	if l.Downloads != nil && l.Downloads.Artifact != nil && strings.TrimSpace(l.Downloads.Artifact.Path) != "" {
		p := strings.TrimSpace(l.Downloads.Artifact.Path)
		if strings.HasPrefix(p, "/") || strings.Contains(p, "..") {
			return "", fmt.Errorf("library %q has an unsafe path %q", l.Name, p)
		}
		return p, nil
	}
	m, err := ParseMaven(l.Name)
	if err != nil {
		return "", err
	}
	return forgeUniversal(m).Path(), nil
}

// ArtifactURL is the first place the library's jar comes from. URLs() is what
// the downloader actually walks.
func (l Library) ArtifactURL() (string, error) {
	urls, err := l.URLs()
	if err != nil {
		return "", err
	}
	if len(urls) == 0 {
		return "", fmt.Errorf("library %q has no download URL", l.Name)
	}
	return urls[0], nil
}

// URLs lists every place a library may be fetched from, most authoritative
// first.
//
// A 1.8.9-era Forge profile names its own Maven url on exactly one entry and
// leaves the rest to the default, so a single-URL resolver 404s on the Forge
// extras (lzma, vecmath, trove4j). The fallbacks are the two public Maven
// repositories those artefacts actually live in; a library that states its own
// URL is fetched from there and nowhere else.
func (l Library) URLs() ([]string, error) {
	if l.Downloads != nil && l.Downloads.Artifact != nil && strings.TrimSpace(l.Downloads.Artifact.URL) != "" {
		return []string{secureURL(l.Downloads.Artifact.URL)}, nil
	}
	rel, err := l.ArtifactPath()
	if err != nil {
		return nil, err
	}
	var bases []string
	if declared := strings.TrimSpace(l.URL); declared != "" {
		bases = append(bases, declared)
	} else {
		bases = append(bases, config.MojangLibraries, config.ForgeMaven+"/", mavenCentral)
	}
	seen := make(map[string]bool, len(bases))
	out := make([]string, 0, len(bases))
	for _, base := range bases {
		url := secureURL(strings.TrimSuffix(strings.TrimSpace(base), "/") + "/" + rel)
		if seen[url] {
			continue
		}
		seen[url] = true
		out = append(out, url)
	}
	return out, nil
}

// mavenCentral is the last fallback for artefacts that predate Mojang's mirror.
const mavenCentral = "https://repo.maven.apache.org/maven2/"

// forgeUniversal makes the 1.8.9 Forge entry resolvable.
//
// The profile names net.minecraftforge:forge:1.8.9-11.15.1.2318-1.8.9 with no
// classifier, but the only artefact published at that coordinate is the
// universal jar — the plain jar 404s. The Forge installer's own
// install_profile.json names the same universal jar in install.filePath, so this
// is the profile's own answer, not a guess.
func forgeUniversal(m Maven) Maven {
	if m.Classifier == "" && strings.EqualFold(m.Group, "net.minecraftforge") && strings.EqualFold(m.Artifact, "forge") {
		m.Classifier = "universal"
	}
	return m
}

// ArtifactSHA1 is the digest the publisher states, or "" when it states none.
func (l Library) ArtifactSHA1() string {
	if l.Downloads != nil && l.Downloads.Artifact != nil && strings.TrimSpace(l.Downloads.Artifact.SHA1) != "" {
		return strings.TrimSpace(l.Downloads.Artifact.SHA1)
	}
	// Pre-1.13 Forge profiles publish the same digest as a list, one entry per
	// mirror; the first is the artefact's own.
	for _, sum := range l.Checksums {
		if trimmed := strings.TrimSpace(sum); trimmed != "" {
			return trimmed
		}
	}
	return ""
}

// nativeClassifier returns the classifier for a platform, e.g. "natives-windows",
// with the ${arch} placeholder resolved.
func (l Library) nativeClassifier(osName string) string {
	if len(l.Natives) == 0 {
		return ""
	}
	raw := strings.TrimSpace(l.Natives[osName])
	if raw == "" {
		return ""
	}
	return strings.ReplaceAll(raw, "${arch}", archBits())
}

// NativeArtifact resolves the native jar for a platform. It returns nil when the
// library ships no natives for it.
func (l Library) NativeArtifact(osName string) (*Artifact, error) {
	classifier := l.nativeClassifier(osName)
	if classifier == "" {
		return nil, nil
	}
	if l.Downloads != nil && len(l.Downloads.Classifiers) > 0 {
		if artifact, ok := l.Downloads.Classifiers[classifier]; ok {
			return &artifact, nil
		}
	}
	m, err := ParseMaven(l.Name)
	if err != nil {
		return nil, err
	}
	m.Classifier = classifier
	base := strings.TrimSpace(l.URL)
	if base == "" {
		base = config.MojangLibraries
	}
	return &Artifact{Path: m.Path(), URL: secureURL(strings.TrimSuffix(base, "/") + "/" + m.Path())}, nil
}

// httpsHosts are repositories that serve the same path over https. The 1.8.9-era
// Forge profiles still name their Maven as http://files.minecraftforge.net/maven/,
// and the launcher only downloads over https.
var httpsHosts = map[string]bool{
	"files.minecraftforge.net": true,
	"maven.minecraftforge.net": true,
	"libraries.minecraft.net":  true,
	"repo.maven.apache.org":    true,
	"repo1.maven.org":          true,
}

// secureURL upgrades an http URL to https for a host known to serve both, and
// leaves anything else exactly as it is: the downloader refuses plain http, so a
// silent rewrite of an unknown host would be worse than a visible refusal.
func secureURL(raw string) string {
	trimmed := strings.TrimSpace(raw)
	u, err := url.Parse(trimmed)
	if err != nil {
		return trimmed
	}
	if !strings.EqualFold(u.Scheme, "http") {
		return trimmed
	}
	if !httpsHosts[strings.ToLower(u.Host)] {
		return trimmed
	}
	u.Scheme = "https"
	return u.String()
}

// Allowed evaluates the library's rules for a platform.
func (l Library) Allowed(osName, osArch string) bool {
	// The pre-1.13 flags come first: a profile that says clientreq:false means
	// "the server needs this, the client does not".
	if l.ClientReq != nil && !*l.ClientReq {
		return false
	}
	if len(l.Rules) == 0 {
		return true
	}
	allowed := false
	for _, rule := range l.Rules {
		if !rule.matches(osName, osArch) {
			continue
		}
		switch strings.ToLower(strings.TrimSpace(rule.Action)) {
		case "allow":
			allowed = true
		case "disallow":
			allowed = false
		}
	}
	return allowed
}

func (r Rule) matches(osName, osArch string) bool {
	if r.OS != nil {
		if name := strings.TrimSpace(r.OS.Name); name != "" && !strings.EqualFold(name, osName) {
			return false
		}
		if arch := strings.TrimSpace(r.OS.Arch); arch != "" && !strings.EqualFold(arch, osArch) {
			return false
		}
	}
	// Feature-gated rules (demo mode, custom resolution) never apply here: the
	// launcher does not start the demo and does not force a resolution.
	if len(r.Features) > 0 {
		return false
	}
	return true
}

// Substitute replaces ${name} placeholders in a Mojang argument template.
func Substitute(template string, vars map[string]string) string {
	if template == "" {
		return ""
	}
	out := make([]byte, 0, len(template))
	for i := 0; i < len(template); {
		if template[i] == '$' && i+1 < len(template) && template[i+1] == '{' {
			end := strings.IndexByte(template[i+2:], '}')
			if end >= 0 {
				key := template[i+2 : i+2+end]
				if value, ok := vars[key]; ok {
					out = append(out, value...)
					i += end + 3
					continue
				}
				// An unknown placeholder would otherwise reach the game as
				// literal "${x}", which is worse than an empty value.
				i += end + 3
				continue
			}
		}
		out = append(out, template[i])
		i++
	}
	return string(out)
}

// StringArguments keeps the plain-string entries of an arguments list.
func StringArguments(raw []json.RawMessage) []string {
	out := make([]string, 0, len(raw))
	for _, item := range raw {
		var s string
		if err := json.Unmarshal(item, &s); err == nil {
			out = append(out, s)
		}
	}
	return out
}

// VersionsDir is <root>/versions.
func VersionsDir(root string) string { return filepath.Join(root, "versions") }

// VersionDir is <root>/versions/<id>.
func VersionDir(root, id string) string { return filepath.Join(VersionsDir(root), id) }

// VersionJSONPath is <root>/versions/<id>/<id>.json.
func VersionJSONPath(root, id string) string {
	return filepath.Join(VersionDir(root, id), id+".json")
}

// ClientJarPath is <root>/versions/<id>/<id>.jar.
func ClientJarPath(root, id string) string {
	return filepath.Join(VersionDir(root, id), id+".jar")
}

// LibrariesDir is <root>/libraries.
func LibrariesDir(root string) string { return filepath.Join(root, "libraries") }

// AssetsDir is <root>/assets.
func AssetsDir(root string) string { return filepath.Join(root, "assets") }

// IndexesDir is <root>/assets/indexes.
func IndexesDir(root string) string { return filepath.Join(AssetsDir(root), "indexes") }

// ObjectsDir is <root>/assets/objects.
func ObjectsDir(root string) string { return filepath.Join(AssetsDir(root), "objects") }

// IndexPath is the asset index document for an id.
func IndexPath(root, id string) string { return filepath.Join(IndexesDir(root), id+".json") }

// ObjectPath is where an asset object with this hash lives.
func ObjectPath(root, hash string) (string, error) {
	h := strings.ToLower(strings.TrimSpace(hash))
	if len(h) < 4 || strings.ContainsAny(h, `/\`) {
		return "", fmt.Errorf("asset hash %q is not usable", hash)
	}
	return filepath.Join(ObjectsDir(root), h[:2], h), nil
}

// NativesDir is where a version's native libraries are unpacked.
func NativesDir(root, id string) string {
	return filepath.Join(VersionDir(root, id), "natives")
}

// EnsureLayout creates the folders a prepared installation needs.
func EnsureLayout(root string) error {
	for _, dir := range []string{VersionsDir(root), LibrariesDir(root), ObjectsDir(root), IndexesDir(root)} {
		if err := paths.EnsureDir(dir); err != nil {
			return err
		}
	}
	return nil
}
