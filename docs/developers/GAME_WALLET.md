# The game's own wallet and BuckMe

**SixM 0.2.43.** A character's money is the server's (`msix.economy.*`, the `wallet.changed` UI event). GTA VI has its own
money too: the pocket cash its HUD shows, and the BuckMe bank app. A server can read both from each player's game, and
can make the game's pocket cash show the character's server cash, so the native HUD money (and a HUD you build on it)
shows the server's balance.

```toml
[economy]
game_wallet = "sync"       # "off" (default), "read", "mirror" or "sync" (0.2.43; the Online mode and preset)
game_wallet_cap = 20000    # mirror: the most the pocket shows, 1-1000000000 dollars (Online: 1000000000; above 20000: "The pocket limit")
game_bank = "off"          # "read": report BuckMe (and the pocket) even with game_wallet = "off"; "mirror" is refused, see below
```

| `game_wallet` | The game |
|---|---|
| `off` | Nothing (as before 0.2.43). |
| `read` | Reports its pocket cash and BuckMe balance about once a second while they change, and every 30 s. |
| `mirror` | Reports them, and sets its pocket cash to the character's server cash. |
| `sync` | The mirror, and the game's own spends are charged to the character's cash (see "Sync" below). |

## Reading it from Lua

`msix.players.game_wallet(session)` (permission `sixm.players.wallet`) returns the last report:
`{cash, bank, observed_ms, mode, cap, mirror}`, or `nil` without a report or with `game_wallet = "off"`.

