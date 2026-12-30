# ReVIvedMP (design reference only)

| | |
| --- | --- |
| Project | ReVIvedMP, a GTA VI multiplayer mod, launcher and server |
| Upstream | https://github.com/ReVIvedMP/ReVIved-MP (the code also links github.com/DerpyLeader/ReVIved-MP) |
| Licence | GPL-3.0-or-later (`LICENSE` here is upstream's file, unchanged; `Cargo.toml` declares `GPL-3.0-or-later`) |
| Copyright | "the authors and contributors" (upstream `LEGAL.md`; no named holder). Team per the launcher's Info page: ChoccyMilk (lead), Snotyep, InkyScud, Micro.wav |
| Revision studied | `main` @ `60ea182faa435df8e221008595c40b3746dcb779` (2026-12-09, mod 0.0.91, launcher 3.0.1), shallow clone on 2026-12-14 |
| Also read | Release notes v0.1.18 to v0.1.134 (GitHub releases, text only; no release binary downloaded) |

## What SixM took

Nothing from the source. SixM's Z player list, ping report and voice-state placeholder are SixM's own code,
written from the published behaviour (release notes) and SixM's existing architecture:

- `server/player_status.hpp`, `client/ping_report.hpp`, `adapters/ui/peek_hotkey.hpp`, the `online.chat`
  `player-list` and `voice-state` commands, and the MSix UI `players` page.

The public source predates the player list (0.1.121) and voice chat (0.1.90): those exist only in release binaries,
which SixM did not download or inspect.

## If code is copied later

Copying GPL-3.0-or-later code into SixM makes the combined work subject to GPL-3.0 unless the authors grant SixM a
separate written licence. Before any copy:

1. Get the permission in writing from the ReVIvedMP authors (who, for which files, under which terms) and store it
   in this folder as `PERMISSION.md`.
2. Keep upstream's file headers, add `Portions from ReVIvedMP (GPL-3.0-or-later), commit <sha>` to each copied file,
   and list the files below.
3. Keep upstream's `LEGAL.md` section 10 credits for code that ReVIvedMP itself ported from others (larp / VIctory,
   snotyep/team-workspace), which carry their own GPL terms.

Copied files: none.


