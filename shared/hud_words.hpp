#pragma once
// The words SixM draws in the game itself (death card, HUD, race panel, chat box, doors, homes), which a server can replace: the
// event online.texts {key = "text", ...} (docs/developers/TEXTS.md; the resource online.texts sends it per language).
// The network client checks and keeps them in the HudWords record; the game module draws them. A word nobody replaced
// is SixM's English one. Untrusted: text is cleaned and cut, only known keys count, and a placeholder that a server
// leaves out is only missing from its line. Plain data, no game.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace sixm::words {

enum Word : std::uint32_t {
    deathKilled, deathDied, deathRespawn,
    micTalking, micMuted, micNone, micOff, micOpen, micHold, micVoice, noReply,
    hintMenu, hintChat, hintPlayers, hintTalk,
    linkConnecting, linkSignIn, linkCharacter, linkJoining, linkEntering, linkAgain, linkAgainWhy, linkConnected, linkLost,
    linkFailed, linkLostWhy, linkLeft, linkFreeRoam,
    chatTitle, chatKeys, chatKeysUp, chatEmpty, chatPrompt, chatNewer,
    racePlayers, raceStarts, racePosition, raceLap, raceCheckpoint, raceTime, raceBest, raceGo, raceMissed, raceBack,
    raceResults, raceStart, raceFinish, raceStop,
    doorEnter, doorEnterNamed, doorLeave, doorLeaveNamed, doorOpen, doorClose, poolHall, poolGoIn, poolEntrance,
    homeFurnish, homeOpening, homeFloor, homeOutside,
    emoteVehicle, emoteFailed,
    engineDriver, engineFailed,
    wordCount
};
struct Entry { std::string_view key, english; };
/// In the order of Word. {name}, {key}: filled in by the game.
inline constexpr std::array<Entry, wordCount> table{{
    {"death.killed", "{name} killed you"}, {"death.died", "You died"}, {"death.respawn", "Respawning at the nearest safe point"},
    {"mic.talking", "TALKING"}, {"mic.muted", "MUTED"}, {"mic.none", "NO MIC"}, {"mic.off", "VOICE OFF"}, {"mic.open", "OPEN MIC"},
    {"mic.hold", "HOLD {key}"}, {"mic.voice", "VOICE"}, {"ping.none", "NO REPLY"},
    {"hint.menu", "SixM Menu"}, {"hint.chat", "Chat"}, {"hint.players", "Players"}, {"hint.talk", "Push to talk"},
    {"link.connecting", "CONNECTING"}, {"link.signin", "SIGNING IN"}, {"link.character", "LOADING CHARACTER"},
    {"link.joining", "JOINING SESSION"}, {"link.entering", "ENTERING THE WORLD"}, {"link.again", "RECONNECTING"},
    {"link.again_why", "Connection problem, reconnecting..."}, {"link.connected", "CONNECTED"}, {"link.lost", "CONNECTION LOST"},
    {"link.failed", "COULDN'T JOIN"}, {"link.lost_why", "The connection to the server was lost."}, {"link.left", "LEFT SIXM ONLINE"},
    {"link.free_roam", "Loading, or in a story mission? SixM starts in free roam: load a free-roam save and join again."},
    {"chat.title", "CHAT"}, {"chat.keys", "ENTER SEND   ESC CLOSE"}, {"chat.keys_up", "PGDN NEWER   ESC CLOSE"},
    {"chat.empty", "No messages yet. Say hi!"}, {"chat.prompt", "Say something..."}, {"chat.newer", "NEWER BELOW"},
    {"race.players", "PLAYERS"}, {"race.starts", "STARTS IN"}, {"race.position", "POSITION"}, {"race.lap", "LAP"},
    {"race.checkpoint", "CHECKPOINT"}, {"race.time", "TIME"}, {"race.best", "BEST LAP"}, {"race.go", "GO"},
    {"race.missed", "MISSED CHECKPOINT"}, {"race.back", "Go back to the ~y~checkpoint~s~."}, {"race.results", "RESULTS"},
    {"race.start", "START"}, {"race.finish", "FINISH"}, {"race.stop", "Stop here to race"},
    {"door.enter", "Enter home"}, {"door.enter_named", "Enter {name}"}, {"door.leave", "Leave home"}, {"door.leave_named", "Leave {name}"},
    {"door.open", "Open door"}, {"door.close", "Close door"},
    {"pool.hall", "Pool hall"}, {"pool.go_in", "{name}: go in"}, {"pool.entrance", "{name} entrance"},
    {"home.furnish", "Furnish your home"}, {"home.opening", "Opening the editor..."}, {"home.floor", "Point at the floor"},
    {"home.outside", "Outside your home"},
    {"emote.in_vehicle", "Get out of the vehicle to use an emote"}, {"emote.failed", "The game did not play this emote"},
    {"engine.driver", "Sit in the driver's seat first"}, {"engine.failed", "The engine does not start: broken or out of fuel"},
}};
static_assert(table[wordCount - 1].key == "engine.failed", "one entry per word, in order");

