package config

// These tests pin the application registration and the way it reaches a build:
// the client ID is the registered one, the authority is the consumers one, and
// both workflows pass the same ID — so a local build, a CI build and a release
// build cannot disagree, and none of them can ship without it.

import (
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"testing"

	"github.com/nebula-client/launcher/internal/account"
)

var uuidPattern = regexp.MustCompile(`^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$`)

// readWorkflow reads one of the two workflows that build the launcher.
func readWorkflow(t *testing.T, name string) string {
	t.Helper()
	data, err := os.ReadFile(filepath.Join("..", "..", ".github", "workflows", name))
	if err != nil {
		t.Fatalf(".github/workflows/%s: %v", name, err)
	}
	return string(data)
}

// TestMicrosoftClientIDIsTheRegisteredApplication pins the one identifier the
// sign-in uses: the application "Nebula-Client" that the project owner
// registered, with the tenant it lives in. It is public, and it is not a secret.
func TestMicrosoftClientIDIsTheRegisteredApplication(t *testing.T) {
	const registered = "ff21113e-815a-4837-bd33-5b32978c4e19"
	if MicrosoftClientID != registered {
		t.Fatalf("MicrosoftClientID = %q, want the registered %q", MicrosoftClientID, registered)
	}
	if !uuidPattern.MatchString(MicrosoftClientID) {
		t.Fatalf("MicrosoftClientID %q is not an application ID", MicrosoftClientID)
	}
	if !uuidPattern.MatchString(MicrosoftTenantID) {
		t.Fatalf("MicrosoftTenantID %q is not a tenant ID", MicrosoftTenantID)
	}
	if strings.EqualFold(MicrosoftClientID, MicrosoftTenantID) {
		t.Fatal("the application ID and the tenant ID are the same value")
	}
}

// TestOAuthAsksTheConsumersAuthority pins the authority: a Minecraft Java
// account is a personal Microsoft account, so the launcher asks the consumers
// tenant, with the code flow and PKCE, and with no client secret anywhere.
func TestOAuthAsksTheConsumersAuthority(t *testing.T) {
	const prefix = "https://login.microsoftonline.com/consumers/oauth2/v2.0/"
	if account.DefaultAuthorizeURL != prefix+"authorize" {
		t.Fatalf("the authorize endpoint is %q, want the consumers one", account.DefaultAuthorizeURL)
	}
	if account.DefaultTokenURL != prefix+"token" {
		t.Fatalf("the token endpoint is %q, want the consumers one", account.DefaultTokenURL)
	}
	for _, want := range []string{"XboxLive.signin", "offline_access"} {
		if !strings.Contains(account.DefaultScope, want) {
			t.Fatalf("the scope %q does not ask for %s", account.DefaultScope, want)
		}
	}
	for name, endpoint := range map[string]string{
		"authorize": account.DefaultAuthorizeURL,
		"token":     account.DefaultTokenURL,
	} {
		if strings.Contains(strings.ToLower(endpoint), "client_secret") {
			t.Fatalf("the %s endpoint carries a client secret", name)
		}
	}
}

// TestTheCallbackIsTheRegisteredLoopback pins the redirect URI: the host is
// "localhost", which is what the registration carries, and the port is the
// launcher's own free one — a fixed port would need a registration per port.
func TestTheCallbackIsTheRegisteredLoopback(t *testing.T) {
	for _, port := range []int{1, 8080, 51234, 65535} {
		got := account.RedirectURI(port)
		want := "http://localhost:" + itoa(port)
		if got != want {
			t.Fatalf("RedirectURI(%d) = %q, want %q", port, got, want)
		}
		if strings.Contains(got, "/callback") || strings.Count(got, "/") != 2 {
			t.Fatalf("RedirectURI(%d) = %q carries a path; the registration is http://localhost", port, got)
		}
	}
}

// TestEveryBuildPassesTheClientID proves that a build without the ID is not one
// of these: both workflows pass it explicitly, with the same value as the
// source, and neither passes a secret for it.
func TestEveryBuildPassesTheClientID(t *testing.T) {
	for _, name := range []string{"ci.yml", "release.yml"} {
		source := readWorkflow(t, name)
		if !strings.Contains(source, "internal/config.MicrosoftClientID=${MICROSOFT_CLIENT_ID}") {
			t.Fatalf("%s does not pass the client ID with -X", name)
		}
		if !strings.Contains(source, "MICROSOFT_CLIENT_ID: "+MicrosoftClientID) {
			t.Fatalf("%s does not set MICROSOFT_CLIENT_ID to %q", name, MicrosoftClientID)
		}
		lowered := strings.ToLower(source)
		for _, forbidden := range []string{"microsoft_client_secret", "microsoftclientsecret", "clientsecret"} {
			if strings.Contains(lowered, forbidden) {
				t.Fatalf("%s passes a client secret (%s); a desktop application has none", name, forbidden)
			}
		}
		if !strings.Contains(source, MicrosoftClientID) {
			t.Fatalf("%s never names the application ID", name)
		}
	}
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
