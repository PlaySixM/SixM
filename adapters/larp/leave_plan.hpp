#pragma once
// Leaving SixM Online (0.2.43 leave fix, audit #20-#27): ONE routine puts back everything SixM changed in the game once
// the presentation goes from live to not live, whatever the way out: Leave, a kick, the client killed or crashed, the
// server gone, the network lost, the game back at its story menu.
//
// Why one routine: before, each host undid its own changes only while CharacterCapture::available. The pair session's
// end sets the capture's deadline to 0 (vicehook_callback.cpp CharacterCapture::update, "pair_disconnected"), so
// `available` never comes back after a kick or a crash (and after a Leave only if the launcher kept PairCapture a little
// longer). Every restore behind it was skipped: the player stayed in the SixM body with the story character hidden,
// frozen, invincible and without collision; the wallet's put-back, the pocket limit, regeneration, the game's dispatch
// and SixM's invincibility were never given back. The routine needs only a valid player ped (for most steps), never the
// capture.
//
// The steps and their order (Step). The first five need at most a player ped; shield and entities run at once, options,
// combat and world after settleMs (0.2.43 r3 review fix 7: a 5 s presentation gap is not a leave: the weather lock,
// regeneration, dispatch, generators and the wanted cap were undone and then put on again, and the weather popped). The
// rest are a chain, each waiting for the one before it:
//   shield    SixM's invincibility (God Mode, teleport protection) off: SET_ENTITY_INVINCIBLE / CAN_BE_DAMAGED.
//   options   F8 Never Wanted and Infinite Ammo off; the wanted cap the game had before SixM wrote it.
//   combat    health regeneration (the recharge multiplier back to 1) and the game's own police dispatch back.
//   world     the server's weather lock released; the traffic gate's boats, trains and generators back (only the areas
//             SixM switched off); the minimap override back to the value it had before SixM took it.
//   entities  the clerks SixM adopted as mission entities released.
//   interior  out of a SixM apartment or the pool hall (no exit prompt once the session is gone) to its street door.
//   body      the story character back where the player stands, visible, unfrozen, with collision, damageable; the
//             SixM body deleted.
//   wallet    the story character's own cash back (what it held when the player joined), when SixM wrote the wallet
//             (the mirror, the loot float). After `body`: the put-back must land in the story character's wallet.
//   pocket    the game's own $20,000 pocket limit back (after the wallet holds at most that again).
//   weapons   time for the SixM Menu (another plugin) to take back the starter weapons it gave (StarterWeaponPlan:
//             the client's record stale after 4 s, then leaveGraceMs, then the job): no story save may land before.
//             Done as soon as the menu says all is taken back (Moment::weapons); weaponsMs only without its word.
// options, combat, world, interior and body wait settleMs after the presentation went away (a stall or a quick
// reconnect keeps the player where and who they are, and the world as it was); interior and body also wait for the
// player to be alive, on foot and out of any cutscene. Nothing is ever forced: a step that
// cannot run waits, saying why every reportMs, and the story's saves stay held (holdSaves) until every step is done or
// has given up (a story character the game deleted, a wallet the game refuses three times).
//
// Idempotent: each step's game side checks its own state and does nothing when there is nothing to undo, so the whole
// routine runs for every session that went live, and again (only what is still outstanding) if the player comes back and
// leaves again before it finished. Coming back mid-way stops it at once (the hosts own the game again); what was not
// done yet stays outstanding for the next leave.
// Pure logic, no game headers (tests/leave_tests.cpp); leave_host.inl asks the game and runs the steps.
#include "quit_plan.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>