/// The replaced words, client to game. Empty: SixM's own.
struct HudWords {
    static constexpr auto channelName = L"HudWords";
    static constexpr std::uint32_t currentVersion = 3;  // 2: doors, homes, emotes; 3: engine (0.2.49)
    static constexpr std::size_t textBytes = 96;
    std::uint32_t version{currentVersion}, pid{};
    char text[wordCount][textBytes]{};
};

/// Characters, not bytes: how much room a name takes in a prompt.
inline std::size_t letters(std::string_view s) {
    std::size_t n = 0;
    for (const char c : s) n += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
    return n;
}
/// `s` cut to `bytes` with its last character whole (a record's fixed text).
inline std::string cut(std::string s, std::size_t bytes) {
    if (s.size() <= bytes) return s;
    while (bytes > 0 && (static_cast<unsigned char>(s[bytes]) & 0xC0) == 0x80) --bytes;
    s.resize(bytes);
    return s;
}
/// The words in effect in this process.
inline HudWords &current() { static HudWords w; return w; }
inline const char *word(Word w) { const char *t = current().text[w]; return *t ? t : table[w].english.data(); }
/// The word with its placeholder ("{name}", "{key}") filled in. The value is never read as a placeholder.
inline std::string word(Word w, std::string_view placeholder, std::string_view value) {
    std::string out = word(w);
    if (const auto at = out.find(placeholder); at != std::string::npos) out.replace(at, placeholder.size(), value);
    return out;
}
/// A sentence the client sent in English that is one of the table's: as the server replaced it.
inline std::string said(const std::string &message) {
    for (std::size_t i = 0; i < table.size(); ++i)
        if (table[i].english == message) return word(static_cast<Word>(i));
    return message;
}
inline bool set(HudWords &w, std::string_view key, std::string_view clean) {
    for (std::size_t i = 0; i < table.size(); ++i) {
        if (table[i].key != key) continue;
        std::size_t n = clean.size() < HudWords::textBytes - 1 ? clean.size() : HudWords::textBytes - 1;
        while (n > 0 && n < clean.size() && (static_cast<unsigned char>(clean[n]) & 0xC0) == 0x80) --n;  // whole characters
        std::memset(w.text[i], 0, HudWords::textBytes);
        std::memcpy(w.text[i], clean.data(), n);
        return true;
    }
    return false;
}
/// The record as the game may use it; false: keep what is in effect.
inline bool usable(HudWords &w, std::uint32_t pid) {
    if (w.version != HudWords::currentVersion || w.pid != pid) return false;
    for (auto &t : w.text) t[HudWords::textBytes - 1] = 0;
    return true;
}
/// The game module's look at the client's record, twice a second, before anything is drawn: the joining panel too. The
/// client that wrote it is one server's; once it is gone the words are SixM's own again.
/// What follow() found: no record (English), one it cannot use (another version or another game's: English stays or
/// what was there stays), the record taken, or nothing read this time (the writer was at it).
enum class Followed { none, refused, taken, busy };
template <class Channel> Followed follow(Channel &channel, std::uint32_t pid) {
    static HudWords next;  // 5 KB: not on the script fiber's stack
    if (!channel.available(pid)) {
        current() = {};
        return Followed::none;
    }
    if (!channel.read(pid, next)) return Followed::busy;
    if (!usable(next, pid)) return Followed::refused;
    current() = next;
    return Followed::taken;
}
/// How many words the server replaced.
inline unsigned replaced(const HudWords &w) {
    unsigned n = 0;
    for (const auto &t : w.text) n += t[0] != 0;
    return n;
}
/// One line for the log when what follow() found changed since `said` (kept by the caller, start at -1); empty: no change.
/// A game outside a session has no record and gets no line for that.
inline std::string followedLine(Followed f, int &said) {
    if (f == Followed::busy) return {};
    const int words = f == Followed::taken ? int(replaced(current())) : 0;
    const int now = f == Followed::refused ? -2 : f == Followed::taken ? (words ? words : -3) : 0;
    if (now == said) return {};
    const int before = said;
    said = now;
    if (now == -2) return "SixM words: the client's record is not one this game module reads (another version): English";
    if (now == -3) return "SixM words: the client's record is here, this server replaces no word";
    if (now > 0) return "SixM words: " + std::to_string(now) + " of " + std::to_string(unsigned(wordCount)) + " from the server";
    return before != -1 ? "SixM words: the client's record is gone: English" : std::string();
}
}  // namespace sixm::words
