#pragma once
// SixM Arcade: one arena as the server runs it (docs/developers/ARENA.md): its stage, who is in it, and what happens to
// them, worked out from the places their games report. Pure: the time and the places are handed in, what is to be said and
// what happened is handed out (tests/arena_server_tests.cpp). server/arena_service.hpp ties it to the server.
//
// Nothing here punishes a player whose connection is slow: without a new place nothing is judged, a place on its way to a
// game suspends every check, and a report that does not fit is left out.
#include "shared/arena_stage.hpp"
#include <deque>
#include <functional>
#include <set>
#include <utility>

namespace sixm::arena {

inline constexpr float bodyM = 1.03f;                 ///< a body's origin over its feet
inline constexpr std::int64_t slowMs = 15000;         ///< a game that has not built or arrived by then: the match goes on
inline constexpr std::int64_t viewMs = 200;           ///< a place is judged against the stage now and this long ago
inline constexpr std::int64_t shoveEveryMs = 800, carHitEveryMs = 800, cutEveryMs = 1500, keyEveryMs = 60;
inline constexpr float shoveM = 2.4f, shoveSlackM = 1.5f, shoveMps = 7.5f, shoveUpMps = 2.6f;
inline constexpr std::int64_t hoverMs = 5000;         ///< standing where nothing has been for this long, with places coming in, is a fall
inline constexpr std::int64_t steadyMs = 500;         ///< places further apart than this are a stall: that count starts again
inline constexpr float carHitMps = 3.f;               ///< slower touches are no hit
inline constexpr float trailStepM = 1.5f, trailOwnM = 12.f, jumpM = 25.f;

/// What the server knows of a player at a tick.
struct Seen {
    std::uint64_t entity{};
    V3 at{};               ///< world: the body's origin, or their car's
    float heading{};       ///< clockwise from north
    V3 velocity{};         ///< world, m/s
    std::int64_t sample{}; ///< another number with every place their game reported
    std::uint64_t car{};   ///< the car entity they drive, 0 on foot
};

struct Happened {
    enum class What : std::uint8_t { ready, step, fell, died, hit, shoved, cut, carHit, carLost, key, left, count } what{};
    std::string session, by{};
    int piece{-1}, was{-1};
    bool slow{};
    float amount{};        ///< hit: damage, carHit: m/s
    std::string text{};    ///< died: cause, key: which, left: why
    std::uint32_t weapon{};
};
inline constexpr std::array<std::string_view, std::size_t(Happened::What::count)> happenedNames{"arena.ready", "arena.step", "arena.fell", "arena.died",
                                                                                              "arena.hit", "arena.shoved", "arena.cut", "arena.car_hit",
                                                                                              "arena.car_lost", "arena.key", "arena.left"};

struct Setup {
    Frame frame{};
    float killZ{-maxReach};
    std::int16_t minute{-1};
    std::string weather{};
    wire::Rules rules{};
};
struct Spot {
    V3 at{};               ///< stage, the feet
    float heading{};       ///< clockwise, 0 along the stage's y
};

struct Player {
    std::uint64_t entity{};
    std::uint8_t team{};
    Colour colour{};
    bool watching{}, dead{};
    float pace{1};
    // where the server put them last
    std::uint32_t serial{};
    Spot spot{};
    std::int64_t placedAt{};
    bool there{};
    std::int64_t frozen{};     ///< 0, wire::untilTold, or until this time
    // what their game has built
    std::uint32_t built{}, owed{};  ///< owed: arena.ready goes out when this build stands (0: already did)
    bool owes{};
    std::int64_t owedAt{};
    // judged from their places
    std::optional<Seen> seen{};
    std::int64_t seenAt{};
    int below{}, piece{-1};
    bool fell{};
    std::int64_t hover{}, hoverAt{};  ///< ms with nothing under them (below 0: thrown, not counted yet), and when that was last looked at
    float hoverZ{};
    int over{-1};              ///< the last piece that was under them, however far
    struct Was { std::int64_t ms{}; V3 way{}; };
    std::deque<Was> ways{};    ///< the speeds of the last half second (stage frame)
    std::int64_t shovedAt{-shoveEveryMs}, keyAt{-keyEveryMs}, cutAt{-cutEveryMs};
    // car and its wall of light
    std::uint64_t car{};
    std::int64_t carSince{}, outSince{-1};
    bool drove{};
    bool trail{};
    Colour trailColour{};
    float trailLength{}, trailHeight{};
    struct Post { V3 at{}; std::int64_t ms{}; };
    std::deque<Post> posts{};
    std::optional<V3> nose{};