namespace sixm::larp::leave {

enum class Step : std::uint8_t { shield, options, combat, world, entities, interior, body, wallet, pocket, weapons, count };
inline constexpr unsigned stepCount = unsigned(Step::count);

inline const char *name(Step s) {
    switch (s) {
    case Step::shield: return "shield";
    case Step::options: return "options";
    case Step::combat: return "combat";
    case Step::world: return "world";
    case Step::entities: return "entities";
    case Step::interior: return "interior";
    case Step::body: return "body";
    case Step::wallet: return "wallet";
    case Step::pocket: return "pocket";
    case Step::weapons: return "weapons";
    case Step::count: break;
    }
    return "none";
}

/// What one run of a step came to.
enum class Outcome { done, wait, gaveUp };

/// The player as the game shows them this tick (each read that did not return is the cautious value).
struct Moment {
    bool ped{};       ///< PLAYER_PED_ID is a valid ped (false on a loading screen or the game's story menu)
    bool alive{};     ///< not dead
    bool onFoot{};    ///< in no vehicle
    bool cutscene{};  ///< a cutscene plays (or the read failed)
    std::uint64_t now{};
    bool weaponsBack{};  ///< the SixM Menu says it took back every starter weapon (false: some left, or an older menu)
};

class Plan {
  public:
    static constexpr std::uint64_t settleMs = 5000;    ///< not live this long before the world, combat, options, interior and body change
    static constexpr std::uint64_t weaponsMs = 20000;  ///< the SixM Menu's starter-weapon take-back has had its time
    static constexpr std::uint64_t retryMs = 500;      ///< a step that waits is run again after this
    static constexpr std::uint64_t pocketMs = 30000;   ///< the pocket limit waits at most this for the wallet
    static constexpr std::uint64_t reportMs = 10000;   ///< why the routine waits: logged this often

    enum class Edge { none, began, resumed };

    /// Every tick: whether the presentation is live. began: the leave starts now (saves held from now on); resumed: the
    /// player is back in a session before it finished (the hosts own the game again; the next leave runs every step).
    Edge observe(bool live, std::uint64_t now) {
        if (live) {
            const bool was = active();
            outstanding_ = allSteps;  // every live session: all steps check their own state at the next leave
            leaving_ = false;
            return was ? Edge::resumed : Edge::none;
        }
        if (leaving_ || !outstanding_) return Edge::none;
        leaving_ = true;
        since_ = now;
        nextReport_ = 0;
        gaveUp_ = 0;
        std::fill(std::begin(retryAt_), std::end(retryAt_), std::uint64_t{0});
        std::fill(std::begin(waitingSince_), std::end(waitingSince_), std::uint64_t{0});
        return Edge::began;
    }
    /// A leave is being restored (the routine runs and the story's saves are held).
    [[nodiscard]] bool active() const { return leaving_ && outstanding_ != 0; }
    /// The story must not save yet: the restore has not finished.
    [[nodiscard]] bool holdSaves() const { return active(); }
    [[nodiscard]] bool outstanding(Step s) const { return (outstanding_ & bit(s)) != 0; }
    [[nodiscard]] std::uint64_t since() const { return since_; }

