#pragma once
// SixM Online creator mode (F8 > Online > Character > Edit Appearance). The F8 menu (SixMMenu.asi) drives the game
// module's creator (adapters/larp/creator_host.inl, in sixm-larp-callback.asi) through two plain records in the game
// process, like VehicleCreateReport: data only, no handles. The camera framing is pure maths, tested headless. C++17.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include "../../shared/body_look.hpp"
#include "../../shared/look_pieces.hpp"

namespace sixm::larp {

/// The camera's framings. face, body and full are 0.2.39's; the rest (0.2.42, the reference creator) frame what the
/// highlighted row changes: chest (necklaces, ties), legs (trousers, skirts), feet (shoes, socks) and back (bags,
/// capes: three-quarter from behind).
enum class CreatorView : std::uint32_t { face = 0, body = 1, full = 2, chest = 3, legs = 4, feet = 5, back = 6 };
inline constexpr std::uint32_t creatorViewCount = 7;

/// Menu -> game module. The game module owns the mapping; the menu opens it for each write and rewrites the record at
/// least every 250 ms while its creator page is open. A record older than creatorLeaseMs ends the creator (as Cancel),
/// so a closed or reloaded menu never leaves the camera or a preview person behind.
struct CreatorControl {
    static constexpr auto channelName = L"CreatorControl";
    enum Action : std::uint32_t { none = 0, save = 1, cancel = 2 };
    static constexpr std::uint32_t currentVersion = 4;  // 2: body shape; 3: body type, parts and face; 4: look around,
                                                        // clothing pieces and tattoos, intro and finish
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t stamp{};         ///< GetTickCount64() of the write
    std::uint64_t visit{};         ///< one value per opening of the creator page (0: none)
    std::uint32_t open{};          ///< 1 while the creator page is open
    std::uint32_t view{};          ///< CreatorView
    std::int32_t turn{};           ///< degrees the person is turned from facing the camera (-180..180)
    std::uint32_t action{};        ///< Action, carried out once per actionSerial
    std::uint64_t actionSerial{};
    std::uint64_t preview{};       ///< the model key to show: a creator person (creator_catalogue.hpp)
    /// Body shape (2) shown on the preview person while the sliders move (body_shape.hpp): fat -100..100, muscle
    /// -40..100 on top of the person's own body. Save sends them to the server with the person.
    std::int16_t fat{}, muscle{};
    /// The outfit shown on the preview person (0.2.40, in what was the reserved tail: an older menu writes 0): one of the
    /// person's own looks (creator_outfits.hpp; 0: as the game made them). Save sends it to the server with the person.
    std::uint32_t outfit{};
    /// Body type, parts and face (3, shared/body_look.hpp), live on the preview person like fat and muscle.
    look::ShapeDetail detail{};
    /// Look around (4): the camera orbits the person by these, on top of the view's own framing: yaw -180..180 degrees
    /// (positive: to the person's left), pitch -20..35 degrees (up), zoom 60..150 percent of the view's distance.
    std::int16_t orbitYaw{}, orbitPitch{}, zoom{100};
    /// 4: 1 the person on screen plays idle animations (arms crossed, waiting...) while the creator is open.
    std::uint8_t idle{1};
    /// 4: the intro before the creator (a first-time character): 1 play it, 2 skip what is left of it.
    std::uint8_t intro{};
    std::uint8_t reserved4[2]{};
    /// Clothing pieces and tattoos (4, shared/look_pieces.hpp) worn over the person's outfit, live on the preview person.
    look::Pieces pieces{};
    /// The welcome after a first save (4): a serial (0 none) and the player's name for the title card.
    std::uint64_t welcome{};
    char welcomeName[40]{};
};
/// Game module -> menu (owned by the game module, rewritten every update).
struct CreatorStatus {
    static constexpr auto channelName = L"CreatorStatus";
    enum State : std::uint32_t { off = 0, loading = 1, showing = 2, failed = 3 };
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};
    std::uint64_t visit{};           ///< the creator visit this describes
    std::uint32_t state{};
    std::uint32_t cameraRendering{}; ///< the script camera renders (IS_CAM_RENDERING)
    std::uint64_t shown{};           ///< model key on screen
    std::uint64_t body{};            ///< the model key of the body the player controls now
    std::uint64_t savedSerial{};     ///< the last save action carried out (CreatorControl::actionSerial)
    std::uint32_t worldReady{};      ///< 1: the server admitted the player into the world, on foot: the creator may open
    std::uint32_t saveOk{};          ///< the last save moved the player into the person
    char text[96]{};                 ///< why it failed or what it waits for
    std::int32_t face{};             ///< the face shape (0.2.40): 0 not needed yet, 1 drawn, -1 off (faceWhy)
    char faceWhy[96]{};
    std::uint32_t intro{};           ///< 1 while the intro plays (0.2.42): the menu hides its panel meanwhile
};
/// Game module -> menu: the pause menu's Online > Create Character / My Character asks the F8 menu to open Edit
/// Appearance (written once the pause menu has closed). The menu acts once per serial, only while it is fresh.
struct CreatorOpenRequest {
    static constexpr auto channelName = L"CreatorOpen";
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};   ///< GetTickCount64() of the request
    std::uint64_t serial{};  ///< one per request
    enum Page : std::uint32_t { creator = 0, voice = 1 };
    std::uint32_t page{};    ///< which F8 page: Edit Appearance, or Voice (the pause menu's Online > Voice Chat)
    std::uint32_t reserved{};
};
static_assert(std::is_trivially_copyable_v<CreatorControl> && std::is_trivially_copyable_v<CreatorStatus> &&
              std::is_trivially_copyable_v<CreatorOpenRequest>);