    bool playing() const { return !watching && !dead; }
    bool held(std::int64_t now) const { return frozen == wire::untilTold || frozen > now; }
    std::uint8_t flags() const { return std::uint8_t((watching ? wire::Member::watching : 0) | (dead ? wire::Member::dead : 0)); }
};

/// Do two upright boxes (half width, half length, clockwise heading) touch, seen from above?
struct Box { V3 at{}; float heading{}, w{}, l{}; };
inline bool touch(const Box &a, const Box &b) {
    const auto axes = [](const Box &x) {
        const double r = double(x.heading) * std::numbers::pi / 180.0;
        const float s = float(std::sin(r)), c = float(std::cos(r));
        return std::array<V3, 2>{V3{c, -s, 0}, V3{s, c, 0}};  // to its right, ahead
    };
    const auto A = axes(a), B = axes(b);
    const V3 d = b.at - a.at;
    const auto dot = [](V3 p, V3 q) { return p.x * q.x + p.y * q.y; };
    for (const auto &axis : {A[0], A[1], B[0], B[1]}) {
        const float ra = a.w * std::abs(dot(A[0], axis)) + a.l * std::abs(dot(A[1], axis));
        const float rb = b.w * std::abs(dot(B[0], axis)) + b.l * std::abs(dot(B[1], axis));
        if (std::abs(dot(d, axis)) > ra + rb) return false;
    }
    return std::abs(d.z) < 2.5f;
}
/// Do two lines cross, seen from above? Then how far along the first (0-1).
inline std::optional<float> crosses(V3 a, V3 b, V3 c, V3 d) {
    const V3 r = b - a, s = d - c, q = c - a;
    const float k = r.x * s.y - r.y * s.x;
    if (std::abs(k) < 1e-6f) return std::nullopt;
    const float t = (q.x * s.y - q.y * s.x) / k, u = (q.x * r.y - q.y * r.x) / k;
    return t >= 0 && t <= 1 && u >= 0 && u <= 1 ? std::optional(t) : std::nullopt;
}

class Arena {
  public:
    struct Out {
        std::string to;  ///< a session, "" everybody inside
        wire::Message message;
    };
    using Players = std::map<std::string, Player>;

    Arena(std::uint32_t id, Setup setup) : id_(id), setup_(std::move(setup)) {}

    std::uint32_t id() const { return id_; }
    const Setup &setup() const { return setup_; }
    const StageModel &stage() const { return stage_; }
    const Players &players() const { return players_; }
    const Player *find(const std::string &session) const {
        const auto it = players_.find(session);
        return it == players_.end() ? nullptr : &it->second;
    }
    std::vector<Out> takeOut() { return std::exchange(out_, {}); }
    std::vector<Happened> takeHappened() { return std::exchange(happened_, {}); }

    // ---- the stage ----

