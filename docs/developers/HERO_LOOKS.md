# Hero looks (after 0.2.46)

What SixM Heroes wear, how a server gives it, and what is planned for own costumes, a cape and effects. Nobody has seen any of it
in the game yet: the tests are marked **game test**.

## Costumes

Pieces of the game's own clothing over the body a player already has. The body, the face and the hair stay theirs.

| Hero | Powers | Moves like | Men and women wear | Trail |
|---|---|---|---|---|
| Skyward | flight, jump | light and fast, flat in the air | sky-blue race suit, sports gloves, grey boots, aqua visor | storm |
| Titan | strength, jump | heavy, stays on the ground | dark red race suit, gloves, black boots, bare face | ember |
| Emberline | flight, heat vision, jump | upright in the air, holds a place and burns | coral race suit, gloves, black boots, red and black visor | ember |
| Paragon | everything | between the two | charcoal race suit, gloves, black boots, yellow visor | sky |
| The hexlord (last in config.toml) | flight, strength, bolt, ward, cage, gate, storm, banish | upright, arms low | green hoodie, grey trousers and boots, sports gloves, metallic hockey mask | none, a green glow |

No emblem and no cape. The hexlord's clothes are the nearest pieces the game has: it has no cloak, no plate armour and no metal face.

`powers.freeroam` gives them. In `config.toml` (or `[resource_config."powers.freeroam"]`):

```toml
costumes = true          # false on a server whose own clothes system sends online.look (online.creator)
costume = "men"          # before a player picks one: "men", "women", "own"

[[heroes]]
id = "skyward"
men = {coveralls = "0CAF03B6", gloves = "C38A5104", shoes = "0284D4C7", glasses = "B054F163"}
women = {coveralls = "2016B0DB", gloves = "CE56A329", shoes = "E3231E16", glasses = "AF02F583"}
```

A player picks men's, women's or their own clothes on the hero page or with `/hero men|women|own`. The other clothes come off
under a costume. The costume stays on while the powers are off. Someone who takes it off gets `[own_clothes]`.

What goes over the wire is what the character creator uses: `online.look` to the player, `online.outfits` to everybody else
(with `outfit = ""`: pieces alone, over the body they have). A client without the powers capability is told nothing.

### Clothes from a kit

The suits and gloves are not in the game's clothing catalogue. They belong to a person of the game who races, and the game
knows them only while that person's kit is loaded. SixM asks for the kit and keeps asking every 3 s while somebody wears a
piece of it (`adapters/larp/kit_pieces.hpp`, `KitPins`). Kerosene (MIT) found this way and uses it in its Wardrobe.

- The kit clothes go on first. Only then do the player's own come off. If a kit does not come within 10 s, or the suit is for the
  other body, the player keeps their own clothes.
- The kits hold one suit in seven colours for each body: blue, dark red, yellow, coral, green and charcoal for both, a second blue for men and off-white for women.
- ViceHook.log: `SixM pieces: the player: 0CAF03B6 Race Suit / Sky Blue on after N ms`, or `not put on: the kit it comes from didn't load`.

## Own costume

The suit has no picture of its colours. It has a map (1024x512) that says which layer each spot is: the item's colour, black or
white. So a new costume is a new map, and every colour of the suit gets it.

`tools/heroes/suit_pattern.py` draws ours (white wings front and back, dark flanks, gauntlets) from rules in the body's own
space; `tools/heroes/pattern` holds the two maps and `recipe.json`, which map of the game each one replaces. All of it is ours.

| | |
|---|---|
| Works offline | the maps go into a copy of the player's own texture pack and come back the same, every spot, for both bodies |
| **Game test** | the pack is served from `mods\sixm`, and the suit shows our pattern on every client |
| Missing | the launcher part: rebuild the pack (0.95 GB) from the player's own copy, check it, place it. Never send the pack |
| Costs | the people of the game who race wear the pattern too: it replaces a map, it does not add a suit |

A wholly new suit or mesh needs a record in a kit and a new drawable in the game's archives. SixM cannot do that today:
stream content (`.sxm`) makes props, not clothes.

## Cape

| | For | Against |
|---|---|---|
| Own cape, own cloth | our shape and colour, moves with the flight, nothing sent | needs a mesh that changes every frame; stream models cannot |
| The game's unused cape (`capehero_mr1_000_large_ws00_full`) | already in every copy, 1.44 m long, made for the body | men's only; no item, no weights and no cloth data found: it would be a stiff board, and nothing can wear it without a new kit record |
| The game's cloth (robes, coats, towels, bed sheets) | moves by itself | robes and coats hide the suit; a sheet prop hangs from one point |
| None | works now, reads less like Superman | less drama in flight |

**Recommendation: no cape in the first release.** The suits, trails and effects carry it. Own cloth is the one to build later.

