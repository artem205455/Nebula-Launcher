# The Microsoft account

The launcher launches Minecraft as a **real Minecraft Java profile**, and it
proves that profile owns the game before it does. There is no offline profile
any more: a name typed into the launcher is not an account, and Minecraft's own
servers refuse one.

## The chain, and what each step proves

| Step | Endpoint | What it proves |
| --- | --- | --- |
| 1. Microsoft OAuth | `login.microsoftonline.com/consumers/oauth2/v2.0/authorize` and `/token` | who the player is, with the player's consent in the system browser |
| 2. Xbox Live | `user.auth.xboxlive.com/user/authenticate` | the Microsoft token belongs to an Xbox identity |
| 3. XSTS | `xsts.auth.xboxlive.com/xsts/authorize` | that identity may use Minecraft Services, in the `RETAIL` sandbox |
| 4. Minecraft Services | `api.minecraftservices.com/authentication/login_with_xbox` | the Minecraft token the game is launched with |
| 5. Entitlements | `api.minecraftservices.com/entitlements/mcstore` | **that the account owns Minecraft Java Edition** |
| 6. Profile | `api.minecraftservices.com/minecraft/profile` | the name, the UUID and the skin |

A successful Microsoft sign-in proves only step 1. An account that owns no game
stops at step 5 with "this account does not own Minecraft Java Edition", and
nothing is launched, no UUID is invented and no profile is written.

## OAuth 2.0, and what is deliberately absent

- authorization code flow, **PKCE with S256** (`code_challenge`, `code_verifier`,
  both random per attempt);
- a random `state`, compared in constant time against the answer;
- `redirect_uri` on the loopback: the listener binds **127.0.0.1** and the URI
  says `http://localhost:<port>`, because Microsoft's loopback exception is
  registered on that name and ignores the port for a native application;
- the listener is closed as soon as one answer arrives, so a code cannot be used
  twice through it;
- **no client secret**, because a desktop application cannot keep one: a secret in
  an executable is a secret for everyone;
- the password is typed on Microsoft's page, in the system browser. The launcher
  has no password form;
- an expired or reused code is `invalid_grant` and is reported as "sign in
  again", never retried silently.

## Registering the application (the project owner's job)

The client ID is a **public identifier**, not a secret. It reaches the build
through `-ldflags`:

```bash
wails build -platform windows/amd64 -ldflags "\
  -X github.com/nebula-client/launcher/internal/config.MicrosoftClientID=<client-id>"
```

Without it the window says "this build has no Microsoft Client ID" and offers
no sign-in: it does not fall back to a name.

1. Microsoft Entra admin center → **App registrations** → New registration.
2. Supported account types: **Accounts in any organizational directory and
   personal Microsoft accounts** — and the launcher asks the **consumers**
   tenant, so a personal account is what is used.
3. **Authentication** → Add a platform → **Mobile and desktop applications** →
   redirect URI `http://localhost` (the port is ignored by the loopback
   exception).
4. **Certificates & secrets**: nothing. The launcher uses no secret.
5. **API permissions**: `XboxLive.signin`, `offline_access` (delegated), granted
   for the account type above.

## Minecraft Services approval — the part that is not automatic

A client ID that works for Microsoft and Xbox Live can still be refused by
Minecraft Services with:

```
403 {"errorMessage":"Invalid app registration. Access to this resource is not
     permitted for the requested app registration."}
```

That is a **separate approval of the application**, and it is not something a
repository can grant. The launcher reports it with its own sentence
(`account-app`, "Microsoft has not approved this application for Minecraft
Services. This is not a wrong password.") instead of blaming the player.

Until that approval exists, the chain stops at step 4. That is the state this
build can reach without the project owner: OAuth, Xbox Live and XSTS are
implemented and tested against stand-in servers, and the last three steps are
tested with the answers Microsoft documents. **Nothing here claims a passing
real sign-in**, because a real one needs the approved client ID.

## The session, and where it lives

- the refresh token, the Minecraft token and the profile are stored as one
  document, encrypted **as a whole** with **Windows DPAPI**
  (`internal/account/protect_windows.go`), in
  `%LOCALAPPDATA%\Nebula\accounts.dat`;
- the file is ciphertext: a token is never a readable field of a JSON file, and
  it is never written to the log or to `localStorage`;
- the window receives the name, the UUID, the face, the licence and the expiry —
  **never a token**;
- on Windows' own start, an expired Minecraft token is renewed from the refresh
  token without the browser; a revoked refresh token reports "the session
  expired, sign in again";
- starting the game renews the token first, so the game always gets a live one;
- **Sign out** deletes the vault entry, and the last account deletes the file.
  Switching accounts keeps every account's own record: one account never
  overwrites another's tokens;
- off Windows the vault refuses to store anything rather than writing a token in
  the clear.

## The launch arguments

`mc.BuildLaunch` receives the real values:

| Argument | Value |
| --- | --- |
| `--username` | the Minecraft profile's name |
| `--uuid` | the profile's UUID (checked to be a UUID, never invented) |
| `--accessToken` | the Minecraft Services token |
| `--userType` | `msa` |

`--userType legacy` and the offline UUID are gone from the launch path.

## What is tested, and what is not

`internal/account`'s tests run the whole chain against one `httptest` server:
the authorize URL's PKCE and state, the loopback answer, the token exchange, the
four chain steps in order, the missing entitlement, the missing profile, XSTS's
`2148916233` (no Xbox profile), 403 `Invalid app registration`, the expired or
reused code, cancellation, the vault's round trip, the token never readable on
disk, logout and switching accounts. No real password, code or token is used.

What no test here can prove is a real sign-in: that needs the approved client
ID, a real Microsoft account that owns the game, and a Windows machine with a
browser. `docs/BUILD.md` lists that check step by step.