    void rules(const wire::Rules &r, std::optional<float> killZ = std::nullopt) {
        setup_.rules = r;
        if (killZ) setup_.killZ = *killZ;
        say(wire::RulesNow{id_, setup_.rules, setup_.killZ});
    }
    /// "" or why not. With `replace` the pieces standing now go; whoever is inside is held until the resource says otherwise.
    std::string build(const std::vector<Piece> &pieces, bool replace, std::int64_t now) {
        std::set<std::uint16_t> ids;
        for (const auto &p : pieces) {
            if (!ids.insert(p.id).second) return "piece " + std::to_string(p.id) + " is in the list twice";
            if (!near(p.at, maxReach)) return "piece " + std::to_string(p.id) + " is further than " + std::to_string(int(maxReach)) + " m from the origin";
        }
        std::size_t total = pieces.size();
        if (!replace)
            for (const auto &[id, e] : stage_.pieces()) total += !ids.contains(id);
        if (total > maxPieces) return "more than " + std::to_string(maxPieces) + " pieces";
        stage_.advance(now);
        const auto build = ++builds_;
        if (replace)
            for (auto &[session, p] : players_)
                if (!p.watching) p.frozen = wire::untilTold, p.below = 0, p.piece = -1, p.hover = 0, p.over = -1, say(session, wire::Freeze{id_, true});
        for (auto &m : wire::pieceMessages(id_, build, pieces, total, replace)) {
            if (const auto *some = std::get_if<wire::Pieces>(&m)) stage_.add(*some);
            if (const auto *all = std::get_if<wire::Built>(&m)) stage_.built(*all);
            say(std::move(m));
        }
        for (auto &[session, p] : players_)
            if (replace || p.owes) owe(p, now);
        return {};
    }
    std::string set(const wire::Which &which, std::optional<State> state, std::optional<Colour> colour, std::int64_t from) {
        if (auto why = known(which); !why.empty()) return why;
        const wire::Change m{id_, which, state, colour, from};
        stage_.change(m);
        say(m);
        return {};
    }
    std::string move(const wire::Which &which, const Motion &motion) {
        if (auto why = known(which); !why.empty()) return why;
        for (const auto &[id, e] : stage_.pieces()) {
            if (!which.all && std::find(which.ids.begin(), which.ids.end(), id) == which.ids.end()) continue;
            auto then = e;
            StageModel::due(then, motion.from);
            const V3 at = poseAt(then.piece, motion.from).at;
            const bool goes = motion.type == Motion::Type::move || motion.type == Motion::Type::slide;
            if (!near(goes ? at + motion.by : at, 2 * maxReach)) return "piece " + std::to_string(id) + " would leave the arena";
        }
        const wire::Move m{id_, which, motion};
        stage_.move(m);
        say(m);
        return {};
    }
    /// `with`: marks that go with a player, by their id.
    std::string marks(const std::vector<Mark> &list, const std::string &to, const std::map<std::uint16_t, std::string> &with = {}) {
        for (const auto &[id, who] : with)
            if (!find(who)) return "mark " + std::to_string(id) + ": its player is not in this arena";
        auto next = to.empty() ? marks_ : own_[to];
        for (const auto &m : list) {
            const auto it = with.find(m.id);
            next[m.id] = {m, it == with.end() ? std::string{} : it->second};
        }
        const std::size_t others = to.empty() ? mostOwn() : marks_.size();
        if (next.size() + others > maxMarks) return "more than " + std::to_string(maxMarks) + " marks";
        (to.empty() ? marks_ : own_[to]) = std::move(next);
        for (auto &m : wire::markMessages(id_, list)) say(to, std::move(m));
        wire::Follow follow{id_, {}};
        for (const auto &[id, who] : with) follow.marks.push_back({id, find(who)->entity});
        if (!follow.marks.empty()) say(to, std::move(follow));
        return {};
    }
    void unmark(const wire::Which &which, const std::string &to) {
        const auto take = [&](Drawn &m) {
            if (which.all) m.clear();
            for (const auto id : which.ids) m.erase(id);
        };
        if (to.empty()) {
            take(marks_);
            for (auto &[session, m] : own_) take(m);
        } else take(own_[to]);
        say(to, wire::Unmark{id_, which});
    }

    // ---- players ----

