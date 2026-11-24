package java

import (
	"errors"
	"fmt"
	"strings"
)

// Explain is the sentence the window shows for a Java failure.
//
// Discover's detail is written for the log — "path: Java 17.0.9 is version 17,
// 8 is required" — and the player must not have to read that. What matters to
// them is whether the launcher will fix it itself, so the known cases become a
// sentence with the action, and anything else keeps its detail underneath.
func Explain(err error) string {
	if err == nil {
		return ""
	}
	// The typed error carries what was found, so it is asked first: its own
	// text also starts with the "missing" wording, and matching that string
	// first would drop the versions the player needs to see.
	var missing *MissingError
	if errors.As(err, &missing) {
		return missing.UserMessage()
	}
	message := strings.ToLower(err.Error())
	switch {
	case strings.Contains(message, "only downloaded on windows"):
		return "Автоматическая установка Java поддерживается только в Windows."
	case strings.Contains(message, "cannot download the java runtime"),
		strings.Contains(message, "cannot unpack the java runtime"):
		return "Не удалось скачать Java 8. Проверьте подключение и повторите попытку."
	case strings.Contains(message, "the downloaded java runtime has no java executable"):
		return "Скачанная Java 8 повреждена. Удалите папку runtime и повторите попытку."
	}
	return "Java 8 не готова: " + err.Error()
}

// MissingError is the error Discover returns when no usable runtime is present.
// It keeps the detail for the log and the reason for the player.
type MissingError struct {
	Notes []string
}

// Error is the log line: the English probe detail, with what was found.
func (e *MissingError) Error() string {
	if e == nil || len(e.Notes) == 0 {
		return "no Java 8 runtime was found"
	}
	return "no Java 8 runtime was found: " + strings.Join(e.Notes, "; ")
}

// Found reports the versions that were seen but are not usable, so the window
// can say "Java 17 is installed, Java 8 is what this profile needs".
func (e *MissingError) Found() []string {
	if e == nil {
		return nil
	}
	return e.Notes
}

// IsMissing reports whether err is a missing runtime rather than a broken one.
func IsMissing(err error) bool {
	var missing *MissingError
	return errors.As(err, &missing)
}

// UserMessage is what the window shows for this error.
func (e *MissingError) UserMessage() string {
	if e == nil || len(e.Notes) == 0 {
		return "Java 8 не найдена. Лаунчер скачает её сам при первом запуске игры."
	}
	return fmt.Sprintf("Java 8 не найдена (найдено: %s). Лаунчер скачает нужную версию сам.",
		strings.Join(e.Notes, "; "))
}
