# The licence system, assessed against the account model

This is a review, not a change. The licence is **not** an approved product
requirement, and nothing here alters it: no route was added, no check was
removed, and no launch is refused for a new reason. What follows is what the
system touches, and which parts of it the account model of this product needs
to keep, ignore, or have decided by its owner.

## 1. What exists today

| Part | Where | What it holds |
| --- | --- | --- |
| the service | `Nebula-Installer` `skins/internal/licence`, `skins/internal/httpapi/licence.go` | `licences`, `licence_devices`, five routes, a five-minute Ed25519 ticket |
| the launcher's half | `Nebula.Core` (`licence.status`, `licence.ticket`, `licence.activate`, `licence.revoke`, `licence_gate`) | the device id, the pinned key, `licence.json`, the door in `run_start` |
| the mod's half | `Nebula-Client` `com.nebula.client.licence` | the same ticket, verified in the game, and `LicenceState.blocksCosmetics()` |

The device id is `SHA-256(MachineGuid)`, the ticket names its second hash, and
both builds pin the same public key — hex in the launcher, base64 in the mod.

## 2. What is independent of the account

These are true whichever identity a player uses, and the account model neither
needs them changed nor is changed by them:

* **the ticket's format and its verification.** It names an account and a
  device, and nothing in either identity's cosmetics or profile reads it;
* **the pinned public key**, which is the same bytes in both builds;
* **the service's routes**, which take a bearer token the launcher already
  holds — the token is the one a Nebula Account's login now issues as well as
  the site's session, so the same routes answer both;
* **`licence.json`'s layout**, which is a launcher / mod agreement and not an
  account's.

## 3. Where it touches the account model

| Touch | Where | What it does |
| --- | --- | --- |
| the launch door | `Nebula.Core` `licence_gate`, before the run slot | a launch is refused unless a ticket verifies — for **either** identity |
| the account switch and the sign-out | `licence_forget()`, after the vault write | the ticket and `licence.json` go with the account that leaves |
| the client's cosmetics | `LicenceState.blocksCosmetics()` | the mod draws no Nebula cosmetics while the licence is refused |
| the licence routes | the Skins service | they answer on the same bearer token the Nebula Account's login issues |

The third row is the one that the account model cannot leave as it is: it is
the only place where the licence and cosmetics meet. It blocks **the Nebula
catalog's** cosmetics, which are the cosmetics of a Nebula Account, and it has
no business blocking a Microsoft account's official skin — a Microsoft player's
skin is Mojang's, and a licence of this product cannot take it away.

## 4. What the account model needs decided

These are the owner's decisions, not an implementation's:

1. **Is a licence required to launch at all?** The account model says nothing
   about it: it describes two ways to sign in and where the cosmetics come
   from. A licence that refuses a launch also refuses a Nebula Account whose
   password is correct, which is a second, unrelated reason a player cannot
   play.
2. **Is a licence required for the Nebula catalog's cosmetics?** This is the
   narrower question, and it is possible to answer it without answering the
   first: the mod's door is one call (`blocksCosmetics()`), and the launch door
   is another (`licence_gate`), so they can be decided separately.
3. **Does a Microsoft account have a licence?** Today the service's seat is
   per account, and a Microsoft account is an account. If a licence follows a
   Microsoft sign-in, then a player who owns Minecraft must also hold a licence
   of this product to play the game they own — which is the model's opposite.

Until those are decided, this document records the state, and the licence
stays exactly as it is: nothing in it was deleted, moved, or tightened for
the account work.

## 5. What was verified while writing this

* `Nebula.Core`'s `licence_gate` is the only door into a run, and it is called
  before the run slot is taken (`core.cpp`, `run_start`);
* `licence.json` is written by `Nebula.Skins` `licence.write` after the ticket
  verifies, and removed by `licence.remove` on a sign-out and a switch;
* the mod's `Licence` recomputes its state from the file and from the account,
  and refuses a ticket for another account or another device;
* no route of the licence reads or writes a skin, a cape or a profile, so the
  cosmetics of both identities are outside it.
