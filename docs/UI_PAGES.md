# UI replies and events within one record

How the server keeps every reply and event to a page whole, and what a page does when a list has more than one part.

## The problem

The server sends every UI reply (`ui <BRIDGE call>`) as a result record and every UI event as a notice. A record holds at most 4096 bytes of text (`protocol/codec.hpp` `maxText`). Before this change, the server cut anything longer:

- **Notices** were cut to 1000 bytes. An `inventory.changed` event with about 8 or more items reached the pages as invalid JSON.
- **Result records** were cut to 4096 bytes. `inventory.list` broke at about 33 items.
- **Other replies that could break:**
  - `characters.list` and `characters.get` included each character's metadata, which can be 16 KiB.
  - The payee list in `bank.summary` grew with the number of players.

## The rule now

Every UI reply and UI event fits one record and is sent whole. The server never cuts JSON.

- **Lists that can grow come in pages.** This covers inventory items, characters and payees. Each page is packed to fit one record.
- **`inventory.changed` carries the first page.** It is built once per server tick, however many items changed in that tick.
- **A queued `wallet.changed` is replaced by a newer one.** A burst of payments sends the latest balance once.
- **Any other reply that would not fit** is refused with the error code `too_large`. This should not happen with the shipped data; it guards against unforeseen sizes.
- **A resource command result over 4096 bytes** is refused: `ok` is false and the text is `too-large: …`.
- **Plain-text notices** (`playing Alice`, `received $5`, resource messages) are cut to 1000 bytes, never inside a UTF-8 character.

The paging code is in [server/ui_pages.hpp](../server/ui_pages.hpp). The UI methods are in [server/gameplay.cpp](../server/gameplay.cpp) (`uiCall`).

## Pages: the contract for the UI library and the client

**Paged methods:** `inventory.list`, `characters.list` and `bank.payees`. Each takes two optional parameters:

| Parameter | Value |
|---|---|
| `cursor` | The `next_cursor` of the previous page. Absent or null: the first page. |
| `limit` | Most entries in the page: a whole number from 1 to 50. Default 50. |

Each page's result adds three fields to the method's own fields:

| Field | Meaning |
|---|---|
| `total` | Entries in the whole list. |
| `revision` | 16 hex digits. Changes whenever any entry of the list changes. |
| `next_cursor` | The cursor for the next page, or null on the last page. |

**Page size.** A page holds at most `limit` entries, and only as many as fit one record. It is never empty while entries remain.

**Reading a whole list.** Call without a cursor. Then call again with `cursor: next_cursor` until `next_cursor` is null.

**Errors:**
- `invalid_params`: a bad `limit`, or a cursor that this server did not send.
- `cursor_expired`: the list changed after the cursor was sent. Start again from the first page.

### Changed methods and events

`inventory.list`
- **Result:** `{items, weight, capacity, total, revision, next_cursor}`. `weight` and `capacity` are always those of the whole inventory.
- **Items:** `category` is at most 32 bytes, and item labels are at most 64 bytes (MSix item definitions).

`inventory.drop`
- **Result:** the first page after the drop, the same as `inventory.list` without parameters.

`inventory.changed` (event)
- **Data:** the first page, in the same shape.
- **Small inventories:** `next_cursor` is null and the event is the whole inventory, as before.
- **Large inventories:** call `inventory.list {cursor: next_cursor}` for the rest. Pages that read only `items` show the first page.

`characters.list`
- **Result:** `{account_id, max_characters, characters, total, revision, next_cursor}`. The cursor and limit go in the same object as `account_id`. The server still ignores `account_id` and uses the connection's account.

Character entries
- **All methods:** `characters.list`, `get`, `create`, `select` and `set_appearance` no longer include `metadata`.
- **Why:** metadata is the resources' own data (permission `characters.data`, up to 16 KiB). No page uses it, and it would not fit a message.

`bank.summary`
- **Result:** `{cash, bank, transactions, payees, payees_total, payees_revision, payees_next_cursor}`.
- **Transactions:** at most 10. `detail` is cut to 100 bytes and `kind` to 32 bytes.
- **Payees:** the first page, sorted by name. If `payees_next_cursor` is not null, `bank.payees {cursor: payees_next_cursor}` continues the same list.

`bank.payees` (new)
- **Parameters:** `{cursor, limit}`.
- **Result:** `{payees, total, revision, next_cursor}`, with payees as `{id, name}`, sorted by name.

