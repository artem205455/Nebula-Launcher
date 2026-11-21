// Package logx is the launcher's log file: one file, rotated once when it grows
// past the limit, written from several goroutines.
package logx

import (
	"fmt"
	"io"
	"os"
	"path/filepath"
	"sync"
	"time"
)

// maxSize is the size at which the log is rotated to <name>.1.
const maxSize = 2 << 20

// Logger writes timestamped lines to a file and optionally to a second writer.
type Logger struct {
	mu   sync.Mutex
	file *os.File
	path string
	also io.Writer
}

// Discard returns a logger that writes nowhere, for paths that run before the
// log file could be opened (or in tests).
func Discard() *Logger {
	return &Logger{}
}

// New opens path for appending, rotating it first when it is too large.
func New(path string) (*Logger, error) {
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return nil, err
	}
	if st, err := os.Stat(path); err == nil && st.Size() > maxSize {
		_ = os.Remove(path + ".1")
		_ = os.Rename(path, path+".1")
	}
	file, err := os.OpenFile(path, os.O_CREATE|os.O_APPEND|os.O_WRONLY, 0o644)
	if err != nil {
		return nil, err
	}
	return &Logger{file: file, path: path}, nil
}

// Tee sends every line to w as well, for a launcher started from a console.
func (l *Logger) Tee(w io.Writer) {
	if l == nil {
		return
	}
	l.mu.Lock()
	l.also = w
	l.mu.Unlock()
}

// Path is the file being written, or "" for a discarding logger.
func (l *Logger) Path() string {
	if l == nil {
		return ""
	}
	l.mu.Lock()
	defer l.mu.Unlock()
	return l.path
}

// Printf writes one line.
func (l *Logger) Printf(format string, args ...any) {
	if l == nil {
		return
	}
	line := fmt.Sprintf(format, args...)
	stamp := time.Now().Format("2006-01-02 15:04:05.000")
	text := stamp + " " + line + "\n"

	l.mu.Lock()
	defer l.mu.Unlock()
	if l.file != nil {
		_, _ = l.file.WriteString(text)
	}
	if l.also != nil {
		_, _ = io.WriteString(l.also, text)
	}
}

// Close flushes and closes the file.
func (l *Logger) Close() error {
	if l == nil {
		return nil
	}
	l.mu.Lock()
	defer l.mu.Unlock()
	if l.file == nil {
		return nil
	}
	err := l.file.Close()
	l.file = nil
	return err
}
