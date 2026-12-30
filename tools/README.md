# Tools

You need none of these to run a server or write a script. Each file says at its top how to use it.

| Folder | What it does |
| --- | --- |
| [`gamedata/`](gamedata/README.md) | Fills the empty game lists from your own copy of the game |
| `content/` | Builds and checks a resource that only holds content |
| `content-compiler/` | Prepares models and sounds of a server for the player's game (Rust) |
| `stream/` | Makes the pictures and the sound of `example.stream` |
| `auth-dev/` | A stand-in for the account service's signing side, for tests |
| `diagnostics/` | The list of error codes, and the page that is made from it |
| `netbench/`, `perf/` | Made-up players that load your own server; CPU use of client and server |
| `hud-preview/`, `menu-preview/` | Draw the pages and the F8 menu without the game |
| `vicehook/`, `menu/` | Get public ViceHook and Kerosene and put our changes on them |
| `hoverbike/`, `arena/`, `heroes/` | Build our own models and sounds from scripts |
| `creator/`, `data/` | Make the lists of the character creator and the street races from your own game lists |
| `freeroam/` | Adds the Online tab to the game's pause map |
