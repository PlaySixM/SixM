#pragma once
// SixM mesh (.sxm): the model source a server sends (docs/developers/STREAM_CONTENT.md, SXM_FORMAT.md). Numbers only, in
// order, with nothing a reader follows: no offsets, no pointers, no names the game sees. The player's SixM client checks
// it with checkSxm() and builds the game's model file from it and from a donor model in the player's own game; the
// game never reads these bytes.
//
// Layout, little-endian:
//   "SXM1" | u16 version (1) | u16 flags (0)
//   f32 min[3], max[3]                      bounding box, metres, every |value| <= 1000
//   u8 lods (1..8) | u8 materials (1..64) | u16 0
//   materials x { u8 length (1..63) | name (a-z 0-9 _) }       slot i maps to the donor's shader i
//   lods x {
//     f32 distance (> previous, <= 5000) | u16 parts (1..64) | u16 0
//     parts x {
//       u8 material | u8 attributes (1 normals, 2 uv0, 4 uv1, 8 colour) | u16 0
//       u32 vertices (3..65535) | u32 indices (3..196605, a multiple of 3)
//       f32 position[3] x vertices | [f32 normal[3] x vertices] | [f32 uv0[2] x vertices] | [f32 uv1[2] x vertices]
//       [u8 colour[4] x vertices] | u16 index x indices | 0-2 zero bytes to a multiple of 4
//     }
//   }
// The file ends exactly there. At most 8 MiB and 524,288 vertices in all.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::stream {

struct SxmPart {
    std::uint8_t material = 0;
    std::vector<float> positions, normals, uv0, uv1;  ///< 3, 3, 2, 2 floats per vertex (empty when absent)
    std::vector<std::uint8_t> colours;                ///< 4 per vertex (empty when absent)
    std::vector<std::uint16_t> indices;               ///< triangles
    std::size_t vertices() const { return positions.size() / 3; }
};
struct SxmLod {
    float distance = 0;
    std::vector<SxmPart> parts;
};
struct Sxm {
    float min[3]{}, max[3]{};
    std::vector<std::string> materials;
    std::vector<SxmLod> lods;
};

inline constexpr std::uint32_t maxSxmFile = 8u << 20;
inline constexpr std::size_t maxSxmVertices = 524288;
inline constexpr float maxSxmExtent = 1000.f, maxSxmLodDistance = 5000.f;

namespace sxmdetail {
struct Reader {
    const unsigned char *d;
    std::size_t n, pos = 0;
    bool need(std::size_t k) const { return k <= n - pos; }
    template <class T> bool get(T &v) {
        if (!need(sizeof v)) return false;
        std::memcpy(&v, d + pos, sizeof v);
        pos += sizeof v;
        return true;
    }
};
} // namespace sxmdetail

