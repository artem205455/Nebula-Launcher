> **Where the Go commands below live.** This document was written while the
> launcher was Go and Wails; that implementation is now kept, unchanged, in
> [Nebula-Launcher-Legacy](https://github.com/artem205455/Nebula-Launcher-Legacy),
> so `go test`, `go vet` and every `internal/...` path here refer to that
> repository or to the Nebula Skins service beside it. The checks themselves —
> what a person starts, what they watch and what the launcher must show — are the
> same for the C++ launcher and are the list the Qt window is tested against.


# Nebula: what the owner checks by hand

Every check below needs something this repository cannot do: a real Microsoft
account, a real Minecraft client, a real panel session or a deployed service.
They are written so a failure says which part failed, and so a report comes back
with the answer a developer can act on.

The service's own automated checks run in CI: `go test -race ./skins/...` against
a real MySQL 8, `go vet`, `gofmt`, the Linux binary's own migration and
`/healthz`, and the Windows build. Nothing here replaces them.

## 1. The Microsoft sign-in

**Where:** the Launcher on Windows, with a Microsoft account that owns Minecraft
Java Edition.

1. Start `Nebula.exe`, press **Sign in with Microsoft**, and finish the sign-in in
   the browser.
2. Look at the profile at the bottom of the sidebar and on Home.

**Expected:** the real Minecraft name, the real UUID and the face; the chain
reports Minecraft Java Edition as owned, and the game can be started.

**If it fails:** the banner names the step (`account-app`, `account-license`,
`account-xbox`, `account-config`, `account-again`). Send the banner's text and
`%APPDATA%\Nebula\Client\logs\launcher.log` — the log never carries a token.

## 2. The Nebula Account sign-in

**Where:** the Launcher, with a Nebula Account.

1. Open the window and look for the second sign-in.

**Expected today:** `not_configured`, with the sentence that this build has no
Nebula Account provider. That is the honest state: the panel's adapter does not
exist yet (section 14 of NEBULA-ACCOUNT-INTEGRATION.md).

**If it shows a signed-in account, a token or a name:** that is a bug. Send a
screenshot and the launcher log.

## 3. A skin: upload, model and history

**Where:** the Skins API, through the Launcher's Skins page, with an account
linked by the site (or by the panel's adapter once it exists).

1. Choose a PNG of 64×64 or 64×32 and press **Set the skin**, with **Classic**
   and then with **Slim**.
2. Look at the preview, then at the history below it.
3. Delete the skin, and upload it again.

**Expected:** the preview is the model with the texture on it (Classic and Slim
differ in the arms), the history holds the last twenty skins newest first, and a
deleted skin disappears from the profile while it stays in the history. A 64×64
file with a non-transparent arm strip is refused as a Slim skin.

**If it fails:** send the file that was refused, the model, and the answer's
`error` code (`invalid_skin`, `slim_not_transparent`, `too_large`,
`unsupported_media_type`).

## 4. A cape: the catalog, the choice and the clear

**Where:** the Skins API, with the owner's `SKINS_OWNER_NEBULA_UUID` set.

1. As the owner, publish a 64×32 cape, then take it out of the catalog
   (`available: false`).
2. As a member, open the catalog, choose the cape, clear it, then choose it
   again while it is available.

**Expected:** a member sees only available entries, a chosen cape appears in the
profile, an entry that was taken out disappears from the catalog and from the
profile, and a member's own attempt to publish is `403 forbidden`.

**If it fails:** send the route, the status, the `error` code and whether the
caller was the owner.

## 5. The two identities stay apart

**Where:** the service's own database, and the game.

1. Link two accounts whose display names are the same.
2. Give one of them a Nebula skin and a cape.

**Expected:** two rows with two Nebula UUIDs, one skin and one cape on one of
them; the other account shows neither. A name never joins them.

**If they join:** that is a bug. Send both UUIDs and the rows' `account_type`.

## 6. Cosmetics in the game

**Where:** Minecraft 1.8.9 Forge with Nebula Client, and a second account that
is not one of ours.

The mod's own contract is in `Nebula-Client/src/main/java/com/nebula/client/
cosmetics`, and CI proves it compiles; nothing in CI can prove what the game
draws, because that needs a client. The checks below are that half.

| # | What to do | What must happen |
| --- | --- | --- |
| 6.1 | Link an account in the Launcher, then look at `<gamedir>/.nebula/nebula.json` | the file holds `nebulaUuid` and `apiBase`, and no token; it appears after the link and a **Disconnect** removes it |
| 6.1a | Sign in with a **Microsoft** account only, start the game, then look at `<gamedir>/.nebula/nebula.json` | the file holds `accountType` `microsoft` and `minecraftUuid` — the Minecraft profile UUID, never the name — and no `nebulaUuid`, because no Nebula Account was made for that player; the game draws that profile's own skin |
| 6.1b | Start the game as a Microsoft account, join a server and watch that player from a second client | that player's own view is the skin the game drew itself; no Nebula Account and no catalogue skin is invented for that profile |
| 6.2 | Start the game as that account, join a server with a second Nebula Client watching | the second client draws that skin in the world **and** in the tab list; the first person's own view is unchanged |
| 6.3 | Upload a **Slim** skin, then a **Classic** one | the arms change with the model; the body does not shift |
| 6.4 | Upload a legacy 64×32 skin | it is drawn like a 64×64 one: the arms and the legs are at the bottom, not blank |
| 6.5 | Choose a catalog cape | the cape is drawn; clear it and the player's own cape (if Mojang issued one) comes back, not a blank one |
| 6.6 | Join with a second account that has no Nebula profile, next to a Nebula user | that account keeps Mojang's own skin and cape, always; the Nebula user beside it keeps its own |
| 6.7 | Stop the Skins service, then start the game and join a server | the join is not delayed, nothing stutters, the game's own skins are drawn, and the log has one line about the service — not one per tick |
| 6.8 | Change the skin on the site, then wait in the game | the new skin is drawn within about ten minutes without rejoining; rejoining is faster, and a restart draws the cached one first |
| 6.9 | Leave the server, then look at the world in single player | no player keeps a Nebula skin that the service no longer has |

**If it fails:** say which row, send `%APPDATA%\Nebula\Client\logs` and the
game's `logs/latest.log`, and say whether the log names
`cosmetics: … is the skin, … is the cape, … is the model`. That line is the
mod saying which of the game's own fields it found; a session without it drew
the game's skins and nothing else.

The mod's own table — a single player world, a server, the local player, two
models, a legacy 64×32 skin, a cape and its clearing, a changed skin, an
unreachable service, and a rejoin — is `Nebula-Client`'s
`docs/MANUAL-TESTING.md`. It is the one that needs a real client.

## 7. After a change, sign in again

1. Change the skin or the cape on the site or in the panel.
2. Rejoin the server with the same account.

**Expected:** the new cosmetics appear after the rejoin; nothing needs a restart
of the game beyond that.

**If the old cosmetics stay:** send the account's UUID and `version` from
`POST /v1/cosmetics` before and after the change.

## 8. The API is unreachable or the session is over

1. Stop the Skins service (or block its port), then use the Launcher's Skins page.
2. Let an access token expire, then press **Refresh**.

**Expected:** an unreachable service is a sentence, not a silent success; an
expired session is `connect again`; a rejected token is `401`. Nothing shows a
skin or a cape from a failed call, and no token appears in a log or a message.

**If it reports success while the service is down:** that is a bug. Send the
route, the time and the launcher log.
