#pragma once
// msix.interact in the game: the records between the network client and the game module, and the rules the module draws
// and reacts by (docs/developers/INTERACT.md; server/interact.hpp decides, client/interact_link.hpp carries).
//   InteractRecord  client -> game module: the prompts a server shows this player, and what NPCs were told to do
//   InteractPress   game module -> client: the option whose key the player pressed (one per serial)
// Plain data and pure functions, no handles: tests/interact_tests.cpp runs them. The host is interact_host.inl. C++17.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>

namespace sixm::larp {

struct InteractPrompt {
    enum Target : std::uint32_t { npc = 0, player = 1, place = 2, models = 3 };
    static constexpr std::size_t maxOptions = 4, maxModels = 8;
    std::uint32_t n{};           ///< the server's number of this prompt; the same number is the same prompt, changed
    std::uint32_t target{};
    std::uint32_t vehicle{};     ///< 0 on foot, 1 both, 2 only in a vehicle
    std::uint32_t options{}, modelCount{};
    float radius{}, height{};
    float x{}, y{}, z{};         ///< place
    std::uint64_t entity{};      ///< npc, player: the wire entity
    std::uint64_t model[maxModels]{};  ///< models: the game's 64-bit model keys
    char title[41]{};
    struct Option {
        char id[33]{}, label[41]{};
        std::uint8_t slot{};     ///< which key: 0-3 of interactKeys, no two the same
    } option[maxOptions];
};

struct InteractReact {
    enum Kind : std::uint32_t { greet = 1, nod, refuse, handover, bye, face, attend };
    std::uint64_t serial{}, entity{}, to{}, at{};  ///< at: client uptime when it arrived
    std::uint32_t kind{}, reserved{};
};

struct InteractRecord {
    static constexpr auto channelName = L"Interact";
    static constexpr std::size_t maxPrompts = 16, maxReacts = 8;
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};       ///< client uptime of the last write; the game module drops a record older than 5 s
    std::uint64_t self{};        ///< the local player's wire entity
    std::uint32_t count{}, reactCount{};
    std::array<InteractPrompt, maxPrompts> prompts{};
    std::array<InteractReact, maxReacts> reacts{};  ///< a ring: slot serialSeen % maxReacts
};

struct InteractPress {
    static constexpr auto channelName = L"InteractPress";
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{}, serial{};
    std::uint32_t n{};
    char option[33]{}, label[41]{};
};
static_assert(std::is_trivially_copyable_v<InteractRecord> && std::is_trivially_copyable_v<InteractPress>);

inline constexpr std::uint64_t interactLeaseMs = 5000, interactPressMs = 2000, interactReactMs = 4000;
constexpr bool interactFresh(std::uint64_t stamp, std::uint64_t now, std::uint64_t lease) noexcept {
    return stamp != 0 && stamp <= now && now - stamp <= lease;
}

/// Whom the people players deal with face, on every game that hears of it; the game that runs a person turns them. The
/// server names the player (face, attend); a reaction to somebody else is a look aside.
class InteractAttention {
  public:
    static constexpr std::uint64_t holdMs = 8000;  ///< without a word from the server they go their own way again
    static constexpr std::uint64_t againMs = 2000;
    static constexpr float offCos = 0.5f;          ///< 60 degrees
    struct One { std::uint64_t entity{}, to{}, until{}, turnedAt{}; };

    void hear(std::uint32_t kind, std::uint64_t entity, std::uint64_t to, std::uint64_t now) {
        One *o = nullptr, *spare = &all_[0];
        for (auto &e : all_) {
            if (e.entity == entity) o = &e;
            if (e.until < spare->until) spare = &e;
        }
        if (kind == InteractReact::bye) {
            if (o) *o = {};
            return;
        }
        if (!o) *(o = spare) = {entity, to, 0, 0};
        const bool named = kind == InteractReact::face || kind == InteractReact::attend;
        if (named || now >= o->until) o->to = to;
        o->until = now + holdMs;
        if (kind != InteractReact::attend) o->turnedAt = now;  // the caller turns them now
    }
    /// Those not turned for a while; f(one) says whether it turned them now.
    template <class F> void each(std::uint64_t now, F &&f) {
        for (auto &e : all_)
            if (e.entity && now < e.until && now - e.turnedAt >= againMs && f(std::as_const(e))) e.turnedAt = now;
    }
    /// (fx, fy) is where they look, (dx, dy) where the player stands from them.
    static bool off(float fx, float fy, float dx, float dy) {
        const float d = std::hypot(dx, dy), f = std::hypot(fx, fy);
        return std::isfinite(d) && d > .3f && f > .01f && (fx * dx + fy * dy) / (d * f) < offCos;
    }
    void clear() { all_ = {}; }