    bool full() const { return players_.size() >= maxPlayers; }
    /// A new player: their game gets the whole arena and then its place.
    void enter(const std::string &session, std::uint64_t entity, Spot at, std::uint8_t team, Colour colour, bool frozen, std::int64_t now) {
        Player p;
        p.entity = entity, p.team = team, p.colour = colour, p.frozen = frozen ? wire::untilTold : 0;
        auto &mine = players_[session] = std::move(p);
        whole(session, now);
        for (const auto &[other, q] : players_)
            if (other != session) say(other, wire::Members{id_, {member(mine)}});
        owe(mine, now);
        put(session, mine, at, true, now);
    }
    /// Team and colour of somebody inside.
    void dress(const std::string &session, std::optional<std::uint8_t> team, std::optional<Colour> colour) {
        auto *p = player(session);
        if (!p) return;
        if (team) p->team = *team;
        if (colour) p->colour = *colour;
        say(wire::Members{id_, {member(*p)}});
    }
    /// `frozenMs`: nullopt leaves a hold as it is, 0 ends it. A dead or watching player is back in the game.
    void place(const std::string &session, Spot at, std::optional<std::int64_t> frozenMs, std::int64_t now) {
        auto *p = player(session);
        if (!p) return;
        if (frozenMs) p->frozen = *frozenMs > 0 ? now + *frozenMs : 0;
        else if (p->frozen != wire::untilTold && p->frozen <= now) p->frozen = 0;
        const bool back = !p->playing();
        if (p->watching) say(session, wire::Spectate{id_, false});
        p->watching = p->dead = false;
        if (back) say(wire::Members{id_, {member(*p)}});
        put(session, *p, at, false, now);
    }
    void freeze(const std::string &session, bool on) {
        for (auto &[who, p] : players_)
            if (session.empty() || who == session) p.frozen = on ? wire::untilTold : 0;
        say(session, wire::Freeze{id_, on});
    }
    void spectate(const std::string &session, bool on, std::int64_t now) {
        auto *p = player(session);
        if (!p || p->watching == on) return;
        if (!on) return place(session, p->spot, std::nullopt, now);
        p->watching = true, p->dead = false;
        stopTrail(session, *p);
        forgetPlace(*p);
        say(session, wire::Spectate{id_, true});
        say(wire::Members{id_, {member(*p)}});
    }
    void push(const std::string &session, V3 speed, std::uint16_t ragdollMs, std::uint64_t by = 0) {
        auto *p = player(session);
        if (!p) return;
        if (!p->hover) p->hover = -3000;  // in the air they are not thrown anew: two could hold each other up
        say(wire::Push{id_, ++pushes_, p->entity, by, speed, ragdollMs});
    }
    /// How fast they walk and run; 1 as always.
    void pace(const std::string &session, float factor) {
        auto *p = player(session);
        if (!p || p->pace == factor) return;
        p->pace = factor;
        say(session, wire::Pace{id_, factor});
    }
    /// The car they drive in the arena, 0: none any more.
    void car(const std::string &session, std::uint64_t entity, std::int64_t now) {
        auto *p = player(session);
        if (!p) return;
        p->car = entity, p->carSince = now, p->drove = false, p->outSince = -1;
        if (!entity) stopTrail(session, *p);
    }
    void trail(const std::string &session, bool on, Colour colour, float length, float height) {
        auto *p = player(session);
        if (!p) return;
        if (!on) return stopTrail(session, *p);
        p->trail = true, p->trailColour = colour, p->trailLength = length, p->trailHeight = height;
        p->posts.clear(), p->nose.reset();
        say(trailMessage(*p));
    }
    void hud(const std::string &session, wire::Hud h) {
        h.arena = id_;
        if (session.empty()) keep(h);
        say(session, std::move(h));
    }
    /// Somebody died: by a shot, or their game says so. False: they were not in the game any more.
    bool died(const std::string &session, const std::string &by, const std::string &cause, std::uint32_t weapon) {
        auto *p = player(session);
        if (!p || !p->playing()) return false;
        p->dead = true;
        stopTrail(session, *p);
        forgetPlace(*p);
        say(wire::Members{id_, {member(*p)}});
        Happened h{Happened::What::died, session, by};
        h.text = cause, h.weapon = weapon;
        happened_.push_back(std::move(h));
        return true;
    }
    bool mayHurt(const std::string &by, const std::string &whom, std::int64_t now) const {
        const auto *a = find(by), *v = find(whom);
        if (!a || !v || a == v || !a->playing() || !v->playing() || a->held(now) || v->held(now) || !v->there) return false;
        return setup_.rules.damage == wire::Damage::all || (setup_.rules.damage == wire::Damage::teams && (!a->team || a->team != v->team));
    }
    void hurt(const std::string &by, const std::string &whom, int damage) {
        Happened h{Happened::What::hit, whom, by};
        h.amount = float(damage);
        happened_.push_back(std::move(h));
    }
    /// Out of the arena. The caller takes them back to the world, or (quietly) into another arena.
    bool leave(const std::string &session, wire::Why why, bool quietly = false) {
        const auto it = players_.find(session);
        if (it == players_.end()) return false;
        auto last = member(it->second);
        last.flags |= wire::Member::gone;
        players_.erase(it);
        own_.erase(session);
        std::erase_if(out_, [&](const Out &o) { return o.to == session; });
        dropMarksOf(session, {}, marks_);
        for (auto &[who, mine] : own_) dropMarksOf(session, who, mine);
        say(wire::Members{id_, {last}});
        if (quietly) return true;
        Happened h{Happened::What::left, session};
        h.text = std::string(wire::whyNames[std::size_t(why)]);
        happened_.push_back(std::move(h));
        return true;
    }

    // ---- what a game says ----