inline constexpr std::uint64_t creatorLeaseMs = 1500;

inline bool creatorFresh(std::uint64_t stamp, std::uint64_t now, std::uint64_t lease = creatorLeaseMs) noexcept {
    return stamp && stamp <= now && now - stamp <= lease;
}

/// A script camera shot: position, rotation (pitch, 0, yaw in degrees) and field of view.
struct CreatorShot {
    float x, y, z, pitch, yaw, fov;
};

/// The yaw and pitch (degrees) that look from one point at another, in the game's convention: heading 0 looks along +Y
/// and 90 along -X (an entity's front is (-sin h, cos h)); pitch is up positive.
inline void creatorLookAt(float fx, float fy, float fz, float tx, float ty, float tz, float &pitch, float &yaw) noexcept {
    const double dx = double(tx) - fx, dy = double(ty) - fy, dz = double(tz) - fz;
    const double toDeg = 180.0 / 3.14159265358979323846;
    yaw = float(std::atan2(-dx, dy) * toDeg);
    pitch = float(std::atan2(dz, std::sqrt(dx * dx + dy * dy)) * toDeg);
}

/// SET_CAM_PARAMS takes its rotation in radians in this game build (probe 2026-12-15: 180 sent as "degrees" turned the
/// camera to 180 radians and the shot showed the sky). Shots keep degrees, which blend and test more readably; this is the
/// (pitch, roll, yaw) the native wants.
struct CreatorCamRotation {
    float pitch, roll, yaw;
};
inline CreatorCamRotation creatorCamRotation(const CreatorShot &s) noexcept {
    constexpr float toRad = float(3.14159265358979323846 / 180.0);
    return {s.pitch * toRad, 0.f, s.yaw * toRad};
}

/// Look around (CreatorControl 4): the orbit on top of a view's framing.
struct CreatorOrbit {
    float yaw{}, pitch{}, zoom{1.f};
};
inline CreatorOrbit creatorOrbit(int yaw, int pitch, int zoomPercent) noexcept {
    while (yaw > 180) yaw -= 360;
    while (yaw < -180) yaw += 360;
    const int p = pitch < -20 ? -20 : pitch > 35 ? 35 : pitch;
    const int z = zoomPercent < 60 ? 60 : zoomPercent > 150 ? 150 : zoomPercent;
    return {float(yaw), float(p), float(z) / 100.f};
}
/// Where on screen the person stands, across (-1 left edge .. 1 right edge): the creator's panel covers the left third,
/// so the person is placed in the middle of what is left (0.2.42, the reference creator).
inline constexpr float creatorScreenX = 0.30f;
/// The screen's width over its height (the game renders 16:9 on every build SixM runs on).
inline constexpr float creatorAspect = 16.f / 9.f;

/// A view's framing: the point it looks at (above the body's centre), how far in front, how far the camera stands above
/// that point, the field of view and the side it shoots from (degrees round the person; 0 in front).
struct CreatorFrame {
    float target, distance, lift, fov, side;
};
inline constexpr CreatorFrame creatorFrames[creatorViewCount] = {
    {0.62f, 1.05f, 0.02f, 30.f, 0.f},     // face: head and shoulders (hair, hats, glasses, masks, piercings)
    {0.22f, 1.80f, 0.05f, 38.f, 0.f},     // body: waist up (tops)
    {-0.05f, 3.30f, 0.25f, 42.f, 0.f},    // full: the whole person
    {0.42f, 1.30f, 0.04f, 34.f, 0.f},     // chest: head to the chest (necklaces, ties)
    {-0.42f, 2.20f, 0.20f, 40.f, 0.f},    // legs: waist down (trousers, shorts, skirts)
    {-0.80f, 1.55f, 0.35f, 38.f, 12.f},   // feet: shoes and socks, a little from the side and above
    {0.10f, 2.70f, 0.25f, 40.f, 150.f},   // back: three-quarter from behind (bags, capes, the back)
};

