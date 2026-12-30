#include "adapters/larp/native_pause_page.hpp"
#include <cstring>
#include <stdexcept>

namespace {
void check(bool condition, const char* description) {
    if (!condition) throw std::runtime_error(description);
}
}

// What the native Current Session page is given for each frontend view. No game is involved.
void nativePausePageTest() {
    using namespace sixm::larp::pause_page;
    // The title's own names prove both hash rules (data paths keep case, channels are lowercased).
    check(dataName("wantedInfo") == 0xF790A7D4u && dataName("wantedLevel") == 0xE042AC32u, "data names keep case");
    check(channel("SIXM_ONLINE") == joaat("sixm_online", false), "channels are lowercased");
    check(dataName(containerName) != channel(containerName), "the two rules differ");

    const auto only = [](const Values& v, Field f) {
        for (int i = ready; i <= unavailable; ++i)
            if ((v.v[i] != 0) != (i == f)) return false;
        return true;
    };
    const auto blank = [](const Values& v) {
        return !v.v[serverPlayers] && !v.v[capacity] && !v.v[roomPlayers] && !v.v[isPublic] && !v.v[isSolo] &&
               !v.v[isInviteOnly];
    };
    check(only(fromView(nullptr), offline) && blank(fromView(nullptr)), "no visit shows nothing");

    SixmNativePageViewV1 view{};
    view.state = SIXM_PAGE_READY;
    view.server_players = 7;
    view.server_capacity = 32;
    view.room_players = 3;
    std::strcpy(view.server_utf8, "SixM Online");
    std::strcpy(view.room_mode, "public");
    auto v = fromView(&view);
    check(only(v, ready) && v.v[serverPlayers] == 7 && v.v[capacity] == 32 && v.v[roomPlayers] == 3, "ready counts");
    check(v.v[isPublic] && !v.v[isSolo] && !v.v[isInviteOnly], "public session");
    std::strcpy(view.room_mode, "solo");
    check(fromView(&view).v[isSolo] && !fromView(&view).v[isPublic], "solo session");
    std::strcpy(view.room_mode, "invite_only");
    check(fromView(&view).v[isInviteOnly], "invite-only session");

    // A mode the page cannot name, or a prefix of one, shows no numbers.
    for (const char* bad : {"publicx", "pub", "", "SOLO"}) {
        std::memset(view.room_mode, 0, sizeof(view.room_mode));
        std::strcpy(view.room_mode, bad);
        check(only(fromView(&view), unavailable) && blank(fromView(&view)), "unknown session type");
    }
    std::memset(view.room_mode, 'x', sizeof(view.room_mode));  // no terminator
    check(only(fromView(&view), unavailable), "unterminated session type");

    std::strcpy(view.room_mode, "public");
    for (auto [state, field] : {std::pair{SIXM_PAGE_WAITING, waiting}, std::pair{SIXM_PAGE_UNAVAILABLE, unavailable},
                                std::pair{SIXM_PAGE_OFFLINE, offline}}) {
        view.state = state;
        check(only(fromView(&view), field) && blank(fromView(&view)), "only a ready view shows values");
    }
    view.state = 99;
    check(only(fromView(&view), offline), "unknown state");

    // Every field has a distinct data name, so no two bindings alias.
    for (int i = 0; i < fieldCount; ++i)
        for (int j = i + 1; j < fieldCount; ++j)
            check(dataName(fields[i].name) != dataName(fields[j].name), "distinct field names");
    check(channel(openChannel) != channel(backChannel), "distinct channels");
    // Only working options are enabled; the page's own values never enable a row.
    Values caps = fromView(&view);
    for (int i = canPlayOnline; i < fieldCount; ++i) check(!caps.v[i], "a view enables no menu row");
    applyCapabilities(caps, MenuState{false, false, false, false});
    check(caps.v[canCurrentSession] && !caps.v[canSoloSession] && !caps.v[canHome] && !caps.v[canLeaveOnline] &&
          !caps.v[canPlayOnline], "offline without a launcher profile: Current Session only");
    applyCapabilities(caps, MenuState{false, false, false, true});
    check(caps.v[canPlayOnline] && !caps.v[canLeaveOnline] && !caps.v[canCreateCharacter], "offline: Play Online, no creator");
    Values joiningView = fromView(nullptr);
    applyCapabilities(joiningView, MenuState{false, true, false, true});
    check(!joiningView.v[canPlayOnline] && joiningView.v[joining] && !joiningView.v[offline], "one join at a time, shown as joining");
    applyCapabilities(caps, MenuState{true, false, false, true});
    check(caps.v[canSoloSession] && caps.v[canInviteOnlySession] && caps.v[canFindSession] && caps.v[canHome] &&
          caps.v[canLeaveOnline] && !caps.v[canPlayOnline] && caps.v[canCreateCharacter] && caps.v[canMyCharacter] && !caps.v[joining],
          "connected: working rows (Character included) and Leave Online");
    applyCapabilities(caps, MenuState{true, false, true, true});
    check(!caps.v[canLeaveOnline] && !caps.v[canSoloSession] && !caps.v[canHome] && !caps.v[canCreateCharacter], "one leave at a time, nothing else meanwhile");
    view.state = SIXM_PAGE_UNAVAILABLE;
    Values unavailableView = fromView(&view);
    applyCapabilities(unavailableView, MenuState{true, false, false, true});
    check(unavailableView.v[waiting] && unavailableView.v[unavailable], "an unavailable reply reads as waiting");
    const auto req = playOnlineRequest(42, 1234, 1765500000000ull);
    check(req == R"({"schema":"sixm.native-request.v1","action":"play_online","serial":42,"pid":1234,"stamp":1765500000000})",
          "Play Online request");
    // Every action row has a server method, a distinct channel and is one of the screen's rows.
    for (const auto& a : menuActions) {
        check(frontendActionMethod(a.action) != nullptr, "action has a method");
        check(channel(a.channel) != channel(openChannel) && channel(a.channel) != channel(backChannel), "distinct action channel");
    }
}