  private:
    std::array<One, 8> all_{};
};

/// Nobody deals in a fight: a prompt bound to a person hides, and takes no key, while the person or the player is in one,
/// until it was calm for calmMs; and for beatenMs after the player themselves hurt that person on foot. Kept by entity, so
/// walking away and back does not help. The same for every resource; the server is not asked.
class InteractCalm {
  public:
    static constexpr std::uint64_t calmMs = 3000, beatenMs = 60000;
    static constexpr std::uint64_t fallMs = 400;  ///< a step off a kerb is no fall
    enum class Why : std::uint8_t { open, person, player, beaten };
    /// What the game says of a person now. `upset`: fights, shoots, flees, is down, getting up, dead or away from the post.
    struct Mood {
        bool upset{}, falling{};
        std::uint64_t hurtAt{};    ///< last hurt by anybody (0: never)
        std::uint64_t beatenAt{};  ///< last hurt by this player on foot (0: never)
    };

    /// Every frame, also while no prompt can show. `fights`: in melee, aiming or shooting.
    void player(std::uint64_t now, bool fights) { if (fights) playerAt_ = now ? now : 1; }
    void see(std::uint64_t entity, std::uint64_t now, const Mood &m) {
        if (!entity) return;
        One &o = slot(entity);
        o.seenAt = now;
        if (!m.falling) o.fallFrom = 0;
        else if (!o.fallFrom) o.fallFrom = now;
        if (m.upset || (o.fallFrom && now - o.fallFrom >= fallMs)) o.upsetAt = now;
        if (m.hurtAt > o.upsetAt) o.upsetAt = m.hurtAt;
        if (m.beatenAt > o.beatenAt) o.beatenAt = m.beatenAt;
    }
    /// The person alone: whether they turn to somebody, nod or speak.
    bool settled(std::uint64_t entity, std::uint64_t now) const {
        const One *o = find(entity);
        return !o || !within(o->upsetAt, now, calmMs);
    }
    /// Why this player gets no prompt at them; open: they do.
    Why why(std::uint64_t entity, std::uint64_t now) const {
        if (!settled(entity, now)) return Why::person;
        if (playerFights(now)) return Why::player;
        const One *o = find(entity);
        return o && within(o->beatenAt, now, beatenMs) ? Why::beaten : Why::open;
    }
    /// A prompt at another player waits for the player's own fight only.
    bool playerFights(std::uint64_t now) const { return within(playerAt_, now, calmMs); }
    void clear() { *this = {}; }

  private:
    struct One { std::uint64_t entity{}, seenAt{}, upsetAt{}, beatenAt{}, fallFrom{}; };
    static bool within(std::uint64_t at, std::uint64_t now, std::uint64_t ms) { return at && (at > now || now - at < ms); }
    const One *find(std::uint64_t entity) const {
        for (const auto &o : all_) if (o.entity == entity) return &o;
        return nullptr;
    }
    One &slot(std::uint64_t entity) {
        One *spare = &all_[0];
        for (auto &o : all_) {
            if (o.entity == entity) return o;
            // The one not seen for longest gives way, a beaten one last.
            if (std::pair(o.beatenAt, o.seenAt) < std::pair(spare->beatenAt, spare->seenAt)) spare = &o;
        }
        *spare = {};
        spare->entity = entity;
        return *spare;
    }
    std::array<One, 32> all_{};
    std::uint64_t playerAt_{};
};

