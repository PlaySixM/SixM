#pragma once
// gameplay.toml [client.world] and [client.hud], as the game module applies them. The server sends them in the
// ui.profile event ("options", server/modes.cpp checkClient); a later "client.options" event with the same shape changes
// them for one player (an on-duty police officer without a wanted level). SessionStatus reads both, the network client
// publishes the bits in PresentationRecord::serverRules, and vicehook_callback.cpp applies them. No bit set: the game as
// it is, which is also what every server without these options gets.
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <msix/runtime/sdk/json.hpp>

namespace sixm::rules {
enum Rule : std::uint32_t {
    noWanted = 1,           ///< world.wanted_level = false: no stars, as F8 > Never Wanted
    noDispatch = 2,         ///< world.police_dispatch = false: stars stay, the game sends no police of its own
    noAmbientPeds = 4,      ///< world.ambient_peds = false: none of the game's own pedestrians (the server's stay)
    noAmbientVehicles = 8,  ///< world.ambient_vehicles = false: none of the game's own traffic and parked cars
    noLockOn = 16,          ///< world.lock_on = false: no aim lock-on
    noIdleCamera = 32,      ///< world.idle_camera = false: the camera that starts after a while without input ends at once
    hideMinimap = 64,       ///< hud.hide "minimap": SixM no longer keeps it shown on foot (the game shows it in a vehicle)
    hideMoney = 128,        ///< hud.hide "money": the cash on SixM's panel
    hideMapTab = 512,       ///< hud.hide "online_map": no Online tab in the list of the game's own map
    hideStatus = 2048,      ///< hud.hide "status": SixM's panel (time, date, ping, microphone, cash) and the bar with the server's name
    noVehicleKeys = 1024,   ///< world.vehicle_keys = false: no "Clone Key", street cars open and every car the player gets into starts
    hideGameParts = 256,    ///< hud.hide names a part only the game draws; it has no switch for them (said in the log)
};
struct Name { std::string_view key; Rule rule; };
inline constexpr Name worldKeys[] = {{"wanted_level", noWanted},          {"police_dispatch", noDispatch},
                                     {"ambient_peds", noAmbientPeds},     {"ambient_vehicles", noAmbientVehicles},
                                     {"lock_on", noLockOn},               {"idle_camera", noIdleCamera},
                                     {"vehicle_keys", noVehicleKeys}};
/// The HUD parts of hud.hide this build of the game cannot hide: no known native, and SixM does not draw them.
inline constexpr std::string_view gameHudParts[] = {"health", "armour", "wanted", "weapon", "area_name", "vehicle_name"};

/// `now` with the options in `o` laid over it: a key that is there decides, one that is missing keeps what was. Anything
/// that is not the documented type is left out, so a newer server's options never break an older client.
inline std::uint32_t apply(std::uint32_t now, const msix::rt::json::Value *o) {
    if (!o || !o->is_object()) return now;
    if (const auto *w = o->find("world"); w && w->is_object())
        for (const auto &k : worldKeys)
            if (const auto *v = w->find(k.key); v && v->is_bool()) now = v->boolean() ? now & ~k.rule : now | k.rule;
    if (const auto *h = o->find("hud"); h && h->is_object())
        if (const auto *list = h->find("hide"); list && list->is_array()) {
            now &= ~std::uint32_t(hideMinimap | hideMoney | hideMapTab | hideStatus | hideGameParts);
            for (const auto &x : list->array()) {
                if (!x.is_string()) continue;
                if (x.string() == "minimap") now |= hideMinimap;
                else if (x.string() == "money") now |= hideMoney;
                else if (x.string() == "online_map") now |= hideMapTab;
                else if (x.string() == "status") now |= hideStatus;
                else
                    for (const auto part : gameHudParts)
                        if (x.string() == part) now |= hideGameParts;
            }
        }
    return now;
}

/// One line for the game's log: what the server turned off.
inline std::string describe(std::uint32_t r) {
    if (!r) return "none (the game as it is)";
    std::string s;
    auto add = [&](std::uint32_t bit, std::string_view text) {
        if (r & bit) s += (s.empty() ? "" : ", ") + std::string(text);
    };
    add(noWanted, "no wanted level");
    add(noDispatch, "no police dispatch");
    add(noAmbientPeds, "no ambient peds");
    add(noAmbientVehicles, "no ambient vehicles");
    add(noLockOn, "no lock-on");
    add(noIdleCamera, "no idle camera");
    add(noVehicleKeys, "vehicles need no key");
    add(hideMinimap, "minimap not kept on foot");
    add(hideMoney, "money hidden");
    add(hideMapTab, "no Online tab on the map");
    add(hideStatus, "no SixM panel");
    add(hideGameParts, "other hidden HUD parts are the game's own and stay");
    return s;
}

/// When to end the game's idle camera. The game has no known way to reset its idle timer, so ending it may start it again
/// at once: after five times in ten seconds this gives up, and the camera is left alone rather than fought every frame.
/// One that does not end is asked again: first the director's exit, after a second a touch of the look stick as a player
/// would give it; after three seconds only once every five.
class IdleCamera {
  public:
    static constexpr std::uint64_t pollMs = 250, windowMs = 10000, exitMs = 1000, tryMs = 3000, restMs = 5000;
    static constexpr unsigned maxEnds = 5;
    enum class Do { nothing, exit, look };
    struct Seen {
        bool idle{};       ///< IS_CINEMATIC_IDLE_CAM_RENDERING: seen true for a moment only (2026-12-24), then the next one alone
        bool cinematic{};  ///< IS_CINEMATIC_CAM_RENDERING
        bool onFoot{}, cutscene{}, page{};
    };
    /// Whether that is the idle camera: a vehicle's own cinematic camera and a cutscene are the player's and the game's.
    [[nodiscard]] bool rendering(const Seen &s) const {
        return !s.cutscene && (s.idle || (s.cinematic && s.onFoot && (s.page || from_ != 0)));
    }
    /// One look (due() said so). `took`: ms it was on, set when it has just ended.
    Do step(bool on, std::uint64_t now, std::uint64_t &took) {
        took = 0;
        if (!on) {
            if (from_) took = std::max<std::uint64_t>(1, now - from_);
            from_ = 0;
            return Do::nothing;
        }
        if (!from_) {
            if (!end(now)) return Do::nothing;
            from_ = now;
        }
        const std::uint64_t on_ms = now - from_;
        if (on_ms < exitMs) return Do::exit;
        if (on_ms < tryMs) return Do::look;
        if (now < rest_) return Do::nothing;
        rest_ = now + restMs;
        return Do::exit;
    }
    [[nodiscard]] bool began(std::uint64_t now) const { return from_ == now; }
    bool due(bool wanted, std::uint64_t now) {
        if (!wanted) { *this = {}; return false; }
        if (gaveUp_ || now < next_) return false;
        next_ = now + pollMs;
        return true;
    }
    /// The idle camera is rendering: true to end it now.
    bool end(std::uint64_t now) {
        if (now - since_ >= windowMs) { since_ = now; ends_ = 0; }
        if (++ends_ > maxEnds) { gaveUp_ = true; return false; }
        return true;
    }
    void unavailable() { gaveUp_ = true; }
    [[nodiscard]] bool gaveUp() const { return gaveUp_; }

  private:
    std::uint64_t next_{}, since_{}, from_{}, rest_{};
    unsigned ends_{};
    bool gaveUp_{};
};
} // namespace sixm::rules
