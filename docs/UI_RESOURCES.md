# Building UI resources for SixM

A UI resource is a folder of HTML, CSS and JavaScript (or a framework build: React, Vue, plain TypeScript) that SixM shows in the game:
- a HUD;
- a character creator;
- an inventory, a bank, a dealership, a phone;
- any full-screen menu.

Pages are written against the UI library's **msix_ui SDK** (`msix.request`, `msix.on`, `msix.ui.close`, `msix.createStore`; templates in its `sdk/templates`). This document covers what is specific to SixM:
- how the game places your interface and gives it input;
- what it may call;
- which events it receives.

## Folder layout

```
ui/
  phone/
    manifest.json
    index.html          (the "entry")
    app.js, style.css, images ...
```

Resources are installed beside the UI host, in `ui_host/ui/<id>/`. The folder name must equal the manifest's `id`.

## manifest.json

```json
{
  "id": "phone",
  "version": "1.0.0",
  "title": "Phone",
  "entry": "index.html",
  "permissions": [
    "app.call:bank.summary",
    "app.call:bank.transfer",
    "app.events:wallet.changed",
    "app.events:runtime.world_lost"
  ],
  "sixm": { "kind": "fullscreen", "z": 5, "hotkey": "F6" }
}
```

### The `"sixm"` block (optional)

The UI host ignores this block; the game reads it.

| Key | Values | Default | Meaning |
|---|---|---|---|
| `kind` | `hud`, `panel`, `fullscreen` | `panel` | **hud:** the whole screen, under menus, never takes input, transparent wherever the page is. **panel:** a centred box that takes mouse and keyboard while open. **fullscreen:** the whole screen, takes input while open. |
| `width`, `height` | 64–8192 | 980, 620 | Panel size in CSS pixels. Multiplied by the display scale, and never larger than the game window less a 10-pixel margin. |
| `z` | −100–100 | 2 | Order among the views of the same UI host |
| `hotkey` | `F2`–`F12` | none | Opens and closes the interface. F2–F5 are taken by the built-in interfaces, and F9 is reserved. A hotkey already claimed is dropped, with a log line. |
| `open` | true / false | true for `hud`, false otherwise | Shown as soon as the game starts |
| `domain` | `a-z 0-9 - _`, 1–32 characters | the resource id | Which UI host runs it. Community resources can never share a first-party host. |

The game refuses a manifest with an unknown `kind`, a size out of range, an unknown hotkey name or an invalid domain. It logs `resource <id> refused: …` and does not show that resource.

### Permissions

Permissions use the msix_ui grammar: `capability:scope`.
- A scope is a dotted name, or a namespace ending in `.*`.
- `bank.*` covers `bank.deposit` and `bank.a.b`, but not `bank` itself.
- Matching is exact and case-sensitive.

| Capability | Grants |
|---|---|
| `app.call:<method>` | Calling a game method (`msix.request`) |
| `script.call:<function>` | Calling a script function (`msix.script.call`), e.g. the character service's `characters.*`. An `app.call` grant does not cover a script call, nor the reverse. |
| `app.events:<event>` | Receiving a game event (`msix.on`) |
| `script.events:<event>` | Receiving a script-sourced event (`gameplay.character.*`) |
| `ui.focus` | Asking for keyboard focus |

Some grants are never given, whatever the manifest says:
- a whole capability (`app.call:*`);
- network access (`net.connect`);
- inline scripts (`content.inline-scripts`);
- `eval` (`content.eval`).

A manifest with an unknown capability, more than 128 entries or an entry over 256 characters is refused.

**Grants are enforced twice:** by the UI host, and again by the game, which reads your installed `manifest.json` and never trusts the UI host. A call outside your grants is answered with `code: "permission_denied"` and never reaches the server.

## Calling the game and receiving events

The methods and events, with their parameter and data types, are in [`sdk/ui/sixm-game.d.ts`](../sdk/ui/sixm-game.d.ts). Use it next to msix_ui's `msix-ui.d.ts`; `tests/ui-types.ps1` shows the setup.

```ts
const wallet = await msix.request('bank.deposit', { amount: 50 }); // typed: { cash, bank }
msix.on('wallet.changed', (w) => render(w.cash, w.bank));
msix.on('runtime.world_lost', () => resetDrafts());
```

Notes:
- **Replies.** Every call goes to the SixM server through the player's own connection and is answered by the real services. Errors arrive as rejected promises with a `code` (`invalid_params`, `not_found`, `permission_denied`, `server_unavailable`, …).
- **Events.**
  - The server's events reach every open interface granted them.
  - An event carrying `"resource": "<id>"` reaches only that resource.
  - An event that arrives truncated is dropped, never delivered in part.
  - C009 sends a state too large for a notice as `<name>.too_large` with empty data: call the matching method to read it instead.