    /// `standing` is where the server should have the player now (stage): their game just put them there.
    std::optional<Spot> arrived(const std::string &session, std::uint32_t serial) {
        auto *p = player(session);
        if (!p || p->there || serial != p->serial) return std::nullopt;
        p->there = true;
        return p->spot;
    }
    void built(const std::string &session, std::uint32_t build) {
        if (auto *p = player(session); p && build <= stage_.build()) p->built = std::max(p->built, build);
    }
    void key(const std::string &session, wire::Key k, std::int64_t now) {
        auto *p = player(session);
        if (!p || !p->playing() || now - p->keyAt < keyEveryMs) return;
        p->keyAt = now;
        Happened h{Happened::What::key, session};
        h.text = std::string(wire::keyNames[std::size_t(k)]);
        happened_.push_back(std::move(h));
    }
    /// `entity`: who their game saw in front of them; the server looks for itself when it saw nobody. `heading`: world.
    void shove(const std::string &session, std::uint64_t entity, float heading, std::int64_t now) {
        auto *p = player(session);
        if (!p || !setup_.rules.shove || !p->playing() || !p->there || p->held(now) || !p->seen || p->seen->car || now - p->shovedAt < shoveEveryMs) return;
        p->shovedAt = now;
        // A game may know of a turn a little earlier, not that they look elsewhere altogether.
        const double r = double(std::abs(turned(heading - p->seen->heading)) > 60.f ? p->seen->heading : heading) * std::numbers::pi / 180.0;
        const V3 ahead{float(std::sin(r)), float(std::cos(r)), 0};
        const std::string *whom{};
        float best = 1e9f;
        for (const auto &[other, q] : players_) {
            if (&q == p || !q.playing() || !q.there || q.held(now) || !q.seen || q.seen->car) continue;
            const V3 d = q.seen->at - p->seen->at;
            const float flat = std::hypot(d.x, d.y), front = d.x * ahead.x + d.y * ahead.y;
            const bool named = entity && q.entity == entity;
            // Who the game names was there a moment ago: some way for the time both need. Others only when clearly in reach.
            if (std::abs(d.z) > 1.8f || flat > shoveM + (named ? shoveSlackM : 0.f)) continue;
            if (flat > .7f && front < flat * (named ? .2f : .6f)) continue;
            const float rank = named ? -1.f : flat;
            if (rank < best) best = rank, whom = &other;
        }
        if (!whom) return;
        const auto speed = wire::stageWay(setup_.frame, ahead * shoveMps + V3{0, 0, shoveUpMps});
        const std::string victim = *whom;
        push(victim, speed, 900, p->entity);
        happened_.push_back({Happened::What::shoved, victim, session});
    }
    /// Their game says their car (or body) ran into somebody: taken when the server's own picture is close to it.
    void ran(const std::string &session, std::uint64_t entity, float mps, std::int64_t now) {
        for (const auto &[other, q] : players_)
            if (other != session && (q.entity == entity || (q.car && q.car == entity))) return collide(session, other, now, 1.5f, mps);
    }

    // ---- the tick ----

    void step(std::int64_t now, const std::function<std::optional<Seen>(const std::string &)> &look) {
        stage_.advance(now);
        for (auto &[session, p] : players_) judge(session, p, look(session), now);
        if (players_.size() > 1)
            for (auto a = players_.begin(); a != players_.end(); ++a)
                for (auto b = std::next(a); b != players_.end(); ++b)
                    if (a->second.seen && b->second.seen && (a->second.seen->car || b->second.seen->car)) collide(a->first, b->first, now, .25f, 0);
        for (auto it = touched_.begin(); it != touched_.end();) it = now - it->second > carHitEveryMs ? touched_.erase(it) : std::next(it);
    }

    /// The place of the feet in the stage's frame.
    V3 feet(const Seen &s) const {
        V3 v = s.at;
        if (!s.car) v.z -= bodyM;
        return setup_.frame.toStage(v);
    }

