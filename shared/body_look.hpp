#pragma once
// SixM Online character creator (0.2.40): the body type, per-part body and face shape a look carries next to Body Fat
// and Muscle. One table for everyone: the server (online.creator, which keeps the same keys and ranges in Lua), the
// client's parsers (online.look, online.bodies, the creator's answers), the F8 menu's rows, the creator's preview and
// the game module that draws it (adapters/larp/body_shape.hpp for the body, adapters/larp/face_shape.hpp for the face).
//
// Data only. The indices below are part of the records' layout and of the wire: a key keeps its index for ever, new
// keys go at the end (up to partSlots and faceSlots). On the wire and in the server's record the values travel by key
// ({"type":"athletic","parts":{"chest_muscle":45},"face":{"jaw_width":-30}}), only those other than 0.
//
//   parts  whole numbers -100..100 on top of the person's own body, added to Body Fat (the *_fat keys) or Muscle (the
//          *_muscle keys) for that part; the four shape keys move the game's own breast, belly, hip and butt controls.
//   face   whole numbers -100..100, a share of each control's range (face_shape.hpp). GTA VI has no face natives: these
//          move the head's own bones, so they show close up; from further away the game draws a simpler head without
//          them.
//   type   which body type preset the parts were started from (display only; "custom" once a part was changed).
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <type_traits>

