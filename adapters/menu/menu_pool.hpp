#pragma once
// SixM Menu (F8) > Online > Pool: 8-ball at the game's pool tables (server resource online.pool). The page is the full
// control (the game's own prompt and keys do the same at the table: E to play, Left/Right to aim, hold E to shoot):
// Play Here, Not Now (an auto-start countdown), Aim, Power, Spin, English, Shoot, Table Camera and Leave Table go to the
// game module as PoolControl
// (adapters/larp/pool_records.hpp, pool_host.inl); the match itself comes from the server through the client
// (PoolState). Included by sixm_menu.cpp after kerosene.h and menu_bridge.hpp; runs on the menu's UI fiber.
#include "../larp/pool_records.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace sixm_menu::pool {
namespace larp = sixm::larp;

inline int g_page = -1;
inline float g_aim = 0.f;                 // table degrees
inline int g_power = 50;                  // percent
inline int g_spin = 2;                    // Draw, Low, Centre, High, Follow
inline int g_english = 1;                 // Left, Centre, Right
inline larp::PoolControl g_control{};
inline uint64_t g_nextWrite = 0, g_actionAt = 0, g_actions = 0, g_nextRead = 0;
inline larp::PoolState g_state{};
inline larp::PoolStatus g_status{};
inline bool g_haveState = false, g_haveStatus = false;
inline uint64_t g_seenRevision = ~0ull, g_seenAck = 0;
inline uint32_t g_seenPhase = 0;

inline std::string field(const char *s, size_t n) { return std::string(s, strnlen(s, n)); }
inline bool pageOpen() { return g_page >= 0 && ui::isOpen() && ui::currentMenu() == g_page; }

inline void write(uint64_t now) {
    const float spins[] = {-1.f, -0.5f, 0.f, 0.5f, 1.f};
    const float english[] = {-0.6f, 0.f, 0.6f};
    g_control.version = 1;
    g_control.pid = GetCurrentProcessId();
    g_control.stamp = now;
    g_control.open = pageOpen() ? 1 : 0;
    g_control.aim = g_aim;
    g_control.power = std::clamp(g_power, 5, 100) / 100.f;
    g_control.spin = spins[std::clamp(g_spin, 0, 4)];
    g_control.ox = english[std::clamp(g_english, 0, 2)];
    g_control.oy = 0.f;
    larp::RecordChannel<larp::PoolControl> channel;  // the game module owns it; opened for this write only
    if (channel.open(GetCurrentProcessId(), false)) (void)channel.transfer(g_control, true);
    g_nextWrite = now + 100;
}

inline void action(larp::PoolControl::Action a) {
    const uint64_t now = GetTickCount64();
    g_control.action = a;
    ++g_actions;
    g_control.actionSerial = (now << 4) | (g_actions & 0xF);
    g_actionAt = now;
    write(now);
}

inline bool inMatch() { return g_haveState && g_state.match && g_state.phase != larp::PoolState::none; }
/// Seconds to the server's auto-start (online.pool.near), 0 for none.
inline unsigned autoIn(uint64_t now) {
    if (!g_haveState || !g_state.nearby.autoAt || !g_state.nearby.autoWith[0]) return 0;
    return g_state.nearby.autoAt > now ? unsigned((g_state.nearby.autoAt - now + 999) / 1000) : 1;
}
inline bool myShot() {
    return inMatch() && g_state.you && g_state.you == g_state.shooter && g_state.phase == larp::PoolState::aiming;
}

inline std::string stateText() {
    if (!g_haveState) return i18n::tr("Join a SixM server");
    if (!inMatch()) {
        if (const unsigned in = autoIn(GetTickCount64()))
            return util::fmt("Pool with %s in %u s", field(g_state.nearby.autoWith, sizeof(g_state.nearby.autoWith)).c_str(), in);
        if (g_haveStatus && g_status.tableNear) return i18n::tr("A pool table: Play Here (or E at the table)");
        return i18n::tr("Stand at a pool table");
    }
    switch (g_state.phase) {
    case larp::PoolState::waiting: return i18n::tr("Waiting for an opponent");
    case larp::PoolState::aiming:
        if (myShot()) return i18n::tr("Your shot");
        return field(g_state.names[g_state.shooter == 2 ? 1 : 0], 32) + i18n::tr("'s shot");
    case larp::PoolState::rolling: return i18n::tr("Rolling...");
    default: return g_state.winner && g_state.winner == g_state.you ? i18n::tr("You won") : i18n::tr("Game over");
    }
}

inline std::string playerText(int i) {
    const std::string name = field(g_state.names[i], 32);
    if (name.empty()) return "-";
    const char *g = g_state.groups[i] == 1 ? "solids" : g_state.groups[i] == 2 ? "stripes" : nullptr;
    return g ? util::fmt("%s (%s, %u left)", name.c_str(), g, g_state.left[i]) : name;
}

