#pragma once
// SixM starter weapons (0.2.43): a server with gameplay.toml [spawn] starter_weapons gives every player who joins those
// weapons (the Online preset: one pistol with 120 rounds, as GTA Online), and again when the game took one away (a death,
// an arrest, a new body), but never more ammo for a weapon the player still owns.
//
//   server (server/starter_weapons.hpp)  --player.starter_weapons {serial, reason, weapons}-->  client
//   client (client/starter_weapons_link.hpp)  --StarterWeaponsV1 (this file, a Local\ record the client owns)-->  the
//   SixM Menu plugin (adapters/menu/starter_weapons_menu.inl), which gives them with the game's inventory give
//   (VI_GIVE_ITEM_TO_PED_ASYNC through Kerosene's vspawn::giveItemRaw, the give the F8 Weapons page uses; GTA VI has no
//   GIVE_WEAPON_TO_PED, WEAPONS.md 3a), sets the ammo with SET_PED_AMMO_BY_TYPE and, only where the server allows the
//   experimental components (0.2.43 final review #7), fits a suppressor on the drawn weapon object (ComponentFit below).
//
// The rules (StarterWeaponPlan below, pure and tested headless in tests/starter_weapons_tests.cpp):
//   * An occasion: a new join (a new client connection), a new serial from the server (a respawn), a new player ped (a
//     character switch, a creator body), or the player back on their feet after being dead, arrested, in a cutscene, a
//     fade or a switch. It is acted on once the player has stood alive and free for settleMs.
//   * On an occasion each starter weapon the player does not own (carried, held or in the inventory) is given, and the
//     ammo of its type raised to the configured amount if it is lower (never added on top). A weapon the player owns is
//     left alone, ammo included: no refill. A give that does not land is retried twice, then left until the next occasion.
//   * Story mode: GTA VI's story characters keep their inventory in the story save, and SixM blocks story saves only
//     while connected (live_pause.hpp "saves", released 5 s after leaving). So every weapon SixM gave is taken back from
//     the ped it went to when the client is gone for leaveGraceMs (left, closed or stalled), and its ammo type put back
//     to at most what the ped had before. A weapon the player owned before is never given, so never taken. The game
//     removes by carry class only (the first weapon of that class it finds), so while the body carries any other weapon
//     of that class the take-back is skipped and logged (takeBackHitsOwn, final review #8): the player's own pistol never
//     loses its attachments or ammo to it.
//   * No refill by leaving and coming back in the same client run, or by changing bodies: the weapon comes back with
//     the ammo it had when it was taken back or on the last body. A death or a respawn notice gives it in full again.
// Old pieces: an older server never grants starterWeaponsCapability (no notice, no record: nothing happens); an older
// client never asks for it (the server sends nothing); an older menu never opens the record.
// C++17 and no platform headers: the menu plugin builds with it, the tests on every platform.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <type_traits>
#include <utility>
#include <vector>

