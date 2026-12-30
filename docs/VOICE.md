# Proximity voice

Players near each other hear each other. Closer voices are louder, and voices come from the speaker's side. Each player chooses push-to-talk (default key N), an open microphone or voice off. The HUD shows a microphone that lights up while the player talks. The player list can show who is talking and who is muted.

A script can also give players a radio channel, spoken into with a second key, or connect two of them in a call: [Radio channels and calls](developers/VOICE_CHANNELS.md) (after 0.2.48, not yet heard in the game).


## How it works

```
microphone -> WASAPI (48 kHz) -> gate (push-to-talk / open mic) -> Opus 20 ms, 24 kbit/s
   -> voice record on the existing SixM connection (TLS over TCP)
   -> server: who may hear it? (scope, instance, distance <= range, not muted, listener not behind)
   -> voiceRelay record with distance and pan, to each listener in range
   -> per-speaker jitter buffer -> Opus decode (loss concealment) -> distance gain, stereo pan -> mix -> WASAPI
```

- **Transport.** Audio goes through the server on the connection the player already has. Nothing peer-to-peer, no extra port, nothing to open on a home router.
- **Server.** Relays opaque Opus frames and never decodes audio. It has no audio dependency, so the Linux server is unchanged.
- **Client.** Capture and playback run in the client process (`sixm-client`), not in the game.

## Protocol (minor 2, `voiceCapability` = 256)

The client asks for voice in its hello. The server grants it only when started with `--voice 1`. A side without the capability never sends or receives voice records. A client receiving an unnegotiated voice record treats it as a protocol error.

| Record | Direction | Fields after the kind byte (little-endian) |
|---|---|---|
| `voice` (21) | client → server | session u64, sequence u32, flags u8, count u8, then `count` × (length u16, Opus bytes) |
| `voiceRelay` (22) | server → client | session u64, speaker player u64, speaker entity u64, sequence u32, flags u8, distance u16 (dm), pan i8 (−100 left … 100 right), range u16 (dm), count u8, frames |
| `voiceState` (23) | both | session u64, player u64, entity u64, flags u8, range u16 (dm) |

Frame rules:

- **Frames.** Each is one 20 ms Opus frame at 48 kHz mono: at most 3 per record, 1–400 bytes each.
- **End of a talk spurt.** Flag `voiceEnd` (1) marks the last record of a talk spurt; such a record may carry no frames.
- **Radio.** Flag `voiceRadio` (2), only with `voiceChannelCapability` (`1 << 51`, asked for with voice when the client logs in; granted on a server with gameplay). From a client: said with the radio key. From the server: by a channel or a call, with distance, pan and range 0. The server ignores the flag from a client without the capability and never sends it one.
- **Malformed records.** Too many frames, empty or oversized frames, and truncated records are refused by the decoder.
- **Sequences.** They count frames. A new talk spurt may restart numbering after an end.