inline int build() {
    if (g_page >= 0) return g_page;
    g_page = ui::create("Pool", "online");
    ui::get(g_page).remember = false;
    ui::get(g_page).rebuild = [](ui::Menu &m) {
        m.info("Status", "Where your game is: at a table, waiting, whose shot, or why the table can't be set up.", [] {
            std::string s = stateText();
            if (g_haveStatus && g_status.text[0]) s += "  " + field(g_status.text, sizeof(g_status.text));
            return s;
        });
        if (!inMatch()) {
            m.action("Play Here", "Start 8-ball at the pool table you stand at, or take the free seat at it (E at the table "
                     "does the same). Another player joins the same way; everyone nearby sees the game.", [] {
                if (!g_haveStatus || !g_status.tableNear) return util::notify("Stand at a pool table first");
                action(larp::PoolControl::join);
                util::notify("Pool: asking the server for this table");
            });
            m.action("Not Now", "When two players stand near one table the server starts a game after a short countdown. "
                     "This says no to it, and to any other for a minute. Walking away does the same.", [] {
                action(larp::PoolControl::decline);
                util::notify(autoIn(GetTickCount64()) ? "Pool: not now" : "Pool: no automatic game for a minute");
            });
            return;
        }
        m.info("Player 1", "The first seat: their group and the balls they have left.", [] { return playerText(0); });
        m.info("Player 2", "The second seat.", [] { return playerText(1); });
        m.real("Aim", &g_aim, -180.f, 180.f, 2.f, "%.0f", "Left and right turn the cue around the cue ball. The cue on the "
               "table shows where it points.", [] { write(GetTickCount64()); });
        m.real("Fine Aim", &g_aim, -180.f, 180.f, 0.2f, "%.1f", "Small turns of the same aim, for the last touch.",
               [] { write(GetTickCount64()); });
        m.integer("Power", &g_power, 5, 100, 5, "%d%%", "How hard you hit the cue ball.", [] { write(GetTickCount64()); });
        m.list("Spin", &g_spin, {"Draw", "Low", "Centre", "High", "Follow"}, "Where you hit the cue ball up and down: draw "
               "pulls it back after the hit, follow rolls it on.", [] { write(GetTickCount64()); });
        m.list("English", &g_english, {"Left", "Centre", "Right"}, "Side spin.", [] { write(GetTickCount64()); });
        m.info("Aiming At", "The ball on the cue's line, as the game sees it.", [] {
            if (!g_haveStatus || g_status.aimBall < 0) return std::string("-");
            return g_status.aimBall == 0 ? std::string("cue") : util::fmt("%d", g_status.aimBall);
        });
        m.action("Shoot", "Takes your shot with this aim, power and spin. Everyone at the table sees it.", [] {
            if (!myShot()) return util::notify("Pool: it isn't your shot");
            action(larp::PoolControl::shoot);
        });
        m.info("Keys", "At the table, without this page: Left and Right turn the cue (hold Shift for small turns), hold E "
               "to fill the power and let go to shoot. While this page is open its Aim is used.",
               [] { return std::string("Left/Right aim, hold E: shoot"); });
        m.action("Table Camera", "Turns the camera over the table on or off.", [] { action(larp::PoolControl::camera); });
        m.action("Leave Table", "Leaves the game: if it has started, you lose it. Press twice.", [] {
            static uint64_t armed = 0;
            const uint64_t now = GetTickCount64();
            if (g_state.phase != larp::PoolState::waiting && now - armed > 3000) {
                armed = now;
                return util::notify("Pool: press Leave Table again to concede the game");
            }
            armed = 0;
            action(larp::PoolControl::leave);
        });
        if (g_state.text[0])
            m.info("Last", "What happened last at the table.", [] { return field(g_state.text, sizeof(g_state.text)); });
    };
    return g_page;
}

/// Every menu tick: keeps the control record fresh while the page is open (and an action for 2 s), reads the match and
/// the game module's status, tells the player what the server said and refreshes the page when the match changes.
inline void tick(uint64_t now) {
    if (g_page < 0) return;
    const bool open = pageOpen();
    if ((open || (g_actionAt && now - g_actionAt < 2000)) && now >= g_nextWrite) write(now);
    if (now < g_nextRead) return;
    g_nextRead = now + 200;
    {
        larp::RecordChannel<larp::PoolState> channel;
        larp::PoolState s{};
        g_haveState = channel.open(GetCurrentProcessId(), false) && channel.transfer(s, false) && s.version == 1 &&
                      s.pid == GetCurrentProcessId() && larp::poolFresh(s.stamp, now, 2500);
        g_state = g_haveState ? s : larp::PoolState{};
    }
    {
        larp::RecordChannel<larp::PoolStatus> channel;
        larp::PoolStatus s{};
        g_haveStatus = channel.open(GetCurrentProcessId(), false) && channel.transfer(s, false) && s.version == 1 &&
                       s.pid == GetCurrentProcessId() && larp::poolFresh(s.stamp, now, 2500);
        s.text[sizeof(s.text) - 1] = 0;
        g_status = g_haveStatus ? s : larp::PoolStatus{};
    }
    g_state.ackText[sizeof(g_state.ackText) - 1] = 0;
    if (g_haveState && g_state.ackSerial != g_seenAck &&
        (g_state.ackState == larp::PoolState::refused || g_state.ackState == larp::PoolState::failed)) {
        g_seenAck = g_state.ackSerial;
        util::notify("Pool: %s", g_state.ackText);
    }
    // The aim the game's keys turned while the page was shut: the page opens with the cue where it is.
    if (!open && myShot() && g_haveStatus && std::isfinite(g_status.aim)) g_aim = g_status.aim;
    const bool changed = g_state.revision != g_seenRevision || g_state.phase != g_seenPhase;
    g_seenRevision = g_state.revision;
    g_seenPhase = g_state.phase;
    if (open && changed) ui::refresh();
}

}  // namespace sixm_menu::pool