**Unchanged:** `wallet.changed`, `gameplay.character.*`, `characters.account`, `characters.capabilities`, `hud.snapshot`, `wallet.get`, `bank.deposit`, `bank.withdraw`, `bank.transfer` and `jobs.list`.

### Permissions

**Names are unchanged.** No method or event was renamed. `bank.payees` falls under `app.call:bank.*`, which the bank page's manifest already grants. A manifest that lists methods one by one must add `app.call:bank.payees`.

**The server's checks are unchanged:**
- Every list belongs to the calling connection: its active character's inventory and its own account's characters.
- Payees are the other active players' session ids and character names, as before.
- One player's events never reach another player.

### What the UI library needs to change (`examples/ui/demo_api.json` and pages)

1. **`inventory.list` params.** Change them from `{"type":"null"}` to null or `{cursor: string (max 40), limit: integer 1–50}`. Until then, the UI host refuses a page's cursor. Calls without parameters keep working.
2. **`characters.list` args.** Allow `cursor` and `limit` next to `account_id`.
3. **New `bank.payees` method,** with permission `app.call:bank.payees`.
4. **Result and event schemas.** Add the optional `total`, `revision` and `next_cursor` fields, and the `payees_` fields to `bank.summary`. Today's schemas do not forbid extra fields, so nothing breaks before this.
5. **Inventory page.**
   - Follow `next_cursor` in `load()`, and after an `inventory.changed` whose `next_cursor` is not null.
   - On `cursor_expired`, start again from the first page.
6. **Bank page.** Load more payees with `bank.payees` when `payees_next_cursor` is not null.

**Today's pages keep working.** They are correct for every inventory whose items fit one page: about 35 typical items, which covers the 30 slots a character has by default. A page that does not follow the cursor shows the first page, not broken JSON.

### What the client runtime needs to change

Update the TypeScript declarations (`sdk/ui/sixm-game.d.ts`) for:
- the new fields and the two error codes;
- `bank.payees`;
- the removed character `metadata`.

The client's 4 KiB call limit and the `"resource"` routing of events are unaffected.

## Tests

`ui-pages` (C++, `tests/ui_pages_tests.cpp`), 10,840 checks:
- 2000 payees with 1–4 byte UTF-8 names and 300 items with the longest labels, paged through replies with the smallest and largest call ids. Every reply fits one record and parses, every entry arrives once and in order, and no page is empty.
- Every page budget from 60 to 2000 bytes is respected, and pages are full.
- An entry too large on its own is refused, not cut.
- Fourteen malformed cursors and five bad limits are refused.
- Cursors of another revision, past the end, or at offset 0 expire.
- `clip` never cuts inside a UTF-8 character.

`ui-limits` (end to end, `tests/ui-limits.ps1`, 36 checks). Two players on a real server with a test-only resource (`tests/fixtures/ui-limits/test.bulk`):
- **Inventory:** 30 items with 63-byte labels are added in one command and send one `inventory.changed` (4007 bytes, the first 22 items and a cursor). `inventory.list` gives all 30 in 2 pages, with labels and categories whole.
- **Paging rules:** limit 3 works; bad limits and cursors return `invalid_params`; a cursor from before a drop returns `cursor_expired`.
- **Oversized results:** a 5000-byte resource result is refused, not cut.
- **Characters:** 12 characters come in 1 page, or 3 pages at limit 5, without metadata.
- **Bank:** `bank.summary` has the `payees_` fields, and `bank.payees` pages.
- **Isolation:** Alice cannot read Bob's character, and Bob never receives Alice's inventory.
- **Integrity:** every notice and result in both logs is at most 4096 bytes, and every JSON notice parses.

## Results

| Build | Result |
|---|---|
| Windows Release, gameplay and CEF (`cef-gameplay` and `c005-two-clients` drive the UI library's pages through the CEF UI host) | 21/21 |
| Windows Debug, gameplay | 18/18 |
| Linux (WSL2 Ubuntu 24.04, GCC 13), gameplay | 15/15, including `ui-pages` and `linux-gameplay` |

No build warnings. `ui-limits` is a PowerShell test and ran on Windows only; the Linux server runs the same paging code, which `ui-pages` checks on Linux. These are pass/fail tests, not measurements.
