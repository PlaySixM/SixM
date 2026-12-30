# Third-party notices

Code and data in this repository that come from other projects, with their licences. The release package ships each
licence under `notices/`. Projects studied as a design reference only (no code taken) are listed in their own
`third_party/<name>/README.md` too.

| Project | Licence | What SixM uses | Record |
|---|---|---|---|
| IMZ Map Editor 1.0.2 | MIT, Copyright (c) 2026 IMZ | the furniture editor's camera, picking, placement and drag code, and its prop list (SixM Online furniture) | [third_party/imz-map-editor](third_party/imz-map-editor/README.md) |
| Kerosene 0.12.0-alpha | MIT | the SixM Menu (F8), a fork built from Kerosene and our patch; and in this repository, code written after its sources: `adapters/larp/native_cash.hpp`, `face_shape.hpp`, `body_shape.hpp`, `model_looks.hpp`, `piece_looks.hpp`, `heat_records.hpp`, `snow.hpp`, `hero_pose_game.hpp` and `client/voice/ps_mic.hpp` | [third_party/kerosene](third_party/kerosene/README.md) |
| OpenRAGE (commit 5f5c0d5) | MIT, OpenRage contributors | `or-io` in sixm-compile (server-sent game content): GTA VI archives, texture dictionaries, drawables; 83 permissively licensed Rust crates | [third_party/openrage](third_party/openrage/README.md) |
| ViceHook 0.3.2 | MIT, Copyright (c) 2026 Ethan Aldrich; its native tables CC BY 4.0 | the plugin loader the game module and the menu run in, built from ViceHook and our patch | [third_party/vicehook](third_party/vicehook/README.md) |
| VISE (commit 33ab404) | MIT, Copyright (c) 2026 letilav0 | the stream seam of the game module (server-sent game content): the `RegisterStreamingFile` hook and the streaming calls | [third_party/vise](third_party/vise/README.md) |
| gta6-oppressor-mk2 | MIT, Copyright (c) 2026 kotelkonrad | the hoverbike's tuning values and handling rules; no assets | [third_party/gta6-hoverbike](third_party/gta6-hoverbike/README.md) |
| Riptide (commit 024e7193) and VI Emotes | MIT, Copyright (c) 2026 ACDevkit and the Kerosene contributors; Copyright (c) 2026 VI Emotes Contributors | knowledge of the game's animation frame, skeleton and cloth jobs for the hero poses | [third_party/hero-pose](third_party/hero-pose/README.md) |
| VI-Presence (commit 4323322f) | MIT, Copyright (c) IkBrian | the connection to Discord (`client/discord_presence.hpp`) | [third_party/vi-presence](third_party/vi-presence/README.md) |
| Taxi Leonida 1.6.3 | MIT, Copyright (c) 2026 v3ry | fare tiers and prices of `server/examples/online.jobs.taxi` | [third_party/taxi-leonida](third_party/taxi-leonida/README.md) |
| VISE Street Scene 1.3.0 | MIT, Copyright (c) 2026 null-pointer-it | reputation names and thresholds of `server/examples/online.street` | [third_party/vise-street-scene](third_party/vise-street-scene/README.md) |
| Bank Heist Mod | MIT, Copyright (c) 2026 the Bank Heist Mod authors | the approach of `shared/robbery_world.hpp` and `adapters/larp/robbery_world_host.inl` | [third_party/bank-heist-mod](third_party/bank-heist-mod/README.md) |
| Opus | BSD 3-clause | voice chat codec | [third_party/opus/COPYING](third_party/opus/COPYING) |
| Body shape credits | see the file | the creator's body sliders | [third_party/body-shape/CREDITS.md](third_party/body-shape/CREDITS.md) |
| ReVIvedMP | GPL-3.0-or-later | design reference only: no code | [third_party/revivedmp](third_party/revivedmp/README.md) |

Made for SixM, by scripts in this repository: the pictures of `content/own-models` (`tools/arena`, `tools/hoverbike`), the
suit patterns (`tools/heroes`), and the pictures and the sound of the example resources (`tools/stream/make-example-files.py`).

Libraries the build downloads (Lua, toml++, SQLite, OpenSSL, WebView2 SDK and, for `sixm-compile`, Rust crates) are not in
this repository; their licences come with them. MSix lists its own in its `docs/THIRD_PARTY_NOTICES.md`.
