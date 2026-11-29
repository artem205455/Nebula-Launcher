# Nebula Account: integrating the site with Nebula Skins

This is the agreement between the **Nebula site / panel** and the **Nebula Skins
API** for the second identity of the product. It describes what the service
already implements, what the site must implement, and the order in which the two
are connected.

Nothing here is a page of the site, a registration form or an OAuth flow: those
are the site's own work, and the service does not implement them. What exists
today is the service's side of the agreement, and it fails closed until the site
provides a session.

The two identities are never mixed:

| Identity | Who it is | Cosmetics |
| --- | --- | --- |
| `microsoft` | a Microsoft account that owns Minecraft Java Edition | Mojang's own skin and cape, never this service's |
| `nebula` | a Nebula Account, proven by the site's own session | the catalog's Skins and Capes |
| `unknown` | a value this service does not recognise | none: it is a refusal, not an identity |

Only a confirmed `microsoft` is a Microsoft account, and only `nebula` — or the
earlier release's `guest`, which meant an account without Minecraft — is a Nebula
account. Anything else is `unknown`, and an unknown account never becomes a
Nebula account by accident: it gets no catalog cosmetics and no administrative
right.

Two accounts with the same display name are two accounts: a name is never an
identifier and never joins two rows.

## What is where

| State | What |
| --- | --- |
| **implemented** | `accountauth.Provider` and `Verified`; `Refusing{}`; `AccountTypeOf` with `microsoft`, `nebula`, `guest`→`nebula` and `unknown`; `users.account_type` widened by `0004`; `CreateNebulaAccount`; skins routes; the cape catalog and its routes; `POST /v1/cosmetics`; the owner's role from `SKINS_OWNER_NEBULA_UUID` |
| **prepared, not connected** | a panel adapter of `accountauth.Provider` (the interface, not an implementation); the launcher's `NebulaAccount` state, which answers `not_configured`; a site session verifier (`siteauth.Provider`), which answers `503 site_auth_unavailable` |
| **needs the site** | the sign-in itself, its session and cookie, the adapter that calls the panel, and the `/link` page where a player confirms a code |
| **needs the owner** | `SKINS_OWNER_NEBULA_UUID`, the panel address for a build, deploying the new server with `SKINS_URL`, and the manual checks of MANUAL-TESTING.md |

## 1. What the site hands over: a session

The site runs its own sign-in. It holds a session for the person who signed in,
and the only thing the Skins API accepts from it is **that session's token**,
sent as a cookie on the site's own requests to the panel adapter — never to the
Skins API itself, and never in a URL, a query or a response body.

The adapter is the site's server-side code, not a browser script: it reads the
session cookie, asks the panel who that session is, and calls the Skins service
with the identity it proved. The Skins service never sees the cookie.

## 2. What the site must implement

The interface the service is written against is
`Nebula-Installer/skins/internal/accountauth.Provider`:

```go
// Provider proves a panel session.
type Provider interface {
	Verify(ctx context.Context, session string) (Verified, error)
}

type Verified struct {
	AccountID string
	DisplayName string
	Type string // "microsoft" | "nebula"
	ExpiresAt time.Time
}
```

The site (or its adapter) must be able to answer, for one session:

1. **Is the session real and current?** A session that does not exist is
   `ErrNoSession`; one that is over is `ErrExpired`.
2. **Which account is it?** `AccountID` — the stable Nebula UUID the panel keeps
   for that account. It is never derived from a display name, never a Minecraft
   UUID, and never a value the caller sends.
3. **What name does the account show?** `DisplayName`, display only.
4. **Which identity is it?** `Type`: `nebula` for a Nebula Account, `microsoft`
   for a Microsoft account the site proved.
5. **When does the session end?** `ExpiresAt`; a zero value means "the panel did
   not say", and the service then uses its own lifetime.

A panel that is down or a store that does not answer is `ErrUnavailable`; a
session the panel refuses is `ErrRejected`. None of the four is an identity.

## 3. Headers and cookies

| Where | What | Why |
| --- | --- | --- |
| site → adapter | the site's own session cookie, `HttpOnly; Secure; SameSite=Lax; Path=/` | the browser never reads it and a script never sends it |
| adapter → Skins service | `Authorization: Bearer nb_at_…` for the account's own calls | the pair the service issued at the end of a link |
| Skins service → adapter | no cookie, no session id | the service is not a web app and does not keep a session |

The session cookie's value is the site's own; the Skins API never stores it, and
the adapter must not forward it to the service.

## 4. How the API verifies a session

The service does not verify the site's session itself: `accountauth.Provider`
does, and the deployment decides which provider it has. A build with no adapter
starts with `accountauth.Refusing{}`, which answers `ErrNotConfigured` for every
session: nothing is linked, and no identity is invented.

