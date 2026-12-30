// Offline path tracer for judging SixM's own models without a window or a GPU (tools/hoverbike). Original code.
//   render <scene.bin> <out.raw> <width> <height> <samples> <threads>
// The scene is written by shots.py: materials, textures, meshes, instances, an environment map and one camera.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <thread>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

struct V {
    float x{}, y{}, z{};
    V operator+(V b) const { return {x + b.x, y + b.y, z + b.z}; }
    V operator-(V b) const { return {x - b.x, y - b.y, z - b.z}; }
    V operator*(V b) const { return {x * b.x, y * b.y, z * b.z}; }
    V operator*(float s) const { return {x * s, y * s, z * s}; }
    V operator-() const { return {-x, -y, -z}; }
    float operator[](int k) const { return k == 0 ? x : k == 1 ? y : z; }
};
static float dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static V norm(V a) { return a * (1.f / std::sqrt(std::max(1e-20f, dot(a, a)))); }
static V mix(V a, V b, float t) { return a * (1 - t) + b * t; }
static float maxc(V a) { return std::max(a.x, std::max(a.y, a.z)); }

struct Rng {
    std::uint64_t s;
    float operator()() {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        std::uint32_t x = std::uint32_t(((s >> 18) ^ s) >> 27), r = std::uint32_t(s >> 59);
        x = (x >> r) | (x << ((32 - r) & 31));
        return float(x >> 8) * (1.f / 16777216.f);
    }
};
struct Texture {
    int w{}, h{};
    std::vector<float> p;  // rgb, linear
    V at(float u, float v) const {
        u -= std::floor(u), v -= std::floor(v);
        const float x = u * w - .5f, y = v * h - .5f;
        const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
        const float fx = x - x0, fy = y - y0;
        auto g = [&](int a, int b) { a = (a % w + w) % w, b = (b % h + h) % h; const float *q = &p[size_t(b * w + a) * 3]; return V{q[0], q[1], q[2]}; };
        return mix(mix(g(x0, y0), g(x0 + 1, y0), fx), mix(g(x0, y0 + 1), g(x0 + 1, y0 + 1), fx), fy);
    }
};
struct Material {
    float base[3], metal, rough, coat, emit[3], coatRough;
    std::int32_t albedo, material, normal, glass;  // texture numbers, -1 none; material map: r occlusion, g roughness, b metal
};
struct Tri { V a, e1, e2, n[3]; float uv[3][2]; int mat; };
struct Node { V lo, hi; int left, count; };

static std::vector<Tri> tris;
static std::vector<Node> nodes;
static std::vector<Material> materials;
static std::vector<Texture> textures;

