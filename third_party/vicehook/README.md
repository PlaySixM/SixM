# ViceHook in SixM

The SixM game module and the F8 menu run as plugins of [ViceHook](https://github.com/0x000NULL/vicehook) by Ethan Aldrich. SixM uses it with changes, so an unchanged ViceHook does not work.

| | |
|---|---|
| Upstream | https://github.com/0x000NULL/vicehook |
| Version | 0.3.2, commit `10d4c35f53aa0e273ed12e2139699e6cd7b00ed9` (5 December 2026) |
| Licence | MIT, [LICENSE](LICENSE). Upstream's native tables are CC BY 4.0, see its `NOTICE.md`. |
| SixM changes | [sixm-vicehook.patch](sixm-vicehook.patch), one patch on that commit, under the same MIT licence |
| Build input | The patched tree is outside this repository. Make it with `tools/vicehook/Prepare-ViceHook.ps1`. |
| Also needed | The headers of the msix engine (`src/runtime/include`), as `MSIX_C006_INCLUDE_DIR` |

## What SixM changes

| Area | Change |
|---|---|
| Other players | A plugin can reserve, create, move, read and remove characters and vehicles that a server asks for. Each belongs to one ticket and one script, and is removed when it is no longer needed. See `docs/REMOTE_PEDS.md` and `docs/REMOTE_VEHICLES.md` in the patched tree. |
| Own cars | A car a player spawns is theirs: not stolen, no tracker, no immobiliser. |
| Objects | An object can be created without waiting for it. |
| Natives | A plugin can ask how the last native call ended. A call that fails gives the game's script lock back. |
| Overlay | It covers the game window that is in front, also when a PC port puts its own window there. |
| Input | A page on the screen can keep both sticks and triggers from the game. |
| Plugin reload | Refused while SixM is loaded. Restart the game instead. |

No game files are in the patch.
