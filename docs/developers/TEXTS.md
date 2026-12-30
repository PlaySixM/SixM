# The words on screen, in your language

SixM draws some words in the game itself: who killed you, the microphone state, the race panel, the chat box, door and home prompts. The
resource `online.texts` replaces them. It is in the server package; name your players' language in `gameplay.toml`:

```toml
[resource_config."online.texts"]
language = "it"      # it, es, de, fr, pt, nl
```

The `online` mode starts it, and a server set up before 0.2.46 gets the folder by itself. In any other mode, or with no
mode, copy `presets/freeroam/resources/online.texts` from the server package into `resources/` (a new server has it) and add:

```toml
[resources]
"start+" = ["online.texts"]

[grants]
"online.texts" = ["sixm.ui.send"]
```

Single words are changed with a `texts` table:

```toml
[resource_config."online.texts".texts]
"death.killed" = "{name} ti ha steso"
```

`{name}` in the door and pool hall words is the name of the place. The `door.`, `pool.`, `home.` and `emote.` words need
SixM 0.2.49 on the server and in the game; older games keep them in English.

The words reach a player once their character enters the server. The panel of the join itself (`link.connecting` to
`link.entering`) therefore shows them when SixM reconnects, and in English the first time.

Another language is one more `[languages.xx]` table in its `config.toml`. Words you leave out stay English. Players need
SixM 0.2.46 or newer; older games keep the English words. GTA VI's own texts follow the game's language setting.

From your own script, for one player (permission `sixm.ui.send`): each call replaces all words, an empty table takes
them back.

```lua
msix.ui.send({session = session, name = "online.texts", data = {["death.died"] = "Sei morto", ["mic.talking"] = "PARLI"}})
```

| Key | English |
|---|---|
| `death.killed` | {name} killed you |
| `death.died` | You died |
| `death.respawn` | Respawning at the nearest safe point |
| `mic.talking` | TALKING |
| `mic.muted` | MUTED |
| `mic.none` | NO MIC |
| `mic.off` | VOICE OFF |
| `mic.open` | OPEN MIC |
| `mic.hold` | HOLD {key} |
| `mic.voice` | VOICE |
| `ping.none` | NO REPLY |
| `hint.menu` | SixM Menu |
| `hint.chat` | Chat |
| `hint.players` | Players |
| `hint.talk` | Push to talk |
| `link.connecting` | CONNECTING |
| `link.signin` | SIGNING IN |
| `link.character` | LOADING CHARACTER |
| `link.joining` | JOINING SESSION |
| `link.entering` | ENTERING THE WORLD |
| `link.again` | RECONNECTING |
| `link.again_why` | Connection problem, reconnecting... |
| `link.connected` | CONNECTED |
| `link.lost` | CONNECTION LOST |
| `link.failed` | COULDN'T JOIN |
| `link.lost_why` | The connection to the server was lost. |
| `link.left` | LEFT SIXM ONLINE |
| `link.free_roam` | Loading, or in a story mission? SixM starts in free roam: load a free-roam save and join again. |
| `chat.title` | CHAT |
| `chat.keys` | ENTER SEND   ESC CLOSE |
| `chat.keys_up` | PGDN NEWER   ESC CLOSE |
| `chat.empty` | No messages yet. Say hi! |
| `chat.prompt` | Say something... |
| `chat.newer` | NEWER BELOW |
| `race.players` | PLAYERS |
| `race.starts` | STARTS IN |
| `race.position` | POSITION |
| `race.lap` | LAP |
| `race.checkpoint` | CHECKPOINT |
| `race.time` | TIME |
| `race.best` | BEST LAP |
| `race.go` | GO |
| `race.missed` | MISSED CHECKPOINT |
| `race.back` | Go back to the ~y~checkpoint~s~. |
| `race.results` | RESULTS |
| `race.start` | START |
| `race.finish` | FINISH |
| `race.stop` | Stop here to race |
| `door.enter` | Enter home |
| `door.enter_named` | Enter {name} |
| `door.leave` | Leave home |
| `door.leave_named` | Leave {name} |
| `door.open` | Open door |
| `door.close` | Close door |
| `pool.hall` | Pool hall |
| `pool.go_in` | {name}: go in |
| `pool.entrance` | {name} entrance |
| `home.furnish` | Furnish your home |
| `home.opening` | Opening the editor... |
| `home.floor` | Point at the floor |
| `home.outside` | Outside your home |
| `emote.in_vehicle` | Get out of the vehicle to use an emote |
| `emote.failed` | The game did not play this emote |
| `engine.driver` | Sit in the driver's seat first |
| `engine.failed` | The engine does not start: broken or out of fuel |
