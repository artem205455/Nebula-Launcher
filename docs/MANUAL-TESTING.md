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

**Where:** Minecraft 1.8.9 Forge with Nebula Client, two clients.

1. Start the game as a Nebula Account that has a skin and a cape; join a server.
2. Look at the player from a second Nebula Client.

**Expected:** the second client shows that skin and that cape; a vanilla client
without Nebula shows neither, and nothing breaks.

**If the model is wrong, the game stutters or a vanilla client breaks:** send
the client's log, the skin file and a screenshot of the model.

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
