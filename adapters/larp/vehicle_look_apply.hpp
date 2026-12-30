#pragma once
// 0.2.43: putting the server's look on the game's copy of a car, without a ViceHook change (VEHICLES.md 3A, "Game,
// fallback"). The shipped ViceHook has no look export (remoteVehicleSetLook / remoteVehicleReadLook are not in it), so
// the game module fits the slots itself on the car's own handle once OwnedVehicles proves it (resolveCar). Limits of
// this path: only cars the player's nearby-vehicle list holds, and no kit change (a preset of another kit needs the car
// made with it: ViceHook's create would have to take the look before creation). Pure logic over a small game interface,
// so the schedule is tested without the game:
//   - 0.2.43 car colour fix: the factory preset first (the look's, or the one its paint picks, on every copy), then the
//     slots once it settled;
//   - the first pass fits every slot whose item differs (the current item is removed first);
//   - checks at 0.4 s, 1 s and 4 s: when every slot holds its item the look is held (appliedRev); otherwise it is
//     fitted again, and after the 4 s check the module gives up on that revision (logged) for 10 s, then tries again;
//   - a held look is checked every 5 s and put back when the game changed it (0.2.43 fix, two-client test).
// A look never names the tracker slot (shared/vehicle_look.hpp), so the tracker ViceHook removed stays off.
#include "incomplete_presets.hpp"
#include "model_presets.hpp"
#include "../../shared/vehicle_look.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <optional>
#include <vector>