  private:
    static bool near(V3 v, float most) { return std::isfinite(v.x + v.y + v.z) && std::abs(v.x) <= most && std::abs(v.y) <= most && std::abs(v.z) <= most; }
    Player *player(const std::string &session) {
        const auto it = players_.find(session);
        return it == players_.end() ? nullptr : &it->second;
    }
    void say(wire::Message m) { say({}, std::move(m)); }
    void say(const std::string &to, wire::Message m) {
        if (to.empty() && players_.empty()) return;
        out_.push_back({to, std::move(m)});
    }
    wire::Member member(const Player &p) const { return {p.entity, p.team, p.colour, p.flags()}; }
    wire::Trail trailMessage(const Player &p) const { return {id_, p.entity, p.trail, p.trailColour, p.trailLength, p.trailHeight}; }
    std::string known(const wire::Which &which) const {
        for (const auto id : which.ids)
            if (!stage_.find(id)) return "there is no piece " + std::to_string(id);
        return {};
    }
    std::size_t mostOwn() const {
        std::size_t n = 0;
        for (const auto &[session, m] : own_) n = std::max(n, m.size());
        return n;
    }
    void owe(Player &p, std::int64_t now) {
        if (!p.owes) p.owedAt = now;
        p.owes = true, p.owed = stage_.build();
    }
    void forgetPlace(Player &p) {
        p.below = 0, p.fell = false, p.piece = -1;
        p.hover = 0, p.over = -1;
        p.nose.reset(), p.posts.clear(), p.ways.clear();
    }
    void put(const std::string &session, Player &p, Spot at, bool enter, std::int64_t now) {
        p.spot = at, p.placedAt = now, p.there = false, ++p.serial;
        forgetPlace(p);
        say(session, wire::Place{id_, p.serial, enter, at.at, turned(at.heading), p.frozen, p.team, p.colour});
    }
    struct Stood { Mark mark; std::string with; };  ///< with: the player it goes with
    using Drawn = std::map<std::uint16_t, Stood>;
    void dropMarksOf(const std::string &session, const std::string &to, Drawn &all) {
        wire::Which gone;
        for (const auto &[id, m] : all)
            if (m.with == session) gone.ids.push_back(id);
        if (gone.ids.empty()) return;
        for (const auto id : gone.ids) all.erase(id);
        say(to, wire::Unmark{id_, std::move(gone)});
    }
    void stopTrail(const std::string &, Player &p) {
        if (!p.trail) return;
        p.trail = false, p.posts.clear();
        say(trailMessage(p));
    }
    /// Everything there is, to one game that has nothing.
    void whole(const std::string &session, std::int64_t now) {
        stage_.advance(now);
        say(session, wire::Stage{id_, setup_.frame, setup_.killZ, setup_.minute, setup_.weather, setup_.rules});
        if (stage_.build()) {
            std::vector<Piece> pieces;
            for (const auto &[id, e] : stage_.pieces()) pieces.push_back(e.piece);
            for (auto &m : wire::pieceMessages(id_, stage_.build(), pieces, pieces.size(), true)) say(session, std::move(m));
            for (const auto &[id, e] : stage_.pieces())
                for (const auto &l : e.later) {
                    if (l.state || l.colour) say(session, wire::Change{id_, {false, {id}}, l.state, l.colour, l.from});
                    if (l.motion) say(session, wire::Move{id_, {false, {id}}, *l.motion});
                }
        }
        std::vector<Mark> marks;
        wire::Follow follow{id_, {}};
        for (const auto &[id, m] : marks_) {
            marks.push_back(m.mark);
            if (const auto *p = m.with.empty() ? nullptr : find(m.with)) follow.marks.push_back({id, p->entity});
        }
        for (auto &m : wire::markMessages(id_, marks)) say(session, std::move(m));
        if (!follow.marks.empty()) say(session, std::move(follow));
        wire::Members all{id_, {}};
        for (const auto &[who, p] : players_) all.members.push_back(member(p));
        say(session, std::move(all));
        for (const auto &[who, p] : players_)
            if (p.trail) say(session, trailMessage(p));
        if (hud_ != wire::Hud{}) say(session, hud_);
    }
    /// What everybody's HUD shows and lasts, for whoever comes later. Banners, toasts and counts are of their moment.
    void keep(const wire::Hud &h) {
        hud_.arena = id_;
        const auto take = [](auto &mine, const auto &theirs) {
            using Is = std::remove_cvref_t<decltype(mine.is)>;
            if (theirs.is == Is::set) mine = theirs;
            if (theirs.is == Is::off) mine = {};
        };
        take(hud_.top, h.top), take(hud_.clock, h.clock), take(hud_.board, h.board), take(hud_.goal, h.goal), take(hud_.keys, h.keys);
    }

