package mc

import (
	"io"
	"os"
	"path/filepath"

	"github.com/nebula-client/launcher/internal/verify"
)

// Small file helpers shared by the preparation steps. They exist so the
// preparation code reads as one plan, and so a test can reuse the same digest
// comparison the launcher uses.

func filepathJoin(elem ...string) string { return filepath.Join(elem...) }

func filepathDir(p string) string { return filepath.Dir(p) }

func sha1Hex(b []byte) string { return verify.SHA1Bytes(b) }

func equalHex(a, b string) bool { return verify.EqualHex(a, b) }

func sha1File(path string) (string, error) { return verify.SHA1File(path) }

// writeFile copies r into target, truncating it, and returns how many bytes it
// held.
func writeFile(target string, r io.Reader) (int64, error) {
	out, err := os.OpenFile(target, os.O_CREATE|os.O_TRUNC|os.O_WRONLY, 0o644)
	if err != nil {
		return 0, err
	}
	written, copyErr := io.Copy(out, r)
	closeErr := out.Close()
	if copyErr != nil {
		return written, copyErr
	}
	return written, closeErr
}
