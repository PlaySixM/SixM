#pragma once
// One of the game's own animation clips on a ped, on build 1794606036 (GTA VI 1.0.2.1): the settings block of
// TASK::PLAY_ENTITY_SCRIPTED_ANIM (0xB818030E885E113A, there is no TASK_PLAY_ANIM on this build), the one of
// _REQUEST_RAGDOLL_FOR_PED (0x54B629567F80CD9A), and ClipPlayer, which loads the dictionary, plays, watches and cleans up.
//
// Use (script fiber only; the natives are ScriptedAnimNatives in scripted_anim_host.inl):
//   anim::ClipPlayer<ScriptedAnimNatives> hand;
//   hand.begin(natives, ped, {.dict = anim::joaat("..."), .clip = anim::joaat("...")}, now);
//   switch (hand.step(natives, ped, now)) { ... }     // every frame until !hand.busy(); never waits
//   hand.stop(natives, ped);                          // early
// It ends by itself on every failure (no such dictionary, not loaded in 5 s, never seen playing, another ped, a native that
// does not return), so an action must not depend on the clip having been seen.
//
// Where the layout comes from (facts only, no code taken), both MIT and in agreement on every offset used here:
//   ViceHook docs/research/animation-clips.md: this block played a stock clip on the player in game (VODKA 0.8.1);
//   VISE docs/re-deep/ped-flags-anims-tasks-1.0.2.1.md: the field meanings, and that the blends are seconds.
// Names are hashed (joaat): a string is refused without a word.
//
// No game header here: tests/scripted_anim.cpp runs it against a made-up game.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sixm::larp::anim {