    void judge(const std::string &session, Player &p, std::optional<Seen> seen, std::int64_t now) {
        if (seen) p.entity = seen->entity;
        const bool fresh = seen && (!p.seen || seen->sample != p.seen->sample);
        const auto before = p.seen;
        if (seen) p.seen = seen;
        if (fresh) p.seenAt = now;
        // Their game's answer is what counts; standing where they were put says the same.
        if (!p.there && fresh && now - p.placedAt >= 300) {
            const V3 d = feet(*seen) - p.spot.at;
            if (std::hypot(d.x, d.y) < 3.f && std::abs(d.z) < 3.f) p.there = true;
        }
        if (p.owes) {
            const bool stands = p.built >= p.owed && p.there;
            if (stands || now - p.owedAt >= slowMs) {
                p.owes = false;
                Happened h{Happened::What::ready, session};
                h.slow = !stands;
                happened_.push_back(std::move(h));
            }
        }
        lostCar(session, p, seen, now);
        if (!fresh || !p.playing() || (!p.there && now - p.placedAt < slowMs)) return;
        const V3 way = wire::stageWay(setup_.frame, seen->velocity), at = feet(*seen);
        p.ways.push_back({now, way});
        while (!p.ways.empty() && now - p.ways.front().ms > 500) p.ways.pop_front();
        // Two samples in a row under the line: one alone may be a jump on the wire.
        if (at.z < setup_.killZ) {
            p.nose.reset();
            if (++p.below >= 2 && !p.fell) p.fell = true, happened_.push_back({Happened::What::fell, session});
            return;
        }
        p.below = 0;
        if (!p.fell && hovers(p, at, now)) p.fell = true, happened_.push_back({Happened::What::fell, session});
        stepped(session, p, at, bool(seen->car), now);
        if (seen->car) drove(session, p, *seen, before, now);
        else p.nose.reset();
    }
    /// Is the piece, or was it for a slow game, somewhere under these feet? With room at its edges for a place that is late.
    static bool under(const Piece &q, V3 at, std::int64_t now) {
        for (const auto ms : {now, now - viewMs}) {
            if (!solid(stateAt(q, ms))) continue;
            const Pose s = poseAt(q, ms);
            const V3 size = shapes[std::size_t(q.kind)].size, d = at - s.at;
            const double y = double(s.yaw) * std::numbers::pi / 180.0, c = std::cos(y), n = std::sin(y);
            const float lx = float(d.x * c + d.y * n), ly = float(-d.x * n + d.y * c), w = size.x * .5f, l = size.y * .5f;
            if (std::abs(lx) > w + 3.f || std::abs(ly) > l + 3.f) continue;
            const float k = float(std::numbers::pi / 180.0);
            if (d.z + 1.5f >= std::clamp(ly, -l, l) * std::tan(s.pitch * k) - std::clamp(lx, -w, w) * std::tan(s.roll * k)) return true;
        }
        return false;
    }
    /// A game that never says its player falls. Whoever does fall is left to the line; and as long as the piece they were
    /// over last still stands they are beside it, where there may be real ground.
    bool hovers(Player &p, V3 at, std::int64_t now) {
        const auto gone = now - std::exchange(p.hoverAt, now);
        const auto rest = [&] { return p.hover = std::min<std::int64_t>(0, p.hover), false; };
        const auto *last = p.over >= 0 ? stage_.find(std::uint16_t(p.over)) : nullptr;
        bool held = last && under(*last, at, now);
        if (!held)
            for (const auto &[id, e] : stage_.pieces())
                if (under(e.piece, at, now)) {
                    held = true, p.over = id;
                    break;
                }
        if (gone > steadyMs) return rest();
        if (p.hover < 0) p.hover = std::min<std::int64_t>(0, p.hover + gone);
        if (held || p.over < 0 || setup_.killZ <= -maxReach || !p.there || p.owes || p.held(now)) return rest();
        if (last && solid(stateAt(*last, now))) return rest();
        if (p.hover < 0) return p.hoverZ = at.z, false;
        if (!p.hover || at.z < p.hoverZ - 3.f) p.hover = 0, p.hoverZ = at.z;
        return (p.hover += gone) >= hoverMs;
    }
    void lostCar(const std::string &session, Player &p, const std::optional<Seen> &seen, std::int64_t now) {
        if (!p.car || !seen) return;
        if (seen->car == p.car) return void((p.drove = true, p.outSince = -1));
        if (p.outSince < 0) p.outSince = now;
        if (now - p.outSince < (p.drove ? 1500 : slowMs)) return;
        p.car = 0;
        stopTrail(session, p);
        happened_.push_back({Happened::What::carLost, session});
    }
    void stepped(const std::string &session, Player &p, V3 at, bool car, std::int64_t now) {
        const float above = car ? 1.6f : .9f;
        const auto on = [&](std::uint16_t id) {
            const auto *q = stage_.find(id);
            return q && (standsOn(*q, at, now, .3f, above) || standsOn(*q, at, now - viewMs, .3f, above));
        };
        const auto inside = [&](std::uint16_t id) {
            const auto *q = stage_.find(id);
            return q && (standsOn(*q, at, now, 0.f, above) || standsOn(*q, at, now - viewMs, 0.f, above));
        };
        if (p.piece >= 0 && inside(std::uint16_t(p.piece))) return;  // most samples end here
        int found = -1;
        for (const auto &[id, e] : stage_.pieces()) {
            const auto &q = e.piece;
            if (q.motion.type == Motion::Type::none) {
                const float dx = at.x - q.at.x, dy = at.y - q.at.y;
                if (dx * dx + dy * dy > 150.f) continue;  // no kind reaches further than 11.7 m from its middle
            }
            if (inside(id)) {
                found = id;
                break;
            }
            if (found < 0 && on(id)) found = id;
        }
        if (found < 0 || found == p.piece) return;
        if (p.piece >= 0 && on(std::uint16_t(p.piece)) && !inside(std::uint16_t(found))) return;  // on the seam: still the old one
        Happened h{Happened::What::step, session};
        h.piece = found, h.was = p.piece;
        p.piece = found;
        happened_.push_back(std::move(h));
    }
    void drove(const std::string &session, Player &p, const Seen &s, const std::optional<Seen> &before, std::int64_t now) {
        const V3 at = feet(s);
        const double r = double(wire::stageHeading(setup_.frame, s.heading)) * std::numbers::pi / 180.0;
        const V3 nose = at + V3{float(std::sin(r)), float(std::cos(r)), 0} * 1.5f;
        const auto from = p.nose;
        p.nose = nose;
        if (p.trail) {
            if (!p.posts.empty() && far(p.posts.back().at, at) > jumpM) p.posts.clear();
            if (p.posts.empty() || far(p.posts.back().at, at) >= trailStepM) p.posts.push_back({at, now});
            float length = 0;
            for (std::size_t i = p.posts.size(); i-- > 1;)
                if ((length += far(p.posts[i].at, p.posts[i - 1].at)) > p.trailLength) {
                    p.posts.erase(p.posts.begin(), p.posts.begin() + std::ptrdiff_t(i - 1));
                    break;
                }
        }
        if (!from || !before || !before->car || far(*from, nose) > jumpM || p.held(now) || now - p.cutAt < cutEveryMs) return;
        for (const auto &[other, q] : players_) {
            if (!q.trail || q.posts.size() < 2) continue;
            const bool own = &q == &p;
            float behind = 0;
            for (std::size_t i = q.posts.size(); i-- > 1;) {
                const auto &a = q.posts[i], &b = q.posts[i - 1];
                behind += far(a.at, b.at);
                // Not the bit right behind one's own car, and nothing so new that this player's game cannot show it yet.
                if (own ? behind < trailOwnM : now - a.ms < viewMs + 100) continue;
                const auto t = crosses(*from, nose, a.at, b.at);
                if (!t || std::abs(from->z + (nose.z - from->z) * *t - a.at.z) > q.trailHeight + .8f) continue;
                p.cutAt = now;
                happened_.push_back({Happened::What::cut, session, other});
                return;
            }
        }
    }
    static float far(V3 a, V3 b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }
    /// The most anybody moved towards `to` in the last half second: at the moment of a crash both already stand still.
    float approach(const Player &p, V3 to) const {
        const float n = std::hypot(to.x, to.y);
        float best = 0;
        if (n > .01f)
            for (const auto &w : p.ways) best = std::max(best, (w.way.x * to.x + w.way.y * to.y) / n);
        return best;
    }
    void collide(const std::string &one, const std::string &two, std::int64_t now, float slack, float said) {
        auto *a = player(one), *b = player(two);
        if (!a || !b || !a->seen || !b->seen || !a->playing() || !b->playing() || !a->there || !b->there || (!a->seen->car && !b->seen->car)) return;
        const V3 pa = feet(*a->seen), pb = feet(*b->seen), d = pb - pa;
        if (std::hypot(d.x, d.y) > 14.f) return;
        const auto box = [&](const Player &p, V3 at) {
            const bool car = p.seen->car;
            return Box{at, wire::stageHeading(setup_.frame, p.seen->heading), (car ? 1.f : .35f) + slack, (car ? 2.35f : .35f) + slack};
        };
        // A named crash may lie a moment back for the server: some way for its speed, as far as the server saw it too.
        float fast = 0;
        for (const auto &w : a->ways) fast = std::max(fast, std::hypot(w.way.x, w.way.y));
        const float room = std::min({said, fast, 30.f}) * .15f;
        auto ba = box(*a, pa);
        ba.w += room, ba.l += room;
        if (!touch(ba, box(*b, pb))) return;
        const float va = approach(*a, d), vb = approach(*b, d * -1.f);
        if (va + vb < carHitMps) return;
        const auto pair = one < two ? std::pair(one, two) : std::pair(two, one);
        if (const auto it = touched_.find(pair); it != touched_.end() && now - it->second <= carHitEveryMs) return;
        touched_[pair] = now;
        const bool first = b->seen->car && (!a->seen->car || vb > va);  // who came with more speed did it; a body never does
        Happened h{Happened::What::carHit, first ? one : two, first ? two : one};
        h.amount = va + vb;
        happened_.push_back(std::move(h));
    }

    std::uint32_t id_{}, builds_{}, pushes_{};
    Setup setup_;
    StageModel stage_;
    Drawn marks_;
    std::map<std::string, Drawn> own_;
    wire::Hud hud_{};
    Players players_;
    std::map<std::pair<std::string, std::string>, std::int64_t> touched_;
    std::vector<Out> out_;
    std::vector<Happened> happened_;
};

}  // namespace sixm::arena