/// Checks a .sxm file and reads it into `out`; false with `error` set when it breaks any rule.
inline bool checkSxm(std::string_view file, Sxm &out, std::string &error) {
    out = {};
    error.clear();
    auto fail = [&](const std::string &why) {
        error = why;
        out = {};
        return false;
    };
    if (file.size() > maxSxmFile) return fail("larger than 8 MiB");
    sxmdetail::Reader r{reinterpret_cast<const unsigned char *>(file.data()), file.size()};
    char magic[4];
    std::uint16_t version = 0, flags = 0, zero16 = 0;
    if (!r.get(magic) || std::memcmp(magic, "SXM1", 4) != 0) return fail("not a SixM mesh (SXM1)");
    if (!r.get(version) || version != 1) return fail("unknown .sxm version");
    if (!r.get(flags) || flags != 0) return fail("unknown .sxm flags");
    for (auto *v : {&out.min[0], &out.min[1], &out.min[2], &out.max[0], &out.max[1], &out.max[2]}) {
        if (!r.get(*v)) return fail("cut off in the bounds");
        if (!std::isfinite(*v) || std::fabs(*v) > maxSxmExtent) return fail("bounds outside 1 km");
    }
    for (int i = 0; i < 3; ++i)
        if (out.min[i] > out.max[i]) return fail("bounds min above max");
    std::uint8_t lods = 0, materials = 0;
    if (!r.get(lods) || !r.get(materials) || !r.get(zero16) || zero16 != 0) return fail("cut off in the header");
    if (lods < 1 || lods > 8) return fail("1 to 8 levels of detail");
    if (materials < 1 || materials > 64) return fail("1 to 64 materials");
    for (unsigned m = 0; m < materials; ++m) {
        std::uint8_t len = 0;
        if (!r.get(len) || len < 1 || len > 63 || !r.need(len)) return fail("invalid material name");
        std::string name(reinterpret_cast<const char *>(r.d + r.pos), len);
        r.pos += len;
        for (char c : name)
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return fail("material names use a-z 0-9 _");
        out.materials.push_back(std::move(name));
    }
    std::size_t totalVertices = 0;
    float lastDistance = 0;
    const float slack = 0.01f;  // bounds may round a little
    for (unsigned l = 0; l < lods; ++l) {
        SxmLod lod;
        std::uint16_t parts = 0;
        if (!r.get(lod.distance) || !r.get(parts) || !r.get(zero16) || zero16 != 0) return fail("cut off in a level of detail");
        if (!std::isfinite(lod.distance) || lod.distance <= lastDistance || lod.distance > maxSxmLodDistance)
            return fail("level-of-detail distances rise, up to 5000 m");
        lastDistance = lod.distance;
        if (parts < 1 || parts > 64) return fail("1 to 64 parts per level of detail");
        for (unsigned p = 0; p < parts; ++p) {
            SxmPart part;
            std::uint8_t attributes = 0;
            std::uint32_t vc = 0, ic = 0;
            if (!r.get(part.material) || !r.get(attributes) || !r.get(zero16) || zero16 != 0 || !r.get(vc) || !r.get(ic))
                return fail("cut off in a part");
            if (part.material >= materials) return fail("a part uses a material that is not listed");
            if (attributes & ~15u) return fail("unknown vertex attributes");
            if (vc < 3 || vc > 65535) return fail("3 to 65535 vertices per part");
            if (ic < 3 || ic > 196605 || ic % 3 != 0) return fail("indices are whole triangles, at most 65535");
            totalVertices += vc;
            if (totalVertices > maxSxmVertices) return fail("more than 524288 vertices");
            auto floats = [&](std::vector<float> &v, std::size_t count) {
                if (!r.need(count * 4)) return false;
                v.resize(count);
                std::memcpy(v.data(), r.d + r.pos, count * 4);
                r.pos += count * 4;
                for (float f : v)
                    if (!std::isfinite(f)) return false;
                return true;
            };
            if (!floats(part.positions, std::size_t(vc) * 3)) return fail("positions cut off or not finite");
            for (std::size_t i = 0; i < part.positions.size(); ++i)
                if (part.positions[i] < out.min[i % 3] - slack || part.positions[i] > out.max[i % 3] + slack)
                    return fail("a vertex lies outside the bounds");
            if ((attributes & 1) && !floats(part.normals, std::size_t(vc) * 3)) return fail("normals cut off or not finite");
            for (std::size_t i = 0; i < part.normals.size(); i += 3) {
                const float len2 = part.normals[i] * part.normals[i] + part.normals[i + 1] * part.normals[i + 1] + part.normals[i + 2] * part.normals[i + 2];
                if (len2 < 0.25f || len2 > 2.25f) return fail("a normal is not of unit length");
            }
            if ((attributes & 2) && !floats(part.uv0, std::size_t(vc) * 2)) return fail("texture coordinates cut off or not finite");
            if ((attributes & 4) && !floats(part.uv1, std::size_t(vc) * 2)) return fail("texture coordinates cut off or not finite");
            for (const auto *uv : {&part.uv0, &part.uv1})
                for (float f : *uv)
                    if (std::fabs(f) > 64.f) return fail("texture coordinates outside -64..64");
            if (attributes & 8) {
                if (!r.need(std::size_t(vc) * 4)) return fail("colours cut off");
                part.colours.assign(r.d + r.pos, r.d + r.pos + std::size_t(vc) * 4);
                r.pos += std::size_t(vc) * 4;
            }
            if (!r.need(std::size_t(ic) * 2)) return fail("indices cut off");
            part.indices.resize(ic);
            std::memcpy(part.indices.data(), r.d + r.pos, std::size_t(ic) * 2);
            r.pos += std::size_t(ic) * 2;
            for (auto i : part.indices)
                if (i >= vc) return fail("an index points past the part's vertices");
            const std::size_t pad = (4 - r.pos % 4) % 4;
            if (!r.need(pad)) return fail("cut off in padding");
            for (std::size_t i = 0; i < pad; ++i)
                if (r.d[r.pos + i] != 0) return fail("padding is not zero");
            r.pos += pad;
            lod.parts.push_back(std::move(part));
        }
        out.lods.push_back(std::move(lod));
    }
    if (r.pos != r.n) return fail("bytes after the last part");
    return true;
}