namespace sixm::larp {

struct StarterWeaponsV1 {
    static constexpr auto channelName = L"StarterWeaponsV1";
    static constexpr std::uint32_t maxWeapons = 8;
    static constexpr std::int32_t maxAmmo = 9999;
    static constexpr std::uint32_t maxComponents = 4;
    enum Reason : std::uint32_t { other = 0, join = 1, respawn = 2, arrest = 3 };
    struct Weapon {
        std::uint32_t hash{};  ///< the game's weapon hash (joaat of its name)
        std::int32_t ammo{};   ///< the ammo of its type the grant gives at least (0: the ammo is left alone, melee)
        std::array<std::uint32_t, maxComponents> components{};  ///< weapon components fitted when drawn (0: none)
    };
    std::uint32_t layout{sizeof(StarterWeaponsV1)};
    std::uint32_t pid{};         ///< the game process the client serves
    std::uint64_t connection{};  ///< the client's nonce for this run: another one is another join
    std::uint64_t stamp{};       ///< GetTickCount64 of the write; refreshed every second
    std::uint32_t live{};        ///< 1: admitted into the world on a server that granted starterWeaponsCapability
    std::uint32_t serial{};      ///< the server's serial of the last notice: a new one is an occasion
    std::uint32_t reason{};      ///< Reason of that notice
    std::uint32_t count{};       ///< weapons used
    std::array<Weapon, maxWeapons> weapons{};
};
static_assert(std::is_trivially_copyable_v<StarterWeaponsV1> && sizeof(StarterWeaponsV1) == 40 + 8 * 24,
              "the channel's layout must not change within a release");

/// What the menu makes of the record this tick.
struct StarterLink {
    bool online{};                ///< a fresh, live record for this game
    std::uint64_t connection{};
    std::uint32_t serial{}, reason{}, count{};
    std::array<StarterWeaponsV1::Weapon, StarterWeaponsV1::maxWeapons> weapons{};
};

/// A record older than this is a client that stopped (a stall or a crash): the menu treats it as gone.
inline constexpr std::uint64_t starterStaleMs = 4000;

/// The record as read (`present`: the client's mapping exists and was read), checked: the layout, this game, a fresh
/// stamp, live, and only well-formed weapons (a zero hash dropped, ammo clamped to 0..maxAmmo, duplicates dropped).
inline StarterLink readStarterLink(const StarterWeaponsV1 &r, bool present, std::uint32_t pid, std::uint64_t now) {
    StarterLink l;
    if (!present || r.layout != sizeof(StarterWeaponsV1) || r.pid != pid || !r.connection || r.live != 1 || !r.stamp ||
        r.stamp > now || now - r.stamp > starterStaleMs || r.count > StarterWeaponsV1::maxWeapons)
        return l;
    l.online = true;
    l.connection = r.connection;
    l.serial = r.serial;
    l.reason = r.reason;
    for (std::uint32_t i = 0; i < r.count; ++i) {
        const auto &w = r.weapons[i];
        if (!w.hash) continue;
        bool seen = false;
        for (std::uint32_t k = 0; k < l.count; ++k) seen = seen || l.weapons[k].hash == w.hash;
        if (seen) continue;
        auto &out = l.weapons[l.count++];
        out = {w.hash, std::clamp<std::int32_t>(w.ammo, 0, StarterWeaponsV1::maxAmmo), {}};
        std::uint32_t n = 0;
        for (const auto c : w.components)
            if (c) out.components[n++] = c;
    }
    return l;
}

/// The player's ped as the menu reads it this tick.
struct StarterPed {
    std::uint64_t key{};  ///< 0: no player ped
    bool alive{};         ///< not dead or dying
    bool free{};          ///< not being arrested, no cutscene, no fade, no character switch
};

/// One thing for the menu to do (it runs it on Kerosene's worker fiber and reports back with given() or revoked()).
struct StarterAction {
    enum class Kind { none, give, revoke };
    Kind kind{Kind::none};
    std::uint64_t ped{};          ///< the ped key it is for
    std::uint32_t hash{};
    std::int32_t ammo{};          ///< give: raise the ammo of its type to at least this (0: leave it alone)
    std::int32_t restoreAmmo{-1}; ///< revoke: lower the ammo of its type to at most this (-1: leave it alone)
};

class StarterWeaponPlan {
  public:
    static constexpr std::uint64_t settleMs = 3000;       ///< alive and free this long before an occasion is acted on
    static constexpr std::uint64_t retryMs = 2000;        ///< between two gives of one weapon in one occasion
    static constexpr std::uint64_t leaveGraceMs = 1500;   ///< the client gone this long: what SixM gave is taken back
    static constexpr std::uint64_t busyTimeoutMs = 20000; ///< a job that never reported is forgotten
    static constexpr unsigned maxTries = 3;               ///< gives per weapon per occasion
    static constexpr std::size_t maxGrants = 32;          ///< peds x weapons remembered for taking back

    enum class Given { failed, given, owned };  ///< owned: the player had it when the job looked again (nothing given)
    struct Grant {
        std::uint64_t ped{};
        std::uint32_t hash{};
        std::int32_t ammoBefore{-1};  ///< the ammo of its type before SixM gave it (-1 unknown)
    };
    enum class Occasion { none, join, resume, serial, body, recovered };