- `cash`: the game's pocket wallet in dollars, as the game's own getter counts it. Absent when it could not be read.
- `bank`: the story character's BuckMe balance in dollars. Absent when it could not be read.
- `observed_ms`: when the server received it (Unix ms). `mirror`: the mirror's state: `on`, `capped` (the server's
  cash is above the cap), `no-wallet` (the player's body has no wallet of its own, see below), `unsupported` (the game
  build's code is not the expected one, or the game undid three writes), `restored`, `read`, `off`.

The player's game sends it, so it is advisory: never pay out from it. Use the server's economy for money; use this to
show, compare or log.

## The mirror

While the player is alive in the world, the game module sets the pocket wallet to the character's server cash
(`wallet.changed`) through the game's own inventory code: the same checked write the NPC-loot float uses
(`adapters/larp/native_cash.hpp`), every function's first bytes checked, the result read back with the game's getter,
and the HUD's own "wallet updated" message posted. Writes wait until the wallet has not changed for 1.5 s.

- **The cap.** GTA VI's pocket holds at most $20,000 of its own. With `game_wallet_cap` above 20000 the game module
  raises that limit (see "The pocket limit") and the pocket shows the cash up to the cap; where the raise does not hold
  (another game build, an older game module) the pocket stays at $20,000. Above the cap the wallet shows the cap and the
  state reads `capped`; the rest stays on the server (show it on your HUD from `msix.economy` or `wallet.changed`). A
  lower cap leaves room for NPC loot: a full pocket cannot rise, so a pickup cannot be seen.
- **Never $0.** The game deletes an emptied cash item, and then nothing can raise the wallet again: an empty server
  balance shows $1.
- **Bodies without a wallet.** A SixM Online creator body (and any appearance body that is not Jason or Lucia) has no
  wallet of its own: it reads $0 and is never written (`no-wallet`) with `mirror`. With `sync` it is paid the
  character's cash first (see "Sync").
- **Leaving.** When the mirror ends (the player leaves, or the server switches it off), the wallet is put back to what
  the game's own changes left: the story save keeps no server money.
- **In-game purchases.** A purchase in a game shop takes money from the game's wallet only; the server is not
  charged, and the mirror tops the wallet back up. Sell things through your framework's own shops.
- **NPC loot and the float.** The NPC-loot float (`[combat.loot]`) is off while mirroring; loot is still credited.

## The pocket limit (0.2.43)

GTA VI caps pocket cash at $20,000: a credit, a pickup or a till above it does not fit ("You can't carry any more
cash. It will be safer in your BuckMe account via an ATM"), and with a wallet written above it the game's shops refuse
purchases. The limit is not in a data file or a constant: the game's item manager keeps, for each item, a list of
most-quantities per variant, and the cash item's (`currency_cash`, `0x7C407083`) hold 20000. The game's "how much more
fits" reads it for every credit, transaction and inventory query (build 1.0.2.1: the manager pointer at `0x0ABB75A0`,
records via `0x00B1ED80`, the read at `0x02EB6BB0`; a per-inventory override table is asked first).

With `mirror` or `sync` and `game_wallet_cap` above 20000, the game module (`adapters/larp/pocket_limit.hpp`,
`native_cash.hpp` `limit::`) raises every $20,000 entry of the cash item to $1,000,000,000 in the game's memory, checks it
every 2 s (and raises it again if the game rebuilt the record) and puts it back once the mirror has ended and the
pocket holds the story's own money again. Only data is written: no game function is called and no game file, archive
or save changes. It refuses (and the pocket stays $20,000) on another build, when the code around the record is not
the expected one, or when the cash item has no $20,000 entry; the client log says which (`SixM wallet: the game's own
pocket limit ...`). Story mode and servers without a larger cap keep the game's own limit.

0.2.43 r4: only another build or a fault switches the raise off for the run. A cash record that is missing or fails its
checks is data the game may build later: it is checked again every 10 s, then every 30 s, for as long as the mirror
wants the raise, and nothing is written before every check passes. Each new failure is logged with every value the
check saw (`SixM wallet: pocket limit check: <which check> ...; manager=... records=... n=... index=... key=...
key_before=... rec=... def=... list=... count=... entries=[...] rec_bytes=...`), so a run's log shows the real layout.
A record list of up to 32 variants is accepted (was 16).

- **Busted.** The game takes the whole pocket when the player is busted. With `sync`, a fall to $0 counts as a spend
  of at most $20,000 (what it cost before the raise), never the whole SixM balance; the mirror then puts the SixM cash
  back. A death is never a spend.
- **Not covered.** The game's separate hint "You're carrying a lot of cash. Deposit at an ATM to keep it safe" is
  shown by the game's scripts on their own threshold, not by the limit (not checked in game); it may still show with a
  large pocket.

- **Robberies with the stock pocket (0.2.43).** Where the raise does not hold, a robbery the server runs where the player
  is writes a pocket of $5,000 or more down to $100 once it has settled (`adapters/larp/robbery_room.hpp`; SixM's own
  write, never reported as a fall or a spend) and the mirror writes nothing else until the robbery is over, so every
  grab still fits; the pocket then shows the SixM cash again. With the raise holding, grabs stay on screen on top of the
  SixM cash.

## Sync (0.2.43)

`game_wallet = "sync"` makes the game's pocket cash the character's SixM cash, both ways. It is on in the `online` mode
and the Online preset; a community server turns it on with `[economy] game_wallet = "sync"` (`game_wallet_cap` applies).
BuckMe is never touched: the pocket mirrors the character's **cash** only, never the bank.

- **Down.** Every change of the character's cash on the server (an activity's pay, `/money-give`, a purchase, a
  deposit or withdrawal, a robbery's cut) reaches the game with `wallet.changed`, and the mirror sets the pocket to it
  (above the cap: the cap).
- **Spends.** What the game itself takes from the pocket (a garage repair, a shop, an NPC's "give me $1") is counted by
  the game module (`adapters/larp/wallet_sync.hpp`: a fall SixM did not write, once the pocket stayed there 0.75 s; a fall
  to $0 only after 5 s; never across a change of body) as one running total per game run. The client reports it,
  `wallet-spend <run> <total>`, on every change and every 5 s. The server charges the difference to what it already
  applied for that character and run (`server/wallet_sync.hpp`): each dollar once (request key
  `game-spend:<character>:<run>:<total>`), never below 0. A spend above the cash there is is charged in part and the
  real cash is pushed back to the game. The first report of a run is its baseline (after a server restart nothing is
  charged twice). While a spend is on its way the mirror does not write the pocket back up. Log event
  `game_wallet_spend {session, character_id, spent, charged_cents, short}`.
- **How much one fall counts** (0.2.43). A fall while the player is dead, being arrested, faded out or switching
  character (and 30 s after) is the game's fee: at most $20,000. Any other fall is a purchase, charged in full up to the
  largest cash purchase: $50,000 by default, or the `spend_most` field of `player.wallet` (1 to 1,000,000,000) when a
  server sends it. A mugger, a pickpocket or a script taking cash from a raised pocket is never charged the whole SixM
  balance. A fall from above $20,000 onto exactly $20,000 is the game clamping the pocket after it lost SixM's raised
  limit: never charged; the limit is raised again at once and the mirror puts the cash back (client log
  `SixM wallet: the game held the wallet to $20000 ...`).
- **Rises.** Through the NPC-loot report as before: NPC loot is credited within `[combat.loot]`'s limits, a till or
  vault during a robbery goes to its take (`sixm.wallet.rise`, paid as cash when the crew gets away), and any other rise
  is taken back out by the mirror's next write.
- **A SixM body.** A SixM Online look's body has no pocket of its own; with sync the game module pays the character's
  cash into it through the game's own credit (`adapters/larp/wallet_seed.hpp`) so the game's scripts can take money from
  it. With no SixM cash the pocket stays empty, as in single player.
- **Trust.** A spend is what the player's game says it spent: a modified game can under-report its own purchases (it can
  never add money: rises go through the loot rules). Never pay out from the game's wallet.

### No double credit with NPC loot

The server credits a rise of the game's wallet as NPC loot (`cash-observed`, Gameplay API,
"NPC loot"). The rule while mirroring: **the wallet the game reports is the game's wallet minus everything SixM itself
wrote into it.** A mirror write never moves the reported number; only the game's own changes do.

