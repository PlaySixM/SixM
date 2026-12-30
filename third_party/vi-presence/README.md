# VI-Presence (code adapted, MIT)

| | |
| --- | --- |
| Project | VI-Presence, Discord Rich Presence for GTA VI on the VODKA runner |
| Upstream | https://github.com/IkBrian/VI-Presence |
| Licence | MIT (`LICENSE` here is upstream's file, unchanged) |
| Revision used | `main` @ `4323322f09533311b789afef4e6a56374939409b` (shallow clone, 2026-12-17) |

## What SixM took

`client/discord_presence.hpp` adapts its Discord connection: the `\\.\pipe\discord-ipc-N` named pipe, the
8-byte frame header (opcode, length), the handshake with the application id and the SET_ACTIVITY command
(VI-Presence.cpp, Send/Receive/Connect/SendActivity). SixM changed it: every text field is JSON-escaped and cut on a
UTF-8 boundary, reads time out instead of blocking, Discord's rate limit is respected and the activity is cleared on exit.

Not taken: its game memory reads, mission table and character detection. SixM builds what Discord shows from its
own session state and the server's `gameplay.toml [presence]`.