    /// The next thing to do, or none. `owned[i]`: whether the player's ped owns link.weapons[i] (1 yes, 0 no, -1 not
    /// read); read by the menu only while wantsFacts() (an occasion is due).
    StarterAction step(std::uint64_t now, const StarterLink &link, const StarterPed &ped, const int *owned) {
        if (busy_) {
            if (now - busySince_ < busyTimeoutMs) return {};
            busy_ = false;  // a job that never came back: its weapon is tried again (a give) or forgotten (a revoke)
            ++timeouts_;
        }
        if (!link.online) {
            if (online_) { online_ = false; offlineSince_ = now; due_ = false; }
            if (grants_.empty() || now - offlineSince_ < leaveGraceMs) return {};
            const Grant g = grants_.front();
            return start(now, {StarterAction::Kind::revoke, g.ped, g.hash, 0, g.ammoBefore});
        }
        if (!online_ || link.connection != connection_) {
            const bool resumed = connected_ && link.connection == connection_;
            if (!resumed) { stash_.clear(); carried_.clear(); }
            connection_ = link.connection;
            connected_ = true;
            online_ = true;
            serial_ = link.serial;
            arm(resumed ? Occasion::resume : Occasion::join);
        } else if (link.serial != serial_) {
            serial_ = link.serial;
            stash_.clear();  // a respawn: a full grant again for what the game took
            carried_.clear();
            arm(Occasion::serial);
        }
        if (ped.key != ped_) {
            // A new body in the same session (a look change, a character switch): a weapon the last body had from SixM
            // comes with the ammo it had there, not a full grant (no refill by changing bodies). A death clears it.
            for (const auto &c : carried_) remember(c.first, c.second);
            carried_.clear();
            ped_ = ped.key;
            settling_ = false;
            if (ped.key) arm(Occasion::body);
        }
        if (!ped.alive && ped.key) carried_.clear();  // died: a respawn may give it in full again
        if (!ped.key || !ped.alive || !ped.free) {
            down_ = true;
            settling_ = false;
            return {};
        }
        if (down_) {
            down_ = false;
            arm(Occasion::recovered);
        }
        if (!settling_) {
            settling_ = true;
            settledSince_ = now;
        }
        if (!due_ || now - settledSince_ < settleMs || !owned) return {};
        bool pending = false;
        for (std::uint32_t i = 0; i < link.count; ++i) {
            if (done_[i]) continue;
            if (owned[i] == 1) { done_[i] = true; ++alreadyOwned_; continue; }
            if (tries_[i] >= maxTries) { done_[i] = true; ++gaveUp_; continue; }
            if (now < nextTry_[i]) { pending = true; continue; }
            if (owned[i] < 0) {  // the game did not say: counts as a try, read again later
                ++tries_[i];
                nextTry_[i] = now + retryMs;
                pending = true;
                continue;
            }
            ++tries_[i];
            nextTry_[i] = now + retryMs;
            const auto &w = link.weapons[i];
            std::int32_t ammo = w.ammo;
            for (const auto &s : stash_)
                if (s.first == w.hash && w.ammo > 0) ammo = std::min(w.ammo, std::max(1, s.second));
            index_ = i;
            startGeneration_ = generation_;
            return start(now, {StarterAction::Kind::give, ped.key, w.hash, ammo, -1});
        }
        if (!pending) due_ = false;
        return {};
    }
    /// The menu's give job finished. ammoBefore: the ammo of its type before the give (-1 unknown).
    void given(const StarterAction &a, Given result, std::int32_t ammoBefore) {
        if (!busy_ || a.kind != StarterAction::Kind::give) return;
        busy_ = false;
        if (result == Given::failed) { ++failed_; return; }
        if (startGeneration_ == generation_ && index_ < done_.size()) done_[index_] = true;  // not if a new occasion came meanwhile
        for (auto it = stash_.begin(); it != stash_.end();)
            it = it->first == a.hash ? stash_.erase(it) : it + 1;
        if (result == Given::owned) { ++alreadyOwned_; return; }
        ++given_;
        for (const auto &g : grants_)
            if (g.ped == a.ped && g.hash == a.hash) return;  // given again after the game took it: the first "before" holds
        if (grants_.size() >= maxGrants) { grants_.erase(grants_.begin()); ++forgotten_; }
        grants_.push_back({a.ped, a.hash, ammoBefore});
    }
    /// The menu's take-back job finished (the weapon is gone, or the ped is, or it could not be removed: the grant is
    /// forgotten either way, so a ped that cannot be changed is not tried forever). ammoLeft: the weapon's ammo when it
    /// was taken (-1 unknown), given back if the same connection comes back.
    void revoked(const StarterAction &a, bool removed, std::int32_t ammoLeft) {
        if (!busy_ || a.kind != StarterAction::Kind::revoke) return;
        busy_ = false;
        for (auto it = grants_.begin(); it != grants_.end(); ++it)
            if (it->ped == a.ped && it->hash == a.hash) { grants_.erase(it); break; }
        if (removed) ++revoked_;
        else ++keptBack_;
        if (removed && ammoLeft >= 0) remember(a.hash, ammoLeft);
    }
    /// The menu read the ammo of a weapon SixM gave the player's current body (four times a second): remembered for the
    /// next body of this session.
    void ammoSeen(std::uint64_t ped, std::uint32_t hash, std::int32_t ammo) {
        if (ped != ped_ || ammo < 0) return;
        for (auto &c : carried_)
            if (c.first == hash) { c.second = ammo; return; }
        carried_.push_back({hash, ammo});
    }