static void build(int at, int first, int count, std::vector<int> &order, const std::vector<V> &mid, const std::vector<V> &tlo, const std::vector<V> &thi) {
    V lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    auto grow = [](V &l, V &h, V a, V b) {
        l = {std::min(l.x, a.x), std::min(l.y, a.y), std::min(l.z, a.z)};
        h = {std::max(h.x, b.x), std::max(h.y, b.y), std::max(h.z, b.z)};
    };
    for (int i = first; i < first + count; ++i) grow(lo, hi, tlo[order[i]], thi[order[i]]);
    nodes[at] = {lo, hi, first, count};
    if (count <= 3) return;
    auto area = [](V l, V h) { const V d = h - l; return d.x * d.y + d.y * d.z + d.z * d.x; };
    float best = float(count) * area(lo, hi);
    int axis = -1, cut = 0;
    V clo{1e30f, 1e30f, 1e30f}, chi{-1e30f, -1e30f, -1e30f};
    for (int i = first; i < first + count; ++i) grow(clo, chi, mid[order[i]], mid[order[i]]);
    constexpr int bins = 16;
    for (int k = 0; k < 3; ++k) {
        const float w = chi[k] - clo[k];
        if (w < 1e-9f) continue;
        struct Bin { V lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f}; int n{}; } b[bins];
        for (int i = first; i < first + count; ++i) {
            const int j = std::min(bins - 1, int((mid[order[i]][k] - clo[k]) / w * bins));
            grow(b[j].lo, b[j].hi, tlo[order[i]], thi[order[i]]), ++b[j].n;
        }
        float right[bins]{};
        int rn[bins]{};
        V l{1e30f, 1e30f, 1e30f}, h{-1e30f, -1e30f, -1e30f};
        int n = 0;
        for (int j = bins - 1; j > 0; --j) {
            if (b[j].n) grow(l, h, b[j].lo, b[j].hi);
            n += b[j].n, right[j] = n ? area(l, h) : 0, rn[j] = n;
        }
        l = {1e30f, 1e30f, 1e30f}, h = {-1e30f, -1e30f, -1e30f}, n = 0;
        for (int j = 0; j < bins - 1; ++j) {
            if (b[j].n) grow(l, h, b[j].lo, b[j].hi);
            n += b[j].n;
            if (!n || !rn[j + 1]) continue;
            const float cost = area(l, h) * n + right[j + 1] * rn[j + 1] + area(lo, hi) * .5f;
            if (cost < best) best = cost, axis = k, cut = j;
        }
    }
    if (axis < 0) return;
    const float w = chi[axis] - clo[axis];
    const auto m = std::partition(order.begin() + first, order.begin() + first + count,
                                  [&](int i) { return std::min(bins - 1, int((mid[i][axis] - clo[axis]) / w * bins)) <= cut; });
    const int n = int(m - order.begin()) - first;
    if (n == 0 || n == count) return;
    const int l = int(nodes.size());
    nodes.resize(nodes.size() + 2);
    nodes[at].left = l, nodes[at].count = 0;
    build(l, first, n, order, mid, tlo, thi);
    build(l + 1, first + n, count - n, order, mid, tlo, thi);
}
struct Hit { float t{1e30f}, u{}, v{}; int tri{-1}; };
static bool trace(V o, V d, Hit &h, bool any) {
    const V inv{1 / (d.x == 0 ? 1e-20f : d.x), 1 / (d.y == 0 ? 1e-20f : d.y), 1 / (d.z == 0 ? 1e-20f : d.z)};
    int stack[96], n = 0;
    auto box = [&](const Node &b) {
        const float x1 = (b.lo.x - o.x) * inv.x, x2 = (b.hi.x - o.x) * inv.x, y1 = (b.lo.y - o.y) * inv.y, y2 = (b.hi.y - o.y) * inv.y,
                    z1 = (b.lo.z - o.z) * inv.z, z2 = (b.hi.z - o.z) * inv.z;
        const float a = std::max({std::min(x1, x2), std::min(y1, y2), std::min(z1, z2), 0.f}), e = std::min({std::max(x1, x2), std::max(y1, y2), std::max(z1, z2), h.t});
        return a <= e ? a : 1e30f;
    };
    if (box(nodes[0]) == 1e30f) return false;
    stack[n++] = 0;
    while (n) {
        const Node &b = nodes[stack[--n]];
        if (b.count) {
            for (int i = b.left; i < b.left + b.count; ++i) {
                const Tri &t = tris[i];
                const V p = cross(d, t.e2);
                const float det = dot(t.e1, p);
                if (std::abs(det) < 1e-14f) continue;
                const float id = 1 / det;
                const V s = o - t.a;
                const float u = dot(s, p) * id;
                if (u < 0 || u > 1) continue;
                const V q = cross(s, t.e1);
                const float v = dot(d, q) * id;
                if (v < 0 || u + v > 1) continue;
                const float w = dot(t.e2, q) * id;
                if (w > 1e-5f && w < h.t) {
                    if (any && materials[t.mat].glass) continue;
                    h = {w, u, v, i};
                    if (any) return true;
                }
            }
            continue;
        }
        const float l = box(nodes[b.left]), r = box(nodes[b.left + 1]);
        if (l < r) { if (r < 1e30f) stack[n++] = b.left + 1; stack[n++] = b.left; }
        else { if (l < 1e30f) stack[n++] = b.left; if (r < 1e30f) stack[n++] = b.left + 1; }
    }
    return h.tri >= 0;
}