/// Which prompt shows. Each frame the host offers every prompt whose target it found; the nearest one the player faces
/// wins, and the one that shows keeps showing until another is clearly better, so two people side by side do not flicker.
struct InteractPick {
    static constexpr float keepRadius = 0.4f, keepScore = 0.6f, faceWeight = 1.5f;
    static constexpr float faceFrom = -0.1f, keepFace = -0.5f, besideM = 0.9f, circleFrom = 5.f, circleTo = 20.f;

    /// The player: position and the direction they face (unit, flat).
    struct Me {
        float x{}, y{}, z{}, fx{}, fy{};
        bool vehicle{};
    };
    void begin() { best_ = 0; score_ = 0; }
    /// True when it may show at all.
    bool offer(const Me &me, std::uint32_t n, float x, float y, float z, float radius, float height, std::uint32_t vehicle) {
        if (!n || (me.vehicle ? vehicle == 0 : vehicle == 2)) return false;
        const float dx = x - me.x, dy = y - me.y, dz = z - me.z, flat = std::sqrt(dx * dx + dy * dy);
        if (!std::isfinite(flat) || !std::isfinite(dz)) return false;
        const bool kept = n == shown_;
        if (flat > radius + (kept ? keepRadius : 0.f) || std::abs(dz) > height + (kept ? keepRadius : 0.f)) return false;
        // In a vehicle, and standing at (nearly on) the place, facing says nothing. Nor in a circle to stand in (a race's
        // start: game test 12-24, no "Join race" with the back to its middle). A person's place is wider still (35 m).
        const bool circle = radius >= circleFrom && radius <= circleTo;
        const float facing = me.vehicle || circle || flat < besideM ? 1.f : (dx * me.fx + dy * me.fy) / flat;
        if (facing < (kept ? keepFace : faceFrom)) return false;
        const float score = flat + faceWeight * (1.f - facing) - (kept ? keepScore : 0.f);
        if (!best_ || score < score_) best_ = n, score_ = score;
        return true;
    }
    /// The prompt to draw this frame (0: none).
    std::uint32_t end() { return shown_ = best_; }
    void clear() { shown_ = best_ = 0; }
    std::uint32_t shown() const { return shown_; }

  private:
    std::uint32_t shown_{}, best_{};
    float score_{};
};

/// The keys of the options: an option's own, else first to fourth. Keyboard letters nothing of the game's, a port's or SixM's uses on foot
/// (F vehicle, G only while aiming, H lights and furniture, N horn and voice, Y chat, Z players); pad: the D-pad, whose
/// right is the game's own context button.
inline constexpr int interactKeys[InteractPrompt::maxOptions] = {'E', 'G', 'B', 'M'};
enum class PadArrow : std::uint8_t { none, right, left, up, down };
inline constexpr PadArrow interactArrows[InteractPrompt::maxOptions] = {PadArrow::right, PadArrow::left, PadArrow::up, PadArrow::down};
/// The slot of an option's own key ("B"); -1: not one of the four.
constexpr int interactSlot(std::string_view key) noexcept {
    for (int i = 0; key.size() == 1 && i < int(InteractPrompt::maxOptions); ++i)
        if (key[0] == char(interactKeys[i])) return i;
    return -1;
}
/// Every option its key: `wanted` (a slot, or -1) first, the others the free keys in order.
inline void interactAssign(InteractPrompt &p, const int (&wanted)[InteractPrompt::maxOptions]) noexcept {
    unsigned taken = 0;
    const auto take = [&](std::uint32_t i, int slot) { p.option[i].slot = std::uint8_t(slot); taken |= 1u << slot; };
    bool own[InteractPrompt::maxOptions]{};
    for (std::uint32_t i = 0; i < p.options; ++i)
        if (wanted[i] >= 0 && !(taken & (1u << wanted[i]))) take(i, wanted[i]), own[i] = true;
    for (std::uint32_t i = 0; i < p.options; ++i)
        for (int k = 0; !own[i] && k < int(InteractPrompt::maxOptions); ++k)
            if (!(taken & (1u << k))) take(i, k), own[i] = true;
}
/// The option on this slot; -1: none.
inline int interactAt(const InteractPrompt &p, unsigned slot) noexcept {
    for (std::uint32_t i = 0; i < p.options; ++i) if (p.option[i].slot == slot) return int(i);
    return -1;
}

}  // namespace sixm::larp
