package account

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"regexp"
	"strings"
	"time"
)

// uuidRe matches a UUID with or without dashes.
var uuidRe = regexp.MustCompile(`^[0-9a-f]{32}$`)

type xblRequest struct {
	Properties struct {
		AuthMethod string `json:"AuthMethod"`
		SiteName   string `json:"SiteName"`
		RpsTicket  string `json:"RpsTicket"`
	} `json:"Properties"`
	RelyingParty string `json:"RelyingParty"`
	TokenType    string `json:"TokenType"`
}

type xblResponse struct {
	Token         string `json:"Token"`
	DisplayClaims struct {
		XUI []struct {
			UHS string `json:"uhs"`
		} `json:"xui"`
	} `json:"DisplayClaims"`
	XErr int `json:"XErr"`
}

type xstsRequest struct {
	Properties struct {
		SandboxID  string   `json:"SandboxId"`
		UserTokens []string `json:"UserTokens"`
	} `json:"Properties"`
	RelyingParty string `json:"RelyingParty"`
	TokenType    string `json:"TokenType"`
}

type minecraftLoginResponse struct {
	Username    string `json:"username"`
	AccessToken string `json:"access_token"`
	ExpiresIn   int    `json:"expires_in"`
}

type entitlementResponse struct {
	Items []struct {
		Name string `json:"name"`
	} `json:"items"`
}

type profileResponse struct {
	ID    string `json:"id"`
	Name  string `json:"name"`
	Skins []struct {
		State string `json:"state"`
		URL   string `json:"url"`
	} `json:"skins"`
}

// chain walks the whole Minecraft chain from a Microsoft token and returns the
// session the launch needs.
//
// Every step checks the status it received, because the three refusals are
// different: an account with no Xbox profile, an account that owns no Minecraft,
// and an application Microsoft has not approved for Minecraft Services. The last
// one is the application's problem, not the player's password.
func (c Config) chain(ctx context.Context, tokens Tokens) (*Session, error) {
	xblToken, userHash, err := c.xboxLive(ctx, tokens.AccessToken)
	if err != nil {
		return nil, err
	}
	xstsToken, err := c.xsts(ctx, xblToken)
	if err != nil {
		return nil, err
	}
	minecraftToken, expires, err := c.minecraftLogin(ctx, userHash, xstsToken)
	if err != nil {
		return nil, err
	}
	entitled, err := c.entitlement(ctx, minecraftToken)
	if err != nil {
		return nil, err
	}
	if !entitled {
		return nil, ErrNoEntitlement
	}
	profile, err := c.minecraftProfile(ctx, minecraftToken)
	if err != nil {
		return nil, err
	}

	now := time.Now().UTC()
	return &Session{
		Profile:          profile,
		Entitled:         true,
		XUID:             userHash,
		Microsoft:        tokens,
		MinecraftToken:   minecraftToken,
		MinecraftExpires: expires,
		CheckedAt:        now,
	}, nil
}

// xboxLive authenticates the Microsoft token with Xbox Live and returns the
// token and the user hash the rest of the chain needs.
func (c Config) xboxLive(ctx context.Context, microsoftToken string) (string, string, error) {
	var body xblRequest
	body.Properties.AuthMethod = "RPS"
	body.Properties.SiteName = "user.auth.xboxlive.com"
	body.Properties.RpsTicket = "d=" + microsoftToken
	body.RelyingParty = "http://auth.xboxlive.com"
	body.TokenType = "JWT"

	status, payload, err := c.postJSON(ctx, c.XBLURL, body, "")
	if err != nil {
		return "", "", err
	}
	if status != http.StatusOK {
		return "", "", fmt.Errorf("%w: Xbox Live answered HTTP %d", ErrUnauthorized, status)
	}
	var answer xblResponse
	if err := json.Unmarshal(payload, &answer); err != nil {
		return "", "", fmt.Errorf("%w: the Xbox Live answer is not JSON", ErrBadResponse)
	}
	if strings.TrimSpace(answer.Token) == "" || len(answer.DisplayClaims.XUI) == 0 {
		return "", "", fmt.Errorf("%w: the Xbox Live answer carries no token", ErrBadResponse)
	}
	userHash := strings.TrimSpace(answer.DisplayClaims.XUI[0].UHS)
	if userHash == "" {
		return "", "", fmt.Errorf("%w: the Xbox Live answer carries no user hash", ErrBadResponse)
	}
	return answer.Token, userHash, nil
}

