# SixM Menu (F8)

F8 opens SixM's in-game menu. It replaces the old F8 overlay page. The menu is Kerosene's (MIT), drawn in the game through ViceHook with Kerosene's look, pages and controls. SixM builds it as its own plugin, `SixMMenu.asi`, beside `sixm-larp-callback.asi`. [What SixM changes and why](../third_party/kerosene/README.md)

- **Vehicles.** Spawner > Vehicle Spawner lists the server's catalogue. The server spawns the vehicle, so every player sees it. Each player has one vehicle, and a new one replaces the last. Vehicle > Instant Repair, Lock Your Vehicle, Unlock Your Vehicle and Delete Current Vehicle act on that vehicle through the server.
- **Shown N/A, with the reason.** The server owns these: World > Time & Weather and the population rows, and Player > Wardrobe, Model Changer and Swap Character. NPC Inspector and Mission are N/A too.
- **Local only.** Everything else acts on your game only: god mode, wanted level, heat, weapons, teleports, noclip, animations, paint and Visuals.
- **Online > Players** lists everyone on the server with their voice and ping. **Waypoint to Nearest Player** (first row) sets the GPS to the nearest other player and says who and how far. Select a player for their page: Ping and Voice, **Set Waypoint** (any distance), **Teleport to Player**, **Spectate** (Backspace or Stop Spectating ends it) and **Block Teleports** (on: they can never teleport to you or spectate you; your list shows "Teleports blocked" on their row). See Player actions for the server's rules and settings.
- **Online > Apartments** (SixM Online) lists the server's apartments with their area, tier and price. Select one to live there. You join SixM Online at your apartment's door and come back there after a death (not in a race or mission). Start at Home off starts you at the marina instead; the answer to a move names where you start next. GPS Route Home sets a route to your door. Inviting players, the doorbell, Start Inside and Leave Apartment are server methods (`online.homes.*`, Apartments) for apartments with a measured inside; none is measured yet, so the page does not show them.
- **Online > Emotes & Name Tags** (SixM Online): Dance (four styles), Smoke, Drink, Cheer and Arms Crossed ask the server (`online.social.emote`), which plays the emote on you for everyone near you; Stop Emote ends it. Show Name Tags hides the names above other players on your game (the game module's `SocialPrefs` record). See Name tags and emotes.
- **Online > Personal Vehicle** (SixM Online): Register This Vehicle, Request Personal Vehicle and Release Vehicle. See Apartments and personal vehicle.
- **Online > Missions** (SixM Online): the server's co-op missions; Start or Join a lobby, Ready, Leave Mission (`online.missions.*`). See Co-op missions.
- **Online > Pool** (SixM Online): 8-ball at the table you stand at: Play Here, Aim, Power, Spin, Shoot, Table Camera, Leave Table (`online.pool.*`). See Pool.
- **Online > Minigolf** (SixM Online): Play Minigolf (join the nearest course's lobby, or a GPS route to it), Start Minigolf Now, Leave Minigolf (`online.minigolf.*`). See Minigolf.
- **Online > Character > Edit Appearance** (SixM Online): Body, Group, Face, Outfit, Body Fat, Muscle, Body Type, Body Parts, Face Shape, Own Body, Camera, Rotate, Save, Discard Changes. Back and closing the menu keep a changed look: it is saved like Save ("Appearance saved" once the server has it); with no change the creator closes as you were. Discard Changes puts back the look the page opened with. The Outfit (one of the person's own looks), Body Fat, Muscle, the body type (Own Build, Slim, Athletic, Muscular, Heavy, Curvy, Stocky, Custom), the per-part sliders (Body Parts page) and the face shape (Face Shape page: jaw, chin, cheekbones, head, eyes, ears, neck) are kept with the look and drawn on every player. The face shape shows up close: from further away the game draws a simpler head without those bones. Delete resets the highlighted row.
- **Settings > Voice** sets voice mode, the push-to-talk key or pad buttons, the microphone, the speakers, the two volumes and the open-mic threshold for SixM's voice chat. The SixM client keeps them.

## Controller

| Action | PlayStation | Xbox |
|---|---|---|
| Open or close the menu by default | R1 + D-pad left | RB + D-pad left |
| Navigate or adjust a value | D-pad | D-pad |
| Select or go back | Cross or Circle | A or B |
| Previous or next creator tab | L1 or R1 | LB or RB |
| Randomise the highlighted option | Square | X |
| Toggle a clothing slot | Triangle | Y |

Change the shortcut in **Launcher → Controls → SixM Menu**. Hold two buttons on
one controller together, then release. Changes take effect next launch.

On hosts that can keep analogue input out of gameplay, open the menu with
the controller and centre both sticks. The left stick navigates. In the
character editor the right stick turns the camera and the triggers zoom.
Use the D-pad and the editor's camera rows on other hosts. Server menu policy
still applies. These controls cover SixM's native menu. Individual server
pages can have different controls.

## Build

```powershell
powershell -NoProfile -File tools/menu/Prepare-KeroseneFork.ps1 -Destination ..\Kerosene-SixM
cmake -S . -B build-menu <your usual options> -DSIXM_MENU_SOURCE=<that folder>
cmake --build build-menu --config Release --target sixm-menu sixm-larp-callback sixm-client menu-tests
ctest --test-dir build-menu -C Release -R "^menu-"
```

`SixMMenu.asi` builds only together with the ViceHook callback module (`SIXM_VICEHOOK_SDK`).

## The client link and the voice records

`adapters/larp/menu_mailbox.hpp` defines the records.

- **Vehicle actions.** The network client owns `MenuRequest` and `MenuResult` for each admission (`client/menu_mailbox.hpp`). The menu writes one request per selection. The client sends the matching `online.freeroam.*` call on its own connection and writes back the server's answer, which the menu shows as a notification. A request needs a fresh stamp and the live connection id, and each serial is sent only once.
- **Apartments and personal vehicle.** Online > Apartments and Personal Vehicle post the same requests (`online.home.get`, `.move`, `.spawn`, `.route`; `online.garage.get`, `.register`, `.request`, `.release`). The client writes the server's answers to `MenuOnline` (client-owned: the apartment rows and the personal vehicle with its saved slots), and the pages show that. For Register This Vehicle the menu first writes `MenuVehicleLook` (the car's paint and part slots, with the request's serial); the client sends those slots with that request only.
- **Player actions.** Online > Players > a player. The list's rows carry each player's session (`MenuPlayers` version 2). Set Waypoint and Waypoint to Nearest Player read the player blips (`online.social`'s layer `players`) from the client's presentation record and set the game's waypoint in the menu; without a blip they post `playerWaypoint` / `nearestWaypoint` (`online.players.waypoint`). Teleport to Player (`playerTeleport`), Spectate (`playerSpectate`, `spectateStop`) and Block Teleports (`blockPlayer`, `unblockPlayer`; each row's `blocked`) always go to the server; the game module does the placement and the camera from the server's `online.player.*` events (presentation record version 14). The menu reads whom you spectate from the same record: Stop Spectating rows, and Backspace with the menu closed. Refusals show the server's sentence without its code.
- **The server's menu policy (0.2.43).** [Menu policy](developers/MENU_POLICY.md). The client keeps the server's `player.menu` event in `MenuPolicy` (client-owned, per admission; kept by the client if it comes before the mailbox binds). Every 250 ms the menu reads it: the pages, links and rows of a blocked feature (`menu::policy` in `menu_bridge.hpp`: pages by image id or title, the pages without an image id only they lead to, single rows such as God Mode, Teleport to Player and Spectate) get a LOCKED badge and "Disabled on this server."; a toggle of theirs that was on is switched off with its own change code; their hotkeys do nothing (the fork's `hotkeyPressed` asks `sixm_menu::hotkeyBlocked`); their server requests are not posted. A dynamic page is locked after each rebuild (`sixm_menu::pageBuilt`). With the menu off, F8 opens nothing (`sixm_menu::mayOpen`) and a toast says "The menu is turned off on this server" once per admission. A locked press or hotkey posts `blockedFeature` (`sixm.menu.blocked {feature}`) at most once every 2 s per feature, so the server's resources hear of it. No record, a stale one or single player: every row as before.
- **Voice settings.** Settings > Voice uses the voice chat's own records in `shared/voice_settings.hpp`; it keeps none of its own. The network client owns both mappings and the settings file (`voice.cfg`).
  - **Status (client → menu):** the menu reads `voice::StatusRecord` (`VoiceStatus`): the settings in effect, the devices the client can use, the microphone level and whether the server has voice. A status older than 2 seconds means no client, and the page then only says to join a server.
  - **Settings (menu → client):** a change becomes a `voice::SettingsRecord` (`VoiceSettings`) with a serial newer than the status's `settingsSerial`. The client sanitizes and applies it.
  - **Rows:** mode, push-to-talk key or pad buttons (LT and RT aren't allowed), microphone, speakers, both volumes, the open-mic threshold, a microphone level meter and the server's voice range.

## How to test it in game (owner)

Nothing has been run in the game yet: these steps are the first check.

1. Build as above. Copy `build-menu/Release/SixMMenu.asi` into the Larp profile's `mods` folder, next to `sixm-larp-callback.asi` and `ViceHook.dll`, and the fork's `data` folder (without `pricedown` and `banner.png`) as `mods\SixMMenu`. The release package does both: `Start-VisibleGame.ps1` installs `SixMMenu.asi` and the files `SixMMenu-data.json` lists.
2. Start the game and join a SixM server as usual. A corner notification should say "SixM Menu ready: F8 opens the menu". `ViceHook.log` should have `[SixM Menu] ... ready` and `vehicles: 318 models of the SixM server's catalogue`.
3. **Look and keys.** Press F8. The SIXM header and Kerosene's pages should appear. Arrow keys and Enter navigate, Backspace goes back, F8 closes. On a pad, RB + d-pad left opens it. F2 to F6 should still open SixM's own pages. The old overlay F8 page must not appear.
4. **Vehicles.** Spawner > Vehicle Spawner > Sports > any car. Check:
   - A notification says "asking the SixM server", then "Vehicle spawned".
   - A second player sees the car.
   - Spawning another car replaces the first one.
   - Vehicle > Lock Your Vehicle stops the second player getting in, and Unlock lets them in again.
   - Delete Current Vehicle removes the car for both players.
   - Instant Repair twice within 15 seconds: the second one shows the server's "wait" message.
5. **Without a server.** Before joining, or after leaving, choose a vehicle. The menu should say to join a SixM server first. The Sandbox's Car Rain should say that only you would see the vehicle, and spawn nothing.
6. **Server-owned rows.** World > Time & Weather, Player > Wardrobe and Player > Model Changer show N/A. Each says why when you select it.
7. **Local options.** Player > God Mode, Wanted Level > Clear, Weapons > a weapon and Teleport > Waypoint should work as in Kerosene.
8. **Voice** (needs the voice chat build of the client). Before joining, Settings > Voice says to join a server. After joining:
   - **Key and devices:** press the key row and then a key, and choose a microphone and speakers. The client's `voice.cfg` and its `voice_settings` log line should show the new values, and they stay after a restart.
   - **Level meter:** Microphone Level should move when you speak.

9. **Apartments** (a SixM Online server). Online > Apartments lists five apartments; three say Soon (their street doors are not measured). A new character joins at its apartment's door. Select the other starter: the notification says you moved and start there next time, and the map's home blip moves. Start at Home off: the next join is at the marina; on: the door again. Die outside a race: you come back at your door. GPS Route Home sets a route and clears at the door.
10. **Personal vehicle.** Spawn a car, paint it in the Mod Shop, drive it, then Online > Personal Vehicle > Register This Vehicle. The answer names the car and how many paint and part slots were saved (`ViceHook.log`: `sixm: personal vehicle ... slots read`). Request Personal Vehicle: the car appears beside you with a personal-vehicle blip; get in and the saved paint goes on ("paint and parts are on"). Leave the server and join again: the car is parked near your door. Destroy it, then Request again: insurance replaces it. Release Vehicle (twice): the blip goes.

11. **Player actions** (two players, A and B, far apart, e.g. A at the marina and B across the map). See the list in Player actions.

Report what differs, with `ViceHook.log` (lines starting `[SixM Menu]`) and the client's log (`online.freeroam` lines).

## Known limits

- In some Larp builds, F8 is also Larp's vehicle camera auto-center (Kerosene's note). The owner chose F8. Choose another key in Settings > Hotkeys if both fire.
- Shift+F8 is still the SixM module's pose capture key. Pressing it also toggles the menu.
- The server spawns plain vehicles. Kerosene's versions (police and taxi presets) and Saved Vehicles' paint and parts are not sent. Since 0.2.43 the server sends every SixM car's look (`vehicle.look`, [Vehicles](VEHICLES.md#paint-and-parts-one-look-per-car-0243)) and every player's game fits its paint and parts slots, a personal vehicle's saved paint included; a preset (police or taxi version) still shows only in the game that applied it. In-game check pending.
- The release package ships `SixMMenu.asi` and its data (`SixMMenu-data/`, listed in `SixMMenu-data.json`), both pinned by the runtime manifest. It ships no Pricedown letters and no Kerosene banner: [third_party/kerosene/README.md](../third_party/kerosene/README.md).
