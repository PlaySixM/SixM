# VISE in SixM: the stream seam

The game module's stream seam (server-sent game content, `docs/developers/STREAM_CONTENT.md`) is ported from VISE's
`vise-vfs` plugin, the loose-file streaming loader for GTA VI 1.0.2.1.

## Dependency record

| | |
|---|---|
| Upstream | https://github.com/letilav0/VISE |
| Version | commit `33ab404` (shallow clone read on 17 December 2026; source only, no VISE binary was run) |
| Licence | MIT, Copyright (c) 2026 letilav0, [LICENSE](LICENSE) (upstream's file, unchanged). The package ships it as `notices/VISE-MIT.txt`. |
| Not taken | The Python tools themselves (never run; ported), Layer 1 (`fiDevice::GetDevice` loose data files), the `mods/stream` folder scan, the animation and map file checks, the menu, hot rescan, the Luau runtime. SixM's list comes from the SixM client for one game process, never from a folder scan. |

## What SixM took

Each adapted file says so in its header comment.

| SixM file | From VISE | Changed for SixM |
|---|---|---|
| `adapters/larp/stream_router.hpp` | `plugins/vise-vfs/src/stream_index.hpp`: `StreamRouter` (bind, mount intercept, reconcile), `plan_stream_sync`, `matches_map_override`, `request_registered_map_types`, the file type ids and invalid values | one list per session (generation), set by the client's list; a file may replace a stock file only when the list says so (the server's `[stream] replace`), and a new name never touches a stock one; replacements are never registered early |
| `adapters/larp/stream_seam.cpp` | `plugins/vise-vfs/src/stream_hook.cpp` (the 1.0.2.1 fingerprint and addresses, the `RegisterStreamingFile` detour, its trampoline and unwind data, the RawStreamer / fiCollection / streaming module calls), `readable_regions.hpp`, `core/src/hook_memory.cpp` (near allocation, the patch), `core/src/thread_suspend.cpp` (other threads suspended, the shared patch lock) | off until a session list exists; the list's files are checked (SHA-256, RSC8 header, path length) before the game sees them; refuses to run beside `vise-vfs.asi`; log lines queued for the script fiber; a probe mode for P0 |
| `tools/content-compiler/src/prop.rs` | `scripts/stream-prop/drawable_write.py` (transplant: vertex parts, octahedral normals, fixed-point positions, clustered index buffers with half-float radii, boxes, LOD distances, graphics relayout), `zdr.py` (drawable walk), `map_types.py` (`make`: one archetype renamed, meta block pointers) | Rust, every donor read bounds checked; the mesh comes from a checked .sxm whose material slot i goes to the donor's shader i; the archetype's guid is derived from `sixm-addon:<name>` |