    /// The step to run now, or Step::count for none this tick. Steps run in their order; a chain step waits for the one
    /// before it (interior -> body -> wallet -> pocket -> weapons).
    [[nodiscard]] Step next(const Moment &m) const {
        if (!active()) return Step::count;
        for (unsigned i = 0; i < stepCount; ++i) {
            const Step s = Step(i);
            if (!outstanding(s)) continue;
            const bool chain = i >= unsigned(Step::interior);
            if (m.now >= retryAt_[i] && ready(s, m)) return s;
            if (chain) return Step::count;  // the chain waits here (an earlier immediate step does not hold it)
        }
        return Step::count;
    }
    /// What the player holds the routine up with (a vehicle, being down, a cutscene, a loading screen), or none.
    [[nodiscard]] quit::Hold holds(const Moment &m) const {
        if (!active() || m.now - since_ < settleMs) return quit::Hold::none;
        if (!m.ped) return quit::Hold::loading;
        const bool character = outstanding(Step::interior) || outstanding(Step::body);
        if (!m.alive && (character || outstanding(Step::wallet))) return quit::Hold::down;
        if (character && m.cutscene) return quit::Hold::cutscene;
        return character && !m.onFoot ? quit::Hold::vehicle : quit::Hold::none;
    }
    /// Why the first outstanding step cannot run now (for the log), or nullptr.
    [[nodiscard]] const char *blocker(const Moment &m) const {
        if (!active()) return nullptr;
        for (unsigned i = 0; i < stepCount; ++i) {
            const Step s = Step(i);
            if (!outstanding(s)) continue;
            if (const char *why = reason(s, m)) return why;
            if (i >= unsigned(Step::interior)) return m.now < retryAt_[i] ? "a step is checking its result" : nullptr;
        }
        return nullptr;
    }
    /// The first outstanding step (Step::count when none).
    [[nodiscard]] Step first() const {
        for (unsigned i = 0; i < stepCount; ++i)
            if (outstanding(Step(i))) return Step(i);
        return Step::count;
    }
    /// What running `s` came to. Returns true when the whole routine finished with it.
    bool finish(Step s, Outcome o, std::uint64_t now) {
        const unsigned i = unsigned(s);
        if (i >= stepCount || !outstanding(s)) return false;
        if (o == Outcome::wait) {
            if (!waitingSince_[i]) waitingSince_[i] = now;
            retryAt_[i] = now + retryMs;
            // The pocket limit is put back only once the wallet holds at most $20,000; a wallet that never does (the
            // put-back refused) must not hold the routine for ever.
            if (s == Step::pocket && now - waitingSince_[i] >= pocketMs) o = Outcome::gaveUp;
            else return false;
        }
        outstanding_ &= ~bit(s);
        if (o == Outcome::gaveUp) gaveUp_ |= bit(s);
        return outstanding_ == 0;
    }
    [[nodiscard]] bool gaveUp(Step s) const { return (gaveUp_ & bit(s)) != 0; }
    /// The step has nothing to do this leave (its host says so: no SixM body, no apartment kept): done without waiting
    /// for its moment, so it never holds the saves for nothing. Returns true when that finished the routine.
    bool skip(Step s, std::uint64_t now) { return active() && finish(s, Outcome::done, now); }
    /// Due to say why it waits (once every reportMs while active).
    bool report(std::uint64_t now) {
        if (!active() || now - since_ < reportMs || now < nextReport_) return false;
        nextReport_ = now + reportMs;
        return true;
    }

  private:
    static constexpr std::uint32_t bit(Step s) { return 1u << unsigned(s); }
    static constexpr std::uint32_t allSteps = (1u << stepCount) - 1;
    /// What a step needs: shield a player ped; entities nothing; options and combat the settled leave and a player ped;
    /// world the settled leave (r3 review fix 7); interior and body the settled leave and a free player; wallet a live
    /// player; pocket nothing more; weapons the take-back's time.
    [[nodiscard]] const char *reason(Step s, const Moment &m) const {
        constexpr const char *grace = "the session may come back (a few seconds' grace)";
        switch (s) {
        case Step::entities:
        case Step::pocket: return nullptr;
        case Step::world: return m.now - since_ < settleMs ? grace : nullptr;
        case Step::options:
        case Step::combat:
            if (m.now - since_ < settleMs) return grace;
            [[fallthrough]];
        case Step::shield: return m.ped ? nullptr : "no player character (loading or the story menu)";
        case Step::interior:
        case Step::body:
            if (m.now - since_ < settleMs) return grace;
            if (!m.ped) return "no player character (loading or the story menu)";
            if (!m.alive) return "the player is down";
            if (m.cutscene) return "a cutscene is playing";
            if (!m.onFoot) return "the player is in a vehicle";
            return nullptr;
        case Step::wallet:
            if (!m.ped) return "no player character (loading or the story menu)";
            return m.alive ? nullptr : "the player is down";
        case Step::weapons: return !m.weaponsBack && m.now - since_ < weaponsMs ? "the SixM Menu takes back its starter weapons" : nullptr;
        case Step::count: break;
        }
        return nullptr;
    }
    [[nodiscard]] bool ready(Step s, const Moment &m) const { return reason(s, m) == nullptr; }