The verification is **fail-closed** in every branch:

* no provider → `ErrNotConfigured`;
* no session → `ErrNoSession`;
* session over → `ErrExpired`;
* panel or its store down → `ErrUnavailable`;
* session refused → `ErrRejected`.

Only a `Verified` value becomes an account, and only its `AccountID` is stored.
Nothing a client sends — a UUID, a name, an account id, a role — is believed.

## 5. How the identity comes back

The service records the account in `users` and answers with the Nebula UUID:

```sql
-- what the adapter's CreateNebulaAccount writes
INSERT INTO users (nebula_uuid, display_name, account_type) VALUES (?, ?, 'nebula');
```

`users.account_type` is `ENUM('microsoft','guest','nebula')` since `0004`:
`guest` is the name an earlier release used for an account without Minecraft and
is read as a `nebula` account. A name is never a key: `uq_users_nebula` is on the
UUID.

## 6. Skins

| Method | Route | Who |
| --- | --- | --- |
| POST | `/v1/me/skin?model=classic\|slim` | the account, `Authorization: Bearer nb_at_…` |
| GET | `/v1/me` | the account: its profile, its skin and its cape |
| GET | `/v1/me/skins` | the account: the last 20 skins, newest first |
| DELETE | `/v1/me/skin` | the account |

The body is the PNG itself with `Content-Type: image/png`, at most 64 KiB, 64×64
or 64×32. The service decodes and re-encodes it, so the file it stores is not
the file that was uploaded and its name is the digest of the canonical bytes. A
slim skin needs the transparent arm strip (`slim_not_transparent`).

## 7. Capes

| Method | Route | Who |
| --- | --- | --- |
| GET | `/v1/capes` | the account: the available entries |
| GET | `/v1/capes/{id}/image.png` | anyone: the file, `ETag` = its digest, `304` |
| POST | `/v1/me/cape` | the account: `{"capeId": <id>}` |
| DELETE | `/v1/me/cape` | the account |

A cape is an entry of the owner's catalog, never a picture a member uploads. An
entry the owner takes out is not shown and cannot be chosen; the choice is kept,
so switching it back on restores it. A cape is a 64×32 PNG, at most 64 KiB.

## 8. The owner's catalog

| Method | Route | Who |
| --- | --- | --- |
| GET | `/v1/admin/capes` | the owner: every entry, available or not |
| POST | `/v1/admin/capes?slug=&name=&kind=vanilla\|nebula` | the owner: one PNG published |
| PATCH | `/v1/admin/capes/{id}` | the owner: `{"name","kind","available"}` |
| DELETE | `/v1/admin/capes/{id}` | the owner |

The owner is decided on the server, from `SKINS_OWNER_NEBULA_UUID` (comma
separated Nebula UUIDs). No client sends a role, a build with no owner refuses
every administrative call with `403 forbidden`, and a malformed value stops the
service at startup. A member's call is `403`; no token at all is `401`.

## 9. What the Launcher uses