// ---- the environment: a latitude/longitude map, z up, sampled by its brightness ----
static Texture sky;
static std::vector<float> rowCdf, cellCdf;
static float skyTotal;
static void skyTables() {
    rowCdf.assign(size_t(sky.h) + 1, 0), cellCdf.assign(size_t(sky.h) * (sky.w + 1), 0);
    for (int y = 0; y < sky.h; ++y) {
        const float s = std::sin((y + .5f) / sky.h * 3.14159265f);
        float *c = &cellCdf[size_t(y) * (sky.w + 1)];
        for (int x = 0; x < sky.w; ++x) {
            const float *q = &sky.p[size_t(y * sky.w + x) * 3];
            c[x + 1] = c[x] + (q[0] + q[1] + q[2]) * s;
        }
        rowCdf[y + 1] = rowCdf[y] + c[sky.w];
    }
    skyTotal = rowCdf[sky.h];
}
static V skyCell(V d, float &pdf) {
    const float th = std::acos(std::clamp(d.z, -1.f, 1.f)), ph = std::atan2(d.y, d.x);
    const int x = std::clamp(int((ph / 6.2831853f + .5f) * sky.w), 0, sky.w - 1), y = std::clamp(int(th / 3.14159265f * sky.h), 0, sky.h - 1);
    const float *q = &sky.p[size_t(y * sky.w + x) * 3];
    pdf = (q[0] + q[1] + q[2]) / skyTotal * sky.w * sky.h / (2 * 3.14159265f * 3.14159265f);
    return {q[0], q[1], q[2]};
}
static V skySample(Rng &r, V &radiance, float &pdf) {
    const float a = r() * skyTotal;
    const int y = std::clamp(int(std::upper_bound(rowCdf.begin(), rowCdf.end(), a) - rowCdf.begin()) - 1, 0, sky.h - 1);
    const float *c = &cellCdf[size_t(y) * (sky.w + 1)];
    const float b = r() * c[sky.w];
    const int x = std::clamp(int(std::upper_bound(c, c + sky.w + 1, b) - c) - 1, 0, sky.w - 1);
    const float th = (y + r()) / sky.h * 3.14159265f, ph = ((x + r()) / sky.w - .5f) * 6.2831853f;
    const V d{std::sin(th) * std::cos(ph), std::sin(th) * std::sin(ph), std::cos(th)};
    radiance = skyCell(d, pdf);
    return d;
}

struct Surface { V base; float metal, rough, coat, coatRough; };
static float ggxD(float nh, float a) { const float k = nh * nh * (a * a - 1) + 1; return a * a / (3.14159265f * k * k); }
static float ggxV(float nv, float nl, float a) {
    const float a2 = a * a;
    return .5f / std::max(1e-6f, nl * std::sqrt(nv * nv * (1 - a2) + a2) + nv * std::sqrt(nl * nl * (1 - a2) + a2));
}
static float weightSpec(const Surface &s) { return s.metal > .5f ? .8f : .35f; }
static V evaluate(const Surface &s, V n, V v, V l, float &pdf) {
    const float nl = dot(n, l), nv = std::max(1e-4f, dot(n, v));
    pdf = 0;
    if (nl <= 0) return {};
    const V h = norm(l + v);
    const float nh = std::max(0.f, dot(n, h)), vh = std::max(1e-4f, dot(v, h));
    const float a = std::max(.002f, s.rough * s.rough), ca = std::max(.002f, s.coatRough * s.coatRough);
    const V f0 = mix({.04f, .04f, .04f}, s.base, s.metal);
    const float sch = std::pow(1 - vh, 5.f);
    const V f = f0 + (V{1, 1, 1} - f0) * sch;
    const float d = ggxD(nh, a);
    V out = f * (d * ggxV(nv, nl, a)) + s.base * (V{1, 1, 1} - f) * ((1 - s.metal) / 3.14159265f);
    const float cf = s.coat * (.04f + .96f * sch), cd = ggxD(nh, ca);
    out = out * (1 - cf) + V{1, 1, 1} * (cf * cd * ggxV(nv, nl, ca));
    const float ws = weightSpec(s), wc = s.coat > 0 ? .25f : 0.f;
    pdf = (1 - wc) * (ws * d * nh / (4 * vh) + (1 - ws) * nl / 3.14159265f) + wc * cd * nh / (4 * vh);
    return out * nl;
}
static V sampleBsdf(const Surface &s, V n, V v, Rng &r) {
    const V t = norm(std::abs(n.z) < .9f ? cross(n, {0, 0, 1}) : cross(n, {1, 0, 0})), b = cross(n, t);
    const float wc = s.coat > 0 ? .25f : 0.f, pick = r(), u = r(), ph = 6.2831853f * r();
    const bool coat = pick < wc;
    if (!coat && (pick - wc) / (1 - wc) >= weightSpec(s)) {
        const float q = std::sqrt(u);
        return norm(t * (q * std::cos(ph)) + b * (q * std::sin(ph)) + n * std::sqrt(std::max(0.f, 1 - u)));
    }
    const float ro = coat ? s.coatRough : s.rough, a = std::max(.002f, ro * ro);
    const float c = std::sqrt((1 - u) / (1 + (a * a - 1) * u)), si = std::sqrt(std::max(0.f, 1 - c * c));
    const V h = norm(t * (si * std::cos(ph)) + b * (si * std::sin(ph)) + n * c);
    return h * (2 * dot(v, h)) - v;
}

