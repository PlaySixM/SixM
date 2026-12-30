#pragma once
// SixM Online minigolf (server/examples/online.minigolf) between the network client and the game module. Plain records
// over the same Local\ mappings as the other Larp channels (observation_channel.hpp): data only, no handles, bounded
// text. The server owns the game; these records only carry what it said and the game's report of one putt.
//
//   GolfView (client -> game module, owned by the client): the online.minigolf.* events folded into one picture: the
//     lobby, the hole (tee, cup, par), whose turn it is and where the balls lie, the last shot's path to replay, the
//     scorecard. Written at least every 250 ms while bound; a stale stamp (over 5 s) means "no game: clean up".
//   GolfShotReport (game module -> client, owned by the client like MenuRequest): the local player's putt for one
//     turn: the ball's sampled path, rest point last, and whether it dropped into the cup. The client sends it once per
//     serial as the UI method online.minigolf.shot on its own connection; the server checks it and answers everyone.
//
// Coordinates are the server's metres, which on SixM Online are the game's own frame (as online.blips and the race
// checkpoints). Headings are degrees clockwise from +Y; the game module converts to the radians the game's entity
// heading natives take in this build.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <type_traits>

namespace sixm::larp {

struct GolfPoint {
    float x{}, y{}, z{};
};

struct GolfView {
    static constexpr auto channelName = L"GolfView";
    static constexpr std::size_t maxPlayers = 4, maxPath = 24, maxHoles = 18;
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{};  ///< the client's nonce for this admission; a shot report must carry it
    std::uint64_t stamp{};       ///< client uptime (ms) of the last write
    // Lobby (online.minigolf.lobby): waiting for players.
    std::uint8_t lobby{}, active{}, reserved0[2]{};
    std::int32_t lobbyPlayers{}, lobbyMax{};
    std::uint64_t lobbyEndsAt{};  ///< client uptime; 0 unknown
    char course[48]{};
    // Hole (online.minigolf.hole).
    std::int32_t hole{}, holes{}, par{};
    float teeHeading{};           ///< degrees
    GolfPoint tee{}, cup{};
    // Turn (online.minigolf.turn).
    std::uint64_t turn{};         ///< the server's turn serial; 0 none
    std::uint8_t myTurn{}, reserved1[3]{};
    std::int32_t stroke{};        ///< the stroke about to be played
    GolfPoint ball{};             ///< the shooter's ball
    std::uint64_t deadlineAt{};   ///< client uptime when the turn runs out
    char shooter[32]{};
    struct Ball {
        GolfPoint at{};
        std::uint8_t you{}, reserved[3]{};
        char name[32]{};
    };
    std::uint32_t ballCount{};
    std::array<Ball, maxPlayers> balls{};  ///< every teed, not yet holed ball on the hole
    // Last shot (online.minigolf.shot), for the replay.
    std::uint64_t shotSerial{};   ///< increases with every shot event; 0 none
    std::uint64_t shotAt{};       ///< client uptime of its arrival
    std::uint64_t shotTurn{};
    std::uint8_t shotYou{}, shotHoled{}, reserved2[2]{};
    std::int32_t shotStrokes{}, shotPenalty{};
    char shotBy[32]{};
    char shotReason[16]{};        ///< ok, out, timeout, implausible, max
    std::uint32_t shotPathCount{};
    std::array<GolfPoint, maxPath> shotPath{};
    GolfPoint shotRest{};
    // Scorecard (online.minigolf.scorecard).
    std::uint64_t cardAt{};       ///< client uptime of its arrival; 0 none
    std::uint8_t cardFinal{}, reserved3[3]{};
    std::uint32_t rowCount{};
    std::array<std::int8_t, maxHoles> par_{};
    struct Row {
        char name[32]{};
        std::array<std::int8_t, maxHoles> strokes{};
        std::int16_t total{}, position{};  ///< position 0: not final
        std::int32_t cash{-1}, rp{-1};      ///< -1: not given
        std::uint8_t you{}, reserved[3]{};
    };
    std::array<Row, maxPlayers> rows{};
    // End (online.minigolf.ended).
    std::uint64_t endedAt{};
    char endReason[16]{};
};

struct GolfShotReport {
    static constexpr auto channelName = L"GolfShot";
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{};   ///< GolfView::connection
    std::uint64_t serial{}, stamp{};  ///< stamp: GetTickCount64() of the write
    std::uint64_t turn{};         ///< GolfView::turn it answers
    std::uint32_t holed{}, count{};
    std::uint32_t durationMs{}, reserved{};
    std::array<GolfPoint, GolfView::maxPath> path{};  ///< first: where the ball was hit; last: where it stopped
};

static_assert(std::is_trivially_copyable_v<GolfView> && std::is_trivially_copyable_v<GolfShotReport>);

/// The UI command the client sends for a report: `ui {"id":3,"method":"online.minigolf.shot","params":{...}}`. Numbers
/// only (no text from the game); false for a report with a bad count or a non-finite point, or when it does not fit.
inline bool golfShotCommand(const GolfShotReport &r, char *out, std::size_t size) noexcept {
    if (!out || size == 0 || r.count < 2 || r.count > GolfView::maxPath || !r.turn || r.turn > (1ull << 53)) return false;
    int n = std::snprintf(out, size, R"(ui {"id":3,"method":"online.minigolf.shot","params":{"turn":%llu,"holed":%s,"duration_ms":%u,"path":[)",
                          static_cast<unsigned long long>(r.turn), r.holed ? "true" : "false", r.durationMs);
    if (n <= 0 || std::size_t(n) >= size) return false;
    std::size_t at = std::size_t(n);
    for (std::uint32_t i = 0; i < r.count; ++i) {
        const auto &p = r.path[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || std::fabs(p.x) > 1e6f || std::fabs(p.y) > 1e6f ||
            std::fabs(p.z) > 1e4f)
            return false;
        n = std::snprintf(out + at, size - at, "%s[%.3f,%.3f,%.3f]", i ? "," : "", double(p.x), double(p.y), double(p.z));
        if (n <= 0 || std::size_t(n) >= size - at) return false;
        at += std::size_t(n);
    }
    n = std::snprintf(out + at, size - at, "]}}");
    return n > 0 && std::size_t(n) < size - at;
}

/// Thins a sampled path to at most GolfView::maxPath points, keeping the first and the last (where the ball stopped).
template <class Points> inline std::uint32_t golfThin(const Points &in, std::size_t count, std::array<GolfPoint, GolfView::maxPath> &out) {
    if (count == 0) return 0;
    if (count <= out.size()) {
        for (std::size_t i = 0; i < count; ++i) out[i] = in[i];
        return std::uint32_t(count);
    }
    const std::size_t n = out.size();
    for (std::size_t i = 0; i < n; ++i) out[i] = in[i * (count - 1) / (n - 1)];
    return std::uint32_t(n);
}

}  // namespace sixm::larp