* the link flow: `POST /v1/link/start`, `GET /v1/link/{state}`,
  `POST /v1/link/confirm` (the site's session proves the Minecraft UUID);
* its own account: `GET /v1/me`, `GET /v1/me/skins`, `POST /v1/me/skin`,
  `DELETE /v1/me/skin`;
* the catalog: `GET /v1/capes`, `POST`/`DELETE /v1/me/cape`,
  `GET /v1/capes/{id}/image.png`;
* the pair: `POST /v1/tokens/refresh`, `POST /v1/logout`.

The second sign-in (a Nebula Account without Minecraft) is **not** in the
Launcher yet: it needs this adapter, and until then the window reports
`not_configured` rather than a session it does not have.

## 10. What the Forge 1.8.9 client uses

| Method | Route | Answer |
| --- | --- | --- |
| POST | `/v1/cosmetics` | `{"nebulaUuids":[…]}` → the players' cosmetics |
| GET | `/v1/users/{uuid}` | one profile, `ETag`, `max-age=60` |
| GET | `/v1/users/{uuid}/skin.png` | the file, `ETag` = its digest, `immutable` |
| GET | `/v1/capes/{id}/image.png` | the file, `ETag`, `max-age=60` |

`POST /v1/cosmetics` answers one entry per **Nebula UUID** it knows, up to 64,
and a UUID it does not know is simply absent:

```json
{"players":[{"nebulaUuid":"7c9e6679-…","accountType":"nebula","name":"Kirill",
 "skin":{"url":"https://…/v1/users/7c9e6679-…/skin.png","sha256":"7905…",
         "model":"classic","width":64,"height":32,"updatedAt":"2026-11-25T15:47:55Z"},
 "cape":{"id":1,"slug":"nebula-blue","name":"Nebula Blue","kind":"nebula",
         "url":"https://…/v1/capes/1/image.png","sha256":"7905…",
         "width":64,"height":32,"available":true,"updatedAt":"2026-11-25T15:47:55Z"},
 "version":"\"18d2c0f4e5a3b200\""}]}
```

`version` is the account row's own timestamp: a client that holds it needs no
new image, and one that holds another fetches the file. A **Microsoft account**
answers with `skin: null` and `cape: null` — its cosmetics are Mojang's, and the
game never mixes the two.

The game must call this on its own thread, never on the render thread, and cache
what it gets by `version`; this document does not describe the mod's code.

## 11. Examples

```http
POST /v1/cosmetics
Content-Type: application/json

{"nebulaUuids":["7c9e6679-7425-40de-944b-e07fc1f90ae7"]}
200 {"players":[{…}]}
400 {"error":"invalid_request","message":"every nebulaUuids entry must be a UUID"}
400 {"error":"too_many","message":"at most 64 UUIDs per request"}
429 {"error":"rate_limited","message":"…","retryAfter":60}
```

```http
POST /v1/me/cape
Authorization: Bearer nb_at_…
Content-Type: application/json

{"capeId":1}
200 {"cape":{"id":1,"slug":"nebula-blue",…}}
400 {"error":"cape_not_available","message":"the owner has taken this cape out of the catalog"}
404 {"error":"cape_not_found","message":"this cape is not in the catalog"}
```

```http
GET /v1/capes/1/image.png
200 Content-Type: image/png
    ETag: "7905db1a…"
304 (If-None-Match: "7905db1a…")
404 {"error":"cape_not_found","message":"this cape is not in the catalog"}
```

## 12. Errors

Every error is a JSON body with a stable `error` code and a sentence, and the
same code is in the `X-Nebula-Error` header of the HTTP answers of the
distribution server. A caller matches on the code and never on the prose.

| Code | Status | Meaning |
| --- | --- | --- |
| `invalid_request` | 400 | a field the contract does not accept |
| `invalid_skin` / `invalid_cape` | 400 | the PNG is not a 64×64/64×32 skin or a 64×32 cape |
| `slim_not_transparent` | 400 | a slim skin whose arm strip is not transparent |
| `cape_not_available` | 400 | an entry the owner took out of the catalog |
| `too_large` | 413 | the file is larger than 64 KiB |
| `unsupported_media_type` | 415 | the body is not declared `image/png` |
| `unauthorized` | 401 | the token is missing, expired or revoked |
| `forbidden` | 403 | the caller is not the catalog's owner |
| `cape_not_found` / `skin_not_found` / `not_linked` | 404 | there is nothing to answer with |
| `cape_exists` | 409 | the catalog already holds that slug |
| `rate_limited` | 429 | the window of §5 is spent |
| `internal` | 500 | the service could not answer |

## 13. Security

* The identity is the one the panel proved, and only `AccountID` is stored.
* A UUID, a name, an account id or a role a client sends is never believed.
* The administrative role is decided on the server from an environment value.
* The session cookie is `HttpOnly`, `Secure`, `SameSite=Lax`; it never reaches
  the Skins API, a log, or a URL.
* Access and refresh tokens travel in `Authorization` only; they are stored as
  digests, and the answers never echo one.
* A PNG is validated by its bytes, not by its declared type or size.
* A panel that is down, a session that expired and a session that is missing are
  three different answers, and none of them is a success.
* No token, code, state or session reaches the request log.

## 14. Connecting the site, in order

1. The site implements its own sign-in and keeps a session, with the cookie of
   §3. Nothing in this repository changes for that.
2. The site implements the adapter of `accountauth.Provider` (§2): `Verify`
   answers a `Verified` value or one of its four refusals.
3. The adapter is wired into the service's `Config` (`skins/cmd/nebula-skins`),
   replacing `accountauth.Refusing{}`. This is a code change in that binary and
   needs its own review.
4. The Nebula UUID of the catalog's owner is set in `SKINS_OWNER_NEBULA_UUID`, so
   the catalog can be managed at all.
5. `POST /v1/link/confirm` stops answering `503 site_auth_unavailable` only when
   a **site** session verifier (`siteauth.Provider`) also exists: linking a
   Minecraft account to a Nebula account is the site's confirmation, and the two
   providers are separate on purpose.
6. Only then does the Launcher's second sign-in have something to talk to; until
   then it reports `not_configured`.

Until steps 1–5 are done, the service is correct and useful for what it does
already: it refuses every session, it keeps every existing account readable, and
it never invents an identity.
