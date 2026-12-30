#pragma once
// SixM Arcade: exactly the weapons of an arena, and the player's own back as they were. Own weapons are never removed (the
// game has no way to give one back with its parts): they stay on the body, but only what the arena allows stays in the hand.
// What the arena gives and the player does not own comes from the SixM Menu plugin, the only one that can hand out a weapon
// (adapters/menu/arena_weapons_menu.inl), and is taken back by it. The body has places for 2 long guns, 2 handguns and 1
// melee weapon, and the game removes by that class only, whichever it finds first. So nothing is given into a class where the
// player has a weapon of their own: that one stands in for the arena's, with the arena's ammo. Whoever has a weapon of the
// class always has one in the match, and nothing given ever stays behind. Ammo counts by type: what each type had before is
// remembered at the first change and set back at the end. Pure; Hands does the game's part (arena_host.inl) or a test's.
// C++17 without platform headers: the menu plugin builds with the record.
#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <map>
#include <utility>
#include <vector>

namespace sixm::larp {

/// What the module tells the menu, both in the game's process (export SixMArenaArms). Not active, or no answer: the arena
/// is over, and what was given goes.
struct ArenaArmsV1 {
    static constexpr std::uint32_t most = 12;
    std::uint32_t layout{sizeof(ArenaArmsV1)}, active{}, count{};
    std::array<std::uint32_t, most> weapons{};
};

/// The menu's list: one thing to do at a time. Given: ped key and weapon.
class ArenaArmsPlan {
  public:
    static constexpr std::uint64_t retryMs = 800, busyMs = 15000;
    static constexpr unsigned tries = 6, refusals = 2;
    struct Todo {
        enum Kind { none, give, take } kind{none};
        std::uint64_t ped{};
        std::uint32_t hash{};
    };
    /// owns(hash): the player's character has it now. ped 0: no character.
    /// Body: bool owns(hash); std::vector<std::uint32_t> carried(); int cls(hash): 3 long gun, 2 handgun, 1 melee, else not one
    /// of these. Who stands in for what is in stands() afterwards.
    template <class Body> Todo step(std::uint64_t now, const ArenaArmsV1 &want, std::uint64_t ped, Body &&body) {
        if (busy_ && now - since_ < busyMs) return {};
        busy_ = false;
        const bool on = want.layout == sizeof(ArenaArmsV1) && want.active;
        const auto wanted = [&](std::uint32_t h) {
            for (std::uint32_t i = 0; on && i < std::min(want.count, ArenaArmsV1::most); ++i)
                if (want.weapons[i] == h) return true;
            return false;
        };
        if (!on) tried_.clear(), stands_.clear(), last_.clear();
        for (auto it = stands_.begin(); it != stands_.end();) it = standsPed_ == ped && wanted(it->first) ? std::next(it) : stands_.erase(it);
        standsPed_ = ped;
        for (const auto &g : given_)
            if ((g.ped != ped && ped) || !wanted(g.hash)) return go(now, {Todo::take, g.ped, g.hash});
        if (!on || !ped) return {};
        std::vector<std::uint32_t> own;  // read when it is needed: a hundred natives
        bool read = false;
        for (std::uint32_t i = 0; i < std::min(want.count, ArenaArmsV1::most); ++i) {
            const auto h = want.weapons[i];
            if (!h) continue;
            if (body.owns(h)) {
                stands_.erase(h);
                continue;
            }
            if (const auto s = stands_.find(h); s != stands_.end()) {
                if (body.owns(s->second)) continue;
                stands_.erase(s);
            }
            if (!std::exchange(read, true))
                for (const auto w : body.carried())
                    if (w && !gave(ped, w)) own.push_back(w);
            auto &t = tried_[{ped, h}];
            // Its class is not known: it could never be taken back, so any gun of theirs is better. The same when the game
            // does not take it.
            const int cls = body.cls(h);
            const bool any = cls < 1 || cls > 3 || t.first >= refusals;
            if (const auto s = pick(h, cls, any, own, wanted, body)) {
                stands_[h] = s, last_[cls] = s;
                continue;
            }
            if (t.first >= tries || now < t.second) continue;
            ++t.first, t.second = now + retryMs;
            return go(now, {Todo::give, ped, h});
        }
        return {};
    }
    /// The job is done. ok: given and it was not the player's own, or taken back (or it cannot be: it is forgotten).
    void done(const Todo &t, bool ok) {
        busy_ = false;
        const auto at = std::find_if(given_.begin(), given_.end(), [&](const Todo &g) { return g.ped == t.ped && g.hash == t.hash; });
        if (t.kind == Todo::take && at != given_.end()) given_.erase(at);
        if (t.kind == Todo::give && ok && at == given_.end()) given_.push_back(t);
    }
    void cancel() { busy_ = false; }
    /// The arena's weapon -> the player's own that is used for it.
    const std::map<std::uint32_t, std::uint32_t> &stands() const { return stands_; }
    bool gave(std::uint64_t ped, std::uint32_t hash) const {
        return std::any_of(given_.begin(), given_.end(), [&](const Todo &g) { return g.ped == ped && g.hash == hash; });
    }
    bool idle() const { return !busy_ && given_.empty(); }