struct Pixel { V c, albedo, n; };
static Pixel radiance(V o, V d, Rng &r, V background, bool useBackground) {
    Pixel out;
    V through{1, 1, 1};
    float pdf = 0;
    bool first = true;
    for (int bounce = 0; bounce < 7; ++bounce) {
        Hit h;
        if (!trace(o, d, h, false)) {
            float p;
            V e = skyCell(d, p);
            if (first && useBackground) { out.c = background; out.albedo = {1, 1, 1}; return out; }
            const float w = pdf > 0 ? pdf * pdf / (pdf * pdf + p * p) : 1.f;
            V add = through * e * w;
            const float m = maxc(add);
            if (bounce && m > 12) add = add * (12 / m);
            out.c = out.c + add;
            break;
        }
        const Tri &t = tris[h.tri];
        const Material &m = materials[t.mat];
        const float w0 = 1 - h.u - h.v, uv[2] = {t.uv[0][0] * w0 + t.uv[1][0] * h.u + t.uv[2][0] * h.v, t.uv[0][1] * w0 + t.uv[1][1] * h.u + t.uv[2][1] * h.v};
        const V p = o + d * h.t;
        V g = norm(cross(t.e1, t.e2)), n = norm(t.n[0] * w0 + t.n[1] * h.u + t.n[2] * h.v);
        if (dot(g, d) > 0) g = -g;
        if (dot(n, g) < 0) n = -n;
        if (m.emit[0] + m.emit[1] + m.emit[2] > 0) {
            out.c = out.c + through * V{m.emit[0], m.emit[1], m.emit[2]};
            if (first) out.albedo = {1, 1, 1}, out.n = n;
            break;
        }
        if (m.glass) {  // thin tinted sheet
            const float c = std::abs(dot(n, d)), f = .04f + .96f * std::pow(1 - c, 5.f);
            if (first) {  // seen directly: what it mirrors is added outright instead of by chance, so it is not speckled
                const V away = d - n * (2 * dot(d, n));
                Hit x;
                float q;
                out.c = out.c + through * (trace(p + g * 1e-4f, away, x, false) ? V{.02f, .02f, .022f} : skyCell(away, q) * std::min(1.f, 5 / maxc(skyCell(away, q)))) * f;
                through = through * (1 - f);
            }
            through = through * V{m.base[0], m.base[1], m.base[2]}, o = p - g * 1e-4f;
            pdf = 0;
            continue;
        }
        Surface s{{m.base[0], m.base[1], m.base[2]}, m.metal, m.rough, m.coat, m.coatRough};
        if (m.albedo >= 0) s.base = s.base * textures[m.albedo].at(uv[0], uv[1]);
        if (m.material >= 0) {
            const V q = textures[m.material].at(uv[0], uv[1]);
            s.rough = q.y, s.metal = q.z;
            s.coat *= 1 - std::clamp((q.y - .3f) * 4.f, 0.f, 1.f);
        }
        if (m.normal >= 0) {
            const V q = textures[m.normal].at(uv[0], uv[1]) * 2.f - V{1, 1, 1};
            const float du1 = t.uv[1][0] - t.uv[0][0], dv1 = t.uv[1][1] - t.uv[0][1], du2 = t.uv[2][0] - t.uv[0][0], dv2 = t.uv[2][1] - t.uv[0][1], det = du1 * dv2 - du2 * dv1;
            if (std::abs(det) > 1e-14f) {
                const V tu = (t.e1 * dv2 - t.e2 * dv1) * (1 / det), tv = (t.e2 * du1 - t.e1 * du2) * (1 / det);
                n = norm(norm(tu - n * dot(n, tu)) * q.x + norm(tv - n * dot(n, tv)) * q.y + n * std::max(.2f, q.z));
                if (dot(n, g) < 0.05f) n = norm(n + g * (.06f - dot(n, g)));
            }
        }
        const V v = -d;
        if (dot(n, v) < .01f) n = norm(n + v * (.02f - dot(n, v)));
        if (first) out.albedo = mix(s.base, {.5f, .5f, .5f}, s.metal * .5f), out.n = n;
        first = false;
        const V from = p + g * 2e-4f;
        {
            V e;
            float lp, bp;
            const V l = skySample(r, e, lp);
            if (dot(l, g) > 0 && lp > 0) {
                const V f = evaluate(s, n, v, l, bp);
                Hit x;
                if (maxc(f) > 0 && !trace(from, l, x, true)) {
                    V add = through * f * e * (lp / (lp * lp + bp * bp));
                    const float mm = maxc(add);
                    if (bounce && mm > 12) add = add * (12 / mm);
                    out.c = out.c + add;
                }
            }
        }
        const V l = sampleBsdf(s, n, v, r);
        if (dot(l, g) <= 0) break;
        const V f = evaluate(s, n, v, l, pdf);
        if (pdf <= 1e-9f) break;
        through = through * f * (1 / pdf);
        const float k = maxc(through);
        if (bounce > 2) {
            const float q = std::min(.95f, k);
            if (r() > q) break;
            through = through * (1 / q);
        }
        o = from, d = l;
    }
    return out;
}

