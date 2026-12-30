#pragma once
// Player sync: a remote's walk aimed at a fixed point of the world. ViceHook's travel task (remotePedDrive command 3) aims
// at an offset from the VIEWER's own ped, so it moved and swung whenever the viewer moved or turned, and had to be started
// again about three times a second: legs that never get into a walk, a body that glides.
//
// TASK_GO_STRAIGHT_TO_COORD (0xB0E190742894A84B) takes its parameters as one 80-byte struct by value after the ped (ten
// cells), read from the game's code (stub 0x044C5BE0, body 0x044E7260, build 1.0.2.1): the timeout shares a cell with the
// speed, so the field-per-cell call of the SDK header leaves it 0 and the game drops the task. Its movement parameters are
// the ones the relative task (0x044E7600) uses, arrival radius .5 included. Pure: tests/ped_follow.cpp.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sixm::larp::world_walk {

inline constexpr uint64_t goStraightToCoord = 0xB0E190742894A84Bull;
inline constexpr uint32_t gameBuild = 1794606036u;  // Xbox Series 1.0.2.1 (PE timestamp)
inline constexpr uint32_t imageSize = 0x0B06D000u;
inline constexpr uint64_t stubRva = 0x044C5BE0, bodyRva = 0x044E7260;
inline constexpr unsigned char stubHead[13] = {0x56, 0x57, 0x48, 0x81, 0xEC, 0x88, 0, 0, 0, 0x83, 0x79, 0x10, 0};
inline constexpr float anyHeading = 40000.f;
/// Longer than PedFollow leaves a task alone (worldRefreshUs), so it never runs out between two.
inline constexpr int32_t timeoutMs = 5000;

struct Params {
    float x{}, y{}, z{}, pad0{};
    float blend{1};           ///< 0x10: 1 walk, 2 run, 3 sprint
    int32_t timeout{timeoutMs};  ///< 0x14: -1 none; 0 is refused
    uint8_t stop{1}, pad1[3]{};  ///< 0x18: as ViceHook's relative call
    float arrive{.5f};        ///< 0x1C
    float heading{anyHeading};  ///< 0x20
    uint32_t lookAtEntity[4]{};  ///< 0x24
    uint32_t pad2[3]{};
    float lookAt[4]{};        ///< 0x40
};
static_assert(sizeof(Params) == 80 && offsetof(Params, blend) == 0x10 && offsetof(Params, timeout) == 0x14 && offsetof(Params, stop) == 0x18 &&
              offsetof(Params, arrive) == 0x1C && offsetof(Params, heading) == 0x20 && offsetof(Params, lookAtEntity) == 0x24 &&
              offsetof(Params, lookAt) == 0x40);

struct Cells { uint64_t at[10]{}; };
/// False: not a call to make (the caller keeps the relative task).
inline bool pack(float x, float y, float z, float blend, Cells &out) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !(blend >= 1.f && blend <= 2.f)) return false;
    Params p;
    p.x = x, p.y = y, p.z = z, p.blend = blend;
    std::memcpy(out.at, &p, sizeof p);
    return true;
}

/// Whether this is the game build the layout is from. Memory M: bool read(uint64_t address, void *out, size_t n).
template <class M> bool known(const M &m, uint64_t base) {
    uint32_t pe = 0, stamp = 0, size = 0;
    unsigned char head[sizeof stubHead]{};
    return base && m.read(base + 0x3C, &pe, 4) && pe >= 0x40 && pe <= 0x1000 && m.read(base + pe + 8, &stamp, 4) &&
           m.read(base + pe + 0x18 + 0x38, &size, 4) && stamp == gameBuild && size >= imageSize &&
           m.read(base + stubRva, head, sizeof head) && std::memcmp(head, stubHead, sizeof head) == 0;
}

/// Whether to use it. It is given up for the session when the game refuses a call, and for a minute when bodies sent off with
/// it are not seen walking: the relative task then does it as before.
class Switch {
    int state_{};       // 0 unchecked, 1 on, -1 off, -2 resting
    std::uint64_t restUntilMs_{};
    bool walked_{};
    unsigned still_{};

  public:
    static constexpr std::uint64_t restMs = 60000;
    static constexpr unsigned stillMost = 24;  ///< looks at travelling bodies in a row without a gait, before the first with one
    bool checked() const { return state_ != 0; }
    void decide(bool usable) { state_ = usable ? 1 : -1; }
    bool on() const { return state_ > 0; }
    void refused() { state_ = -1; }
    /// Someone swimming or standing on a moving boat shows no gait either: given up for a minute, then tried again.
    void wake(std::uint64_t nowMs) {
        if (state_ == -2 && nowMs >= restUntilMs_) state_ = 1, still_ = 0;
    }
    /// A look at a body under this task that should be moving. True: it was given up now.
    bool saw(bool gait, std::uint64_t nowMs) {
        if (!on() || walked_) return false;
        if (gait) { walked_ = true; return false; }
        if (++still_ < stillMost) return false;
        state_ = -2;
        restUntilMs_ = nowMs + restMs;
        return true;
    }
};

}  // namespace sixm::larp::world_walk
