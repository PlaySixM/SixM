#pragma once
// SixM Online social features: name tags above other players and emotes (dance, smoke, drink) everyone nearby sees.
//
// The server decides (server/examples/online.social): a player asks to emote (F8 > Online > Emotes, or the "emote"
// player command), the server checks the emote, the rate limit and that the player stands still, then sends
// online.emote to the player and to every player near them. Name tags follow the server's online.nametags setting
// and the player's own F8 toggle.
//
// Three plain records in the game process's Local\ mappings (observation_channel.hpp), data only, no handles:
//   SocialRecord  client -> game module: the emotes to play on which network entity (the local player's own: self),
//                 and the server's name tag setting. Owned by the network client (client/social_link.hpp).
//   SocialPrefs   F8 menu -> game module: the player's own "Show Name Tags" toggle. Owned by the game module.
//   SocialStatus  game module -> F8 menu: what the local player is playing now, or why it could not. Owned by the
//                 game module.
// The game module (social_host.inl) plays each emote as a game scenario on the ped of that player. Every emote
// parameter (the scenario hash, the smoke puff, the drunk effect, an optional prop) comes from the server's
// config.toml, so a wrong name found in game is corrected on the server without a new client. C++17.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace sixm::larp {

/// The game's 32-bit name hash (Jenkins one-at-a-time over the lower-case name), as scenario, effect and asset names
/// are hashed in this build (Kerosene research notes: REQUEST_NAMED_PTFX_ASSET takes joaat("core") = 0xC27BFEA1).
constexpr std::uint32_t socialJoaat(const char *text) noexcept {
    std::uint32_t h = 0;
    for (; text && *text; ++text) {
        char c = *text;
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        h += static_cast<unsigned char>(c);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}
static_assert(socialJoaat("core") == 0xC27BFEA1u, "the game's asset hash of \"core\"");

/// What an emote adds to its scenario.
enum SocialEffect : std::uint32_t {
    socialEnter = 1,  ///< play the scenario's intro (lighting up, opening the can) instead of snapping into it
    socialPuff = 2,   ///< a puff of smoke at the head every fxEveryMs (smoking)
    socialDrunk = 4,  ///< the player who plays it gets drunk: wobble, camera sway, a haze (drinking; self only)
    socialProp = 8,   ///< attach propModel to the hand (only when the scenario brings no prop of its own)
};

/// One emote to play: on the local player (self) or on the replica of a nearby player (entity).
struct SocialEmote {
    std::uint64_t entity{};      ///< the network entity of the player who emotes (their own when self)
    std::uint64_t serial{};      ///< the server's play serial: a new serial on the same entity restarts the emote
    std::uint64_t receivedAt{};  ///< client uptime (GetTickCount64) when the play arrived
    std::uint32_t self{};        ///< 1: the local player
    std::uint32_t scenario{};    ///< the scenario hash (TASK_START_SCENARIO_IN_PLACE_HASH)
    std::uint32_t durationMs{};  ///< what is left of it when it arrived; 0: until stopped
    std::uint32_t effects{};     ///< SocialEffect
    // Smoke puff (socialPuff): a looped effect started on the ped and stopped after fxLengthMs.
    std::uint32_t fxAsset{}, fxName{};
    float fxScale{};
    std::uint32_t fxEveryMs{}, fxLengthMs{};
    float fxOffset[3]{};
    // Drunk (socialDrunk, self only).
    float drunkLevel{};          ///< 0..1 (_SET_PED_DRUNKNESS)
    std::uint32_t drunkMs{};     ///< how long it lasts from the start of the emote
    std::uint32_t shake{};       ///< camera shake name hash (SHAKE_GAMEPLAY_CAM); 0: none
    float shakeAmplitude{};
    // Prop (socialProp): the game's 64-bit model key, attached to a ped bone.
    std::uint64_t propModel{};
    std::int32_t propBone{-1};   ///< bone tag (GET_PED_BONE_INDEX); -1: the ped's root
    std::uint32_t limitMs{};     ///< what was left of the server's maximum (max_ms) when it arrived; 0: not said (older server)
    float propOffset[3]{}, propRotation[3]{};
    char emote[24]{};            ///< the emote's id (logs, the menu)
};

struct SocialRecord {
    static constexpr auto channelName = L"Social";
    static constexpr std::size_t maxEmotes = 33;  ///< 32 nearby players and the local one
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};          ///< client uptime of the last write; the game module drops a record older than 5 s
    std::uint32_t tagsEnabled{1};   ///< 0: the server turned name tags off
    std::uint32_t tagDistance{};    ///< the server's reach for name tags in metres; 0: the client's own (--tag-distance)
    std::uint32_t count{};          ///< emotes used
    std::uint32_t online{};         ///< 1 while the client is in a server with emotes (its online.nametags came); 0 after leaving
    std::array<SocialEmote, maxEmotes> emotes{};
};

