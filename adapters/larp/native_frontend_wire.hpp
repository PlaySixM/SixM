#pragma once
#include <cstdint>
#include <type_traits>

namespace sixm::larp {
enum class FrontendState : std::uint32_t { offline = 0, waiting = 1, ready = 2, unavailable = 3 };

// Both mappings are owned by the network client for one admission. Host-side opens are transient.
// A nonzero page identifies one visit, including across plugin reloads. Closing publishes page 0.
struct FrontendPageRequest {
    static constexpr auto channelName = L"NativeFrontendRequest";
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{}, page{}, stamp{};
};

struct FrontendPageSnapshot {
    static constexpr auto channelName = L"NativeFrontendSnapshot";
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{}, page{}, stamp{};
    FrontendState state{FrontendState::offline};
    std::uint32_t serverPlayers{}, capacity{}, roomPlayers{};
    char server[256]{}, roomMode[16]{};
};

// Native Online menu actions (pause menu rows). The SixM module writes one record per selection; the network
// client sends the matching UI method on the existing permission-checked route, once per serial, only for its own
// live connection. The module never waits for the result: the page and server notices show it.
// leaveOnline has no server method: the client leaves as for the Online menu's Leave (reason player_left), and the
// controller keeps the game open for the next Play Online.
enum class FrontendAction : std::uint32_t { none = 0, publicSession = 1, soloSession = 2, inviteOnlySession = 3, routeHome = 4, leaveOnline = 5 };
struct FrontendActionRequest {
    static constexpr auto channelName = L"NativeFrontendAction";
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{}, serial{}, stamp{};
    FrontendAction action{FrontendAction::none};
    std::uint32_t reserved{};
};
inline const char* frontendActionMethod(FrontendAction a) noexcept {
    switch (a) {
    case FrontendAction::publicSession: return "online.sessions.public";
    case FrontendAction::soloSession: return "online.sessions.solo";
    case FrontendAction::inviteOnlySession: return "online.sessions.invite_only";
    case FrontendAction::routeHome: return "online.home.route";
    default: return nullptr;
    }
}

// Both sides use the same system uptime clock. Clock regressions or old leases fail closed.
inline bool frontendFresh(std::uint64_t stamp, std::uint64_t now) noexcept {
    return stamp != 0 && stamp <= now && now - stamp <= 5000;
}
static_assert(std::is_trivially_copyable_v<FrontendPageRequest> && sizeof(FrontendPageRequest) == 32);
static_assert(std::is_trivially_copyable_v<FrontendPageSnapshot> && sizeof(FrontendPageSnapshot) == 320);
static_assert(std::is_trivially_copyable_v<FrontendActionRequest> && sizeof(FrontendActionRequest) == 40);

// In the SixM module (native_frontend.cpp), for its own pause page provider.
bool frontendConnected();                         // the client reports a live admission
bool postFrontendAction(FrontendAction action);   // false when there is no live admission to act on
inline bool frontendActionValid(FrontendAction a) noexcept { return frontendActionMethod(a) || a == FrontendAction::leaveOnline; }
}
