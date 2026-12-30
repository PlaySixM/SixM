#pragma once
// SixM Arcade: AI players (docs/developers/ARENA.md, "AI players"). They live in the server and take part in an arena as
// a person does: a session ("ai:17"), a place, health, weapons, a car. A resource gives the orders (msix.arena.ai_do),
// server/arena_ai_body.hpp carries them out, server/arena.hpp judges them like everybody else. Pure: time, chance and the
// others' places are handed in, shots are handed out (tests/arena_ai_tests.cpp).
#include "server/arena.hpp"
#include "server/arena_ai_body.hpp"
#include "shared/weapon_state.hpp"
#include <map>
#include <random>
#include <string>

namespace sixm::arena::ai {

/// The numbers an AI player has where a person has their session and player number: far over any the server gives out
/// (it counts up from 1), and still a positive number for whoever reads them signed.
inline constexpr std::uint64_t firstId = 1ull << 62;
inline constexpr bool isId(std::uint64_t session) { return session >= firstId; }
inline constexpr std::string_view suffix = " (AI)";
inline constexpr std::size_t nameBytes = 24;  ///< without the suffix

/// Ordinary clothed people of the game, as everybody's creator has them, with one of their own outfits.
struct Look { std::string_view model, key, outfit; };
inline constexpr std::array<Look, 16> looks{{
    {"a_m_y_aa_streetwear_casual_mixed_mid_00", "2D0764B63AE0CB7E", "F55B4ADD"},
    {"a_f_y_aa_streetwear_casual_mixed_mid_00", "DA38B803052ADE88", "A39A4319"},
    {"a_m_y_aa_basketball_casual_mixed_mid_00", "B46A7A512AEC747B", "92C36A70"},
    {"a_f_y_aa_genpop_casual_mixed_mid_00", "9A3A5AAAEE35D3E4", "B4041C0B"},
    {"a_m_y_aa_genpopcuban_casual_mixed_mid_00", "F8BC61E07CA8A431", "F1444778"},
    {"a_f_y_aa_skatewear_casual_mixed_mid_00", "0FFFDD3E009C810B", "4825929C"},
    {"a_m_y_aa_hipsterarty_casual_mixed_mid_00", "68C7E4E2F56CE1FC", "3947255E"},
    {"a_f_y_aa_hiphop_casual_mixed_mid_00", "09BA59DF13C72376", "F3A77F84"},
    {"a_m_y_aa_skatewear_casual_mixed_mid_00", "F1B508C8730603AF", "745945F0"},
    {"a_f_y_aa_hipsterarty_casual_mixed_mid_00", "8C3E134C5C6799EE", "19EE47E6"},
    {"a_m_y_kl_genpop_casual_mixed_mid_00", "E4E40736E366D491", "1B406DD6"},
    {"a_f_y_aa_cyclist_sport_mixed_mid_00", "50A55E5898CE0814", "366E2234"},
    {"a_m_y_aa_hiphop_casual_mixed_mid_00", "2A183FEB65E84A8C", "41264D3B"},
    {"a_f_x_aa_daywear_casual_mixed_mid_00", "2BCA866CE8670F3E", "57287E4D"},
    {"a_m_x_aa_daywear_casual_mixed_mid_00", "1DAA0FB76A94FC2C", "239F95B2"},
    {"a_f_y_kl_genpop_casual_mixed_mid_00", "1004A37EAECC10A3", "AB4FA5C7"},
}};
inline int lookOf(std::string_view name) {
    std::uint32_t h = 2166136261u;
    for (const char c : name) h = (h ^ std::uint8_t(c)) * 16777619u;
    return int(h % looks.size());
}

/// How a weapon is used by somebody fair. Told by the game's own name of it; an unknown one is a handgun.
struct Arm {
    std::uint32_t weapon{};
    bool melee{};
    int everyMs{420}, burst{1}, restMs{};  ///< burst shots every everyMs, then a rest
    float reach{60};
};
inline Arm armOf(std::uint32_t weapon, std::string_view name) {
    const auto is = [&](std::string_view part) { return name.find(part) != name.npos; };
    if (is("melee") || is("knife") || is("bat")) return {weapon, true, 950, 1, 0, 2.1f};
    if (is("sniper")) return {weapon, false, 1700, 1, 0, 150};
    if (is("marksman")) return {weapon, false, 1000, 1, 0, 130};
    if (is("shotgun")) return {weapon, false, 1000, 1, 0, 28};
    if (is("smg")) return {weapon, false, 130, 6, 750, 55};
    if (is("rifle")) return {weapon, false, 150, 5, 750, 95};
    if (is("revolver") || is("fiftycal")) return {weapon, false, 700, 1, 0, 60};
    return {weapon};
}
/// The chance of one shot: aim 1 hits 60 of 100 at 20 m, 0 hits 10; nearer more, further less, never sure of it.
inline float hitChance(float aim, float metres) {
    const float at20 = .1f + .5f * std::clamp(aim, 0.f, 1.f);
    return std::min(.8f, metres > 20 ? at20 * 20 / metres : at20 * (1.35f - .35f * metres / 20));
}

struct Order {
    std::optional<V3> go;
    bool height{}, bold{}, hop{};
    float mps{5}, aim{.5f}, boost{};
    std::string face, shove, shoot, ram;
    std::optional<V3> facing;
    std::optional<wire::Key> key;
    std::int64_t shoveTill{};  ///< nobody in reach until then: forgotten
};

struct Member {
    std::uint64_t id{}, entity{};
    std::string session, name;
    int look{};
    std::uint32_t arena{};
    std::string instance;      ///< where it is shown; "": nowhere
    // its body
    Body body;
    std::int64_t sample{};
    std::uint32_t serial{};
    bool placed{}, inside{}, relocated{}, jumped{};
    Order order;
    std::uint32_t orderFor{};  ///< the place it was given at: an older one is no longer true
    // health in the server's points
    int health{}, armour{};
    // weapons
    std::vector<Arm> arms;
    std::int64_t sawAt{-1}, shootAt{}, aimedAt{-10000};
    std::string target;
    int burst{};
    std::uint8_t shots{};
    float aimHeading{}, aimPitch{}, aimM{};
    std::uint64_t aimEntity{};
    // car
    std::string vehicle;
    std::uint64_t car{};
    std::int64_t carAt{};      ///< its place was written down then
    V3 carWas{};               ///< and that was here
    V3 origin{}, speed{};      ///< in the world, as shown last: the body's, or its car's
    float heading{};
};

/// One hit that has been worked out; what it does is up to the arena's rules.
struct Shot { std::string by, whom; std::uint32_t weapon{}; bool melee{}; };
struct Fall { std::string who; float mps{}; };

class Crew {
  public:
    using Members = std::map<std::string, Member>;
    static constexpr std::int64_t everyMs = 45;  ///< moved at most this often: once a tick