/// Writes `m` as .sxm (tools and tests). The bounds are written as given; checkSxm() then confirms them.
inline std::string writeSxm(const Sxm &m) {
    std::string out("SXM1", 4);
    auto put = [&](const auto &v) { out.append(reinterpret_cast<const char *>(&v), sizeof v); };
    put(std::uint16_t(1)), put(std::uint16_t(0));
    for (float v : m.min) put(v);
    for (float v : m.max) put(v);
    put(std::uint8_t(m.lods.size())), put(std::uint8_t(m.materials.size())), put(std::uint16_t(0));
    for (const auto &name : m.materials) put(std::uint8_t(name.size())), out += name;
    for (const auto &lod : m.lods) {
        put(lod.distance), put(std::uint16_t(lod.parts.size())), put(std::uint16_t(0));
        for (const auto &p : lod.parts) {
            const std::uint8_t attributes = static_cast<std::uint8_t>((p.normals.empty() ? 0 : 1) | (p.uv0.empty() ? 0 : 2) |
                                                                      (p.uv1.empty() ? 0 : 4) | (p.colours.empty() ? 0 : 8));
            put(p.material), put(attributes), put(std::uint16_t(0));
            put(std::uint32_t(p.vertices())), put(std::uint32_t(p.indices.size()));
            for (const auto *v : {&p.positions, &p.normals, &p.uv0, &p.uv1})
                out.append(reinterpret_cast<const char *>(v->data()), v->size() * 4);
            out.append(reinterpret_cast<const char *>(p.colours.data()), p.colours.size());
            out.append(reinterpret_cast<const char *>(p.indices.data()), p.indices.size() * 2);
            out.append((4 - out.size() % 4) % 4, '\0');
        }
    }
    return out;
}

/// Sets the bounds of `m` to its vertices' box.
inline void fitSxmBounds(Sxm &m) {
    bool first = true;
    for (const auto &lod : m.lods)
        for (const auto &p : lod.parts)
            for (std::size_t i = 0; i + 2 < p.positions.size(); i += 3)
                for (int a = 0; a < 3; ++a) {
                    const float v = p.positions[i + a];
                    if (first) m.min[a] = m.max[a] = v;
                    m.min[a] = std::min(m.min[a], v);
                    m.max[a] = std::max(m.max[a], v);
                    if (a == 2) first = false;
                }
}