    /// The menu could not start the job (its queue is full): nothing happened, the plan asks again later.
    void cancel(const StarterAction &a) {
        if (!busy_ || a.kind == StarterAction::Kind::none) return;
        busy_ = false;
        if (a.kind == StarterAction::Kind::give && index_ < tries_.size() && tries_[index_]) --tries_[index_];
    }
    bool busy() const { return busy_; }
    /// Nothing of SixM's is on a story character and nothing more comes: the client is gone and all is taken back.
    bool settled() const { return !online_ && !busy_ && grants_.empty(); }
    bool online() const { return online_; }
    bool wantsFacts() const { return due_ && online_ && !busy_; }
    Occasion occasion() const { return occasion_; }
    const std::vector<Grant> &grants() const { return grants_; }
    struct Counts { unsigned given, owned, failed, gaveUp, revoked, keptBack, timeouts, forgotten; };
    Counts counts() const { return {given_, alreadyOwned_, failed_, gaveUp_, revoked_, keptBack_, timeouts_, forgotten_}; }

  private:
    void remember(std::uint32_t hash, std::int32_t ammo) {
        for (auto &s : stash_)
            if (s.first == hash) { s.second = ammo; return; }
        stash_.push_back({hash, ammo});
    }
    StarterAction start(std::uint64_t now, StarterAction a) {
        busy_ = true;
        busySince_ = now;
        return a;
    }
    void arm(Occasion why) {
        due_ = true;
        occasion_ = why;
        ++generation_;
        settling_ = false;  // the player stands free for settleMs from now (a join, a respawn, a new body)
        done_.fill(false);
        tries_.fill(0);
        nextTry_.fill(0);
    }