/// The camera for a view of a person standing at (x, y, z) (GET_ENTITY_COORDS: the body's centre) whose front faced
/// `facing` degrees when the creator opened, orbited by `orbit` (look around) and turned so the person stands at
/// `screenX` across the screen (0 the middle). Rotate turns the person, never the camera.
inline CreatorShot creatorShot(CreatorView view, float x, float y, float z, float facing, CreatorOrbit orbit = {},
                               float screenX = 0.f) noexcept {
    const CreatorFrame &f = creatorFrames[unsigned(view) < creatorViewCount ? unsigned(view) : 2u];
    constexpr double toRad = 3.14159265358979323846 / 180.0;
    const double a = (double(facing) + f.side + orbit.yaw) * toRad;
    const float frontX = float(-std::sin(a)), frontY = float(std::cos(a));
    const float distance = f.distance * orbit.zoom;
    // Look around up and down: the camera climbs a circle round the target, never below the ground's side of it.
    const double p = double(orbit.pitch) * toRad;
    const float flat = float(distance * std::cos(p)), up = float(distance * std::sin(p));
    CreatorShot s{};
    s.x = x + frontX * flat;
    s.y = y + frontY * flat;
    s.z = z + f.target + f.lift + up;
    s.fov = f.fov;
    creatorLookAt(s.x, s.y, s.z, x, y, z + f.target, s.pitch, s.yaw);
    if (screenX != 0.f) {
        // The person at screenX: the camera turns away from them by the angle that puts them there (the game's FOV is
        // vertical; across, it is wider by the aspect).
        const double half = std::atan(std::tan(double(f.fov) * toRad * 0.5) * creatorAspect);
        s.yaw += float(std::atan(double(screenX) * std::tan(half)) / toRad);
    }
    return s;
}

/// The intro before a first-time character's creator (0.2.42): establishing shots of where the player stands, then the
/// creator's first framing. `t` is the time since it started (ms); the shots cut from one to the next and each drifts
/// slowly. Returns false once the intro is over (`t` past creatorIntroMs).
inline constexpr float creatorIntroMs = 9000.f;
inline bool creatorIntroShot(float t, float x, float y, float z, float facing, CreatorShot &out) noexcept {
    struct Leg { float from, to, angle, dist0, dist1, height0, height1, fov; };
    static constexpr Leg legs[] = {
        {0.f, 3200.f, 35.f, 90.f, 70.f, 45.f, 38.f, 50.f},    // high over the area, looking down at the spot
        {3200.f, 6200.f, -60.f, 26.f, 20.f, 7.f, 5.f, 45.f},  // the street, from the side
        {6200.f, 9000.f, 10.f, 9.f, 6.5f, 1.9f, 1.7f, 42.f},  // in front of the player, closing in
    };
    for (const Leg &l : legs) {
        if (t < l.from || t >= l.to) continue;
        const float k = (t - l.from) / (l.to - l.from);
        const double a = (double(facing) + l.angle + k * 8.0) * 3.14159265358979323846 / 180.0;
        const float d = l.dist0 + (l.dist1 - l.dist0) * k, h = l.height0 + (l.height1 - l.height0) * k;
        out = CreatorShot{x + float(-std::sin(a)) * d, y + float(std::cos(a)) * d, z + h, 0.f, 0.f, l.fov};
        creatorLookAt(out.x, out.y, out.z, x, y, z + 0.4f, out.pitch, out.yaw);
        return true;
    }
    return false;
}

/// How long the camera glides from one shot to the next, in milliseconds (the reference creator: about half a second).
inline constexpr float creatorBlendMs = 550.f;

/// Ease in and out (smootherstep): starts and ends at rest, so a move between views never jerks.
inline float creatorEase(float t) noexcept {
    t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
    return t * t * t * (t * (t * 6.f - 15.f) + 10.f);
}

/// The shot `t` (0..1, eased here) of the way from `a` to `b`. Yaw takes the short way round, so a move never spins
/// the camera through the long side.
inline CreatorShot creatorBlend(const CreatorShot &a, const CreatorShot &b, float t) noexcept {
    const float k = creatorEase(t);
    // Exact at both ends (x at 0, y at 1), so a glide always ends on the target shot.
    const auto mix = [k](float x, float y) { return x * (1.f - k) + y * k; };
    float dyaw = std::fmod(b.yaw - a.yaw, 360.f);
    if (dyaw > 180.f) dyaw -= 360.f;
    if (dyaw < -180.f) dyaw += 360.f;
    return CreatorShot{mix(a.x, b.x), mix(a.y, b.y), mix(a.z, b.z), mix(a.pitch, b.pitch), a.yaw + dyaw * k, mix(a.fov, b.fov)};
}

/// A heading kept within [0, 360).
inline float creatorHeading(float degrees) noexcept {
    float h = std::fmod(degrees, 360.f);
    return h < 0 ? h + 360.f : h;
}

/// GET/SET_ENTITY_HEADING work in radians in this game build, increasing the same way as these degrees (toward -X), and
/// SET ignores a value outside [-pi, pi] (probe 2026-12-15: 90 left the heading at 0, 1.5708 turned the player). The
/// creator keeps degrees; these convert at the natives.
inline float creatorNativeHeading(float degrees) noexcept {
    constexpr double pi = 3.14159265358979323846;
    return float(std::remainder(double(degrees) * pi / 180.0, 2.0 * pi));
}
inline float creatorDegreesFromNative(float radians) noexcept {
    return creatorHeading(float(double(radians) * 180.0 / 3.14159265358979323846));
}

}  // namespace sixm::larp