    bool empty() const { return members_.empty(); }
    std::size_t size() const { return members_.size(); }
    const Members &all() const { return members_; }
    Member *find(const std::string &session) {
        const auto it = members_.find(session);
        return it == members_.end() ? nullptr : &it->second;
    }
    const Member *find(const std::string &session) const { return const_cast<Crew *>(this)->find(session); }
    const Member *byId(std::uint64_t id) const { return isId(id) ? find("ai:" + std::to_string(id - firstId)) : nullptr; }

    Member &add(std::uint32_t arena, const std::string &name, std::optional<int> look, std::uint64_t entity) {
        Member m;
        const auto n = ++last_;
        m.id = firstId + n, m.entity = entity, m.session = "ai:" + std::to_string(n), m.arena = arena;
        m.name = name.ends_with(suffix) ? name : name + std::string(suffix);
        m.look = look ? *look % int(looks.size()) : lookOf(name);
        return members_[m.session] = std::move(m);
    }
    void remove(const std::string &session) { members_.erase(session); }
    void forget(std::uint32_t arena) { grounds_.erase(arena); }

    void order(Member &m, Order o, std::uint32_t serial) {
        if (o.shoot != m.order.shoot || m.orderFor != serial) m.sawAt = -1;
        m.order = std::move(o), m.orderFor = serial;
    }

    /// What the arena sees of it, as of a person.
    std::optional<Seen> seen(const Member &m, const Frame &f) const {
        if (!m.placed) return std::nullopt;
        Seen s;
        s.entity = m.entity, s.sample = m.sample, s.car = m.body.car ? m.car : 0;
        s.at = f.toWorld(m.body.at);
        if (!s.car) s.at.z += bodyM;  // also while its car is still being made
        s.heading = wire::worldHeading(f, m.body.heading), s.velocity = wire::worldWay(f, m.body.way);
        return s;
    }