`voiceState` flags (`shared/voice_settings.hpp` `PlayerFlag`): talking 1, operatorMuted 2, selfMuted 4, microphone 8, radio 32 (only in a client's own state from the server: its radio key speaks into a channel).

- **From a client** it reports only selfMuted and microphone. The server ignores the other bits.
- **From the server** every voice player learns every voice player's flags once, then only changes.
- **A player who leaves** gets one last record with flags 0 and entity 0.

Pan uses the server frame: heading in degrees clockwise from +y, forward = (sin h, cos h). This matches `shared/vehicle.hpp` and the mock adapter, and is checked in `voice-relay`. That it matches the game's camera-relative left and right in the Larp adapter is an assumption (see unknowns below).

## Server

| Option | Default | Meaning |
|---|---|---|
| `--voice 0\|1` | 0 | Offer proximity voice |
| `--voice-range <m>` | 25 | Hearing range, 1–50 m. Scope enters at 50 m, so the range never exceeds what the server already streams |

Who hears a speaker: every player who negotiated voice, has a character in the world, and has the speaker in scope (`View::visible`) in the same instance, within the speaker's range.

Channels and calls (`server/voice_channels.hpp`): a record of the radio key goes to the members of the speaker's channel instead, and in a call the voice key also reaches the other player; both only to players with a character in the world. The server's own lists decide.

Limits per speaker:

- **Rate.** 60 frames/s with a burst of 30, and 8000 bytes/s with a burst of 8000. Records over either limit are dropped and counted.
- **Slow listeners.** A listener with more than 96 queued records or 48 KiB queued is skipped, so voice never fills a connection's queue. TCP refuses beyond 256 records and would disconnect.

The player list (F8 > Online > Players, the Z list; `online.chat` `player-list`) takes each player's voice from the relay through `msix.players.status` (`voice`: `on`, `off` for voice off, no microphone or operator-muted, `talking`); a player without negotiated voice shows "no voice".

The status query shows `"voice":{"range_m":25}` when voice is on. Counters are printed at shutdown as `{"event":"voice",...}` (`radio_relayed`: of `relayed`, by a channel or a call; `dropped_radio`: radio records without a channel, over four talkers or over the server's budget).

Operator commands are available with gameplay (`--data`) on the console and the management API, with the `players.kick` permission. A player is named by session number or public name.

| Command | Effect |
|---|---|
| `voice status` | Players with voice: range, talking, muted, voice off |
| `voice mute <player>` / `voice unmute <player>` | Stop or resume relaying that player's voice. Everyone sees the mute flag |
| `voice range <player> <m>` | Per-player range, 1–50 m. 0 restores the server default |
| `kick ...` | The existing kick command |

## Client

| Option | Default | Meaning |
|---|---|---|
| `--voice 0\|1` | on with `--larp-pid` or `--ui-overlay`, off headless | Ask for voice |
| `--voice-backend wasapi\|mock` | wasapi | Windows audio, or synthetic audio for tests |
| `--voice-mode ptt\|open\|off` | from settings | Override the settings file (tests) |
| `--voice-settings <file>` | `%LOCALAPPDATA%\SixM\voice.cfg` | Settings file |
| `--voice-radio 0\|1` | 0 | Mock backend: the radio key is held all the time |
| `--voice-channels 0\|1` | 1 | 0: do not ask for channels, like a client up to 0.2.48 (tests) |
| `--voice-tone <Hz>` / `--voice-listen <Hz>` | — | Mock backend: the microphone's tone, and tones the speakers measure (repeatable) |

Push-to-talk reads the key with `GetAsyncKeyState`, only while the game (or this client's overlay) has the foreground. The default key is N (`0x4E`). A controller combination (`ptt_pad`, XInput button bits that must all be held, polled every 20 ms) also talks.

The radio key (`radio_key` in `voice.cfg`, default comma `0xBC`, 0 for none) is read the same way. It works in push-to-talk and open-microphone mode, only while the server says the player has a channel, and has the voice when both keys are held. The same key as push-to-talk means push-to-talk. There is no controller combination for it.

While the player types (the game's chat box, an open page, a text box of the F8 menu), a letter, digit or sign is text: a press of it that begins then does not talk, for either key (`shared/talk_key.hpp`). A key held since before keeps talking. Mouse buttons, F keys, Ctrl, Alt, Caps Lock and controllers always talk. Until 0.2.48 an N typed into the chat opened the microphone.

The PlayStation DualSense and DualSense Edge mic button talks too when `ptt_ps_mic=1` (0.2.43; set in the launcher's Controls page, shown on the F8 Voice Chat page). XInput can't see that button, so `client/voice/ps_mic.hpp` reads it straight from HID: a thread of its own, running only while voice is negotiated, the mode is push-to-talk and the setting is on. It opens Sony `054C` pads `0CE6` and `0DF2` (gamepad collection only) for shared reading with overlapped reads, finds new pads every 2 s, and never writes to them: no output report (the mute light stays as it is) and no feature report. The bit is byte 10 of USB report `0x01` and byte 11 of Bluetooth report `0x31`, mask `0x04`. A Bluetooth pad that nothing has switched to full reports (Steam, SDL and the game layers do) sends only the simple report, which has no mic bit. Several pads count as one button. An unplugged pad is closed with its state, a pad silent for 1 s counts as released, and the reader must confirm "held" every 250 ms, so nothing can leave push-to-talk stuck. A pad hidden by HidHide or held exclusively by DS4Windows can't be read. The client logs `voice_ps_mic` (pads, blocked, simple) when that changes. The DualShock 4's touchpad button is never used.

Audio pipeline:

- **Sending.** Opus VOIP at 24 kbit/s VBR, complexity 5, no FEC and no DTX: TCP delays frames but never loses them, and continuous numbering lets the receiver tell late from lost. Push-to-talk keeps sending for 100 ms after release. The open microphone stays open 300 ms below the threshold (default −40 dBFS).
- **Receiving.**
  - Each speaker starts playing after 60 ms buffered and is capped at 300 ms, dropping the oldest beyond that.
  - When the buffer runs dry, the engine conceals without skipping, so a late frame still plays and the delay absorbs the jitter. After 100 ms of concealment the speaker stops.
  - A real hole (the server dropped a record) is concealed and skipped.
  - Gain is 1 up to 1.5 m and falls as (1 − t)² to 0 at the range. Pan is constant-power, limited to 60 % so no voice sits fully in one ear. A soft limiter keeps many voices from clipping.
- **Logs.** `voice_ready`, `voice_tx`, `voice_rx` (player, talking, distance) and `voice_stats` at exit. `voice_audio` is added with the mock backend.

## Settings and shared state (`shared/voice_settings.hpp`)

- **`Settings`.** Mode, push-to-talk key, controller combination and PlayStation mic button (`pttExtras`, the byte that was `reserved`: `pttPsMic` 1, `pttExtrasKnown` 0x80; a record from an older F8 menu has it 0, and the client then keeps the mic button as it is), input and output volume (0–200 %), open-microphone threshold, radio key (the byte that was `reserved2`; 0 from an older F8 menu: the client keeps the key it has), input and output device (WASAPI endpoint id, empty for the default). The client owns `voice.cfg`, one `key=value` per line; unknown keys are ignored.
- **Menu → client: `SettingsRecord`.** Channel `Local\SixM.Larp.VoiceSettings.v1.<game pid>`, the existing `RecordChannel` pattern. The writer bumps `serial`. The client applies newer serials for its own game, sanitizes the values, saves the file, and reopens devices when a device or the off state changes. In-process writers (the CEF overlay) call `voice::inbox().propose(settings)`.
- **Client → menu, HUD and player list: `StatusRecord`.** Channel `VoiceStatus`, every 100 ms. It carries the settings in effect, the last serial applied, up to 8 input and 8 output devices, the input level, own flags, the range, and up to 32 players with flags, level and distance. A player's flags there add `heard` (16, client-side only): their audio is playing here or a frame arrived in the last 300 ms. The server's `talking` reaches every listener, also out of earshot; name tags show their microphone on `heard` only.
- **HUD.** `sixm.session.changed` carries `"voice":{"available","mode","ptt_key","ptt_pad","ptt_ps_mic","microphone","talking","muted","radio_key","radio","radio_talking","range_m","speaking":[player ids],"muted_players":[...]}`. The HUD panel's microphone (MSix UI branch `sixm-online/voice-ui`) follows it.

## Dependency record: Opus

| | |
|---|---|
| Version | 1.5.2, release archive `opus-1.5.2.tar.gz` |
| Origin | https://downloads.xiph.org/releases/opus/, SHA-256 `65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1` (matches Xiph's `SHA256SUMS.txt`; pinned in CMake) |
| Terms | BSD-3-Clause (Xiph.Org, Skype, Octasic, others) with royalty-free patent licences from Xiph.Org, Microsoft and Broadcom (IETF IPR 1524, 1914, 1526). Text in `third_party/opus/COPYING` |
| Use | Static library in `sixm-client` only (`SIXM_WITH_VOICE`, default on Windows). Built without DRED, OSCE, programs or tests |
| Transitive | None (Opus has no dependencies). WASAPI, MMCSS (`avrt`) and COM (`ole32`) are Windows system libraries |
| Obligations | Reproduce the notice with binaries: the freeroam package copies it to `notices/Opus-BSD.txt` |

Offline builds: `-DSIXM_OPUS_ARCHIVE=<path to the same archive>`. The hash is still checked. A server-only Windows build can skip Opus and the download with `-DSIXM_WITH_VOICE=OFF`; Linux builds leave it off by default.

ReVIvedMP (GPL-3.0) has no voice implementation yet; only a roadmap row names it. Nothing was taken from it, and GPL code cannot go into SixM. FiveM and Mumble were used for architectural comparison only.

## Tests (headless, no microphone)

| Test | What it checks |
|---|---|
| `voice-codec` | Wire layout, round trips, refusal of malformed records |
| `voice-relay` | Who hears whom: range, scope, instance, capability, world; pan geometry; order; per-player range; backlog skip; mute; frame and byte rate limits; state publication and player departure |
| `voice-channels` | Channels and calls in the relay: who hears the radio key, nobody beside the speaker, an older client, mute, backlog, instance, two resources with one name, call end, stopped and restarted resources, every limit |
| `voice-channels-e2e` | A real server and five clients with synthetic tones: a member in another instance hears the channel, players beside the speaker get no record of it, an older client is in neither channel nor call, a call ends when one leaves, a stopped resource leaves no channel |
| `roleplay-radio-resource` | The example's own tests |
| `voice-settings` | Settings file round trip; hostile values; record sanitising; in-process inbox |
| `voice-engine` | Opus end to end on a virtual clock: tone through, nothing at another frequency; 5 m much louder than 20 m; pan; push-to-talk gating, tail and end flag; the radio key's gating, records and sound; voice off; no server voice; bursty delivery without skipping; a lost record and a garbage frame concealed; server state, mute and range |
| `voice` | One server (`--voice 1 --voice-range 8`) and four real clients over loopback TCP with synthetic tones. A and C stay near the spawn, B walks out of range and back, D has no voice. C hears A fully and B less; B hears A only part of the time and logs A fading at the edge; a silent microphone sends nothing; D sees no voice record; server counters |

## Try it in game

1. **Server.** Start it with `--voice 1`; add `--voice-range 25` to set the range.
2. **Client build.** Use one built with `SIXM_WITH_VOICE` (default on Windows). A game client (`--larp-pid` or `--ui-overlay`) asks for voice by default. The launcher needs no change.
3. **Two players.** Join and walk within 25 m of each other.
4. **Talk.** Hold N to talk. The other player hears you, louder as you get closer and from the side you stand on. Your microphone in the bottom-left panel turns green while you talk.
5. **Open microphone.** Close the game, set `mode=open` in `%LOCALAPPDATA%\SixM\voice.cfg`, and join again. Until the F8 menu writes the settings record, the file is the only way to change mode.
6. **Server console.** Use `voice status`, `voice mute <name>` (the microphone turns red for that player) and `voice range <name> 50`.
7. **Logs.** The client prints `voice_ready`, `voice_tx` and `voice_rx` lines; `voice_stats` at exit shows sent, received, concealed and dropped counts.

Not yet observed in game: real devices, the push-to-talk key while the game has focus, and left/right matching the game camera. See below.

## Unknowns

| Question | Evidence to close | Until then |
|---|---|---|
| Does the server-frame heading map to the game camera's left and right in the Larp adapter? | Two players in game: a speaker on the listener's right is heard on the right | Pan is limited to 60 %; a sign error swaps sides but keeps levels right |
| Does `GetAsyncKeyState` see N while the game has focus, and does the game also act on N? | In-game check with the pinned Larp host | Choose another key in `voice.cfg` (`ptt_key`, virtual-key code) |
| WASAPI on players' devices (Bluetooth headsets, exclusive-mode apps) | Reports from the alpha. `voice_ready` logs the device error | Playback still works without a microphone |
| Bandwidth with 16 players in one place | A load test with 16 voice clients (`online-load16` style) | Rate limits and backlog skipping bound it per listener |
