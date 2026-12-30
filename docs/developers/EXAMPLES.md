# Example resources

Each example is a complete resource with tests. Run the tests with
`sixm-server --test-resource server/examples/<id>`. To try one on your server, copy its folder into
`resources/`, add its `[grants]` (and `[player_commands]`) lines from its `resource.toml`, and
`resource ensure <id>`.

| Resource | Shows | Tests |
|---|---|---|
| [example.jobs](../../server/examples/example.jobs) | A courier job: player commands, a timer that checks the server's positions, salaries with a request key per payment, the store, UI events, session events, an export | 6 |
| [example.shop](../../server/examples/example.shop) | A shop with a page: UI methods (catalog, buy), refusals as page codes, the gameplay shop service, a daily limit in the store, a UI event, a dependency | 6 |
| [example.race](../../server/examples/example.race) | A checkpoint time trial: countdown, checkpoints in order, split times, personal bests and a leaderboard in the store, abandon on leave, time-out and disconnect | 8 |
| [example.chase](../../server/examples/example.chase) | A stolen car to catch: a driver who flees from the player ([NPC_DRIVERS.md](NPC_DRIVERS.md)) | 4 |
| [example.hoverbike](../../server/examples/example.hoverbike) | A flying hoverbike on a command, replacing the player's old one, and a refill ([HOVERBIKE.md](HOVERBIKE.md)) | (end-to-end test) |
| [roleplay.core](../../server/examples/roleplay.core), [roleplay.chat](../../server/examples/roleplay.chat), [roleplay.jobs](../../server/examples/roleplay.jobs) | The roleplay mode's base: money and `/pay`, configurable chat channels with ranges, jobs with grades and duty ([Roleplay](ROLEPLAY.md)) | 7, 8, 6 |
| [roleplay.radio](../../server/examples/roleplay.radio) | A radio channel for every job on duty ([Radio channels and calls](VOICE_CHANNELS.md)) | 5 |
| [example.board](../../server/examples/example.board) | A message board pages use: methods, events to everyone, paging through the store | (end-to-end test) |

The resources the SixM Online server runs are larger examples: `online.chat` (lobby chat and player
list), `online.races`, `online.missions` (data-driven co-op missions with a lobby, player caps and capped rewards),
`online.activities`, `vehicles.freeroam`, `online.freeroam`.

## example.jobs

```text
/job-start     start a shift: drive to the first stop
/job-status    the next stop and deliveries so far
/job-quit      end the shift
```

Every `check_ms` the resource reads each courier's position with `msix.world.player_pose`. At a
stop it pays with `msix.economy.grant` (a `request_key` per delivery, so a retry never pays twice),
counts the delivery in the store and sends `example.jobs.delivered` to the player's pages. A shift
ends on `/job-quit`, after `max_shift_s`, or when the character leaves
(`session.character_deactivated`). Other resources read a character's total with the
`deliveries` export.

The stops in `config.toml` are placeholders: replace them with places on your map.
`economy.admin` creates money; grant it only to resources you trust.

## example.shop

The page (`ui/shop`) lists the shop's items with the player's cash and buys with one click. The
resource defines the shop with the gameplay shop service, so a purchase is one transaction:
payment, stock and item. Refusals (`insufficient_funds`, `daily_limit`, `out_of_stock`, `capacity`,
`no_character`, `invalid_params`) reach the page as codes. The
[UI guide](UI_RESOURCES_GUIDE.md) walks through it.

## example.race

```text
/race-start    a countdown, then race through the checkpoints in order
/race-leave    give up
/race-top      the leaderboard
```

Checkpoints count only after the countdown and only in order. The finish time comes from
`msix.time.now_ms`. Each character's best time and the top 10 are kept in the store, so they
survive restarts. Pages receive `example.race.countdown`, `go`, `checkpoint` (with the next
checkpoint's position), `finished` and `abandoned`.