namespace sixm::look {

inline constexpr int valueMin = -100, valueMax = 100;
inline constexpr std::size_t partSlots = 24, faceSlots = 32;

struct Key {
    const char *key;    ///< the wire and record name
    const char *label;  ///< the F8 and launcher row
};

// ---- body parts ------------------------------------------------------------------------------------------------------
enum Part : int {
    chestFat, chestMuscle, bellyFat, bellyMuscle, hipsFat, hipsMuscle, legsFat, legsMuscle, armsFat, armsMuscle, backFat,
    backMuscle, neckFat, neckMuscle, breasts, bellyRound, hipWidth, buttSize, partCount
};
inline constexpr Key parts[partCount] = {
    {"chest_fat", "Chest Fat"},       {"chest_muscle", "Chest Muscle"},   {"belly_fat", "Belly & Waist Fat"},
    {"belly_muscle", "Abs"},          {"hips_fat", "Hips & Butt Fat"},    {"hips_muscle", "Glutes"},
    {"legs_fat", "Leg Fat"},          {"legs_muscle", "Leg Muscle"},      {"arms_fat", "Arm & Shoulder Fat"},
    {"arms_muscle", "Arm & Shoulder Muscle"}, {"back_fat", "Back Fat"},   {"back_muscle", "Back Muscle"},
    {"neck_fat", "Neck Fat"},         {"neck_muscle", "Neck Muscle"},     {"breasts", "Breast Size"},
    {"belly_round", "Belly Roundness"}, {"hip_width", "Hip Width"},       {"butt_size", "Butt Size"},
};
static_assert(partCount <= int(partSlots));

// ---- face ------------------------------------------------------------------------------------------------------------
enum Face : int {
    headWidth, headHeight, headDepth, headBack, jawSize, jawWidth, jawForward, jawHeight, chinSize, chinWidth, chinForward,
    chinHeight, cheekFullness, cheeksOut, cheekHeight, eyeSize, eyeSpacing, eyeHeight, eyeDepth, earSize, earsOut, earHeight,
    throat, neckSides, faceCount
};
inline constexpr Key faces[faceCount] = {
    {"head_width", "Head Width"},     {"head_height", "Head Height"},     {"head_depth", "Head Depth"},
    {"head_back", "Back of the Head"}, {"jaw_size", "Jaw Size"},          {"jaw_width", "Jaw Width"},
    {"jaw_forward", "Jaw Forward"},   {"jaw_height", "Jaw Height"},       {"chin_size", "Chin Size"},
    {"chin_width", "Chin Width"},     {"chin_forward", "Chin Forward"},   {"chin_height", "Chin Height"},
    {"cheek_fullness", "Cheek Fullness"}, {"cheeks_out", "Cheekbones Out"}, {"cheek_height", "Cheekbone Height"},
    {"eye_size", "Eye Size"},         {"eye_spacing", "Eye Spacing"},     {"eye_height", "Eye Height"},
    {"eye_depth", "Eye Depth"},       {"ear_size", "Ear Size"},           {"ears_out", "Ears Out"},
    {"ear_height", "Ear Height"},     {"throat", "Throat"},               {"neck_sides", "Neck Width"},
};
static_assert(faceCount <= int(faceSlots));

// ---- body types ------------------------------------------------------------------------------------------------------
enum Type : std::uint8_t { own, slim, athletic, muscular, heavy, curvy, stocky, custom, typeCount };
struct Preset {
    const char *key, *label;
    std::int8_t parts[partCount];  ///< what choosing the type sets every part to
};
// Order of parts: chest f/m, belly f/m, hips f/m, legs f/m, arms f/m, back f/m, neck f/m, breasts, belly round, hip width,
// butt size. They add to Body Fat and Muscle, so a type keeps those two rows meaningful (Heavy with Body Fat -30 is a
// lighter Heavy).
inline constexpr Preset types[typeCount] = {
    {"own", "Own Build", {}},
    {"slim", "Slim", {-50, -10, -60, -10, -50, -10, -45, -10, -50, -10, -50, -10, -40, -5, 0, -20, -15, -10}},
    {"athletic", "Athletic", {-35, 45, -50, 50, -35, 30, -35, 45, -35, 50, -35, 40, -30, 25, 0, -20, 0, 10}},
    {"muscular", "Muscular", {-20, 90, -35, 70, -20, 50, -20, 80, -20, 100, -20, 90, -10, 70, 0, -10, 0, 15}},
    {"heavy", "Heavy", {70, 0, 100, 0, 70, 0, 60, 0, 60, 0, 70, 0, 70, 0, 20, 70, 20, 30}},
    {"curvy", "Curvy", {30, 0, -20, 0, 70, 10, 40, 10, 10, 0, 0, 0, 0, 0, 50, -20, 60, 70}},
    {"stocky", "Stocky", {35, 45, 60, 30, 35, 30, 35, 40, 35, 50, 35, 45, 50, 50, 0, 30, 10, 10}},
    {"custom", "Custom", {}},
};

/// What a look carries beyond Body Fat and Muscle. Plain data (records and the wire), 60 bytes.
struct ShapeDetail {
    std::uint8_t type{};      ///< Type (display only)
    std::uint8_t reserved[3]{};
    std::int8_t parts[partSlots]{};
    std::int8_t face[faceSlots]{};
    bool anyParts() const noexcept {
        for (const auto v : parts) if (v) return true;
        return false;
    }
    bool anyFace() const noexcept {
        for (const auto v : face) if (v) return true;
        return false;
    }
    bool any() const noexcept { return anyParts() || anyFace(); }
    bool sameAs(const ShapeDetail &o) const noexcept {
        return type == o.type && std::memcmp(parts, o.parts, sizeof parts) == 0 && std::memcmp(face, o.face, sizeof face) == 0;
    }
};
static_assert(std::is_trivially_copyable_v<ShapeDetail> && sizeof(ShapeDetail) == 60);

/// The whole shape: Body Fat, Muscle and the detail.
struct Shape {
    int fat{}, muscle{};
    ShapeDetail d{};
    bool any() const noexcept { return fat || muscle || d.anyParts() || d.anyFace(); }
    bool bodyAny() const noexcept { return fat || muscle || d.anyParts(); }
    bool sameAs(const Shape &o) const noexcept { return fat == o.fat && muscle == o.muscle && d.sameAs(o.d); }
};

inline int partIndex(std::string_view key) noexcept {
    for (int i = 0; i < partCount; ++i) if (key == parts[i].key) return i;
    return -1;
}
inline int faceIndex(std::string_view key) noexcept {
    for (int i = 0; i < faceCount; ++i) if (key == faces[i].key) return i;
    return -1;
}
inline int typeIndex(std::string_view key) noexcept {
    for (int i = 0; i < typeCount; ++i) if (key == types[i].key) return i;
    return -1;
}
inline const char *typeKey(int t) noexcept { return t >= 0 && t < typeCount ? types[t].key : types[custom].key; }
inline const char *typeLabel(int t) noexcept { return t >= 0 && t < typeCount ? types[t].label : types[custom].label; }
inline std::int8_t clampValue(int v) noexcept { return std::int8_t(v < valueMin ? valueMin : v > valueMax ? valueMax : v); }

/// Choosing a body type: every part takes the preset's value (Own Build: all 0).
inline void applyType(ShapeDetail &d, int t) noexcept {
    if (t < 0 || t >= typeCount || t == custom) return;
    d.type = std::uint8_t(t);
    for (int i = 0; i < partCount; ++i) d.parts[i] = types[t].parts[i];
}
/// The type the parts match exactly (own when all 0), else custom.
inline int typeOfParts(const ShapeDetail &d) noexcept {
    for (int t = 0; t < typeCount; ++t) {
        if (t == custom) continue;
        bool same = true;
        for (int i = 0; i < partCount && same; ++i) same = d.parts[i] == types[t].parts[i];
        if (same) return t;
    }
    return custom;
}

/// Writes `"type":"...","parts":{...},"face":{...}` (non-zero values only; empty objects when none). False when it does
/// not fit. For JSON requests and files: the keys are plain ASCII names, the values whole numbers.
inline bool writeDetailJson(const ShapeDetail &d, char *out, std::size_t size) noexcept {
    if (!out || !size) return false;
    std::size_t at = 0;
    const auto text = [&](const char *s) {
        const std::size_t n = std::strlen(s);
        if (n >= size - at) return false;
        std::memcpy(out + at, s, n + 1);
        at += n;
        return true;
    };
    const auto pair = [&](bool first, const char *key, int v) {
        const int n = std::snprintf(out + at, size - at, first ? "\"%s\":%d" : ",\"%s\":%d", key, v);
        if (n < 0 || std::size_t(n) >= size - at) return false;
        at += std::size_t(n);
        return true;
    };
    const auto object = [&](const std::int8_t *values, const Key *keys, int count) {
        if (!text("{")) return false;
        bool first = true;
        for (int i = 0; i < count; ++i) {
            if (!values[i]) continue;
            if (!pair(first, keys[i].key, values[i])) return false;
            first = false;
        }
        return text("}");
    };
    out[0] = 0;
    return text("\"type\":\"") && text(typeKey(d.type)) && text("\",\"parts\":") && object(d.parts, parts, partCount) &&
           text(",\"face\":") && object(d.face, faces, faceCount);
}

/// Reads {type?, parts?, face?} from a JSON object (any value type with find / is_object / object / is_number / number /
/// is_string / string, as msix's json::Value). Values outside -100..100, not whole numbers or not numbers are left out
/// (0); unknown keys are ignored (a newer server may know more); an unknown type reads as custom.
template <class V> void readDetail(const V &shape, ShapeDetail &out) {
    out = ShapeDetail{};
    if (!shape.is_object()) return;
    const auto fill = [](const V *obj, std::int8_t *dst, int (*index)(std::string_view) noexcept) {
        if (!obj || !obj->is_object()) return;
        for (const auto &[k, v] : obj->object()) {
            const int i = index(k);
            if (i < 0 || !v.is_number()) continue;
            const double n = v.number();
            if (!(n >= valueMin && n <= valueMax) || n != double(int(n))) continue;
            dst[i] = std::int8_t(int(n));
        }
    };
    fill(shape.find("parts"), out.parts, &partIndex);
    fill(shape.find("face"), out.face, &faceIndex);
    const V *t = shape.find("type");
    const int ti = t && t->is_string() ? typeIndex(t->string()) : -1;
    out.type = std::uint8_t(ti >= 0 ? ti : (out.anyParts() ? custom : own));
}

/// The same from plain text with no JSON library (the F8 menu reading the launcher's sixm-look.json): the first
/// "type":"...", "parts":{...} and "face":{...} of `text` (flat objects of "key":whole number). Same rules as readDetail.
/// True when any of the three was there.
inline bool readDetailText(std::string_view text, ShapeDetail &out) {
    out = ShapeDetail{};
    const auto object = [&](std::string_view name, std::int8_t *dst, int (*index)(std::string_view) noexcept) {
        const auto at = text.find(name);
        if (at == std::string_view::npos) return false;
        const auto open = at + name.size(), close = text.find('}', open);
        if (close == std::string_view::npos) return false;
        std::string_view body = text.substr(open, close - open);
        while (!body.empty()) {
            const auto q1 = body.find('"');
            if (q1 == std::string_view::npos) break;
            const auto q2 = body.find('"', q1 + 1);
            if (q2 == std::string_view::npos) break;
            const std::string_view key = body.substr(q1 + 1, q2 - q1 - 1);
            std::size_t i = q2 + 1;
            while (i < body.size() && (body[i] == ' ' || body[i] == ':')) ++i;
            const bool neg = i < body.size() && body[i] == '-';
            if (neg) ++i;
            int n = 0, digits = 0;
            for (; i < body.size() && body[i] >= '0' && body[i] <= '9' && digits < 4; ++i, ++digits) n = n * 10 + (body[i] - '0');
            const bool whole = digits && (i >= body.size() || body[i] == ',' || body[i] == ' ');
            n = neg ? -n : n;
            const int k = index(key);
            if (k >= 0 && whole && n >= valueMin && n <= valueMax) dst[k] = std::int8_t(n);
            const auto comma = body.find(',', q2);
            body = comma == std::string_view::npos ? std::string_view() : body.substr(comma + 1);
        }
        return true;
    };
    bool any = object("\"parts\":{", out.parts, &partIndex);
    any = object("\"face\":{", out.face, &faceIndex) || any;
    int t = -1;
    if (const auto at = text.find("\"type\":\""); at != std::string_view::npos) {
        const auto from = at + 8, to = text.find('"', from);
        if (to != std::string_view::npos && to - from < 16) t = typeIndex(text.substr(from, to - from));
        any = true;
    }
    out.type = std::uint8_t(t >= 0 ? t : (out.anyParts() ? custom : own));
    return any;
}

}  // namespace sixm::look