`shared/hero_cape.hpp` is that cloth, ready and tested without the game (`hero-cape-tests`): 11 x 15 points held at the
shoulders, pushed out of the back, arms and legs, blown by the flight, in steps of 1/120 s. Every client works it out from the
body it draws. From 20 to 144 frames a second it never enters the body shapes and stretches under 10 %. One cape costs about
0.23 ms a frame at 60 fps, so the nearest three get it. It does not collide with itself. Next: a draw route for a mesh that
changes every frame. Without one there is no cape.

## Effects

### What the game has

| | Names | Known from |
|---|---|---|
| In use | `veh_engine_smoke_plane_jet`, `ent_amb_fire_sparkler`, `ent_amb_electric_crackle`, `ent_amb_scrape_sparks_loop`, `veh_engine_fire_wrecked_plume`, `exp_air_grenade` | the powers |
| Start in the game | `veh_air_downwash_dirt`, `ent_amb_wind_dust_lrg`, `ent_amb_smoke_factory_generic`, `veh_exhaust_industrial_stack`, `veh_engine_smoke_plane`, `_plane_prop`, `_plane_jet_fighter`, `_heli`, `ent_amb_electric_sparks_lrg`, `ent_anm_electric_sparks_burst_loop`, `ent_amb_fire_flare`, `_torch`, `_bonfire` | Kerosene's tests |
| In the game's vehicle data, never started | `veh_air_downwash`, `_sand`, `_grass`, `_foliage`, `_water`, `_wet`; `veh_plane_wing_vapor`, `veh_plane_wingtip`, `veh_plane_afterburner`, `veh_splash_trail`, `veh_debris_trail`, `veh_exhaust_nitrous` | names matched by hash |
| Do not start | `ent_brk_electric_spark`, `ent_brk_electric_sparking_loop`, `ent_sht_electric_sparks`, `exp_air_flashbang`, `ent_amb_smoke_factory_stack_haze_lrg` | Kerosene's tests |
| Camera shake | `JOLT_SHAKE` only. LARGE, MEDIUM, SMALL and GRENADE_EXPLOSION_SHAKE, ROAD_VIBRATION, HAND, VIBRATE, DRUNK and SKY_DIVING moved it under 0.1 degrees | Kerosene's tests |
| Sounds | no name of a game sound is known to play. Ours: `tools/heroes/make_sounds.py` (takeoff, boom, landing, wind, beam), for `msix.sound.play` | |

All are in the asset `core`, which is always loaded. An effect that does not start returns 0: try the second name.

### Proposal

Times from the moment the power starts. Everybody sees the effects; shake and field of view are the player's own.

| Moment | Effect | Sound | Camera |
|---|---|---|---|
| Take-off | 0-0.6 s: 6 `veh_air_downwash_dirt` in a ring 0.6 m out, growing to 2.5 m, scale 0.5 to 0.2; over water `_water` | `takeoff` at 0, 40 m | `JOLT_SHAKE` 0.25; view +4 degrees in 0.3 s, back in 0.5 s |
| Flight | the hero's trail from 12 m/s; from 45 m/s `veh_plane_wingtip` on both hands (else `ent_amb_electric_crackle`, scale 0.2) | `wind` loop, only for the player: volume (speed / 80) squared | view +0.25 degrees for every m/s over 20, at most +15 |
| Low over water, under 4 m, over 20 m/s | `veh_air_downwash_water` below, every 0.15 s | | |
| Boost | 0-0.35 s: `veh_plane_wing_vapor` round the chest (else a ring of 8 `ent_amb_smoke_factory_generic`, 0.4 to 3 m, left behind); trail 1.6 times as big for 1 s | `boom` at 0.05 s, 200 m; again after 4 s at the earliest | `JOLT_SHAKE` 0.6; view +10 degrees in 0.15 s, then the flight's |
| Brake | 0-0.4 s: `ent_amb_wind_dust_lrg` in front, only within 6 m of the ground | | view back in 0.6 s |
| Soft landing | 0-0.4 s: 4 `veh_air_downwash_dirt`, scale 0.3 | `landing`, volume 0.3 | none |
| Slam | at the hit `exp_air_grenade` 0.6 (now); 0-0.8 s: 10 `veh_air_downwash_dirt` growing to 8 m; 0-1.5 s: `ent_amb_wind_dust_lrg` in the middle | `landing`, 80 m | `JOLT_SHAKE` 1.2, less with distance, none beyond 30 m |
| Ground crack | none now: no decal route is proven, and an explosion that leaves a mark hurts | | |
| Heat vision | the eyes glow 0.25 s before the beam: `DRAW_LIGHT_WITH_RANGE` 250, 0.35 m, at the eyes, and the drawn glow (now) | `beam` loop, 40 m | none |
| Super jump | half of the take-off | `takeoff`, volume 0.6 | `JOLT_SHAKE` 0.15 |

Limits: full within 60 m, trail only to 200 m, at most 12 heroes and 12-20 emitters of one effect at a time (more break up into
blobs). `msix.sound.play` allows a resource 10 starts in 5 s, so boom and slam go first. A sound from the server is late by the
player's ping: a sound that must meet the eye (boom, slam) should later be started by the client.
