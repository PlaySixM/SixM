#pragma once

// Stick motion is local to SixM's native menu. It never becomes a game key
// or a button that can complete a shortcut or be saved in a binding.
namespace sixm_menu::controller {
struct Motion {
    enum : unsigned { up = 1, down = 2, left = 4, right = 8 };
    unsigned held{}, pressed{};
    int yaw{}, pitch{}, zoom{};
    bool armed{}, orbitReady{}, zoomReady{};

    static constexpr int axis(int v, int previous) {
        if (v >= 18000 || (previous > 0 && v > 10500)) return 1;
        if (v <= -18000 || (previous < 0 && v < -10500)) return -1;
        return 0;
    }
    void update(bool enabled, int lx, int ly, int rx, int ry, unsigned buttons, bool lt, bool rt) {
        if (!enabled) { *this = {}; return; }
        // Neutral first on open, hotplug, capture end or focus return.
        const auto centred = [](int v) { return v >= -10500 && v <= 10500; };
        if (!orbitReady) orbitReady = centred(rx) && centred(ry);
        if (!zoomReady) zoomReady = !lt && !rt;
        yaw = orbitReady ? axis(rx, yaw) : 0;
        pitch = orbitReady ? axis(ry, pitch) : 0;
        zoom = zoomReady ? int(lt) - int(rt) : 0;
        const int x = axis(lx, int(bool(held & right)) - int(bool(held & left)));
        const int y = axis(ly, int(bool(held & up)) - int(bool(held & down)));
        pressed = 0;
        if (buttons & 15u) { armed = false; held = 0; return; }
        if (!x && !y) { armed = armed || (centred(lx) && centred(ly)); held = 0; return; }
        if (!armed) return;
        // A diagonal can move one row OR adjust a value, never both.
        const unsigned next = y && (!x || (held & (up | down)) ||
            (!held && (ly < 0 ? -ly : ly) >= (lx < 0 ? -lx : lx)))
            ? (y > 0 ? up : down) : (x > 0 ? right : left);
        pressed = next & ~held;
        held = next;
    }
};
inline Motion motion;
} // namespace sixm_menu::controller