struct SocialPrefs {
    static constexpr auto channelName = L"SocialPrefs";
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};      ///< GetTickCount64() of the menu's write (0: the menu never wrote)
    std::uint32_t showTags{1};  ///< the player's F8 toggle: 0 hides every name tag on this game
    std::uint32_t reserved{};
};

struct SocialStatus {
    static constexpr auto channelName = L"SocialStatus";
    /// refused and cancelled: the game module ended the local player's play `serial` on its own (refused: with a reason
    /// for the menu; cancelled: by a key press or the left stick, or the player was no longer able to). The network client
    /// tells the server, which stops it for everyone (audit 0.2.40 S10, S12).
    enum State : std::uint32_t { idle = 0, playing = 1, refused = 2, cancelled = 3 };
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};
    std::uint32_t state{};
    std::uint32_t drunk{};      ///< 1 while the drunk effect lasts
    std::uint64_t serial{};     ///< the play this describes
    char emote[24]{};
    char text[96]{};            ///< why it could not play
};
static_assert(std::is_trivially_copyable_v<SocialRecord> && std::is_trivially_copyable_v<SocialPrefs> &&
              std::is_trivially_copyable_v<SocialStatus>);

/// A record stamp from the future or older than `lease` ms is not used.
constexpr bool socialFresh(std::uint64_t stamp, std::uint64_t now, std::uint64_t lease = 5000) noexcept {
    return stamp != 0 && stamp <= now && now - stamp <= lease;
}

/// True while an emote should still be playing at `now` (durationMs 0: until the server stops it).
constexpr bool socialPlaying(const SocialEmote &e, std::uint64_t now) noexcept {
    return e.scenario != 0 && (e.durationMs == 0 || (now >= e.receivedAt && now - e.receivedAt < e.durationMs));
}

/// How long a viewer holds a remote player's emote at most (audit 0.2.40 S11): as long as the server plays it. The
/// server's stop (or the record's 5 s lease, when the client goes) ends it first; this only guards a lost stop. The
/// server says what is left of its maximum (limitMs); an older server, which does not, has a 10-minute default.
inline constexpr std::uint64_t socialDefaultLimitMs = 600000, socialLimitGraceMs = 5000;
constexpr bool socialHoldExpired(const SocialEmote &e, std::uint64_t now) noexcept {
    const std::uint64_t limit = (e.limitMs ? std::uint64_t(e.limitMs) : socialDefaultLimitMs) + socialLimitGraceMs;
    return now > e.receivedAt && now - e.receivedAt > limit;
}

/// An emote id as the server spells them: 1..23 of a-z, 0-9 and '_'.
inline bool socialEmoteIdValid(const char *id) noexcept {
    if (!id) return false;
    std::size_t n = 0;
    for (; n < sizeof(SocialEmote::emote) && id[n]; ++n) {
        const char c = id[n];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    }
    return n > 0 && n < sizeof(SocialEmote::emote);
}

}  // namespace sixm::larp
