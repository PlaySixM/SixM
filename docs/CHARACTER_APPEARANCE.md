# Character appearance for SixM servers

This guide is for server developers and coding agents building character creators, clothing stores, barber shops, wardrobes, uniforms and multi-character systems on a SixM gameplay server. It covers everything needed without SixM or MSix source code: configuration, the Lua API, the documents, the notices clients receive, synchronisation, persistence, errors, examples and troubleshooting.

Machine-readable companions:

- [msix-appearance-c011.json](msix-appearance-c011.json): every `msix.appearance` function with permission, arguments, results and errors, plus events and reasons.
- [character-appearance.json](character-appearance.json): the SixM configuration, notices, example resources and status.
- Schemas, installed with the MSix SDK under `share/msix/schemas/`: `appearance.v2.schema.json` (documents) and `appearance-catalogue.v1.schema.json` (catalogues).

Requirements: a SixM server built with MSix gameplay 0.4 or later (`SixM gameplay: msix_gameplay 0.4.0` in the configure log) and an appearance catalogue.

## What works today

| Status | Capability |
|---|---|
| **Implemented and live verified** | The activewear base character was visible in the earlier trial. Both profiles reported Lucia as their local model. A creator selection has yet to be verified visually. |
| **Implemented and automatically tested** | Catalogue loading and capability discovery; per-model parameters, ranges and defaults; clothing and accessories by slot with variants and tints; incompatible combinations; restricted items; validation with reasons; persistent documents with revisions; outfits; previews (state, view, commit, cancel, expiry); multiple characters per account per server; restoration on login and after a restart; owner and peer notices with privacy rules and parts; the schema 1 migration; five example resources. MSix `tests/appearance_tests.cpp` covers the library and SixM `tests/gameplay-appearance.ps1` the real server and client. |
| **Experimental** | Drawing a document on a game character. A runtime adapter must publish a catalogue and apply resolved documents ([runtime adapter contract](#runtime-adapter-contract)). The Larp adapter reads the equipped outfit of a remote character; it cannot yet apply one (see [Remote characters after a world reload](#remote-characters-after-a-world-reload)). |
| **Unsupported** (on the reviewed runtime) | Facial morphs and body proportions as GTA V head-blend values. The reviewed GTA VI references describe characters built from kits (parts with states and tints) and show no morph setter. The format supports such parameters if a runtime offers them. |
| **Planned** | Preview camera, rotation and lighting drawn by the runtime; per-item runtime keys in a qualified Larp catalogue; tattoo overlays on a runtime. |

Do not present the automated tests as proof of 3D customisation: they check data and rules with a synthetic catalogue.

## First-time SixM Online creator

The intended entry point is the first playable session for each new Online character. The server can create that record before the game finishes loading. Opening character creation therefore requires both a playable local character and support for the native interactions. Authentication alone is too early.

1. Start a private appearance preview for the active character. Offer compatible base models, head presets and skin tones when the host can identify, apply and read them back. Choose these separately so a player can combine the features they want.
2. Use the installed game's salon interaction for hairstyle and colour. The chair, close-up camera, controls and live changes belong to the title. Capture its accepted selection into the draft. A cancelled selection retains the previous value.
3. Continue the same draft through the game's wardrobe interaction. Let the player try compatible pieces and complete outfits. Additional SixM-authored or licensed outfits need catalogue entries qualified for that base model. Going back to the salon preserves the clothing draft.
4. On final confirmation, validate and persist one appearance revision. Peers receive the committed look. On cancel, restore the previously committed appearance. Returning players restore that revision and can edit later without repeating onboarding.

This is the target flow. The shipped Larp catalogue currently contains base models only. Before making onboarding mandatory, demonstrate a haircut, colour and clothing change on the local character, cancellation back to the original look, then the same committed look on a peer and after reconnect. A camera transition or server-side preview event alone cannot verify those outcomes.

## Setting up a server

1. Copy the catalogue your runtime adapter publishes next to `gameplay.toml`. For development, use the synthetic demo catalogue in `server/examples/appearance-catalogue.demo.json`.
2. In `gameplay.toml`:

   ```toml
   [character_appearance]
   catalogue_file = "appearance-catalogue.json"   # or an inline [character_appearance.catalogue]
   max_previews = 256
   preview_idle_s = 600
   ```

   Without a catalogue, `msix.appearance` functions report `unsupported` and characters keep schema 1 documents (`[appearance]`).
3. To use the examples, copy them from `server/examples/` into `resources/`. Their grants and player commands are already in the shipped `gameplay.toml`. They are replaceable: disable them and write your own on the same API.

Each server stores its own characters for an account (`[gameplay] server_id`). `max_characters` sets how many each account may have on that server.

## Concepts

**Catalogue.** What the runtime can draw:

- Models (`female`, `male`...) with an archetype and a support level.
- Each model's parameters, with its own ranges and defaults.
- Its slots, default items and presets.
- The preview views it can show.
- Items per slot, with variants, tints, tags, `requires`, `conflicts` and `covers`.
- Roleplay traits.

Discover it at runtime; never hard-code it.

**Support levels**:

- `planned`: refused.
- `synthetic`: data only, with no runtime drawing it.
- `experimental`: implemented by an adapter, not verified live.
- `verified`: verified live on that runtime.

Show players only what your server intends to offer. A UI may label experimental entries.

**Document (schema 2).** What a character looks like:

```json
{
  "schema": 2, "model": "female", "preset": "casual",
  "parameters": { "face.jaw_width": 0.3, "hair.color": 4 },
  "items": { "hat": { "item": "hat.cap", "tints": [3] }, "shoes": false, "jewellery": ["jewellery.ring"] },
  "traits": { "age": 34 }
}
```

- `parameters` are visual: scalars in the model's range, or indexes and colours `0..count-1`.
- `items` per slot: an item id, `{item, variant, tints}`, a list for multi-item slots, or `false` for an empty slot.
- `traits` are **roleplay values** (age, height in cm, nationality). They are never drawn and never sent to other players. Visible age or height is a parameter.

**Resolved document.** The complete appearance:

- Every parameter, with defaults filled in.
- The items after model defaults, then the preset, then the document's own choices, each as `{item, variant, tints}`.
- `hidden`: slots covered by other items.

Clients and runtimes draw the resolved document.

**Revision.** Grows by one with every stored change. Use `expected_revision` to make a change conditional.

## Lua API

Permissions, requested in `resource.toml` and granted in `gameplay.toml [grants]`:

- `appearance.read`
- `appearance.manage`: changes, outfits, previews.
- `appearance.admin`: entitlements, `force`.

Functions that change a character require it to be playing (`no-session`) unless the resource holds `gameplay.offline`. Every function takes one table and raises `"<reason>: <message>"` on failure.

| Function | Permission | Arguments | Returns |
|---|---|---|---|
| `msix.appearance.catalogue` | read | `{}` | `{etag, runtime, models = [{id, label, archetype, support, parameters, slots, presets}], items}` |
| `msix.appearance.model` | read | `{model}` | `{id, label, archetype, support, parameters = [{id, group, label, kind, min, max, count, palette, default, support}], slots = [{id, group, label, required, outfit, max_items}], presets, traits, preview = {cameras, lighting, rotation}, default}` |
| `msix.appearance.items` | read | `{model?, slot?, tag?, character_id?, offset?, limit? (1-100)}` | `{items = [{id, slot, label, models, variants, tints, tags, requires, conflicts, covers, support, price?, allowed?}], total, offset}` |
| `msix.appearance.item` | read | `{item_id}` | one item |
| `msix.appearance.default` | read | `{model}` | `{appearance, resolved}` |
| `msix.appearance.validate` | read | `{appearance}` | `{ok = true, resolved}` or `{ok = false, error, reason}` |
| `msix.appearance.migrate` | read | `{appearance}` (schema 1) | `{appearance, dropped}` |
| `msix.appearance.get` | read | `{character_id}` | `{character_id, revision, schema, appearance, resolved, valid, problem?}` |
| `msix.appearance.set` | manage | `{character_id, appearance, expected_revision?, force?}` | record |
| `msix.appearance.update` | manage | `{character_id, patch, expected_revision?, force?}` | record |
| `msix.appearance.outfits.save_current` | manage | `{character_id, name}` | `true` |
| `msix.appearance.outfits.apply` | manage | `{character_id, name, expected_revision?, force?}` | record |
| `msix.appearance.outfits.wear` | manage | `{character_id, outfit = {schema = 2, model, preset?, items?}, ...}` | record |
| `msix.appearance.entitlements` | read | `{character_id}` | tags |
| `msix.appearance.may_wear` | read | `{character_id, item_id}` | boolean |
| `msix.appearance.grant` / `revoke` | admin | `{character_id, tag}` | `true` |
| `msix.appearance.preview.begin` | manage | `{owner = session, character_id?}` or `{owner, base = model id or document}` | preview |
| `msix.appearance.preview.update` | manage | `{preview_id, patch}` or `{preview_id, appearance}` | preview |
| `msix.appearance.preview.view` | manage | `{preview_id, camera?, heading?, lighting?}` | preview |
| `msix.appearance.preview.get` | read | `{preview_id}` or `{owner}` | preview or nil |
| `msix.appearance.preview.commit` | manage | `{preview_id, force?}` | record |
| `msix.appearance.preview.cancel` | manage | `{preview_id}` | `true` |

A preview is `{preview_id, owner, character_id ('' for a draft), base_revision, appearance, resolved, view, started_at, touched_at}`.

A patch is `{model?, preset? (id or false), parameters? {id = value or false}, items? {slot = selection or false}, traits? {id = value or false}}`:

- In `parameters` and `traits`, `false` returns to the default.
- In `items`, `false` empties the slot.
- Changing `model` keeps only what the new model has.

Related functions you already know:

- `msix.session.create_character{session, name, appearance}` creates and plays a character for a session's account.
- `msix.characters.create`, `msix.characters.outfits.list|save|delete`, and `msix.characters.validate_appearance` (validates by schema).

### Events

| Event | Payload |
|---|---|
| `gameplay.character.appearance_changed` | `{v, character_id, revision, schema, session?}` after every stored change |
| `gameplay.appearance.preview_started`, `preview_changed` | `{v, preview_id, owner, character_id, base_revision, appearance (resolved), view, session?}` |
| `gameplay.appearance.preview_ended` | `{v, preview_id, owner, character_id, reason, revision?}` with reason `committed`, `cancelled`, `replaced`, `owner-left` or `expired` |
| `gameplay.appearance.entitlement_granted`, `entitlement_revoked` | `{v, character_id, tag, by?}` |

### Errors

| Reason | Meaning | What to do |
|---|---|---|
| `invalid` | malformed: wrong type, unknown field, a required slot left empty, a list in a one-item slot | fix the call |
| `unsupported` | not in the catalogue, planned, outside **the model's** range, a preview view the runtime lacks, or no catalogue | check `msix.appearance.model` first |
| `conflict` | items that cannot be worn together | offer to remove the other item |
| `restricted` | an item needs an entitlement the character lacks, or `force` without `appearance.admin` | `msix.appearance.may_wear`, `grant` |
| `stale` | the appearance changed since `expected_revision` or since the preview began | read again and retry, or tell the player |
| `unavailable` | committing a draft preview | create the character with the preview's `appearance` |
| `capacity` | too many previews, or entitlements on one character | end previews, revoke tags |
| `no-session` | the character is not playing | act on playing characters or hold `gameplay.offline` |
| `not-found`, `retired` | no such character, item, model, outfit, entitlement or preview; retired character | |

## Rules

- **Authority.** The server validates every document against the catalogue, the model and the entitlements. A client never sends a document; it sends a command or UI request to a resource, which calls the API.
- **Whose character.** Act on the character of the session that asked (`gameplay.characters` export `character_of(session)`). Changing another player's character needs your own server rule, such as an admin role. Session enforcement refuses characters that are not playing.
- **Restricted items** (`requires`). Wearing one needs an entitlement (`grant`, `appearance.admin`). Presets and defaults count. A preview may show one, but committing it is refused. Revoking does not undress: change the clothes first, then revoke.
- **Outfits** replace every outfit slot (`slots[].outfit`). Hair, tattoos, parameters and traits stay. They are checked again when applied.
- **Server-specific restrictions** belong in your resource (banned tags, allowed models, prices, jobs). The catalogue only says what the runtime can draw.

## Notices to clients

The server sends UI events `{"t":"event","name":...,"data":...,"script":false}` to the client's pages and runtime. No notice is larger than 4096 bytes.

| Notice | To | Data | When |
|---|---|---|---|
| `player.appearance` | the character's own session | `{character_id, revision, schema, valid, catalogue, part, parts, appearance}` (resolved, with traits) | on activation (login, reconnect, character switch) and after every change |
| `peer.appearance` | every session that can see the character | `{session, entity, generation, revision, catalogue, part, parts, appearance}` (resolved, **no traits**) | when the peer enters view, its replica is recreated (new `entity`/`generation`), or its appearance changes |
| `appearance.preview` | the preview's owner only | active: `{preview_id, character_id, state = "active", base_revision, revision, view, catalogue, part, parts, appearance}` (`revision` counts the preview's changes); ended: `{preview_id, character_id, state = "ended", reason, revision?}` | while editing; at the end |

Schema 1 characters arrive with `schema = 1` and their schema 1 document. `catalogue` is the catalogue's etag: if it differs from the client's copy, the client is out of date.

**Parts.** A document that does not fit one notice arrives as `parts` notices with the same header and revision. Part 1 has every field except `parameters`, `items` and `traits`. Every part has `schema` and `model` and a share of those three maps. Merge them:

```ts
type Appearance = { schema: 1 | 2; model?: string; preset?: string; hidden?: string[];
  parameters?: Record<string, number>;
  items?: Record<string, { item: string; variant?: string; tints: number[] } | { item: string; variant?: string; tints: number[] }[]>;
  traits?: Record<string, number | string | boolean>; [k: string]: unknown };
type AppearanceNotice = { revision: number; part: number; parts: number; appearance: Appearance; [k: string]: unknown };

/** Collects parts per key (peer session, character or preview id); returns the document once complete. */
export function collector() {
  const pending = new Map<string, { revision: number; parts: AppearanceNotice[] }>();
  return (key: string, n: AppearanceNotice): Appearance | null => {
    let p = pending.get(key);
    if (!p || p.revision !== n.revision) pending.set(key, (p = { revision: n.revision, parts: [] }));
    p.parts[n.part - 1] = n;
    if (p.parts.filter(Boolean).length < n.parts) return null;
    pending.delete(key);
    const doc: Appearance = { ...p.parts[0].appearance };
    for (const part of p.parts) for (const k of ["parameters", "items", "traits"] as const)
      if (part.appearance[k]) doc[k] = { ...(doc[k] as object), ...(part.appearance[k] as object) } as never;
    return doc;
  };
}
```

Use the peer's `session` as the key for `peer.appearance`, `character_id` for `player.appearance` and `preview_id` for `appearance.preview`. Ignore a revision lower than the one already applied (for a preview, the revision is its change counter).

## Synchronisation and persistence

- **Change-based.** Appearance never travels with movement. It is sent on activation, on a change (revision) and on a new replica. A notice already delivered for the same replica and revision is not repeated.
- **Persistence.** Documents, revisions, outfits and entitlements are stored in the server database. Restarting the server or reconnecting restores everything; `player.appearance` is sent again on activation.
- **Multiple characters.** Each account has up to `max_characters` characters per server, each with its own appearance, outfits and entitlements. `msix.session.create_character` creates and plays one; `character-select` switches.
- **Reconnection and world reload.** When a peer's replica is recreated, the server sends its current document again with the new `entity` and `generation`. The runtime must apply it to that replica (next section).
- **Schema versions.** Every document carries `schema`. Schema 1 documents stay valid. `msix.appearance.migrate` turns one into schema 2 where the catalogue's `legacy` tables say how, and lists what it could not map.

## Runtime adapter contract

The client runtime (the Larp adapter) is responsible for:

1. **Publishing a catalogue** for the build it runs on. Give each model, parameter and item its `runtime` data (model key, kit key and state, preset key) and an honest `support`. The operator installs it on the server. Server and client use the same file, which they compare by `catalogue` etag.
2. **Applying the resolved document** of `player.appearance` to the local character, and of `peer.appearance` to the replica named by `entity` and `generation`. Every new replica gets the latest document, which avoids the wrong outfit after a reload.
3. **Reading back** what the title reports (model, equipped outfit) and recording a mismatch as evidence. The server stays authoritative and is not told what the runtime drew.
4. **Previews.** Applying the preview document to the local character only, and showing the requested view when the catalogue offers it. On `state = "ended"`, the stored `player.appearance` goes back on.

### Remote characters after a world reload

Trials on SixM recorded a remote character recreated after a reload wearing another equipped outfit (`6709FC7C` then `BB5D2525`; `55BC59E1` then `145665C6`). The server side of the fix is in place: the server resends the document whenever the replica's entity or generation changes, and the document names exactly what to wear.

The client side is open. Applying an outfit to a reconstructed replica needs the runtime's typed appearance task, its result and its release, plus a catalogue mapping item ids to those keys. Until then the mismatch can be detected (readback against the document) but not corrected.

## Example resources

| Resource | Commands (players type them; the server adds the session) | Shows |
|---|---|---|
| `appearance.creator` | `look-new <model>`, `look-edit`, `look-set <parameter> <value>`, `look-wear <slot> <item\|none> [variant]`, `look-preset`, `look-trait`, `look-view <camera> [heading]`, `look-save [name]`, `look-cancel` | basic and advanced creation, previews, multiple characters, roleplay traits |
| `appearance.clothing_store` | `clothes <slot>`, `buy-clothes <item> [variant]` | catalogue-driven listing, prices, economy payment with refund, a banned tag (server rule) |
| `appearance.barber` | `haircut <item>`, `hair-color <colour> [highlight]`, `beard <item\|none>` | paid parameter and item changes, conditional writes |
| `appearance.wardrobe` | `outfits`, `outfit-save <name>`, `outfit-wear <name>`, `outfit-delete <name>` | saving, selecting and deleting outfits |
| `appearance.uniforms` | `uniform on\|off` | an entitlement-restricted uniform for authorised officers, restoring civilian clothes |

The sources are in `server/examples/appearance.*` and are short enough to read in one sitting. A complete store purchase:

```lua
local item = msix.appearance.item({item_id = item_id})
if not msix.appearance.may_wear({character_id = id, item_id = item_id}) then error("restricted: not for you", 0) end
local before = msix.appearance.get({character_id = id})
-- No request_key here: replaying a payment that was refunded would make the next purchase free.
msix.economy.take({character_id = id, currency = "USD", kind = "cash", amount = item.price * 100, reason = "clothing:" .. item_id})
local ok, rec = pcall(msix.appearance.update, {character_id = id, expected_revision = before.revision,
                                               patch = {items = {[item.slot] = item_id}}})
if not ok then
  msix.economy.grant({character_id = id, currency = "USD", kind = "cash", amount = item.price * 100, reason = "refund"})
  error(rec, 0)
end
```

For multi-item slots (jewellery), send the list of what is worn plus the new item: a single item replaces the whole slot. `appearance.clothing_store` shows both cases.

## Capability detection

```lua
local ok, cat = pcall(msix.appearance.catalogue)
if not ok then
  -- "unsupported: this server has no appearance catalogue": fall back to schema 1 or disable the feature
  return
end
for _, m in ipairs(cat.models) do
  if m.support ~= "planned" then
    local model = msix.appearance.model({model = m.id})
    -- model.parameters (ranges, defaults), model.slots, model.presets, model.preview.cameras ...
  end
end
```

A frontend receives the same information through your resource, for example a UI request your resource answers with `msix.appearance.model`. Keep replies within one UI message: page `msix.appearance.items` with `offset` and `limit`.

## Prompts for coding agents

Give the agent this guide, [msix-appearance-c011.json](msix-appearance-c011.json), [character-appearance.json](character-appearance.json), `AGENTS.md` and the example resource closest to the task. Examples:

- *Build a custom character creator for my SixM roleplay server.* Start from `appearance.creator`. Read models with `msix.appearance.model`, drive a draft preview, and create the character with `msix.session.create_character`. Show the player only views in `model.preview`.
- *Create a clothing store with persistent outfits.* Combine `appearance.clothing_store` with `appearance.wardrobe`. Page items by slot, charge with `msix.economy.take`, then `msix.appearance.update` with `expected_revision`, and refund on failure.
- *Build a barber shop that charges players using the economy API.* Start from `appearance.barber`. Hair is an item slot, and colours are colour parameters whose range comes from the model.
- *Allow players to create multiple characters with different appearances.* Raise `max_characters`. Use `look-new` and `look-save <name>` per character and `character-select` to switch. Each character keeps its own appearance, outfits and entitlements.
- *Create a police uniform selection system restricted to authorised officers.* Start from `appearance.uniforms`. Mark uniform items `requires: ["police"]` in the catalogue, grant the entitlement from your job system, wear the uniform with `outfits.wear`, and restore civilian clothes before revoking.

Ask the agent to cite the function and reason codes it relies on. It must not invent fields: unknown fields are refused.

## Troubleshooting

| Symptom | Cause |
|---|---|
| `unsupported: this server has no appearance catalogue` | No `[character_appearance] catalogue_file`, or a server built with MSix gameplay 0.3 |
| The server stops at start with `[character_appearance] catalogue: invalid: /items/x/slot ...` | The catalogue references something it does not define; the message names the path |
| `unsupported: /parameters/body.height 0.9 is outside -0.5..0.5 for model 'female'` | Ranges are per model: read them from `msix.appearance.model` |
| `restricted: /items/top 'top.police_shirt' needs one of: police` | Grant the entitlement first (`appearance.admin`) |
| `stale: the appearance changed since revision 4 (now 5)` | Another resource changed it; read it again |
| `no-session: character ... is not active in a session` | Act on playing characters, or hold `gameplay.offline` for offline tools |
| A client sees an old look | It ignored a part or a newer revision; merge parts by revision |
| `peer.appearance.too_large` | A single entry larger than a notice; keep trait texts short |
| A player edits but others see nothing | Previews are private until `preview.commit` |

## Manual acceptance session

Run this once a runtime adapter publishes a catalogue. It needs one host, two clients and about 20 minutes.

1. Install the adapter's catalogue on the server. Copy the five examples into `resources/` and set `officers` in `appearance.uniforms/config.toml` to the first tester's character name.
2. Tester A: `look-new <model>`, `look-set` two parameters, `look-wear` an item, `look-view face`, `look-save Test A`. Record what is visible before and after the save.
3. Tester B stands next to A. Record B's view of A after each of A's changes: `buy-clothes`, `haircut`, `outfit-save x`, `buy-clothes`, `outfit-wear x`, `uniform on`, `uniform off`.
4. A reloads the world (save load) and reconnects. Record what B sees of A, and what A sees of themselves.
5. Restart the server. A logs in again. Record A's appearance.
6. Record the client's equipped-outfit readbacks against the document revisions.

Record each step as **visually accepted**, **wrong** (what was seen) or **not visible**. Server results and notices already pass automatically; this session checks only what the runtime draws.

## Larp and the F2 creator

The private pair ships `server/data/appearance-catalogue.larp.json` for Larp 1.3.0 and Scarlett 1.0.2.1. Its C011 etag is `54e01479f2ab88a3`. Enable it with `catalogue_file = "appearance-catalogue.larp.json"` in `[character_appearance]`. The private rehearsal data generator does this. A server without a catalogue continues to serve schema 1 clients.

| Selection | Source and scope |
|---|---|
| `ambient_activewear` | `0323EA959DAF6D5C`. The base model rendered during earlier remote-character gameplay. The title picked its clothes. |
| `lucia` | `6B13B6B43F959856`. Local model and streaming checked in both profiles. Creating this exact remote body from a saved creator selection still needs a visual comparison. |

The Characters page uses its existing `script.call:characters.*` grant. With the UI-enabled Join shortcut, open F2, open **Player model** to see whether the server is following the in-game character. Select a catalogue model and press **Save preferred model** to persist a preference. The server applies the document to the active character on that connection. Each viewer submits the selected base model through its existing owned-entity ticket. A changed model retires the previous ticket before the resident table permits another reservation. A new local world reuses the latest authorised selection. Only the two reviewed model IDs can reach the game. The controller requests both assets in the local pair and releases them on exit. The callback checks streaming before submission and logs requested and observed model keys per ticket. Those logs complement the existing equipped-outfit readback.

```js
const page = await msix.script.call('characters.appearance_models', {limit: 10});
const record = await msix.script.call('characters.appearance_get', {});
await msix.script.call('characters.appearance_save', {
  expected_character_id: record.character_id, catalogue: page.catalogue,
  revision: record.revision, appearance: {schema: 2, model: 'lucia'}
});
```

The catalogue request accepts a cursor and limit. Read returns character_id, catalogue, revision and appearance. Save requires all four fields shown above. A stale revision, character selection or catalogue requires a fresh read. The page cannot select another account's character by supplying its ID. Model validation and restricted-item entitlements run in the existing appearance service. Each peer notice carries the selected character's activation sequence, visibility generation and revision. Character switches can start a lower document revision. Private traits stay with the owner. The pinned base-model catalogue fits in one notice. The renderer declines unknown catalogues and multipart documents. The general server still splits larger synthetic or future catalogues' documents at the existing protocol limit. Owner and preview documents can be consumed by permitted pages. In-world preview and replacing the local playable protagonist remain unqualified.

**Outfit and facial customisation.** OpenRage's MIT character assembler describes offline kit, state and tint composition. The reviewed ViceHook SDK's equipped-outfit observation can detect a change after recreation. The rage.tools reference for the preset setter marks the signature low-confidence. Its collection operation edits a collection, while its asynchronous kit/outfit request needs a typed appearance result with ownership, cancellation and release. A colour or outfit hash in a saved document alone cannot restore the title's selected outfit. The SET_PLAYER_MODEL reference reports a queued request with no observed model change on its tested build. No supported runtime operation for individual eyes, facial morphs or hair is qualified here. The runtime catalogue therefore publishes zero garment or facial controls. The five example Lua resources exercise those policies against the separately labelled demo catalogue.

**Paired-game result, December 10.** Both local characters reported Lucia (`6B13B6B43F959856`), as did the owned remote character in each host. Both local outfit layers returned zero while the visible remote bodies reported `2F6863DD`. A’s dark top matches the top on `locala` in B. B’s denim jacket matches the jacket on `localb` in A. The readbacks validate the base model. The screenshots and outfit layers leave exact component parity unresolved. The logs do not establish that the operator saved an F2 selection.

The local player can wear a composite wardrobe with a zero outfit layer. The callback now records the active persistent wardrobe when the checked player, persistent handle, character ID and active-slot queries succeed. It reads once per second and logs changes. A wardrobe ID alone does not describe every equipped component. The current creation path supplies an empty outfit argument, so the receiving game dresses the model. The next runtime dependency is a checked, owned appearance request that can finish with the outfit handle for creation, handle cancellation and release, and validate worn kit/state values on the resulting remote ped. A sender's game handle must never cross the network.

**Creator packaging.** Use the B010 Characters resource from MSix UI revision `6db8edd` via `-DSIXM_CREATOR_RESOURCE_DIR=<MSix>/examples/ui/resources/character` when building from the legacy CEF distribution. The build preserves the resource permissions and rejects a legacy creator. The **Player model** action in the Characters header identifies the source of the peer base model. The Larp catalogue hides the illustrative creator controls. Ordinary play should eventually replicate the player's equipped components automatically. Another manual model-selection or reconnect run would not establish garment parity.

### Comparing the same character on two hosts

The launcher's model-mirroring mode waits for the source player's checked model report before publishing that character to the resident renderer. A saved model selection alone cannot dress the remote player in this mode. A newer selection or an explicit unavailable model withdraws the old body through the existing ownership and retirement path. Once the new selection has an observed, locally supported model, the renderer can create its replacement. A missed observation does not publish a change. Development sessions that explicitly use saved models or the trial fallback retain those policies.

The comparison tool reports each viewer interval and ownership ticket separately. Keep the source player in the same outfit across a reload or reconnect. Compare each of the three sampled kits on every observed replica and check screenshots for the remaining components. The presence of a matching ticket before recreation is insufficient evidence for the next body.

Use A’s local observation and the entity labelled A on B, then reverse the comparison. Two different accounts can legitimately wear different clothes. The server entity in each client's `active` record identifies the local source. `remote_model` and `worn_kits role=remote` identify the replica by network entity and owned ticket. Limit comparisons to the same server session, character selection and observation interval on each host. Each host numbers its own intervals. The pair controller extracts this join’s wardrobe records into `wardrobe.log` beside `client.log`. Compare a worn item’s source and replica only where both sides returned a state.

ViceHook revision `29ee185` adds `BOOL remotePedKitState(uint64_t ticket, uint32_t kit, uint32_t* state)`. It checks the current reservation owner, live entity and native call result. SixM samples three documented example kits on the local player and on each owned replica. Bits 0–2 of `known` correspond to shoes `DC09F658`, top `18CD978D` and shorts `DAF6AC13` in that order. A set bit with state zero means the getter found no state for that specific kit. A clear bit means the read failed. Comparing three zeros cannot establish matching outfits. Run `Compare-PairWardrobe.ps1 -GameA <A diagnostics folder> -GameB <B diagnostics folder>` against the two joins. A change during sampling or a missing observation yields an inconclusive result. The script refuses mismatched server epochs. The IDs are diagnostic examples and confer no wearable catalogue permissions. The reference describes the getter and identifies the three sample kits. [Getter](https://github.com/ragetools/vi-natives/blob/a8b349159fd28da7a86da203204b39dc5d92173c/natives/PED/_GetItemslotKitForPed.md) · [Collection example](https://github.com/ragetools/vi-natives/blob/a8b349159fd28da7a86da203204b39dc5d92173c/natives/MISC/_CopyPedOutfitToCollection.md)

The Characters page consults the server catalogue. For the Larp runtime it hides the illustrative avatar and legacy component editor, preserves character selection, and distinguishes the saved model preference from the observed live model. Changing a preference does not equip a local garment. A native preview and wardrobe writes still require an owned, cancellable appearance operation with verified visual readback.

### Local appearance observation

In pair-capture mode the Larp SDK provider exposes optional capability `sixm.larp.local.appearance_observation` v1. Query it using `sizeof(AppearanceObservationApi)`. Its read signature is `bool read(DWORD pid, uint64_t epoch, uint32_t interval, uint64_t since, AppearanceObservation* out) noexcept`. Pass the current gameplay observation's process, epoch, interval and monotonic millisecond stamp. A successful read returns the observed 64-bit model, stamp, outfit and three sampled states. Check `known` bit 3 before using the outfit and bits 0–2 before using the corresponding kit states. A successful read can contain only the model. Failure leaves the output untouched. Match stamp and model to pair the two snapshots. Data expires after two seconds.

`--larp-presentation-status` reports `local_appearance` for a matching pair, with `equipped_outfit` and `sampled_kits` keyed by the eight-digit kit IDs above. Unavailable fields are JSON null. For a richer known-catalogue look, SixM displays the current selection's observed, supported base and keeps accepting wardrobe revisions. A character switch cannot inherit the previous selection's observation. An explicitly unavailable source model still withdraws the replica. Appearance persistence and revision authority remain with C011.

### Owned-character wardrobe readback

Query `sixm.larp.remote.appearance_observation` v1 with `sizeof(OwnedAppearanceApi)`. Call `read(pid, epoch, interval, &list)` with the current gameplay sample. The SDK lists fresh ticket-owned replicas with a checked matching model. Use `list.find(identity, ticket)` to select one, where identity contains the server session, entity, world and generation. A recreated body has a different ticket. Each entry includes the observed model, equipped-outfit value, three sampled kit states, freshness stamp and availability bits. This is local observation on the viewing client. No game handle crosses the interface. The same records appear under `owned_appearances` in presentation status. An empty array means the active sampler currently has no qualifying bodies. A null means the sampler is unavailable or stale.

**Wardrobe writes and camera qualification.** The documented worn-kit enumerator returns a VM-owned array valid for the current tick. VI Scripting documents a reader on its VIctory host. The Larp provider needs a supported copy-out operation for this array. Its three known-kit scalar reads cannot enumerate variants, tints or hairstyles. The native per-item setter needs the 12-byte key produced by a typed asynchronous request. The collection helper that returned success in earlier experiments edits the collection. Neither supplies a verified reversible operation on a SixM-owned body. [Worn-kit enumeration](https://github.com/ragetools/vi-natives/blob/a8b349159fd28da7a86da203204b39dc5d92173c/natives/PED/_GetEquippedItemKitDataForPed.md) · [Item application](https://github.com/ragetools/vi-natives/blob/a8b349159fd28da7a86da203204b39dc5d92173c/natives/INVENTORY/_ApplyInventoryItemToPed.md) · [Collection operation](https://github.com/ragetools/vi-natives/blob/a8b349159fd28da7a86da203204b39dc5d92173c/natives/MISC/_ForceApplyOutfitFromCollectionToPed.md)

The native salon can retain the story protagonist after control moves to another ped. Before exposing the creator, its adapter must bind the selected SixM identity to the observed target, confirm camera ownership and read changes from that same body. Confirm, cancel and disconnect must restore the previous camera and input. If the selected ticket expires, discard its pending wardrobe operations. No camera type or salon retargeting interface satisfying this contract was identified in the reviewed Larp SDK. Runtime evidence

#### First garment qualification

Use the documented shoes kit `DC09F658` as a candidate. Its presence and state have been observed on Lucia. Equipping it on an eligible independently owned body still needs proof. The stored-outfit preload returns a pollable handle, but takes the ID of a named outfit. The game distinguishes outfit IDs from clothing-kit IDs. A worn-kit state hash, a saved wardrobe record and the handle for a preloaded outfit do not establish a valid apply request for these shoes. The synchronous kit removal operation also lacks an independently verified in-place inverse on this host. [Outfits versus kits](https://github.com/ragetools/vi-natives/blob/a8b349159fd28da7a86da203204b39dc5d92173c/natives/MISC/_DoesOutfitExist.md) · [Preload](https://github.com/ragetools/vi-natives/blob/a8b349159fd28da7a86da203204b39dc5d92173c/natives/MISC/_RequestOutfitPreload.md)

The smallest useful extension to the resident Larp SDK would accept a current owner ticket and approved kit/state pair, start the model-bound garment request on the game script fibre, and expose pending, equipped, cancelled and failed outcomes. The runtime must own the task and loaded handle until release, recheck the ticket before application, and confirm the requested state on the same body after application. Cancel on retirement, world change or disconnect. VI Scripting documents named task resolution, awaiting and result cells on VIctory. The shipped Larp SDK's existing task driver exposes creation and returns an entity. Its garment caller would need an appearance result with a different type and lifetime. [Per-ped request](https://github.com/ragetools/vi-natives/blob/a8b349159fd28da7a86da203204b39dc5d92173c/natives/MISC/_RequestOutfitForPedFromKit.md) · [VI Scripting managed tasks](https://github.com/ragetools/vi-scripting/blob/f5ce622684906757d0830f5fa40c3ab04153d7bd/API.md#script-objects)

For the first live proof, begin with a compatible owned actor on which the item is absent. Record its model and current kit state, equip once, and confirm a visible change and matching state on the same ticket. Check that the story protagonist and an unrelated replica were unaffected. Use C011's committed revision on the second client and after reconnect. Confirm the garment independently on both replicas and verify retirement of the previous ticket. A pre-equipped body cannot establish a successful change.

A separate preview lead is the native streaming portrait renderer. Its render request takes an entity, but the documented texture lookup uses a persistent-character name. Before adopting it, demonstrate distinct results for two owned characters with the same model, refresh after a garment change, and release on exit. It may supply a portrait but does not establish an interactive 3D camera. [Render character](https://github.com/ragetools/vi-natives/blob/a8b349159fd28da7a86da203204b39dc5d92173c/natives/STREAMING/_StreamingPresetRenderCharacter.md) · [Texture lookup](https://github.com/ragetools/vi-natives/blob/a8b349159fd28da7a86da203204b39dc5d92173c/natives/STREAMING/_StreamingPresetGetCharacterTexture.md)
