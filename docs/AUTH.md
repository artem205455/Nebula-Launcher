> **Where the Go file names below live.** This document was written for the Go
> and Wails implementation, which is now kept, unchanged, in
> [Nebula-Launcher-Legacy](https://github.com/artem205455/Nebula-Launcher-Legacy).
> Every `internal/...` path here refers to that repository, and so do the `go`
> and `wails` commands: they build that implementation, not this one. The C++
> project in this repository implements the same chain in `Nebula.Auth.dll`, which
> is not written yet; the chain, the refusals and the rule that no token is ever
> stored in clear text are the same in both.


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

## The registered application

The launcher uses one application, registered by the project owner:

| Field | Value |
| --- | --- |
| Name | `Nebula-Client` |
| Application (client) ID | `ff21113e-815a-4837-bd33-5b32978c4e19` |
| Directory (tenant) ID | `5907b0b9-1bec-40b3-bfdd-403f8a8e1764` |
| Object ID | `9a994806-50ab-450d-93a4-19ed401ebfaf` |
| Supported account types | any organizational directory **and** personal Microsoft accounts |
| Access token version | 2 |
| Public client flows | enabled |
| Redirect URI | `http://localhost` (platform: Desktop / public client) |
| Client secret | **none**, and none must be created |

The client ID is a **public identifier**, not a secret: it is in
`internal/config/config.go` and it is passed explicitly by both workflows, so a
local build, a CI build and a release build carry the same application, and none
of them can ship without it.

```bash
wails build -platform windows/amd64 -ldflags "\
  -X github.com/nebula-client/launcher/internal/config.MicrosoftClientID=ff21113e-815a-4837-bd33-5b32978c4e19"
```

`internal/config/oauth_test.go` holds the three builds to that: the value is the
registered one and an application ID, both workflows pass exactly it with `-X`,
they set `MICROSOFT_CLIENT_ID` to it, neither passes a Microsoft secret, and
the `test`/`build` jobs assert the ID is inside the produced `Nebula.exe`.

### Why the code matches that registration

- **authority**: `https://login.microsoftonline.com/consumers/oauth2/v2.0/…`.
  A Minecraft Java account is a personal Microsoft account, so the launcher asks
  the consumers tenant. A work or school account is refused there by design;
  the registration allows organizational accounts too, so the authority can be
  widened to the tenant (or `common`) if that is ever wanted.
- **redirect URI**: `http://localhost:<free port>`, no path
  (`account.RedirectURI`). The registration carries `http://localhost`, whose
  loopback exception ignores the port for a native application; a fixed port
  would need one registration per port. The listener binds `127.0.0.1` only.
- **PKCE S256** and a random `state` per attempt; the code is exchanged with
  its verifier, so an intercepted code is useless.
- **public client flows**: enabled, so `http://localhost` is accepted without a
  secret; the launcher sends no client secret anywhere.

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

Connecting the client ID does **not** prove that approval: it can only be found
out by a real sign-in, which has not been run from here. Until it is confirmed,
the chain may stop at step 4, and this document cannot say otherwise.

## The session, and where it lives

- the refresh token, the Minecraft token and the profile are stored as one
  document, encrypted **as a whole** with **Windows DPAPI**
  (`internal/account/protect_windows.go`), in
  `%LOCALAPPDATA%\Nebula\accounts.dat`;
- the file is ciphertext: a token is never a readable field of a JSON file, and
  it is never written to the log or to `localStorage`;
- the window receives the name, the UUID, the face and the expiry of the
  session — **never a token**;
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