static void load(const std::vector<float> &raw, const std::vector<std::int32_t> &mats) {
    const int count = int(mats.size());
    std::vector<Tri> given(static_cast<size_t>(count));
    std::vector<V> mid, lo, hi;
    std::vector<int> order;
    for (int i = 0; i < count; ++i) {
        const float *q = &raw[size_t(i) * 24];
        V p[3];
        Tri &t = given[i];
        for (int k = 0; k < 3; ++k) p[k] = {q[k * 8], q[k * 8 + 1], q[k * 8 + 2]}, t.n[k] = {q[k * 8 + 3], q[k * 8 + 4], q[k * 8 + 5]}, t.uv[k][0] = q[k * 8 + 6], t.uv[k][1] = q[k * 8 + 7];
        t.a = p[0], t.e1 = p[1] - p[0], t.e2 = p[2] - p[0], t.mat = mats[i];
        mid.push_back((p[0] + p[1] + p[2]) * (1 / 3.f));
        lo.push_back({std::min({p[0].x, p[1].x, p[2].x}), std::min({p[0].y, p[1].y, p[2].y}), std::min({p[0].z, p[1].z, p[2].z})});
        hi.push_back({std::max({p[0].x, p[1].x, p[2].x}), std::max({p[0].y, p[1].y, p[2].y}), std::max({p[0].z, p[1].z, p[2].z})});
        order.push_back(i);
    }
    nodes.clear(), nodes.reserve(size_t(count) * 2), nodes.resize(1);
    build(0, 0, count, order, mid, lo, hi);
    tris.resize(given.size());
    for (int i = 0; i < count; ++i) tris[i] = given[order[i]];
}