// xsts authorizes the Xbox Live token for Minecraft Services.
func (c Config) xsts(ctx context.Context, xblToken string) (string, error) {
	var body xstsRequest
	body.Properties.SandboxID = "RETAIL"
	body.Properties.UserTokens = []string{xblToken}
	body.RelyingParty = "rp://api.minecraftservices.com/"
	body.TokenType = "JWT"

	status, payload, err := c.postJSON(ctx, c.XSTSURL, body, "")
	if err != nil {
		return "", err
	}
	if status == http.StatusUnauthorized {
		var refusal xblResponse
		_ = json.Unmarshal(payload, &refusal)
		switch refusal.XErr {
		case 2148916233:
			return "", ErrNoXboxAccount
		case 2148916238:
			return "", fmt.Errorf("%w: this is a child account and an adult has to approve it", ErrNoXboxAccount)
		}
		return "", fmt.Errorf("%w: XSTS answered HTTP 401", ErrUnauthorized)
	}
	if status != http.StatusOK {
		return "", fmt.Errorf("%w: XSTS answered HTTP %d", ErrUnauthorized, status)
	}
	var answer xblResponse
	if err := json.Unmarshal(payload, &answer); err != nil {
		return "", fmt.Errorf("%w: the XSTS answer is not JSON", ErrBadResponse)
	}
	if strings.TrimSpace(answer.Token) == "" {
		return "", fmt.Errorf("%w: the XSTS answer carries no token", ErrBadResponse)
	}
	return answer.Token, nil
}

// minecraftLogin exchanges the XSTS token for a Minecraft Services token.
func (c Config) minecraftLogin(ctx context.Context, userHash, xstsToken string) (string, time.Time, error) {
	body := map[string]string{"identityToken": "XBL3.0 x=" + userHash + ";" + xstsToken}
	status, payload, err := c.postJSON(ctx, c.MinecraftURL, body, "")
	if err != nil {
		return "", time.Time{}, err
	}
	if status == http.StatusForbidden {
		lowered := strings.ToLower(string(payload))
		if strings.Contains(lowered, "invalid app registration") || strings.Contains(lowered, "app registration") {
			// The client ID is not approved for Minecraft Services. It is
			// not the player's password and not the launcher's URL.
			return "", time.Time{}, ErrAppNotApproved
		}
		return "", time.Time{}, fmt.Errorf("%w: Minecraft Services answered HTTP 403", ErrUnauthorized)
	}
	if status == http.StatusUnauthorized {
		return "", time.Time{}, fmt.Errorf("%w: Minecraft Services answered HTTP 401", ErrUnauthorized)
	}
	if status != http.StatusOK {
		return "", time.Time{}, fmt.Errorf("%w: Minecraft Services answered HTTP %d", ErrBadResponse, status)
	}
	var answer minecraftLoginResponse
	if err := json.Unmarshal(payload, &answer); err != nil {
		return "", time.Time{}, fmt.Errorf("%w: the Minecraft answer is not JSON", ErrBadResponse)
	}
	if strings.TrimSpace(answer.AccessToken) == "" {
		return "", time.Time{}, fmt.Errorf("%w: the Minecraft answer carries no token", ErrBadResponse)
	}
	expires := time.Now().Add(time.Duration(answer.ExpiresIn) * time.Second)
	return answer.AccessToken, expires, nil
}

