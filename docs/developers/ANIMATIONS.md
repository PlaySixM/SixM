# Animations for players

`online.social` plays the game's own animations on a player, for everyone near them. Your resource asks with one event;
it needs no permission and no dependency. SixM Online starts `online.social`; on another server copy
`examples/online.social` into `resources/`, start it and grant it what its `resource.toml` asks for.

```lua
msix.emit("online.social.play", {session = session, emote = "mop", seconds = 8, ref = "floor-3"})
msix.emit("online.social.stop", {session = session})   -- ends the one your resource started

msix.on("online.social.state", function(e, info)
  if info.source ~= "online.social" or e.resource ~= msix.resource.id then return end
  if e.ref == "floor-3" and e.state == "ended" and e.why == "time" then pay_for_the_floor(e.session) end
end)
```

`seconds` is optional (1-3600): without it the animation plays until it is stopped or the player leaves it.
`e.state` is `playing`, `refused` or `ended`.

| `e.why` | Means |
|---|---|
| `time` | It ran its full length |
| `walked off`, `cancelled in game`, `in a vehicle` | The player left it: do not pay for the work |
| `stopped`, `replaced` | You or the player ended it, or another animation started |
| `left`, `gone`, `new body` | The player is no longer there |
| `moving`, `vehicle`, `not-ready` | Refused: they must stand still, on foot, in the world |
| `unknown`, `too-fast` | Refused: no such animation here, or two for one player within half a second |

The animations are the `[[emotes]]` in `online.social`'s `config.toml`. What a character holds comes with them.

| For | `emote` |
|---|---|
| Fun | `dance`, `dance_techno`, `dance_rock`, `dance_latin`, `cheer`, `smoke`, `drink`, `eat`, `selfie`, `yoga` |
| Standing about | `arms_crossed`, `wait`, `lean`, `guard`, `phone`, `read`, `map`, `exhausted`, `sit`, `sleep` |
| Work | `mop`, `sweep`, `rake`, `leaf_blower`, `weld`, `hammer`, `drill`, `inspect`, `clipboard`, `notebook`, `tablet` |
| Outdoors | `photo`, `binoculars`, `fish` |

Players can use all of them with `/emote <id>`. `players = false` on an entry keeps it for resources (being cuffed, for
example). Add your own with the hash of any of the game's scenarios. Some were made for men only; the config says which.

An animation is only a look. Decide money and items on the server from your own rules, as with any other event.