- A pickup raises the wallet by its amount: the report rises by the same amount, the server credits it once (its
  usual rules: a recent kill, the limits) and the new balance comes back as the mirror's target, which the wallet
  already shows. No write, no second credit.
- A rise the server does not credit (no kill: an ATM, a trainer) is taken back out by the next write, without moving
  the report.
- A server charge (rent, a fine) lowers the wallet; nothing is credited.
- Spending money SixM put there moves the report's baseline down to the wallet itself (never below 0); the server
  sees a fall, which credits nothing.

`tests/combat_tests.cpp` `wallet-mirror` runs these against the server's own loot rules.

## BuckMe

BuckMe can be **read**, not mirrored. `bank` in the report is the story character's balance from the game's own bank
getter (checked like the wallet's).

Writing it is not safe, so `game_bank = "mirror"` stops the server with that reason:

- The game takes money out of BuckMe only through its own spending and transfers. Kerosene (the menu SixM's F8 is built
  on) found that writing the balance by hand, the way the wallet is written, makes the game refuse every bank
  transaction until the save is loaded again: the number shown and the game's own books no longer agree.
- Money can go in through the game's own deposit (Kerosene's "Add BuckMe", a bank transaction the game books), but only
  up: a server balance that falls (a framework charging a player) could never be shown, and the account's limit grows
  with the story, so a deposit can also be refused.
- A banking resource would end up showing a number that is neither the server's nor the game's.

So for banking, keep the balance on the server (`msix.economy`, `wallet.changed` carries `bank`) and show it in your own
UI page; read `bank` from `msix.players.game_wallet` if you want to compare or import a story balance once.

## Wire

The server sends `player.wallet` (`{mode, cap, bank}`) at character activation when `game_wallet` is not `off` or
`game_bank = "read"`. The game module writes the `WalletObservation` record (`adapters/larp/wallet_observation.hpp`); the
client sends `wallet-observed <cash> <bank> <state>` (dollars, `-1` unknown), at most once a second. Older games ignore
`player.wallet`; older servers never send it.