    bool online_{}, connected_{}, due_{}, down_{}, busy_{}, settling_{};
    std::uint64_t connection_{}, ped_{}, settledSince_{}, offlineSince_{}, busySince_{};
    std::uint32_t serial_{}, index_{}, generation_{}, startGeneration_{};
    Occasion occasion_{Occasion::none};
    std::array<bool, StarterWeaponsV1::maxWeapons> done_{};
    std::array<unsigned, StarterWeaponsV1::maxWeapons> tries_{};
    std::array<std::uint64_t, StarterWeaponsV1::maxWeapons> nextTry_{};
    std::vector<Grant> grants_;
    std::vector<std::pair<std::uint32_t, std::int32_t>> stash_;    ///< hash -> ammo it comes back with (same session)
    std::vector<std::pair<std::uint32_t, std::int32_t>> carried_;  ///< hash -> ammo on the current body (from the menu)
    unsigned given_{}, alreadyOwned_{}, failed_{}, gaveUp_{}, revoked_{}, keptBack_{}, timeouts_{}, forgotten_{};
};

/// 0.2.43 final review #8: the game's only verified remove is _REMOVE_PED_WEAPONS_OF_TYPE(ped, carry class), which takes
/// the FIRST carried weapon of that class (Kerosene's weapons.cpp; there is no remove by hash, and the remove by GUID
/// needs natives nothing here has checked). Taking back the starter weapon `given` (carry class `cls`) could therefore
/// take one of the player's own instead (its attachments and ammo lost, and saved to the story). True when the body
/// carries any other weapon of that class, or one whose class is unknown (`carried`: each carried weapon and its class,
/// -1 unknown): then the take-back is skipped. Also true when `given` has no class to remove by (nothing can be done).
inline bool takeBackHitsOwn(std::uint32_t given, int cls, const std::vector<std::pair<std::uint32_t, int>> &carried) {
    if (cls <= 0) return true;
    for (const auto &c : carried)
        if (c.first != given && c.first && (c.second == cls || c.second < 0)) return true;
    return false;
}

/// 0.2.43 r3 review fix 9: the ammo of the take-back's type, whatever came of the take-back. Removed or not (skipped
/// because the body carries the player's own weapon of that class: no verified native removes one weapon by hash, and
/// the remove by GUID needs a GUID nothing here can read), SixM's ammo goes: the type back to at most what the ped had
/// before the give (`restoreAmmo`, 0 when it had none). The ammo `now`; returns the value to set, or -1 to leave it (not
/// above it, or the ammo before the give unknown: the player's own ammo is never guessed at).
inline std::int32_t takeBackAmmo(std::int32_t now, std::int32_t restoreAmmo) {
    return restoreAmmo >= 0 && now > restoreAmmo ? restoreAmmo : -1;
}

/// The game's script arrays (VISE re-deep: GET_PED_NEARBY_PEDS, GET_MOD_ITEMS_ON_VEHICLE, _GET_MODIFICATIONS_OF_WEAPON_ITEM,
/// _ADD_WEAPON_OBJECT_COMPONENTS): a 0x28-byte header (u32 count at +0x08 with the capacity in the upper half, u32
/// element size at +0x10), the elements from +0x28 (a hash in the low 4 bytes of each). Pure helpers, so the layout
/// rules are tested headless; the menu reads the game's memory and calls the natives.
struct ScriptArrays {
    static constexpr std::size_t headerCells = 5;
    static constexpr std::uint32_t maxList = 256;     ///< a mods list longer than this is not believed
    static constexpr std::uint32_t maxElements = 64;  ///< elements a built array holds (at the widest element size)
    static constexpr std::size_t builtCells = headerCells + 2 * maxElements;
    static std::uint32_t count(const std::uint64_t *h) { return std::uint32_t(h[1]); }
    static std::uint32_t elementSize(const std::uint64_t *h) { return std::uint32_t(h[2]); }
    static bool sizeOk(std::uint32_t s) { return s == 4 || s == 8 || s == 16; }
    /// A game-made list's header, believed: an element size of 4, 8 or 16 and a count up to maxList.
    static bool listOk(const std::uint64_t *h) { return sizeOk(elementSize(h)) && count(h) <= maxList; }
    /// The hashes of a list (`elements`: its bytes from +0x28, count(h) * elementSize(h) of them).
    static std::vector<std::uint32_t> hashes(const std::uint64_t *h, const unsigned char *elements) {
        std::vector<std::uint32_t> out;
        if (!listOk(h) || !elements) return out;
        for (std::uint32_t i = 0; i < count(h); ++i) {
            std::uint32_t v = 0;
            std::memcpy(&v, elements + std::size_t(i) * elementSize(h), sizeof v);
            out.push_back(v);
        }
        return out;
    }
    /// The array _ADD_WEAPON_OBJECT_COMPONENTS is given for one component (`out`: builtCells cells): the header the
    /// game itself made for its mods list, copied, with the count set to 1 (its capacity, element size and the rest as
    /// the game wrote them), and EVERY element cell holding the component. So however the game reads it (one element at
    /// the stated size; or, were the count elsewhere, up to 16 elements of up to 16 bytes) it reads only this component
    /// and nothing past the buffer. False (nothing built) for a header that is not believed or a list that was empty.
    static bool build(const std::uint64_t *gameHeader, std::uint32_t component, std::uint64_t *out) {
        if (!gameHeader || !out || !component || !listOk(gameHeader) || count(gameHeader) == 0) return false;
        if (elementSize(gameHeader) > 16) return false;
        for (std::size_t i = 0; i < headerCells; ++i) out[i] = gameHeader[i];
        out[1] = (gameHeader[1] & 0xFFFFFFFF00000000ull) | 1u;
        const std::uint64_t cell = elementSize(gameHeader) == 4 ? (std::uint64_t(component) << 32) | component : component;
        for (std::size_t i = headerCells; i < builtCells; ++i) out[i] = cell;
        return true;
    }
};

/// Which component the SixM Menu fits next on a drawn starter weapon (0.2.43 final review #7: experimental, only when
/// the server sends components, which it does only with [spawn] starter_weapons_components_experimental = true). The
/// configured components are suppressor candidates, tried in order; a candidate is tried only when the game lists it
/// as a mod of that weapon (_GET_MODIFICATIONS_OF_WEAPON_ITEM), never blind. After a fit the menu waits a tick, then
/// asks whether it is on the weapon object (_IS_WEAPON_MOD_ON_WEAPON_OBJECT) and whether the weapon is silenced
/// (_IS_PED_CURRENT_WEAPON_SILENCED): silenced keeps it (the winner, the only one fitted on later draws); on but not
/// silenced is taken off again and not tried again; not on is tried again on a later draw, at most maxTries times. At
/// most maxCalls fits a session until one is seen to work; a fit native that does not return switches it all off.
class ComponentFit {
  public:
    static constexpr unsigned maxTries = 3, maxCalls = 48;
    enum class Skip { none, notListed, noList };
    /// The component to fit now on a drawn `weapon` with `candidates` (0s ignored); `mods`: the game's mods list for the
    /// weapon (nullptr: not read). 0: nothing to fit. `skipped`: why candidates were passed over (for the log).
    std::uint32_t next(std::uint32_t weapon, const std::array<std::uint32_t, 4> &candidates, const std::vector<std::uint32_t> *mods,
                       Skip *skipped = nullptr) {
        if (skipped) *skipped = Skip::none;
        if (off_ || !weapon) return 0;
        auto &w = weapons_[weapon];
        if (w.winner) return w.winner;  // a fit seen to work this session: on every draw (each draw is a new object)
        if (calls_ >= maxCalls) return 0;
        for (const auto c : candidates) {
            if (!c || w.bad.count(c)) continue;
            if (!mods) {
                if (skipped) *skipped = Skip::noList;
                return 0;
            }
            if (std::find(mods->begin(), mods->end(), c) == mods->end()) {
                w.bad.insert(c);
                if (skipped) *skipped = Skip::notListed;
                continue;
            }
            return c;
        }
        return 0;
    }
    /// The fit native was called for `component` (returned: whether the call came back).
    void called(bool returned) {
        ++calls_;
        if (!returned) off_ = true;
    }
    enum class Verdict { kept, takeOff, again, dropped };
    /// What a fit came to, read a tick later on the same weapon object.
    Verdict seen(std::uint32_t weapon, std::uint32_t component, bool on, bool silenced) {
        auto &w = weapons_[weapon];
        if (silenced) {
            w.winner = component;
            w.tries.erase(component);
            return Verdict::kept;
        }
        if (on) {
            w.bad.insert(component);
            if (w.winner == component) w.winner = 0;
            return Verdict::takeOff;
        }
        return tried(w, component);
    }
    /// The weapon object changed before the fit could be read (put away, swapped): counts as a try.
    Verdict lost(std::uint32_t weapon, std::uint32_t component) { return tried(weapons_[weapon], component); }
    void switchOff() { off_ = true; }
    bool off() const { return off_; }
    unsigned calls() const { return calls_; }
    std::uint32_t winner(std::uint32_t weapon) const {
        const auto it = weapons_.find(weapon);
        return it == weapons_.end() ? 0 : it->second.winner;
    }

  private:
    struct Weapon {
        std::uint32_t winner{};
        std::set<std::uint32_t> bad;
        std::map<std::uint32_t, unsigned> tries;
    };
    Verdict tried(Weapon &w, std::uint32_t component) {
        if (++w.tries[component] < maxTries) return Verdict::again;
        w.bad.insert(component);
        if (w.winner == component) w.winner = 0;
        return Verdict::dropped;
    }
    std::map<std::uint32_t, Weapon> weapons_;
    unsigned calls_{};
    bool off_{};
};

}  // namespace sixm::larp