namespace sixm::larp {

// ---- the factory preset (0.2.43 car colour fix) --------------------------------------------------------------------------
// Two-client test 2026-12-18 (build 94d8a55): one player's F8 Animus red on their own screen, silver on the other's, while
// the friend's copy read back every slot of the look (look_held 11/11). Each game creates its own copy and the game gives
// each copy one of the model's factory presets at random (Kerosene research/vehicles; the Animus has 17). The preset is
// what the car is built from, and no native reads it back, so the look never carried it: fitting the slots made the
// slot reads agree while each copy stayed the car its own preset built. Now every copy is put on one preset with
// _APPLY_VEHICLE_PRESET_BY_HASH (in game: Kerosene's police versions and tracker-free presets), the first reader's own
// copy included, so every screen builds the car the same way; the slots go on after it.
/// Presets the game draws without a body (Kerosene vehpresets.cpp: the Stockade's and the Tempesta's police kits).
inline constexpr std::uint32_t bodylessPresets[] = {0x526BC3A0u, 0x6459677Bu, 0x691E2C3Bu};
/// The look's factory preset for a look that names none: one of the copy's possible presets (its kit's), picked by
/// vlook::paintSeed. `choices` is sorted first, so the order the game lists them in does not matter. 0: none to pick.
inline std::uint32_t pickPreset(std::vector<std::uint32_t> choices, std::uint64_t seed) {
    std::erase_if(choices, [](std::uint32_t p) {
        return !p || std::find(std::begin(bodylessPresets), std::end(bodylessPresets), p) != std::end(bodylessPresets);
    });
    // 0.2.48: none that leaves out whole groups of parts (a car without tyres or a front), unless the kit has no other.
    const auto incomplete = [](std::uint32_t p) {
        return std::binary_search(std::begin(incompletePresets), std::end(incompletePresets), p);
    };
    if (!std::all_of(choices.begin(), choices.end(), incomplete)) std::erase_if(choices, incomplete);
    std::sort(choices.begin(), choices.end());
    choices.erase(std::unique(choices.begin(), choices.end()), choices.end());
    return choices.empty() ? 0 : choices[seed % choices.size()];
}
/// _GET_POSSIBLE_PRESETS_FOR_VEHICLE's managed array, its first 0x28 bytes: the count of 4-byte hashes stored from +0x28
/// (0: not a sane array). VISE vehicle-paints-cosmetics 1.0.2.1 (GET_MOD_ITEMS_IN_VEHICLE_SLOT, the same array type): u32
/// count +0x08, capacity +0x0C, element size +0x10. Kerosene read a u64 count at +0x10, which is the element size 4: its
/// Lowline had 4 presets and its police Lowline 4 where the files list 6, and every mod-item list it read had 4 items.
inline constexpr std::size_t presetArrayHead = 0x28, maxPresets = 256;
inline std::size_t presetArrayCount(const std::uint8_t *head) {
    std::uint32_t count{}, capacity{}, stride{};
    std::memcpy(&count, head + 0x08, 4);
    std::memcpy(&capacity, head + 0x0C, 4);
    std::memcpy(&stride, head + 0x10, 4);
    return stride == 4 && count && count <= capacity && count <= maxPresets ? count : 0;
}

/// A health slot holding exactly 0: what every 0.2.43 game before fix 4 read and reported for a whole car (cellNumber
/// below). A viewer never puts it on (an engine set to 0 smokes: every car from an older driver would); a real health that
/// close to 0 is a moment on the way to a fire, and the next report carries it.
inline bool unreadHealth(std::uint32_t slot, std::uint32_t item) {
    return (slot == vlook::bodySlot || slot == vlook::engineSlot || slot == vlook::tankSlot) && item == vlook::health(0.f);
}

/// 0.2.48 (a player's recording, 2026-12-26): another player's car arrived beside them green, turned yellow, then red:
/// the game's own pick, the factory preset, the paint a second later. A new copy with a look to put on stays unseen until
/// the look holds, longestMs at most (riddenMs with another player in it), then fades in. Never one the local player uses,
/// nor one already seen without its look: `born` is when this game made the car, not when its handle was found.
struct FirstPaint {
    static constexpr std::uint64_t longestMs = 2000, riddenMs = 1200, lateMs = 500, fadeMs = 300;
    std::uint64_t born{}, shownAt{};
    bool hidden{}, done{};
    bool busy() const { return hidden && !done; }
    /// The alpha to set now; 255: whole again (once); -1: leave it alone.
    int alpha(bool wanted, bool pending, bool used, std::uint64_t now, bool ridden = false) {
        if (done) return -1;
        if (!born) born = now ? now : 1;
        if (used || (!hidden && ((wanted && !pending) || now - born > lateMs))) {
            done = true;
            return hidden ? 255 : -1;
        }
        if (!hidden && !wanted) return -1;
        hidden = true;
        if (!shownAt && wanted && pending && now - born < (ridden ? riddenMs : longestMs)) return 0;
        if (!shownAt) shownAt = now ? now : 1;
        if (now - shownAt >= fadeMs) {
            done = true;
            return 255;
        }
        return int(51 + 204 * (now - shownAt) / fadeMs);
    }
};

struct LookApplier {
    static constexpr std::uint64_t checkMs[] = {400, 1000, 4000};
    /// 0.2.43 fix (two-client test 2026-12-18: shared cars in another paint on the other screen): a look that
    /// held is checked again every verifyEveryMs and put back when the game changed it (a re-roll on stream-in, a part
    /// the game fitted itself); a revision given up on is tried again after retryAfterMs instead of never.
    static constexpr std::uint64_t verifyEveryMs = 5000, retryAfterMs = 10000;
    /// 0.2.43 car colour fix: after a preset goes on, the game swaps the car's parts over the next frames (Kerosene saw it
    /// take up to ~1 s); the slots are checked (and fitted) only once it had that long.
    static constexpr std::uint64_t presetSettleMs = 1000;
    std::uint64_t rev{}, appliedRev{}, gaveUpRev{};
    std::uint64_t startedAt{}, nextVerify{}, retryAt{};
    unsigned step{};  ///< checks done for `rev`
    enum class Event { none, applied, held, refitted, gaveUp, drifted };
    struct Result {
        Event event{};
        unsigned asked{}, held{}, fitted{}, unknown{};
        std::uint32_t mismatchSlot{}, expectedItem{};
        std::int64_t actualItem{-1};
        std::uint32_t preset{};  ///< the factory preset this look puts the copy on (0: none, the slots alone)
        bool presetPut{};        ///< it went on in this pass (the slots follow at the checks)
        bool presetMissing{};    ///< the look names a preset this copy's kit does not have (another kit: the seed's pick instead)
    };
    /// 0.2.43 car colour fix: a game that can put a factory preset on its copy. uint32_t presetOn(): the preset SixM put on
    /// this copy (0: the game's own pick, which nothing reads); std::vector<uint32_t> presetChoices(): the copy's possible
    /// presets (its kit's; empty: none or not readable); bool applyPreset(uint32_t). Optional: bool presetPlain(uint32_t)
    /// (not a police or taxi preset: a look that names none never makes a plain car one) and void dropTracker() (a
    /// preset's tracker taken off again, as ViceHook does on every SixM car). A game without them fits slots only.
    template <class Game> static constexpr bool presetGame = requires(Game &g) {
        g.presetOn();
        g.presetChoices();
        g.applyPreset(0u);
    };
    struct PresetChoice {
        std::uint32_t preset{};
        bool missing{};
    };
    /// The preset `look` puts a copy on: the one it names when this copy's kit has it, or another kit of the same car
    /// (a police or ambulance version: the game then changes the kit with it), else pickPreset over the copy's
    /// plain presets with vlook::paintSeed. A look without paint (a police car's siren alone) puts none on.
    template <class Game> static PresetChoice choosePreset(Game &game, const vlook::Look &look) {
        PresetChoice c;
        if constexpr (presetGame<Game>) {
            if (!look.hasPaint()) return c;
            const std::vector<std::uint32_t> all = game.presetChoices();
            if (all.empty()) return c;
            if (look.preset) {
                if (std::find(all.begin(), all.end(), look.preset) != all.end()) {
                    c.preset = look.preset;
                    return c;
                }
                if constexpr (requires { game.presetKnown(0u); }) {
                    const bool bodyless = std::find(std::begin(bodylessPresets), std::end(bodylessPresets), look.preset) != std::end(bodylessPresets);
                    if (!bodyless && game.presetKnown(look.preset)) {
                        c.preset = look.preset;
                        return c;
                    }
                }
                c.missing = true;
            }
            std::vector<std::uint32_t> plain = all;
            if constexpr (requires { game.presetPlain(0u); }) {
                std::erase_if(plain, [&](std::uint32_t p) { return !game.presetPlain(p); });
                if (plain.empty()) plain = all;  // a police or taxi kit: all its presets are such
            }
            c.preset = pickPreset(std::move(plain), vlook::paintSeed(look));
        }
        return c;
    }
    /// 0.2.48: the preset a new street car with no look yet is built from, before its paint is read. The read then names it
    /// and its own colours, so every game builds the same car. Without it each game put a seeded preset on 2 s later: the
    /// car changed its shape in view and wore the first preset's colours on the second one's parts (red tyres).
    template <class Game> static std::uint32_t firstPreset(Game &game, std::uint64_t seed) {
        if constexpr (presetGame<Game>) {
            const std::vector<std::uint32_t> all = game.presetChoices();
            std::vector<std::uint32_t> plain = all;
            if constexpr (requires { game.presetPlain(0u); }) {
                std::erase_if(plain, [&](std::uint32_t p) { return !game.presetPlain(p); });
                if (plain.empty()) plain = all;
            }
            const std::uint32_t p = pickPreset(std::move(plain), seed);
            if (p && game.applyPreset(p)) return p;
        }
        return 0;
    }
    template <class Game> static void dropTracker(Game &game) {
        if constexpr (presetGame<Game> && requires { game.dropTracker(); })
            if (game.presetOn()) game.dropTracker();
    }
    /// `game`: int64_t read(uint32_t slot) (-1 unknown), void remove(uint32_t item), void fit(uint32_t item),
    /// void setState(uint32_t slot, uint32_t item) for vlook::stateSlot slots (radio, siren, the condition), void
    /// beginStates(const vlook::Look &) before them (a repair), and optionally the preset calls (presetGame). State slots
    /// are set when they read otherwise and are never counted: the paint alone decides whether the look holds.
    /// `states` false: state slots are left alone (the car the local player drives: the driver's radio is its own).
    /// `conditions` (0.2.43 fix 3, audit 2): the condition slots too. A new revision always puts them on (a late joiner
    /// sees the car as its driver left it); the 5 s check only while another player drives the car, whose game reports it:
    /// a parked car's tyres shot out here stay out, its fire burns on.
    /// 0.2.43 car colour fix: the factory preset first (choosePreset); a pass that puts it on fits no slot (the preset swaps
    /// the parts over the next frames): the checks fit them once it settled.
    template <class Game> static Result fitAll(Game &game, const vlook::Look &look, bool states = true, bool conditions = true) {
        Result r;
        if constexpr (presetGame<Game>) {
            const auto choice = choosePreset(game, look);
            r.preset = choice.preset;
            r.presetMissing = choice.missing;
            if (choice.preset && game.presetOn() != choice.preset) r.presetPut = game.applyPreset(choice.preset);
        }
        // 0.2.43 fix 3: a car repaired on the driver's screen first comes back whole here (Game::beginStates may call
        // SET_VEHICLE_FIXED), then its condition slots are set from that.
        if (states && conditions) game.beginStates(look);
        for (std::uint32_t i = 0; i < look.count && i < vlook::maxSlots; ++i) {
            const auto &s = look.slots[i];
            if (!s.slot || !s.item || s.slot == vlook::trackerSlot) continue;
            if (vlook::stateSlot(s.slot)) {
                if (!states || (!conditions && vlook::conditionSlot(s.slot)) || unreadHealth(s.slot, s.item)) continue;
                if (game.read(s.slot) != std::int64_t(s.item)) game.setState(s.slot, s.item);
                continue;
            }
            ++r.asked;
            if (r.presetPut) continue;  // fitted at the checks, after the preset's parts settled
            const std::int64_t cur = game.read(s.slot);
            if (cur == std::int64_t(s.item)) continue;
            if (cur < 0) ++r.unknown;
            if (cur > 0) game.remove(std::uint32_t(cur));
            game.fit(s.item);
            ++r.fitted;
        }
        return r;
    }
    template <class Game> static unsigned heldCount(Game &game, const vlook::Look &look, Result &result) {
        unsigned n = 0;
        result.asked = 0;
        for (std::uint32_t i = 0; i < look.count && i < vlook::maxSlots; ++i) {
            const auto &s = look.slots[i];
            if (!s.slot || !s.item || s.slot == vlook::trackerSlot || vlook::stateSlot(s.slot)) continue;
            ++result.asked;
            const auto item = game.read(s.slot);
            if (item == std::int64_t(s.item)) ++n;
            else if (!result.mismatchSlot) {
                result.mismatchSlot = s.slot;
                result.expectedItem = s.item;
                result.actualItem = item;
            }
        }
        return n;
    }
    /// One tick for the server's look `targetRev` (0: none). What it did, for the log. `verify`: a held look is checked
    /// again (false for the car the local player drives: the driver's own Mod Shop change is reported, never undone).
    /// `driving` (0.2.43 review fix 10): the local player drives this car: the driver is the authority on its look. The
    /// server echoes the driver's own report back as a new revision (rate-limited, so often an older one): fitting it
    /// retuned the radio to the older station and could undo a newer part. So nothing is fitted while driving, except the
    /// paint and parts of the very first look this copy ever gets (a car spawned with the player already in the seat);
    /// every later revision is taken as held. State slots (radio, siren) are never set on it.
    /// 0.2.43 car colour fix: that first look puts the factory preset on the driver's own copy too (the first look of a car
    /// the driver spawned is the driver's own first report, echoed: every copy is then built from the same preset), and
    /// its slots are checked and fitted after it as on any copy, until they hold or a later revision arrives.
    /// `enforce` (0.2.43 fix 3, audit 2): the 5 s check also puts the condition back (another player drives the car).
    template <class Game>
    Result tick(std::uint64_t targetRev, const vlook::Look &look, std::uint64_t now, Game &game, bool verify = true, bool driving = false,
                bool enforce = true) {
        if (!targetRev) return {};
        if (driving) {
            if (!rev && !appliedRev && !gaveUpRev) {  // the first look this copy gets: its paint and parts, once
                rev = targetRev;
                auto r = fitAll(game, look, false);
                step = r.presetPut ? 0 : std::size(checkMs);  // checks only after a preset (its slots follow it)
                started(now, r.presetPut);
                r.event = Event::applied;
                return r;
            }
            if (targetRev != rev || appliedRev || step >= std::size(checkMs)) {
                appliedRev = rev = targetRev;  // the driver's look is the car's: taken as held, nothing written
                gaveUpRev = 0;
                nextVerify = now + verifyEveryMs;
                return {};
            }
            // the first look's checks after its preset: below, its slots only (states stay the driver's)
        }
        if (targetRev == appliedRev) {
            if (!verify || now < nextVerify) return {};
            nextVerify = now + verifyEveryMs;
            dropTracker(game);
            Result r;
            r.held = heldCount(game, look, r);
            if (r.held == r.asked) {
                fitAll(game, look, true, enforce);  // only state slots that differ are set again (no slot is fitted: all held)
                return {};
            }
            appliedRev = 0;  // the game changed it: put on again, checked as a new revision
            rev = targetRev;
            step = 0;
            auto f = fitAll(game, look, true, enforce);
            started(now, f.presetPut);
            f.held = r.held;
            f.event = Event::drifted;
            return f;
        }
        if (targetRev == gaveUpRev) {
            if (now < retryAt) return {};
            gaveUpRev = 0;
            rev = 0;  // tried again from the start
        }
        if (targetRev != rev) {
            rev = targetRev;
            step = 0;
            auto r = fitAll(game, look);
            started(now, r.presetPut);
            r.event = Event::applied;
            return r;
        }
        if (step >= std::size(checkMs) || now < startedAt || now - startedAt < checkMs[step]) return {};
        ++step;
        dropTracker(game);
        Result r;
        r.held = heldCount(game, look, r);
        if (r.held == r.asked) {
            appliedRev = rev;
            nextVerify = now + verifyEveryMs;
            r.event = Event::held;
            return r;
        }
        if (step >= std::size(checkMs)) {
            gaveUpRev = rev;
            retryAt = now + retryAfterMs;
            r.event = Event::gaveUp;
            return r;
        }
        const auto again = fitAll(game, look, !driving);
        r.fitted = again.fitted;
        r.unknown = again.unknown;
        r.preset = again.preset;
        r.event = Event::refitted;
        return r;
    }
    /// The checks of a pass count from `now`, or from when the preset it put on had presetSettleMs to settle.
    void started(std::uint64_t now, bool presetPut) { startedAt = presetPut ? now + (presetSettleMs - checkMs[0]) : now; }
    /// A look is being put on (or waits for the car's handle): the copy's handle is wanted.
    bool pending(std::uint64_t targetRev) const { return targetRev && targetRev != appliedRev && targetRev != gaveUpRev; }
    /// The look holds on the copy (shown since, or checked again).
    bool holds(std::uint64_t targetRev) const { return targetRev && targetRev == appliedRev; }
};

// ---- a car's condition and radio track (0.2.43 fix 3) ---------------------------------------------------------------------
/// The copy needs SET_VEHICLE_FIXED before the driver's condition goes on: the driver's car is healthier than this copy by
/// a margin (a repair: the Mod Shop, the F8 menu), or fully healthy while this copy still has a broken window, door or
/// tyre that no other native mends. At most once every repairEveryMs per copy (a window this build reads as broken
/// whatever happens never makes the car flicker between repaired and damaged).
inline constexpr std::uint64_t repairEveryMs = 30000;
struct CarCondition {
    float body{1000};
    std::uint32_t tyres{}, windows{}, doors{};
};
/// Audit 2: a repair is the driver's car getting better (its reported body rose by 50 or more since the condition this
/// copy last had, `before`; none yet: no repair), never this copy being worse than the driver's: damage done to this copy
/// here (a viewer shooting the car, the same crash seen before the driver's report) is never wiped. Then, with the
/// driver's car whole again, the copy's broken windows, doors and tyres go too.
inline bool needsRepair(const CarCondition &target, const CarCondition &copy, const CarCondition *before) {
    if (!before || target.body < before->body + 50.f) return false;
    if (target.body >= copy.body + 50.f) return true;
    if (target.body < 990.f) return false;
    const std::uint32_t brokenDoors = 0xFFu;  // bits 0..7: doors off (8..15: open, not damage)
    return (copy.windows & ~target.windows) != 0 || (copy.doors & brokenDoors & ~target.doors) != 0 ||
           (copy.tyres & ~target.tyres) != 0;
}
/// 0.2.43 fix 6: windows 6 and 7, the windscreens (smashMask below).
inline constexpr std::uint32_t windscreens = 0xC0u;
/// What a copy remembers for the repair rule: its last SET_VEHICLE_FIXED and the driver's condition it last had.
struct CopyCondition {
    std::uint64_t repairedAt{};
    CarCondition last{};
    bool known{};
    std::uint32_t smash{windscreens};  ///< 0.2.43 fix 6: the windows smashed, not rolled (smashMask)
};
/// What a passenger's game does to play the driver's track at the driver's point in it. GTA VI
/// plays every station as one timeline per game; SixM moves this game's station to the driver's track
/// (_FORCE_RADIO_STATION_TRACK) and position (_SKIP_RADIO_CURRENT_TRACK_TO_TIME). `time`, `duration`: this game's
/// position in its current track (seconds); `want`: where the driver is in theirs.
enum class RadioStep { none, force, skip };
// The native queue is per station. Touch only a confirmed passenger station.
// The second attempt may cross a single track boundary, once, after a
// successful queue call. Never advance an unknown or already matching song.
inline float radioQueueAdvance(unsigned attempt, uint32_t queued, uint32_t nowPlaying,
                               uint32_t wanted, float position, float duration) {
    if (attempt != 2 || !queued || queued != nowPlaying || nowPlaying == wanted ||
        !(position >= 0.f && position < duration && duration <= 600.f)) return 0.f;
    return duration - position + .05f;
}
inline constexpr float radioSlackS = 2.f;  ///< closer than this is the same moment (clocks and reads differ by a few 100 ms)
/// No song runs longer than this: a start further back is a driver's track that ended (the next one comes with the
/// driver's next report), never one to force again.
inline constexpr float radioLongestS = 600.f;
/// `wantDuration`: the driver's track's length once this game has played it (0: not known yet).
inline RadioStep radioStep(std::uint32_t track, float time, float duration, std::uint32_t wantTrack, float want, float wantDuration = 0.f) {
    if (!wantTrack || !(want >= 0.f) || want > radioLongestS) return RadioStep::none;  // no track, or one long over
    if (wantDuration > 0.f && want >= wantDuration - 1.f) return RadioStep::none;  // the driver's track has ended or is ending
    if (track != wantTrack) return RadioStep::force;
    if (duration > 0.f && want >= duration - 1.f) return RadioStep::none;
    if (!(time == time) || std::abs(time - want) > radioSlackS) return RadioStep::skip;
    return RadioStep::none;
}
/// Seconds into the driver's track now: `startTick` is the track's start in this game's GetTickCount64 (low 32 bits).
inline float radioPosition(std::uint32_t startTick, std::uint64_t now) {
    return float(std::int32_t(std::uint32_t(now) - startTick)) / 1000.f;
}
// Station and power follow independently of best-effort track seeking.
struct PassengerStation {
    std::uint32_t station{};
    std::uint64_t checkAt{};
    bool due(std::uint32_t wanted, std::uint64_t now) const {
        return wanted && (wanted != station || now >= checkAt);
    }
    bool retune(std::uint32_t wanted, std::int64_t heard, std::uint64_t now) {
        if (!due(wanted,now)) return false;
        const bool changed = station != wanted;
        station = wanted;
        checkAt = now + 1000;
        return heard != wanted && (changed || heard >= 0);
    }
};
/// 0.2.43 fix 4 (live test 2026-12-18, the passenger's game): _FORCE_RADIO_STATION_TRACK never took. Through 48 forces 0.7 s
/// apart over two of the driver's tracks the station read the same track (0x82E0C959, its time running on from 82.8 s to
/// 117.5 s), and the forcing went on for as long as the passenger rode. A passenger's follower per car now tries a track
/// at most maxForces times, waiting longer each time (a track that only changes at the end of the playing one is seen
/// then), and gives up on it; after failedTracksOff tracks given up without any force ever taking on this game, forcing is
/// off for the session (the station alone is followed, vlook::radioSlot). A skip that does not take is given up the same
/// way. Every action and outcome is a Note the host logs once per track.
struct RadioFollow {
    static constexpr unsigned maxForces = 3, maxSkips = 3, failedTracksOff = 2;
    static constexpr std::uint64_t checkMs = 2000;
    static constexpr std::uint64_t forceWaitMs[maxForces] = {1000, 3000, 6000};
    /// What this game learnt about forcing a track (one for every car: it is the same native).
    struct Game {
        bool worked{}, off{};
        unsigned failedTracks{};
    };
    enum class Note { none, forced, took, skipped, gaveUp, off };
    struct Plan {
        RadioStep step{};
        std::uint64_t waitMs{checkMs};
        Note note{};
        unsigned tries{};
    };
    std::uint32_t track{};  ///< the driver's track this follower works on
    unsigned forces{}, skips{};
    bool gaveUp{}, took{};
    /// `here`, `time`, `duration`: this game's station now; `want`, `wantAt`, `wantDuration`: the driver's (radioStep).
    Plan next(std::uint32_t here, float time, float duration, std::uint32_t want, float wantAt, float wantDuration, Game &game) {
        if (want != track) *this = RadioFollow{want};
        Plan plan{};
        if (forces && !took && here == track) {  // a force took (at once, or when the playing track ended)
            took = true;
            gaveUp = false;
            game.worked = true;
            game.off = false;
            plan.note = Note::took;
            plan.tries = forces;
        }
        const auto step = radioStep(here, time, duration, want, wantAt, wantDuration);
        if (step == RadioStep::none || gaveUp) return plan;
        if (step == RadioStep::force) {
            if (game.off) return plan;
            if (forces >= maxForces) {
                gaveUp = true;
                plan.tries = forces;
                plan.note = Note::gaveUp;
                if (!game.worked && ++game.failedTracks >= failedTracksOff) {
                    game.off = true;
                    plan.note = Note::off;
                }
                return plan;
            }
            ++forces;
            return {RadioStep::force, forceWaitMs[forces - 1], forces == 1 ? Note::forced : Note::none, forces};
        }
        if (skips >= maxSkips) {
            gaveUp = true;
            return {RadioStep::none, checkMs, Note::gaveUp, skips};
        }
        ++skips;
        return {RadioStep::skip, checkMs, plan.note != Note::none ? plan.note : skips == 1 ? Note::skipped : Note::none,
                plan.note != Note::none ? plan.tries : skips};
    }
};

// ---- numbers in native cells and setters checked by readback (0.2.43 fix 4) --------------------------------------------
/// Live test 2026-12-18: GET_VEHICLE_BODY / ENGINE / PETROL_TANK_HEALTH read 0 on every car in every log, a fresh car
/// included (the condition items were 0x80000FA0, a health of 0, in all reads), so a crash never changed the driver's read
/// and no damage was ever sent; and the viewer's copy read the same 0, so nothing was ever set on it either. The native
/// table types them float, but this build's cell holds something else: an integer 1000 read as a float is 1.4e-42. A
/// cell's number in [lo, hi] whatever its form: a normal float; an integer (a positive one below 2^23 has a float's zero
/// exponent, a negative one down to -2^23 its all-ones exponent; no float in a sane range has either); a double (its low
/// half zero). An all-zero cell is 0 in every form, and what a native this build does not run leaves: `zero` (nullopt:
/// unknown, for a health a fresh car never has). Anything else: unknown.
inline std::optional<float> cellNumber(std::uint64_t raw, float lo, float hi, std::optional<float> zero = std::nullopt) {
    if (!raw) return zero;
    auto inRange = [&](double v) { return std::isfinite(v) && v >= double(lo) && v <= double(hi); };
    const auto low = std::uint32_t(raw);
    if (!low) {
        double d;
        std::memcpy(&d, &raw, sizeof d);
        return inRange(d) ? std::optional<float>(float(d)) : std::nullopt;
    }
    const unsigned exponent = (low >> 23) & 0xFFu;
    if (exponent != 0 && exponent != 0xFFu) {
        float f;
        std::memcpy(&f, &low, sizeof f);
        return inRange(f) ? std::optional<float>(f) : std::nullopt;
    }
    const auto i = std::int32_t(low);
    return inRange(i) ? std::optional<float>(float(i)) : std::nullopt;
}
/// 0.2.43 fix 5 (in-game test 2026-12-18, build 8777f04): a fresh car's body, engine and tank getters return the
/// float 1.0 (raw cell 0x3F800000), not 1000: this build keeps a car's health as a fraction of full. A crash left the read
/// at body=0 (vlook::health counts in steps of 10 game units, a whole fraction rounds into one step) and nothing was sent.
/// HealthScale turns a getter's number into game units (-4000 .. 1000, what vlook::health carries on the wire) and a wanted
/// health back into the cell's number for the setter. A number beyond unitsAbove is game units for the rest of the session
/// (a build that does use them); until one is seen a number is a fraction.
/// 0.2.43 fix 6: game units only from a number beyond unitsAbove. The body getter is scaled by the car's armour (VISE
/// vehicle-physics-controls 1.0.2.1 2.3: max(0.2, armour factor)), so an armoured car's fraction may pass 1 a little; one
/// such read turned every later fraction into a wreck for the whole session. A car in game units below 10 is burning.
/// The setter gets a fraction in [0, 1] (damage = 1 - fraction: above 1 the car would carry negative damage).
struct HealthScale {
    static constexpr float unitsAbove = 10.f;
    bool units{};
    float toUnits(float cell) {
        if (std::abs(cell) > unitsAbove) units = true;
        return units ? cell : cell * 1000.f;
    }
    float toCell(float unitsValue) const { return units ? unitsValue : std::clamp(unitsValue / 1000.f, 0.f, 1.f); }
};
/// 0.2.43 fix 6: dirt is a fraction too (the driver's raw cell 0x3EB02661, 0.34, read as level 0 and every copy was washed;
/// SET_VEHICLE_DIRT_LEVEL ignores anything above 1.0). The wire keeps the level 0..15; a read beyond 1 is a level already.
inline float dirtLevel(float cell) { return cell > 1.0001f ? cell : cell * 15.f; }
inline float dirtCell(float level) { return std::clamp(level / 15.f, 0.f, 1.f); }

// ---- the condition setters, checked on a later frame (0.2.43 fix 6) -----------------------------------------------------
/// In-game test 2026-12-18 (the passenger's game): every body and engine set read back unchanged in the same frame,
/// so fix 4's probe went on to push the health as an integer. In a float argument the integer 1 is 1.4e-45: the copy's
/// body and engine went to 0 (the body getter's floor read 200, the engine's all-zero cell "?", and its engine stopped:
/// engine_on 0x1>0x0), and after three such probes the setters were given up for the session (form=none). Nothing on the
/// copy undoes a set (ViceHook's car natives never touch its health; the "replica's own damage is undone" rule is the
/// player's ped, combat_host.inl): the read in the same frame simply does not show the set yet.
/// Now the form is known (VISE 1.0.2.1 2.3: SET_VEHICLE_BODY / ENGINE / PETROL_TANK_HEALTH take a float fraction, damage =
/// 1 - fraction), only the driver's own value is ever pushed, and it is read back settleMs later, on another frame. A
/// SetterCheck tracks one push (in the wire's units) for the log; it never stops a set.
struct SetterCheck {
    static constexpr std::uint64_t settleMs = 500;
    static constexpr unsigned loggedPushes = 3;  ///< pushes logged (with their outcome) until one took
    enum class Outcome { none, took, missed };
    bool pending{}, took{}, logPending{}, tookLogged{};
    float pushed{}, before{};
    bool beforeKnown{};
    std::uint64_t at{};
    unsigned pushes{}, misses{};
    /// One push of `value`; `read`: the copy's read just before. True: log this push.
    bool push(float value, std::optional<float> read, std::uint64_t now) {
        pending = true;
        pushed = value;
        beforeKnown = read.has_value();
        before = read ? *read : 0.f;
        at = now;
        ++pushes;
        logPending = !took && pushes <= loggedPushes;
        return logPending;
    }
    bool due(std::uint64_t now) const { return pending && now - at >= settleMs; }
    struct Settled {
        Outcome outcome{};
        bool log{};
    };
    /// The read settleMs after the push. It took when it reads as pushed, or moved from the read before towards it (the
    /// copy's own crash in between, or the getter's 0.2 body floor).
    Settled settle(std::optional<float> read, float slack) {
        if (!pending) return {};
        pending = false;
        const bool moved = read && beforeKnown && std::abs(*read - before) > slack && std::abs(*read - pushed) < std::abs(before - pushed);
        Settled s{Outcome::missed, logPending};
        logPending = false;
        if (read && (std::abs(*read - pushed) <= slack || moved)) {
            took = true;
            s.outcome = Outcome::took;
            if (!tookLogged) s.log = tookLogged = true;
            return s;
        }
        ++misses;
        return s;
    }
};

// ---- broken windows (0.2.43 fix 6) ---------------------------------------------------------------------------------------
/// IS_VEHICLE_WINDOW_INTACT is false for a window rolled down and for a broken one (fix 4). The windscreens (6 front, 7
/// rear: VISE 1.0.2.1 window table) never roll, so on them it is always glass broken: the live test's crash read 0x71 after
/// 0x31 (window 6), and rolling it down did nothing. A side window that goes in a report where the driver's body fell is
/// broken by the crash; one that goes without damage is rolled down (the driver's own window when he sits in).
/// The windows this copy smashes rather than rolls (kept until the driver's window reads intact again, so a smash that
/// did not take is tried again as a smash). `before`: the driver's previous condition (none: a late joiner, whose broken
/// windows on a damaged car are taken as smashed).
inline std::uint32_t smashMask(std::uint32_t mask, const CarCondition &target, const CarCondition *before) {
    const std::uint32_t added = target.windows & ~(before ? before->windows : 0u);
    if (before ? target.body + 5.f < before->body : target.body < 990.f) mask |= added;
    return (mask | windscreens) & target.windows;
}
enum class WindowStep { none, rollDown, rollUp, smash };
/// `want`: the driver's window is not intact; `had`: this copy's is not; `smash`: smashMask has it.
inline WindowStep windowStep(int window, bool want, bool had, bool smash) {
    if (want == had) return WindowStep::none;
    if (!want) return (windscreens >> window) & 1u ? WindowStep::none : WindowStep::rollUp;  // broken glass mends with a repair
    return smash || ((windscreens >> window) & 1u) ? WindowStep::smash : WindowStep::rollDown;
}

/// 0.2.43 fix: a shared car is kept invisible until its server look holds on this copy, at most showAfterMs after the
/// copy's handle was found (a look the game will not take, or a server that has none yet, never hides a car longer).
inline constexpr std::uint64_t showAfterMs = 3000;
inline bool hideUntilPainted(bool waitingForLook, bool lookHolds, std::uint64_t sinceHandleMs) {
    return waitingForLook && !lookHolds && sinceHandleMs < showAfterMs;
}

// ---- creating other players' cars (0.2.43, VEHICLES.md 3D) ------------------------------------------------------------
/// A car waits for the world's collision under it before it is created (or it falls through). The player's own car
/// stopped waiting after collisionGiveUpMs since 0.2.38; another player's waited for ever when the query never said
/// so. Now every car within remoteGiveUpRadius of the player stops waiting too: the world is loaded around the player.
/// Native units, metres in GTA VI (IN-GAME CHECK: a car 100 m away is created after 8 s without falling through).
inline constexpr std::uint64_t collisionGiveUpMs = 8000;
inline constexpr float remoteGiveUpRadius = 150.f;
/// `distance`: from the local player to the car (negative: unknown).
inline bool createWithoutCollision(bool self, std::uint64_t waitedMs, float distance) {
    if (waitedMs < collisionGiveUpMs) return false;
    return self || (distance >= 0.f && distance <= remoteGiveUpRadius);
}
/// A model that is not loaded after modelGiveUpMs: the player's own car fails (the F8 menu brings another); another
/// player's is asked for again every modelRetryMs instead of never being shown in this membership.
inline constexpr std::uint64_t modelGiveUpMs = 20000, modelRetryMs = 10000;
enum class ModelWait { wait, fail, retryLater };
inline ModelWait modelWait(bool self, std::uint64_t waitedMs) {
    if (waitedMs < modelGiveUpMs) return ModelWait::wait;
    return self ? ModelWait::fail : ModelWait::retryLater;
}

} // namespace sixm::larp