    /// All of one arena's, dt after the last time. Shots and hard landings are left for the caller.
    void step(Arena &a, std::int64_t now, float dt, std::vector<Shot> &shots, std::vector<Fall> &falls) {
        auto &ground = grounds_[a.id()];
        ground.look(a.stage(), now);
        const auto &f = a.setup().frame;
        rows_.clear();
        for (const auto &[who, p] : a.players()) {
            if (!p.playing()) continue;
            Row r{&who, &p, find(who), {}};
            if (r.ai) {
                arrive(*r.ai, p, a);
                r.at = {r.ai->body.at, r.ai->body.way, r.ai->body.heading, r.ai->body.car, true};
            } else if (p.seen) r.at = {a.feet(*p.seen), wire::stageWay(f, p.seen->velocity), wire::stageHeading(f, p.seen->heading), p.seen->car != 0, false};
            else continue;
            if (p.there || r.ai) rows_.push_back(r);
        }
        for (const auto &[who, p] : a.players())
            if (auto *m = p.playing() ? nullptr : find(who)) idle(*m, p, a, ground, now, dt);
        // Not always the same ones first when there is one search for all.
        const std::size_t n = rows_.size();
        for (std::size_t k = 0; k < n; ++k)
            if (auto &r = rows_[(k + turn_) % n]; r.ai) act(r, a, ground, now, dt, shots, falls);
        ++turn_;
    }
    void newStep() { mayRoute_ = 2; }

  private:
    struct Row { const std::string *who; const Player *p; Member *ai; Other at; };