    std::uint32_t outstanding_{}, gaveUp_{};
    bool leaving_{};
    std::uint64_t since_{}, nextReport_{};
    std::uint64_t retryAt_[stepCount]{}, waitingSince_[stepCount]{};
};

/// The story character's own cash, for the wallet step. Read once a session goes live while the player is the story
/// character (never a SixM body) and before SixM wrote the wallet; kept across a quick rejoin until it is put back.
/// 0.2.43 r3 review fix 9: $0 is a story value too (a story character who joined with no cash). An inventory not ready
/// yet also reads $0, so $0 counts only after zeroConfirmMs of $0 readings on the same ped, and a real reading of that
/// ped before SixM writes the wallet still replaces it (target() 0: the wallet emptied, as far as the game allows).
/// The put-back target: that cash (at most the game's $20,000, at least $1: the game deletes an emptied cash item and
/// change() never writes 0); without it (the player was in a SixM body all along, the read failed) the mirror's own
/// rule (what the game's own changes left, WalletMirror::restore). Nothing is written when SixM wrote nothing.
class StoryCash {
  public:
    static constexpr std::int64_t pocketStock = 20000;  ///< PocketLimit::kStock
    static constexpr std::uint64_t zeroConfirmMs = 5000;  ///< $0 readings this long on one ped: the story's own $0
    /// Every tick while live: `storyBody` the player is not in a body SixM made; `cash` the game's wallet (< 0 unread);
    /// `ped` a key of the player ped; `now` milliseconds.
    /// A wallet that reads $0 is taken only once it has read $0 for zeroConfirmMs (an inventory not ready yet reads 0
    /// for a moment); a real reading of the same ped replaces it until SixM writes the wallet (a late inventory).
    void observe(bool storyBody, std::int64_t cash, std::uint64_t ped, std::uint64_t now = 0) {
        if (wrote_ || !storyBody || cash < 0 || !ped) return;
        if (known_ && (cash_ > 0 || ped != ped_)) return;  // read once (a $0 only gives way to its own ped's real cash)
        if (cash > 0) {
            known_ = true;
            cash_ = cash;
            ped_ = ped;
            zeroSince_ = 0;
            return;
        }
        if (known_) return;  // $0 known, $0 again
        if (!zeroSince_ || zeroPed_ != ped) {
            zeroSince_ = now ? now : 1;
            zeroPed_ = ped;
            return;
        }
        if (now >= zeroSince_ + zeroConfirmMs) {
            known_ = true;
            cash_ = 0;
            ped_ = ped;
        }
    }
    /// Nothing more to read: a real amount is known, or SixM wrote the wallet (a known $0 is still watched).
    [[nodiscard]] bool settled() const { return wrote_ || (known_ && cash_ > 0); }
    /// SixM wrote the game's wallet (a mirror write, a loot-float lowering, a seed): it must be put back at the leave.
    void wrote() { wrote_ = true; }
    [[nodiscard]] bool pending() const { return wrote_; }
    [[nodiscard]] bool known() const { return known_; }
    [[nodiscard]] std::int64_t cash() const { return cash_; }
    [[nodiscard]] std::uint64_t ped() const { return ped_; }
    /// What to put in the wallet: -1 nothing (SixM wrote nothing, or nothing is known to put back); 0 the story's own
    /// empty wallet (WalletPutBack: at most $1, the least the game keeps in a cash item).
    [[nodiscard]] std::int64_t target(std::int64_t mirrorRestore) const {
        if (!wrote_) return -1;
        if (known_) return cash_ >= 1 ? std::min(cash_, pocketStock) : 0;
        return mirrorRestore >= 1 ? std::min(mirrorRestore, pocketStock) : -1;
    }
    /// Whether the wallet the player holds now is the story's to put back: the story character read at the join, or
    /// (that one gone or never read) the SixM body / the restored story character the creator knows. Another ped (a
    /// story save loaded from the menu, the other protagonist) keeps its own wallet.
    [[nodiscard]] bool owns(std::uint64_t ped, bool creatorKnows) const {
        if (!ped) return false;
        return (known_ && ped == ped_) || creatorKnows;
    }
    /// Put back (or given up): a new session reads afresh.
    void done() { *this = StoryCash{}; }
    /// A new session goes live (no leave of an earlier one still running): a reading SixM never wrote over is an earlier
    /// session's (the story character has played on since, or it is the other protagonist): read afresh. A pending one
    /// (written, not put back yet) is kept: it is still what the story character had.
    void newSession() {
        if (!wrote_) done();
    }

