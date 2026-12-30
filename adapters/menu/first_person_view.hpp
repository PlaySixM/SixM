#pragma once
// F8 menu > First Person: the view another tool switched. The PC ports have a first-person key of their own (F7), which
// does the same as the menu's F12 without a word: the menu's switch stayed Off and the next F12 seemed to do nothing.
// The menu now follows it. Only a change right after that key counts: the game goes to first person by itself too
// (scopes, scenes) and nobody wants a notice for those. Pure logic; the menu reads the game (firstperson.cpp).
#include <cstdint>

namespace sixm::menu {

/// The game's answer to IS_FIRST_PERSON_CAMERA_ACTIVE: a bool, so only the low byte of the cell is its own.
constexpr int viewOf(std::uint32_t cell) { return (cell & 0xFFu) != 0 ? 1 : 0; }

class ViewWatch {
    double key_{-1e9};
    int seen_{-1};
    bool first_{};
    bool ours_{}, pressed_{};   ///< the menu's own switch was on at the last look; the port's key went down under it
    double oursEnded_{};

public:
    enum class Say { nothing, on, off, stays };  ///< stays: the menu let go, the port did not
    static constexpr int portKey = 0x76;       ///< F7
    static constexpr double followS = 1.5;     ///< how long after the key a change of the view is the key's
    static constexpr double settleS = 0.4;     ///< the view follows the menu's switch a moment later

    /// key: the port's key went down now. view: the game's word on the view (1 first person, 0 not, -1 unknown).
    /// ours: the menu's own First Person is on or still switching back.
    Say tick(bool key, int view, bool ours, double now) {
        if (key) key_ = now;
        if (view < 0) return Say::nothing;
        const int before = seen_;
        seen_ = view;
        if (ours) {
            pressed_ = key || (ours_ ? pressed_ : first_);
            ours_ = true;
            first_ = false;
            return Say::nothing;
        }
        if (ours_) ours_ = false, oursEnded_ = now;
        if (key || !view) pressed_ = false;
        if (pressed_) {  // F12, F7, F12: the port took the view over and still holds it
            if (now - oursEnded_ < settleS) return Say::nothing;
            pressed_ = false;
            first_ = true;
            return Say::stays;
        }
        if (!view && first_) { first_ = false; return Say::off; }  // left by the key, by the menu or by the game
        if (view && before == 0 && !first_ && now - key_ <= followS) { first_ = true; return Say::on; }
        return Say::nothing;
    }
    /// First person is on by the port's key.
    bool first() const { return first_; }
};
}  // namespace sixm::menu