    void arrive(Member &m, const Player &p, Arena &a) {
        if (m.placed && m.serial == p.serial) return;
        const bool first = !m.placed;
        m.placed = true, m.serial = p.serial, m.relocated = true;
        m.body.car = !m.vehicle.empty();
        put(m.body, p.spot.at, turned(p.spot.heading));
        m.sawAt = -1, m.target.clear(), m.aimEntity = 0;
        a.built(m.session, a.stage().build());
        (void)a.arrived(m.session, p.serial);
        if (first) ++m.sample;
    }
    /// Dead or watching: a body that falls and lies, or none at all.
    void idle(Member &m, const Player &p, Arena &a, const Ground &g, std::int64_t now, float dt) {
        arrive(m, p, a);
        a.built(m.session, a.stage().build());
        ++m.sample;
        m.target.clear(), m.aimEntity = 0;
        if (p.watching) return void(m.body.way = {});
        m.body.limpTill = now + 1000;
        if (m.body.car) drive(m.body, g, {}, {}, false, now, dt);
        else (void)walk(m.body, g, {}, {}, false, now, dt, nullptr);
        bottom(m, a);
    }
    static void bottom(Member &m, const Arena &a) {
        const float low = a.setup().killZ - 40;
        if (m.body.at.z < low) m.body.at.z = low, m.body.way = {};
    }
    const Row *row(const std::string &who) const {
        if (who.empty()) return nullptr;
        for (const auto &r : rows_)
            if (*r.who == who) return &r;
        return nullptr;
    }
    void act(Row &r, Arena &a, const Ground &g, std::int64_t now, float dt, std::vector<Shot> &shots, std::vector<Fall> &falls) {
        Member &m = *r.ai;
        const Player &p = *r.p;
        Body &b = m.body;
        ++m.sample;
        a.built(m.session, a.stage().build());
        if (m.orderFor != m.serial) m.order = {}, m.orderFor = m.serial;
        Order &o = m.order;
        const bool held = p.held(now), free = !held && !b.limp(now);
        if (!o.shove.empty() && !o.shoveTill) o.shoveTill = now + 1500;
        if (o.shoveTill && now > o.shoveTill) o.shove.clear();
        if (o.key && free) a.key(m.session, *o.key, now), o.key.reset();

        Wish w;
        w.go = o.go, w.height = o.height, w.mps = o.mps * p.pace, w.bold = o.bold, w.boost = o.boost;
        if (const auto *f = row(o.face)) w.face = headingOf(f->at.at - b.at);
        else if (o.facing) w.face = headingOf(*o.facing - b.at);
        if (const auto *t = row(o.shove); t && t != &r && !b.car) {
            const V3 d = t->at.at - b.at;
            if (flat(d) < shoveM * .8f && std::abs(d.z) < 1.5f) {
                w.face = headingOf(d);
                if (free && std::abs(turned(*w.face - b.heading)) < 25) {
                    a.shove(m.session, t->p->entity, wire::worldHeading(a.setup().frame, b.heading), now);
                    if (r.p->shovedAt == now) o.shove.clear();  // not yet: it has just shoved somebody
                }
            }
        }
        if (const auto *t = row(o.ram); t && t != &r) {
            const V3 d = t->at.at - b.at;
            if (b.car) w.go = t->at.at + t->at.way * std::min(.6f, flat(d) / 25), w.mps = std::max(w.mps, 16.f);
        }
        const V3 before = b.way;
        aim(m, r, a, g, w, free, now, shots);

        others_.clear();
        for (const auto &q : rows_)
            if (&q != &r && flat(q.at.at - b.at) < 9) others_.push_back(q.ai ? Other{q.ai->body.at, q.ai->body.way, q.ai->body.heading, q.ai->body.car, true} : q.at);
        if (b.car) drive(b, g, w, others_, held, now, dt);
        else {
            b.hop = b.hop || (free && std::exchange(o.hop, false));
            const auto jump = b.jumpedAt;
            if (walk(b, g, w, others_, held, now, dt, mayRoute_ > 0 ? &router_ : nullptr)) --mayRoute_;
            m.jumped = m.jumped || b.jumpedAt != jump;
        }
        if (b.landed > 9) falls.push_back({m.session, b.landed});
        if (const auto *t = row(o.ram); t && t != &r && b.car && flat(t->at.at - b.at) < 5.2f && flat(before) > 3) a.ran(m.session, t->p->entity, flat(before), now);
        bottom(m, a);
    }
    void aim(Member &m, const Row &r, const Arena &a, const Ground &g, Wish &w, bool free, std::int64_t now, std::vector<Shot> &shots) {
        const auto *t = m.arms.empty() || m.body.car ? nullptr : row(m.order.shoot);
        m.aimEntity = 0;
        if (!t || t == &r) return void(m.sawAt = -1);
        const Arm &arm = m.arms.front();
        const V3 d = t->at.at - m.body.at;
        const float n = flat(d);
        if (!g.sees(m.body.at, t->at.at) || n > arm.reach * 1.2f) return void(m.sawAt = -1);
        w.face = headingOf(d);
        if (!free) return;
        if (arm.melee) {
            if (n > arm.reach || now < m.shootAt || std::abs(d.z) > 1.5f || std::abs(turned(*w.face - m.body.heading)) > 40) return;
            m.shootAt = now + arm.everyMs, ++m.shots, m.aimedAt = now;
            if (chance() < .45f + .45f * m.order.aim && a.mayHurt(m.session, *t->who, now)) shots.push_back({m.session, *t->who, arm.weapon, true});
            return;
        }
        w.aims = true;
        m.aimEntity = t->p->entity, m.aimM = std::hypot(n, d.z);
        m.aimHeading = *w.face, m.aimPitch = std::atan2(d.z, std::max(.5f, n)) * float(180 / std::numbers::pi);
        if (m.sawAt < 0) m.sawAt = now, m.burst = arm.burst, m.shootAt = std::max(m.shootAt, now + 350 + std::int64_t(chance() * 250));
        if (now < m.shootAt || n > arm.reach || std::abs(turned(*w.face - m.body.heading)) > 12) return;
        // Not at somebody it cannot hurt: held, not there yet, one of its own.
        if (!a.mayHurt(m.session, *t->who, now)) return;
        const bool more = --m.burst > 0;
        m.shootAt = now + (more ? arm.everyMs : arm.burst > 1 ? arm.restMs : arm.everyMs) + std::int64_t(chance() * 80);
        if (!more) m.burst = arm.burst;
        ++m.shots, m.aimedAt = now;
        // Who runs across is harder to hit.
        const float side = n > 1 ? std::abs(t->at.way.x * d.y - t->at.way.y * d.x) / n : 0;
        if (chance() < hitChance(m.order.aim, m.aimM) * (1 - std::min(.35f, side * .05f))) shots.push_back({m.session, *t->who, arm.weapon, false});
    }
    float chance() { return std::uniform_real_distribution<float>(0, 1)(rng_); }

    Members members_;
    std::map<std::uint32_t, Ground> grounds_;
    Router router_;
    std::vector<Row> rows_;
    std::vector<Other> others_;
    std::mt19937 rng_{std::random_device{}()};
    std::uint64_t last_{};
    std::size_t turn_{};
    int mayRoute_{};
};

}  // namespace sixm::arena::ai