// render bake <in> <out.raw> <size> <rays> <threads>: what each texel sees. In: a count and that many solid triangles,
// then a count and the triangles that have texture space. Out, per texel: place, normal, openness, edge, triangle + 1 (0: empty).
static int bake(char **a) {
    std::ifstream in(a[2], std::ios::binary);
    auto read = [&](std::vector<float> &raw) {
        std::int32_t n{};
        in.read(reinterpret_cast<char *>(&n), 4);
        raw.resize(size_t(n) * 24);
        in.read(reinterpret_cast<char *>(raw.data()), std::streamsize(raw.size() * 4));
        return n;
    };
    std::vector<float> solid, own;
    const int n = read(solid), m = read(own), size = std::atoi(a[4]), rays = std::atoi(a[5]);
    if (!in || !n || !m) return std::puts("bad input"), 1;
    load(solid, std::vector<std::int32_t>(static_cast<size_t>(n)));
    materials.resize(1);
    std::vector<float> out(size_t(size) * size * 9);
    std::vector<int> owner(size_t(size) * size, -1);
    std::vector<float> depth(size_t(size) * size, -1e30f);  // how far inside its triangle a texel lies
    for (int i = 0; i < m; ++i) {
        const float *q = &own[size_t(i) * 24];
        float x[3], y[3];
        for (int k = 0; k < 3; ++k) x[k] = q[k * 8 + 6] * size - .5f, y[k] = q[k * 8 + 7] * size - .5f;
        const float det = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
        if (std::abs(det) < 1e-9f) continue;
        const float longest = std::sqrt(std::max({(x[1] - x[0]) * (x[1] - x[0]) + (y[1] - y[0]) * (y[1] - y[0]), (x[2] - x[1]) * (x[2] - x[1]) + (y[2] - y[1]) * (y[2] - y[1]), (x[0] - x[2]) * (x[0] - x[2]) + (y[0] - y[2]) * (y[0] - y[2])}));
        const float slack = -1.6f * longest / std::abs(det);
        for (int v = std::max(0, int(std::floor(std::min({y[0], y[1], y[2]}) - 1.5f))); v <= std::min(size - 1, int(std::ceil(std::max({y[0], y[1], y[2]}) + 1.5f))); ++v)
            for (int u = std::max(0, int(std::floor(std::min({x[0], x[1], x[2]}) - 1.5f))); u <= std::min(size - 1, int(std::ceil(std::max({x[0], x[1], x[2]}) + 1.5f))); ++u) {
                float b = ((u - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (v - y[0])) / det, c = ((x[1] - x[0]) * (v - y[0]) - (u - x[0]) * (y[1] - y[0])) / det;
                const float inside = std::min({b, c, 1 - b - c});
                if (inside < std::max(slack, -1.f)) continue;
                const float rank = inside >= 0 ? 1.f : inside / std::max(1e-6f, -slack);
                const size_t at = size_t(v) * size + u;
                if (rank <= depth[at]) continue;
                depth[at] = rank, owner[at] = i;
                b = std::clamp(b, 0.f, 1.f), c = std::clamp(c, 0.f, 1.f - b);
                const float w = 1 - b - c;
                float *o = &out[at * 9];
                for (int k = 0; k < 6; ++k) o[k] = q[k] * w + q[8 + k] * b + q[16 + k] * c;
                o[8] = float(i + 1);
            }
    }
    std::atomic<int> next{0};
    auto work = [&] {
        for (int y; (y = next++) < size;)
            for (int x = 0; x < size; ++x) {
                const size_t at = size_t(y) * size + x;
                float *o = &out[at * 9];
                if (owner[at] < 0) continue;
                Rng r{(std::uint64_t(at) * 0x9E3779B97F4A7C15ull) | 1};
                r(), r();
                const float *q = &own[size_t(owner[at]) * 24];
                const V p{o[0], o[1], o[2]}, n0 = norm({o[3], o[4], o[5]});
                const V p0{q[0], q[1], q[2]}, p1{q[8], q[9], q[10]}, p2{q[16], q[17], q[18]};
                V g = norm(cross(p1 - p0, p2 - p0));
                if (dot(g, n0) < 0) g = -g;
                const V t = norm(std::abs(n0.z) < .9f ? cross(n0, {0, 0, 1}) : cross(n0, {1, 0, 0})), b = cross(n0, t);
                float open = 0, edge = 0;
                for (int i = 0; i < rays; ++i) {
                    const float u = (i + r()) / rays, ph = 6.2831853f * r(), s = std::sqrt(u), c = std::sqrt(1 - u);
                    const V d = t * (s * std::cos(ph)) + b * (s * std::sin(ph)) + n0 * c;
                    Hit h;
                    h.t = .30f;
                    if (dot(d, g) <= 0) open += .5f;
                    else if (!trace(p + g * 3e-4f, d, h, false)) open += 1;
                    else open += std::pow(h.t / .30f, 1.4f) * .8f;
                    if (i % 2) continue;
                    Hit k;
                    k.t = .006f;
                    if (trace(p - g * 5e-4f, -d, k, false)) edge += 1 - k.t / .006f;
                }
                o[6] = open / rays, o[7] = edge * 2 / rays;
            }
    };
    std::vector<std::thread> pool;
    for (int i = 0; i < std::clamp(std::atoi(a[6]), 1, 12); ++i) pool.emplace_back(work);
    for (auto &t : pool) t.join();
    std::ofstream(a[3], std::ios::binary).write(reinterpret_cast<const char *>(out.data()), std::streamsize(out.size() * 4));
    return 0;
}

int main(int c, char **a) {
    if (c == 7 && !std::strcmp(a[1], "bake")) {
#ifdef _WIN32
        SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
#endif
        return bake(a);
    }
    if (c < 7) return std::puts("render <scene> <out> <w> <h> <samples> <threads>"), 2;
#ifdef _WIN32
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
#endif
    std::ifstream in(a[1], std::ios::binary);
    auto i32 = [&] { std::int32_t v{}; in.read(reinterpret_cast<char *>(&v), 4); return v; };
    auto floats = [&](float *p, size_t n) { in.read(reinterpret_cast<char *>(p), std::streamsize(n * 4)); };
    float cam[12];  // eye, target, up, vertical field of view in degrees, lens radius, focus distance (0: the target)
    floats(cam, 12);
    float back[4];  // background colour; the fourth: use it instead of the environment
    floats(back, 4);
    materials.resize(size_t(i32()));
    for (auto &m : materials) in.read(reinterpret_cast<char *>(&m), sizeof m);
    auto picture = [&](Texture &t) { t.w = i32(), t.h = i32(), t.p.resize(size_t(t.w) * t.h * 3), floats(t.p.data(), t.p.size()); };
    textures.resize(size_t(i32()));
    for (auto &t : textures) picture(t);
    picture(sky);
    const int count = i32();
    std::vector<float> raw(size_t(count) * 24);
    std::vector<std::int32_t> mats(static_cast<size_t>(count));
    floats(raw.data(), raw.size());
    in.read(reinterpret_cast<char *>(mats.data()), std::streamsize(count) * 4);
    if (!in || !count) return std::puts("bad scene"), 1;
    load(raw, mats);
    raw.clear(), raw.shrink_to_fit();
    skyTables();

    const int w = std::atoi(a[3]), h = std::atoi(a[4]), spp = std::atoi(a[5]), threads = std::clamp(std::atoi(a[6]), 1, 12);
    const V eye{cam[0], cam[1], cam[2]}, target{cam[3], cam[4], cam[5]};
    const V f = norm(target - eye), side = norm(cross(f, {cam[6], cam[7], cam[8]})), up = cross(side, f);
    const float half = std::tan(cam[9] * .5f * 3.14159265f / 180), focus = cam[11] > 0 ? cam[11] : std::sqrt(dot(target - eye, target - eye));
    std::vector<float> image(size_t(w) * h * 9);
    std::atomic<int> next{0};
    auto work = [&] {
        for (int y; (y = next++) < h;)
            for (int x = 0; x < w; ++x) {
                Rng r{(std::uint64_t(y) * 1973 + std::uint64_t(x) * 9277 + 26699) * 0x9E3779B97F4A7C15ull | 1};
                r(), r();
                V c{}, al{}, no{};
                for (int s = 0; s < spp; ++s) {
                    const float px = (2 * (x + r()) / w - 1) * half * w / h, py = (1 - 2 * (y + r()) / h) * half;
                    V d = norm(f + side * px + up * py), o = eye;
                    if (cam[10] > 0) {
                        const V p = eye + d * (focus / dot(d, f));
                        const float q = cam[10] * std::sqrt(r()), ph = 6.2831853f * r();
                        o = eye + side * (q * std::cos(ph)) + up * (q * std::sin(ph)), d = norm(p - o);
                    }
                    const Pixel p = radiance(o, d, r, {back[0], back[1], back[2]}, back[3] > 0);
                    if (std::isfinite(p.c.x + p.c.y + p.c.z)) c = c + p.c, al = al + p.albedo, no = no + p.n;
                }
                float *q = &image[size_t(y * w + x) * 9];
                const V v[3] = {c * (1.f / spp), al * (1.f / spp), no * (1.f / spp)};
                std::memcpy(q, v, 36);
            }
    };
    std::vector<std::thread> pool;
    for (int i = 0; i < threads; ++i) pool.emplace_back(work);
    for (auto &t : pool) t.join();
    std::ofstream(a[2], std::ios::binary).write(reinterpret_cast<const char *>(image.data()), std::streamsize(image.size() * 4));
    std::printf("%d triangles, %zu nodes\n", count, nodes.size());
}