  private:
    /// One of their own for h: of its class, one no other weapon of the arena uses, and not the one of the step before.
    template <class Wanted, class Body> std::uint32_t pick(std::uint32_t h, int cls, bool any, const std::vector<std::uint32_t> &own, Wanted &&wanted, Body &&body) const {
        std::uint32_t best = 0;
        int most = 0;
        for (const auto w : own) {
            const int c = body.cls(w);
            if (w == h || (c != cls && !any) || (any && c != cls && c != 2 && c != 3)) continue;
            const bool used = wanted(w) || std::any_of(stands_.begin(), stands_.end(), [&](const auto &s) { return s.second == w; });
            const auto l = last_.find(cls);
            const int good = 1 + (c == cls && cls > 0 ? 8 : 0) + (used ? 0 : 4) + (l == last_.end() || l->second != w ? 2 : 0);
            if (good > most) best = w, most = good;
        }
        return best;
    }
    Todo go(std::uint64_t now, Todo t) { return busy_ = true, since_ = now, t; }
    std::vector<Todo> given_;
    std::map<std::uint32_t, std::uint32_t> stands_;
    std::map<int, std::uint32_t> last_;  ///< the last stand-in of a class
    std::uint64_t standsPed_{};
    std::map<std::pair<std::uint64_t, std::uint32_t>, std::pair<unsigned, std::uint64_t>> tried_;
    bool busy_{};
    std::uint64_t since_{};
};

/// The module's side.
/// Hands: std::uint64_t body(); std::uint32_t inHand(), unarmed(); void draw(hash); bool owns(hash);
///        std::uint32_t type(hash); int ammo(type); void setAmmo(type, n).
class ArenaArms {
  public:
    struct Item {
        std::uint32_t hash{};
        int ammo{};
        std::uint32_t use{};  ///< the player's own weapon that stands in for it, 0: itself
        std::uint32_t real() const { return use ? use : hash; }
    };
    template <class Hands> void enter(Hands &hands) {
        if (on_) return;
        pay(hands);
        on_ = true, body_ = hands.body(), before_ = hands.inHand(), items_.clear(), drawn_ = told_ = false;
    }
    template <class Hands> void loadout(Hands &hands, std::vector<Item> items) {
        if (!on_) enter(hands);
        if (items.size() > ArenaArmsV1::most) items.resize(ArenaArmsV1::most);
        items_ = std::move(items), filled_.assign(items_.size(), false), drawn_ = false;
    }
    /// The menu says, again and again, which own weapon stands in for one of the arena's (0: none does).
    void standIn(std::uint32_t hash, std::uint32_t own) {
        told_ = true;
        for (std::size_t i = 0; i < items_.size(); ++i)
            if (items_[i].hash == hash && items_[i].use != own) items_[i].use = own, filled_[i] = false, drawn_ = drawn_ && i > 0;
    }
    /// No menu speaks (it is missing, or an older one): better the weapon they came in with than none.
    template <class Hands> bool makeDo(Hands &hands) {
        if (!on_ || told_ || items_.empty() || filled_[0] || !before_ || before_ == hands.unarmed() || !hands.owns(before_)) return false;
        items_[0].use = before_;
        return true;
    }
    /// A few times a second. True: something was in the hand that does not belong there.
    template <class Hands> bool step(Hands &hands) {
        if (!on_) return pay(hands), false;
        const auto body = hands.body();
        if (!body) return false;
        // Another body of the same character has the same ammo: what is remembered stays.
        if (body != body_) {
            body_ = body, filled_.assign(items_.size(), false), drawn_ = false, before_ = 0;
            for (auto &i : items_) i.use = 0;
        }
        for (std::size_t i = 0; i < items_.size(); ++i) {
            if (filled_[i] || !hands.owns(items_[i].real())) continue;
            filled_[i] = true;
            if (const auto t = hands.type(items_[i].real())) {
                was_.try_emplace(t, hands.ammo(t));
                int sum = 0;  // two weapons of one type share it
                for (std::size_t k = 0; k <= i; ++k)
                    if (filled_[k] && hands.type(items_[k].real()) == t) sum += items_[k].ammo;
                hands.setAmmo(t, sum);
            }
        }
        const auto now = hands.inHand();
        const auto mine = [&](std::uint32_t h) { return std::any_of(items_.begin(), items_.end(), [&](const Item &i) { return i.real() == h; }); };
        const std::uint32_t first = !items_.empty() && filled_[0] ? items_[0].real() : 0;
        if (first && !drawn_) {
            drawn_ = now == first;
            if (!drawn_) hands.draw(first);
            return false;
        }
        if (now == hands.unarmed() || !now || mine(now)) return false;
        hands.draw(first ? first : hands.unarmed());
        return true;
    }
    /// The arena is over: ammo as it was, the weapon that was in the hand back in it. Without a body at that moment the ammo
    /// waits for the next one (step).
    template <class Hands> void leave(Hands &hands) {
        if (!on_) return;
        on_ = false;
        if (hands.body() == body_ && body_) {
            if (before_ && hands.owns(before_)) hands.draw(before_);
            else hands.draw(hands.unarmed());
        }
        pay(hands);
        items_.clear(), filled_.clear();
    }
    /// What is still owed is not for the next body: it is another character's.
    void forget() {
        if (!on_) was_.clear();
    }
    ArenaArmsV1 record() const {
        ArenaArmsV1 r;
        r.active = on_, r.count = std::uint32_t(items_.size());
        for (std::size_t i = 0; i < items_.size(); ++i) r.weapons[i] = items_[i].hash;
        return r;
    }
    bool on() const { return on_; }
    /// The first weapon that did not come yet, 0: all are there.
    std::uint32_t missing() const {
        for (std::size_t i = 0; i < items_.size(); ++i)
            if (!filled_[i]) return items_[i].hash;
        return 0;
    }

  private:
    template <class Hands> void pay(Hands &hands) {
        if (was_.empty() || !hands.body()) return;
        for (const auto &[t, n] : was_) hands.setAmmo(t, n);
        was_.clear();
    }
    bool on_{}, drawn_{}, told_{};
    std::uint64_t body_{};
    std::uint32_t before_{};
    std::vector<Item> items_;
    std::vector<bool> filled_;
    std::map<std::uint32_t, int> was_;  ///< the player's own ammo by type, until it is back
};

}  // namespace sixm::larp