// entitlement asks Minecraft Services whether this account owns the game. A
// successful Microsoft sign-in proves nothing here: the answer does.
func (c Config) entitlement(ctx context.Context, minecraftToken string) (bool, error) {
	status, payload, err := c.getJSON(ctx, c.EntitlementURL, minecraftToken)
	if err != nil {
		return false, err
	}
	if status == http.StatusUnauthorized {
		return false, fmt.Errorf("%w: the entitlements answered HTTP 401", ErrUnauthorized)
	}
	if status != http.StatusOK {
		return false, fmt.Errorf("%w: the entitlements answered HTTP %d", ErrBadResponse, status)
	}
	var answer entitlementResponse
	if err := json.Unmarshal(payload, &answer); err != nil {
		return false, fmt.Errorf("%w: the entitlements answer is not JSON", ErrBadResponse)
	}
	for _, item := range answer.Items {
		switch strings.ToLower(strings.TrimSpace(item.Name)) {
		case "product_minecraft", "game_minecraft", "product_minecraft_bedrock":
			return true, nil
		}
	}
	return false, nil
}

// minecraftProfile reads who the account is: the name, the UUID and the skin.
func (c Config) minecraftProfile(ctx context.Context, minecraftToken string) (Profile, error) {
	status, payload, err := c.getJSON(ctx, c.ProfileURL, minecraftToken)
	if err != nil {
		return Profile{}, err
	}
	if status == http.StatusNotFound {
		return Profile{}, ErrNoProfile
	}
	if status == http.StatusUnauthorized {
		return Profile{}, fmt.Errorf("%w: the profile answered HTTP 401", ErrUnauthorized)
	}
	if status != http.StatusOK {
		return Profile{}, fmt.Errorf("%w: the profile answered HTTP %d", ErrBadResponse, status)
	}
	var answer profileResponse
	if err := json.Unmarshal(payload, &answer); err != nil {
		return Profile{}, fmt.Errorf("%w: the profile answer is not JSON", ErrBadResponse)
	}
	uuid, err := normalizeUUID(answer.ID)
	if err != nil {
		return Profile{}, err
	}
	name := strings.TrimSpace(answer.Name)
	if name == "" {
		return Profile{}, fmt.Errorf("%w: the profile carries no name", ErrBadResponse)
	}
	profile := Profile{ID: uuid, Name: name}
	for _, skin := range answer.Skins {
		if strings.EqualFold(strings.TrimSpace(skin.State), "ACTIVE") && strings.HasPrefix(skin.URL, "http") {
			profile.Skin = skin.URL
			break
		}
	}
	return profile, nil
}

// normalizeUUID checks a UUID and formats it with dashes; a profile whose UUID
// is not a UUID is a broken answer, never a random one.
func normalizeUUID(raw string) (string, error) {
	clean := strings.ToLower(strings.ReplaceAll(strings.TrimSpace(raw), "-", ""))
	if !uuidRe.MatchString(clean) {
		return "", fmt.Errorf("%w: the profile UUID %q is not a UUID", ErrBadResponse, raw)
	}
	return clean[0:8] + "-" + clean[8:12] + "-" + clean[12:16] + "-" + clean[16:20] + "-" + clean[20:32], nil
}

func (c Config) postJSON(ctx context.Context, endpoint string, body any, token string) (int, []byte, error) {
	data, err := json.Marshal(body)
	if err != nil {
		return 0, nil, err
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, bytes.NewReader(data))
	if err != nil {
		return 0, nil, err
	}
	req.Header.Set("Content-Type", "application/json")
	req.Header.Set("Accept", "application/json")
	if token != "" {
		req.Header.Set("Authorization", "Bearer "+token)
	}
	return c.do(req)
}

func (c Config) getJSON(ctx context.Context, endpoint, token string) (int, []byte, error) {
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, endpoint, nil)
	if err != nil {
		return 0, nil, err
	}
	req.Header.Set("Accept", "application/json")
	if token != "" {
		req.Header.Set("Authorization", "Bearer "+token)
	}
	return c.do(req)
}

func (c Config) do(req *http.Request) (int, []byte, error) {
	resp, err := c.Client.Do(req)
	if err != nil {
		return 0, nil, err
	}
	defer resp.Body.Close()
	payload, err := io.ReadAll(io.LimitReader(resp.Body, 1<<20))
	if err != nil {
		return resp.StatusCode, nil, err
	}
	return resp.StatusCode, payload, nil
}