  private:
    std::int64_t cash_{};
    std::uint64_t ped_{}, zeroPed_{}, zeroSince_{};
    bool known_{}, wrote_{};
};

/// The wallet step's put-back: the wallet read `now`, the target. done when it holds; write when it must be written;
/// gaveUp after maxWrites writes that did not hold.
struct WalletPutBack {
    static constexpr unsigned maxWrites = 3;
    static constexpr std::uint64_t holdMs = 2000;  ///< a write must hold this long (WalletMirror::kVerifyMs)
    enum class Act { done, write, verify, gaveUp };
    unsigned writes{};
    std::uint64_t wroteAt{};
    /// What the write asks the game for: `target`, at least $1 (change() never writes 0: the game may delete an emptied
    /// cash item).
    static std::int64_t writable(std::int64_t target) { return target < 1 ? 1 : target; }
    /// `target` < 0: nothing to do; 0 (r3 review fix 9): the story's empty wallet: done at $0 or $1.
    Act decide(std::int64_t wallet, std::int64_t target, std::uint64_t now) {
        if (target < 0) return Act::done;
        const bool there = target == 0 ? wallet >= 0 && wallet <= 1 : wallet == target;
        if (there) return !writes || now - wroteAt >= holdMs ? Act::done : Act::verify;
        if (writes && now - wroteAt < holdMs) return Act::verify;  // a write the game is still taking up
        if (writes >= maxWrites) return Act::gaveUp;
        ++writes;
        wroteAt = now;
        return Act::write;
    }
};

/// SET_GAME_PAUSED(FALSE) while connected (0.2.30: the pause menu does not stop the world). It ran every frame while the
/// game's pause flags were set; the weapon and radio wheels and other frontend moments set them too, and a call every
/// frame fought them (audit #27: a suspect for the native HUD and the wheels going). Now once per pause: when the flags
/// rise from 0 (or change to another set), never again while they stay.
class PauseLift {
  public:
    /// `flags`: _GET_PAUSE_STATE_FLAGS (read: whether it returned). True: call SET_GAME_PAUSED(FALSE) now.
    bool step(bool connected, bool read, int flags) {
        if (!read) return false;
        if (!connected || flags == 0) {  // a pause seen while connected again is a new one
            last_ = 0;
            return false;
        }
        const bool rise = flags != last_;
        last_ = flags;
        return rise;
    }

  private:
    int last_{};
};

/// The traffic gate's parked-car generators (traffic_host.inl): switched off in a 300 m box around the player, again as
/// the player moves. Before, the gate's end switched EVERY generator on (SET_ALL_VEHICLE_GENERATORS_ACTIVE), also those
/// a story mission had switched off; now only the boxes SixM switched off are switched on again. More than `most` boxes:
/// the old global call (the only one that reaches them all).
class GeneratorAreas {
  public:
    static constexpr unsigned most = 256;
    static constexpr float joinM = 60.f;  ///< a box centred this close to a kept one is not kept again
    struct Box { float x, y, z; };
    void off(float x, float y, float z) {
        if (overflow_) return;
        for (unsigned i = 0; i < count_; ++i) {
            const Box &b = boxes_[i];
            if (std::abs(b.x - x) < joinM && std::abs(b.y - y) < joinM && std::abs(b.z - z) < joinM) return;
        }
        if (count_ >= most) { overflow_ = true; return; }
        boxes_[count_++] = {x, y, z};
    }
    [[nodiscard]] unsigned count() const { return count_; }
    [[nodiscard]] bool overflow() const { return overflow_; }
    [[nodiscard]] const Box &at(unsigned i) const { return boxes_[i]; }
    void clear() { count_ = 0; overflow_ = false; }

  private:
    Box boxes_[most]{};
    unsigned count_{};
    bool overflow_{};
};

}  // namespace sixm::larp::leave