- **Size limits and paging.** Every reply and event fits one 4096-byte record and arrives whole.
  - **Paged lists:** `inventory.list`, `characters.list` and `bank.payees` come in pages. Pass `{ cursor, limit }` and call again with `cursor: next_cursor` until it is null. On `cursor_expired`, start again from the first page.
  - **Events and summaries carry a first page:** `inventory.changed` and `bank.summary`'s payees are the first page. Follow `next_cursor` / `payees_next_cursor` for the rest.
  - **Oversized replies:** a reply that cannot fit is refused with `too_large`.
- **The game's own events.** `runtime.world_lost` (loading, reload, quit to menu: menus close, HUDs hide) and `runtime.world_ready`.
- **Gameplay changes** (respawn, garage, purchases) go through server resources and their player commands, not new UI methods (C009).

## Input, focus and controllers

- **Opening a menu** (a panel or full-screen interface) takes the mouse and keyboard from the game and focuses your page. Esc, the controller's B, View or Menu button, or `msix.ui.close()` closes it. The game then gets its input back.
- **Controllers.** While a menu is open, the controller drives the page through keys:

  | Controller | Key |
  |---|---|
  | D-pad or left stick | Arrows (repeat) |
  | A | Enter |
  | B | Esc |
  | X | Space |
  | LB / RB | Shift+Tab / Tab |
  | LT / RT | Page Up / Page Down |

  Tab order is the only navigation every page gets. Make your controls reachable with Tab, and handle the arrow keys yourself if you want grid navigation (inventories, phones). Don't also read `navigator.getGamepads()`: the pad would act twice.
- **HUDs** never receive input.
- **Cursor.** CSS cursors are shown over your interface.

## Resolution and scaling

- **Display scale.** The game window's DPI sets the display scale (Windows' scaling). Your page lays out in CSS pixels and renders sharp at any scale: a 980×620 panel is 1470×930 physical pixels at 150%.
- **Resizing.** When the game window changes size or display, interfaces are resized and re-laid out.
- **Screen modes.** Interfaces appear over games running windowed or borderless. Exclusive full-screen bypasses desktop composition, and nothing can appear over it.

## Lifetime, crashes and performance

- **UI hosts.** Each community resource runs in its own UI host: its own processes, AppContainer, private desktop and job.
  - If your interface crashes, only its host restarts, and its views reopen.
  - If the host fails repeatedly, it stops.
  - The HUD and other interfaces are unaffected.
- **Idle stop.** Menu hosts start when first opened and stop after two minutes with nothing open, which gives back their memory. HUDs run for the whole session.
- **Drawing cost.** The game redraws only when a page changes, so a static HUD costs almost nothing. Avoid animations that never stop.

## Trying an interface

Install it under `build-c010/Release/ui_host/ui/<id>/` and start a SixM server. Then show the UI over any windowed program, for example the stand-in game window SynthApp:

```powershell
$game = Start-Process "..\msix\build\runtime-cef\bin\Release\msix_rt_synthapp.exe" -ArgumentList "--gpu --size 1280x720" -PassThru
build-c010\Release\sixm-client.exe --port 30120 --login synthetic:dev --ui-overlay $game.Id
```

The client logs:
- which resources it found, and their trust domains (`UI resources: …`);
- manifests it refused;
- grants it did not give;
- every refused call (`permission denied: <resource> called "<method>"`).

An interface without a hotkey is opened by the game (`GameUi::toggle`).

Not yet available:
- opening one interface from another, through msix_ui's `ui.open` permission;
- a server-side way for resources to open interfaces;
- a developer console.


### Loading and spawn notices

On a server requiring runtime readiness, an already open resource can subscribe to `session.loading` and `session.spawned` by granting `app.events:session.loading` and `app.events:session.spawned` in its manifest. Each notice describes the viewer’s own session. The loading event repeats while the server waits. The spawn event fires when the server creates the selected character’s network entity. An interface opened later can miss the event. The join console provides the fallback during browser startup or world loss.

```js
msix.on('session.loading', ({server, message, phase}) => {
  document.querySelector('#server').textContent = server;
  document.querySelector('#description').textContent = message;
  document.querySelector('#phase').textContent = phase;
});
msix.on('session.spawned', ({entity}) => {
  document.querySelector('#phase').textContent = 'Joined as entity ' + entity;
});
```