constexpr std::uint32_t joaat(std::string_view s) noexcept {
    std::uint32_t h = 0;
    for (const char raw : s) {
        const auto c = static_cast<unsigned char>(raw);
        h += c >= 'A' && c <= 'Z' ? std::uint32_t(c) + 32u : std::uint32_t(c);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    return h + (h << 15);
}

struct alignas(16) ScriptedAnimParams {
    std::uint64_t header{};
    std::uint32_t dict{}, clip{};
    float startPhase{};                      ///< 0..1
    float rate{1.f}, weight{1.f};
    std::uint32_t filter{};
    float blendIn{.125f}, blendOut{.125f};   ///< seconds
    std::int32_t durationMs{-1};             ///< -1: the whole clip; 0 never starts
    std::uint32_t reserved2c[3]{};
    std::uint64_t flags{};                   ///< bit 0: loop
    std::uint64_t flags2{1}, ikFlags{0x8000};///< as in the block seen playing
    float blendInOverride{-1.f};             ///< below 0: blendIn counts
    std::uint32_t reserved54{};
    float position[3]{};
    std::uint32_t reserved64{};
    float rotation[3]{};
    std::uint32_t reserved74{};
    std::uint32_t facialClip{}, reserved7c[3]{};
    std::uint8_t useClipSet{}, reserved89[7]{};
};
static_assert(sizeof(ScriptedAnimParams) == 0x90 && offsetof(ScriptedAnimParams, dict) == 0x08 && offsetof(ScriptedAnimParams, clip) == 0x0C &&
              offsetof(ScriptedAnimParams, rate) == 0x14 && offsetof(ScriptedAnimParams, weight) == 0x18 &&
              offsetof(ScriptedAnimParams, blendIn) == 0x20 && offsetof(ScriptedAnimParams, durationMs) == 0x28 &&
              offsetof(ScriptedAnimParams, flags) == 0x38 && offsetof(ScriptedAnimParams, flags2) == 0x40 &&
              offsetof(ScriptedAnimParams, ikFlags) == 0x48 && offsetof(ScriptedAnimParams, blendInOverride) == 0x50 &&
              offsetof(ScriptedAnimParams, position) == 0x58 && offsetof(ScriptedAnimParams, rotation) == 0x68 &&
              offsetof(ScriptedAnimParams, facialClip) == 0x78 && offsetof(ScriptedAnimParams, useClipSet) == 0x88);

/// Bits of ScriptedAnimParams::flags. Only `loop` is used by a source that saw it play; the others are named after GTA V's
/// and UNPROVEN on this build (the test file tries them).
namespace flag {
inline constexpr std::uint64_t loop = 1, holdLastFrame = 2, upperBody = 16, secondary = 32;
}

struct Clip {
    std::uint32_t dict{}, clip{};
    std::uint64_t flags{};
    float rate{1.f}, startPhase{}, blendIn{.125f}, blendOut{.125f};
    std::int32_t durationMs{-1};
    bool clearTasks{true};  ///< CLEAR_PED_TASKS first, as in the proven call
    std::uint64_t flags2{1}, ikFlags{0x8000};
};

inline ScriptedAnimParams paramsOf(const Clip &c) {
    const auto within = [](float v, float lo, float hi, float otherwise) { return std::isfinite(v) ? std::clamp(v, lo, hi) : otherwise; };
    ScriptedAnimParams p{};
    p.dict = c.dict;
    p.clip = c.clip;
    p.startPhase = within(c.startPhase, 0.f, 1.f, 0.f);
    p.rate = within(c.rate, .1f, 4.f, 1.f);
    p.blendIn = within(c.blendIn, 0.f, 2.f, .125f);
    p.blendOut = within(c.blendOut, 0.f, 2.f, .125f);
    p.durationMs = c.durationMs > 0 ? c.durationMs : -1;
    p.flags = c.flags;
    p.flags2 = c.flags2;
    p.ikFlags = c.ikFlags;
    return p;
}

/// _REQUEST_RAGDOLL_FOR_PED's block: 16 cells, the kind and the least and longest time.
struct alignas(16) RagdollParams {
    std::uint32_t kind{joaat("relax")};
    std::int32_t minMs{500}, maxMs{1500};
    std::uint32_t mode{};
    std::uint64_t rest[14]{};
};
static_assert(sizeof(RagdollParams) == 0x80 && offsetof(RagdollParams, minMs) == 4 && offsetof(RagdollParams, maxMs) == 8);

enum class Reply : std::uint8_t { no, yes, failed };  ///< failed: the native did not return

enum class Step : std::uint8_t {
    none,          ///< nothing new
    started,       ///< the game says it is playing
    ended,         ///< it played and is over
    noDictionary,  ///< the game has no dictionary of that name
    loadTimeout,
    neverStarted,  ///< the native took it, the game never played it (usually: no such clip in the dictionary)
    interrupted,   ///< the ped is gone or another one
    unavailable,   ///< a native did not return
};
inline const char *nameOf(Step s) {
    switch (s) {
    case Step::started: return "started";
    case Step::ended: return "ended";
    case Step::noDictionary: return "no such dictionary";
    case Step::loadTimeout: return "dictionary not loaded in time";
    case Step::neverStarted: return "never seen playing (is the clip in that dictionary?)";
    case Step::interrupted: return "the ped changed";
    case Step::unavailable: return "a native did not return";
    default: return "nothing";
    }
}

/// N: `Ped` (copyable, ==), and
///   Reply exists(dict), loaded(dict), playing(ped, dict, clip); bool alive(ped);
///   bool request(dict), play(ped, ScriptedAnimParams&), clear(ped); void release(dict), stop(ped, dict, clip, blendOutS).
/// Every request() is matched by one release().
template <class N> class ClipPlayer {
  public:
    using Ped = typename N::Ped;
    static constexpr std::uint64_t loadMs = 5000, startMs = 2000;

    bool busy() const { return phase_ != Phase::idle; }
    bool playing() const { return phase_ == Phase::playing; }
    const Clip &clip() const { return clip_; }

    /// Step::none: on its way. A clip already on its way or playing here is replaced.
    Step begin(N &n, const Ped &ped, const Clip &c, std::uint64_t now) {
        finish(n, true);
        if (!c.dict || !c.clip) return Step::noDictionary;
        const Reply known = n.exists(c.dict);
        if (known != Reply::yes) return known == Reply::no ? Step::noDictionary : Step::unavailable;
        if (!n.request(c.dict)) return Step::unavailable;
        ped_ = ped;
        clip_ = c;
        since_ = now;
        phase_ = Phase::loading;
        return Step::none;
    }
    /// Once a frame. `ped`: whom the caller means now.
    Step step(N &n, const Ped &ped, std::uint64_t now) {
        if (phase_ == Phase::idle) return Step::none;
        if (!(ped == ped_) || !n.alive(ped_)) {
            finish(n, false);
            return Step::interrupted;
        }
        if (phase_ == Phase::loading) {
            const Reply r = n.loaded(clip_.dict);
            if (r == Reply::failed) return end(n, Step::unavailable);
            if (r == Reply::no) return now - since_ >= loadMs ? end(n, Step::loadTimeout) : Step::none;
            params_ = paramsOf(clip_);  // a member: it outlives the call
            if ((clip_.clearTasks && !n.clear(ped_)) || !n.play(ped_, params_)) return end(n, Step::unavailable);
            phase_ = Phase::starting;
            since_ = now;
            return Step::none;
        }
        const Reply r = n.playing(ped_, clip_.dict, clip_.clip);
        if (r == Reply::failed) return end(n, Step::unavailable);
        if (phase_ == Phase::starting) {
            if (r == Reply::yes) {
                phase_ = Phase::playing;
                return Step::started;
            }
            return now - since_ >= startMs ? end(n, Step::neverStarted) : Step::none;
        }
        if (r == Reply::yes) return Step::none;
        phase_ = Phase::idle;  // over by itself: nothing to stop
        n.release(clip_.dict);
        return Step::ended;
    }
    void stop(N &n, const Ped &ped) { finish(n, ped == ped_ && n.alive(ped_)); }

  private:
    enum class Phase : std::uint8_t { idle, loading, starting, playing } phase_{Phase::idle};
    Ped ped_{};
    Clip clip_{};
    ScriptedAnimParams params_{};
    std::uint64_t since_{};

    Step end(N &n, Step why) {
        finish(n, true);
        return why;
    }
    void finish(N &n, bool pedIsThere) {
        if (phase_ == Phase::idle) return;
        // A clip that never started may still be on its way: it is stopped too, or it would play later.
        if (pedIsThere && phase_ != Phase::loading) n.stop(ped_, clip_.dict, clip_.clip, clip_.blendOut);
        n.release(clip_.dict);
        phase_ = Phase::idle;
    }
};

}  // namespace sixm::larp::anim