/// Reads a Wavefront OBJ (v, vt, vn, f; o/g/usemtl start a new material slot) into a one-LOD mesh, or returns an error.
/// For authors: sixm-server --make-sxm turns an OBJ exported from Blender into a .sxm.
inline std::string sxmFromObj(std::string_view text, Sxm &out, float lodDistance = 150.f) {
    out = {};
    std::vector<float> v, vt, vn;
    struct Corner {
        int v, t, n;
        bool operator<(const Corner &o) const { return v != o.v ? v < o.v : t != o.t ? t < o.t : n < o.n; }
    };
    std::vector<std::string> materials;
    std::vector<std::vector<std::array<Corner, 3>>> tris;  // per material
    int current = -1;
    auto useMaterial = [&](std::string name) {
        std::string clean;
        for (char c : name) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
            clean += ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') ? c : '_';
        }
        if (clean.empty()) clean = "material";
        clean = clean.substr(0, 63);
        for (std::size_t i = 0; i < materials.size(); ++i)
            if (materials[i] == clean) return current = static_cast<int>(i), void();
        materials.push_back(clean);
        tris.emplace_back();
        current = static_cast<int>(materials.size() - 1);
    };
    std::size_t pos = 0, lineNo = 0;
    while (pos < text.size()) {
        auto end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string line(text.substr(pos, end - pos));
        pos = end + 1;
        ++lineNo;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> w;
        for (std::size_t s = 0; s < line.size();) {
            while (s < line.size() && (line[s] == ' ' || line[s] == '\t')) ++s;
            std::size_t e = s;
            while (e < line.size() && line[e] != ' ' && line[e] != '\t') ++e;
            if (e > s) w.push_back(line.substr(s, e - s));
            s = e;
        }
        if (w.empty() || w[0][0] == '#') continue;
        auto nums = [&](std::vector<float> &into, std::size_t count) {
            if (w.size() < count + 1) return false;
            for (std::size_t i = 1; i <= count; ++i) {
                char *endp = nullptr;
                const float f = std::strtof(w[i].c_str(), &endp);
                if (!endp || *endp || !std::isfinite(f)) return false;
                into.push_back(f);
            }
            return true;
        };
        if (w[0] == "v") {
            if (!nums(v, 3)) return "line " + std::to_string(lineNo) + ": invalid vertex";
        } else if (w[0] == "vt") {
            if (!nums(vt, 2)) return "line " + std::to_string(lineNo) + ": invalid texture coordinate";
        } else if (w[0] == "vn") {
            if (!nums(vn, 3)) return "line " + std::to_string(lineNo) + ": invalid normal";
        } else if (w[0] == "usemtl" || w[0] == "o" || w[0] == "g") {
            if (w[0] == "usemtl") {
                std::string name;
                for (std::size_t i = 1; i < w.size(); ++i) name += (i > 1 ? "_" : "") + w[i];
                useMaterial(name.empty() ? "material" : name);
            }
        } else if (w[0] == "f") {
            if (current < 0) useMaterial("material");
            std::vector<Corner> poly;
            for (std::size_t i = 1; i < w.size(); ++i) {
                Corner c{0, 0, 0};
                int *slot[3] = {&c.v, &c.t, &c.n};
                std::size_t s = 0;
                for (int k = 0; k < 3 && s <= w[i].size(); ++k) {
                    const auto e = std::min(w[i].find('/', s), w[i].size());
                    if (e > s) {
                        const long idx = std::strtol(w[i].substr(s, e - s).c_str(), nullptr, 10);
                        const long count = static_cast<long>((k == 0 ? v.size() / 3 : k == 1 ? vt.size() / 2 : vn.size() / 3));
                        const long resolved = idx < 0 ? count + idx + 1 : idx;
                        if (resolved < 1 || resolved > count) return "line " + std::to_string(lineNo) + ": a face refers to a missing element";
                        *slot[k] = static_cast<int>(resolved);
                    }
                    s = e + 1;
                }
                if (c.v == 0) return "line " + std::to_string(lineNo) + ": a face corner has no vertex";
                poly.push_back(c);
            }
            if (poly.size() < 3) return "line " + std::to_string(lineNo) + ": a face has fewer than 3 corners";
            for (std::size_t i = 1; i + 1 < poly.size(); ++i) tris[current].push_back({poly[0], poly[i], poly[i + 1]});
        }
    }
    SxmLod lod;
    lod.distance = lodDistance;
    for (std::size_t m = 0; m < materials.size(); ++m) {
        if (tris[m].empty()) continue;
        // Split into parts of at most 65535 vertices.
        std::size_t at = 0;
        while (at < tris[m].size()) {
            SxmPart part;
            part.material = static_cast<std::uint8_t>(m);
            std::vector<std::pair<Corner, std::uint16_t>> seen;  // small linear map per part (sorted insert)
            bool hasT = false, hasN = false;
            for (const auto &t : tris[m])
                for (const auto &c : t) hasT = hasT || c.t, hasN = hasN || c.n;
            auto vertexOf = [&](const Corner &c) -> int {
                auto it = std::lower_bound(seen.begin(), seen.end(), c, [](const auto &e, const Corner &k) { return e.first < k; });
                if (it != seen.end() && !(c < it->first) && !(it->first < c)) return it->second;
                if (part.vertices() >= 65535) return -1;
                const auto index = static_cast<std::uint16_t>(part.vertices());
                for (int k = 0; k < 3; ++k) part.positions.push_back(v[(c.v - 1) * 3 + k]);
                if (hasN) {
                    float nx = c.n ? vn[(c.n - 1) * 3] : 0, ny = c.n ? vn[(c.n - 1) * 3 + 1] : 0, nz = c.n ? vn[(c.n - 1) * 3 + 2] : 1;
                    const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                    if (len < 1e-6f) nx = 0, ny = 0, nz = 1;
                    else nx /= len, ny /= len, nz /= len;
                    part.normals.insert(part.normals.end(), {nx, ny, nz});
                }
                if (hasT) {
                    part.uv0.push_back(c.t ? vt[(c.t - 1) * 2] : 0);
                    part.uv0.push_back(c.t ? 1.f - vt[(c.t - 1) * 2 + 1] : 0);  // OBJ v runs up, the game's down
                }
                seen.insert(it, {c, index});
                return index;
            };
            for (; at < tris[m].size(); ++at) {
                std::uint16_t idx[3];
                bool full = false;
                for (int k = 0; k < 3; ++k) {
                    const int i = vertexOf(tris[m][at][k]);
                    if (i < 0) full = true;
                    else idx[k] = static_cast<std::uint16_t>(i);
                }
                if (full) break;
                part.indices.insert(part.indices.end(), idx, idx + 3);
            }
            if (part.indices.empty()) return "a material's faces cannot be split into parts";
            lod.parts.push_back(std::move(part));
            if (lod.parts.size() > 64) return "more than 64 parts (simplify the model)";
        }
    }
    if (lod.parts.empty()) return "no faces";
    if (materials.size() > 64) return "more than 64 materials";
    out.materials = materials;
    out.lods.push_back(std::move(lod));
    fitSxmBounds(out);
    return {};
}

} // namespace sixm::stream
