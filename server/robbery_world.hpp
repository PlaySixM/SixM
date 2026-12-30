#pragma once
// 0.2.43 shared robbery world state, the server's book (shared/robbery_world.hpp has the vocabulary). Pure logic, no
// gameplay service: server/robbery_world_service.hpp feeds it reports, poses and the tick, and sends what it says.
//
// One state per place: a "site" is (instance, the game's robbery-site hash). The robber's game reports each fixture
// change; the book checks it and keeps it:
//   * only sessions that negotiated robberyWorldCapability report, at most `perSecond` reports a second (burst `burst`);
//   * the model must be in the catalogue with that kind (a model swapped in by the game, Entry::after, counts as its
//     original), the flags allowed for the kind;
//   * the fixture lies within the catalogue entry's reach (+ slack) of where the SERVER has the reporter (flat, and
//     within `verticalM` up or down): nobody breaks or takes what they are not standing at;
//   * a new site is anchored at its first fixture; later fixtures must lie within `siteRadiusM` of it; at most
//     `maxSites` sites and rworld::maxFixtures fixtures per site (the next report is refused, never an old one dropped);
//   * the same model within `sameM` of a known fixture is that fixture (an entity set: the same set anywhere in the site);
//   * flags only rise until the place resets: the first report that sets a flag wins (its reporter is the actor; a second
//     player at the same case at the same moment gets "already"); a door's ratio or an entity set's on/off (`value`) may
//     change either way, from anyone in range, when it moved by more than a little;
//   * a planted charge whose planter leaves, or that has not gone off after `chargeTimeoutMs`, is marked gone (every game
//     removes its copy, no explosion is shown); a charge reported exploded is exploded for everyone.
// Owner: the first reporter of a place keeps it (its game's door swing wins: another game's different ratio for a door the
// owner moved within `ownerHoldMs` is refused, so two games never fight over one door). When the owner leaves (disconnect,
// no position, out of range) the place goes to the nearest player with the capability within `interestM`, or to nobody
// until the next report. There is no other owner to hand over: every game runs its own clerk and sounds its own alarm from
// the server's robbery phase (robbery_host.inl), and a charge belongs to its planter (gone when the planter leaves).
// Interest (deliver): a session gets a site's whole state when it comes within `interestM` of the site's anchor in the
// same instance (late joiners included) and again after every change (one revision per change); beyond `leaveM` it is
// told the site is gone for it (its game undoes what it applied; it gets the state again when it comes back). Every
// fixture carries the actor's wire entity, its age and whether it is the viewer's own change.
// Reset: a resource resets a place (online.robberies when the place's cooldown ends: msix.robbery_world.reset) or the
// book does after `resetIdleMs` without a change. 0.2.43 final review: a resource that runs the place's cooldown holds it
// (msix.robbery_world.hold, online.robberies for the place's cooldown_s): no idle reset before the hold ends, so a bank
// robbed with a 40 min cooldown is not put back after 30 min idle; the idle default is 45 min for places nobody holds. A reset site keeps its anchor with no fixtures until it has been empty
// for `tombstoneMs`, so viewers in range get the empty state (their games put everything back).
#include "shared/robbery_world.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace sixm {

class RobberyWorldBook {
  public:
    using Ms = std::uint64_t;
    struct Settings {
        double interestM = 120, leaveM = 160, siteRadiusM = 60, verticalM = 4, reachSlackM = 1.5, sameM = 0.75;
        Ms resetIdleMs = 45ull * 60 * 1000, chargeTimeoutMs = 180000, tombstoneMs = 10ull * 60 * 1000, ownerHoldMs = 1500;
        std::size_t maxSites = 128;
        double perSecond = 8, burst = 16;
        std::size_t newSitesPerWindow = 3;   ///< places one session may open per `newSiteWindowMs` (a cheat cannot fill maxSites)
        Ms newSiteWindowMs = 10ull * 60 * 1000;  ///< the client sends at most 5 a second (robbery_world_channel.hpp): never refused
        std::vector<rworld::Entry> catalogue = rworld::defaultCatalogue();
    };
    /// Where the server has a player: its position (server frame), instance and wire entity.
    struct Where {
        double x{}, y{}, z{};
        std::string instance;
        std::uint64_t entity{};
    };
    enum class Verdict { accepted, unchanged, refused };
    struct Outcome {
        Verdict verdict{Verdict::refused};
        std::string reason;
        std::uint8_t added{};  ///< flags this report set first
        bool valueChanged{};
        std::string instance;
        std::uint32_t site{}, serial{};
        rworld::Fixture fixture{};
    };
    using SiteKey = std::pair<std::string, std::uint32_t>;
    struct Delivery {
        SiteKey site;
        std::uint64_t rev{};
        bool gone{};   ///< the site left the viewer's interest (or was erased): its game drops it
        bool owner{};  ///< the viewer keeps the place now
        std::uint32_t reset{};  ///< the site's reset count (a viewer's game puts back the place when it rises)
        std::vector<rworld::Fixture> fixtures;
    };
    struct Reset {
        SiteKey site;
        std::string reason;  ///< "resource", "idle"
    };
    struct Handover {
        SiteKey site;
        std::string from, to;  ///< "" nobody
        std::string reason;    ///< "first", "left", "away"
    };
    struct Expired {
        SiteKey site;
        rworld::Fixture fixture;
        std::string reason;  ///< "planter_left", "timeout"
    };

    RobberyWorldBook() = default;
    explicit RobberyWorldBook(Settings s) : s_(std::move(s)) {}
    const Settings &settings() const { return s_; }

    /// The session negotiated robberyWorldCapability (true), or its connection ended (false: everything about it goes,
    /// and charges it planted are gone for everyone).
    void setClient(const std::string &session, bool on, Ms now) {
        if (on) {
            clients_[session];
            return;
        }
        clients_.erase(session);
        for (auto &[key, site] : sites_) {
            if (site.owner == session) handover(key, site, "left");
            for (auto &f : site.fixtures)
                if (f.actorSession == session && f.kind == rworld::charge && (f.flags & rworld::planted) &&
                    !(f.flags & (rworld::exploded | rworld::gone))) {
                    f.flags |= rworld::gone;
                    f.serial = ++serial_;
                    f.changedAt = now;
                    site.rev = ++serial_;
                    expired_.push_back({key, view(f, now, {}), "planter_left"});
                }
        }
    }
    bool client(const std::string &session) const { return clients_.contains(session); }

    /// A report from `session`'s game; `at`: where the server has that player now (nullopt: nowhere).
    Outcome report(const std::string &session, const rworld::Report &r, const std::optional<Where> &at, Ms now) {
        Outcome o;
        auto c = clients_.find(session);
        if (c == clients_.end()) return refuse(o, "unsupported: this client did not negotiate robbery world state");
        if (!at) return refuse(o, "no_position: the server has no position for you");
        // Rate: a token bucket per session.
        auto &b = c->second;
        if (b.at) b.tokens = std::min(s_.burst, b.tokens + double(now - b.at) * s_.perSecond / 1000.0);
        else b.tokens = s_.burst;
        b.at = now;
        if (b.tokens < 1) return refuse(o, "too_fast: robbery reports are limited");
        b.tokens -= 1;
        const rworld::Entry *entry = nullptr;
        std::uint64_t model = r.model;
        for (const auto &e : s_.catalogue)
            if ((e.model == r.model || (e.after && e.after == r.model)) && e.kind == r.kind) {
                entry = &e;
                model = e.model;
                break;
            }
        if (!entry && r.kind == rworld::entitySet) {
            // Entity sets are not in the object catalogue: the robbery places' sets only, "used" and a 0/1 value.
            if (!rworld::robberyEntitySet(r.model)) return refuse(o, "not_fixture: not a robbery place's entity set");
            if (r.value != 0.f && r.value != 1.f) return refuse(o, "invalid: an entity set's value is 1 (active) or 0");
        } else if (!entry) {
            return refuse(o, "not_fixture: that model is not a robbery fixture of that kind");
        }
        if (r.flags & ~rworld::allowedFlags(r.kind)) return refuse(o, "invalid: flags not allowed for that kind");
        const double reach = (entry ? entry->reach : 4.0) + s_.reachSlackM;
        const double dx = r.x - at->x, dy = r.y - at->y, dz = r.z - at->z;
        if (std::hypot(dx, dy) > reach || std::abs(dz) > s_.verticalM)
            return refuse(o, "out_of_range: the fixture is not within your reach");
        // The site.
        const SiteKey key{at->instance, r.site};
        auto it = sites_.find(key);
        if (it == sites_.end()) {
            if (sites_.size() >= s_.maxSites) return refuse(o, "full: too many robbery sites");
            auto &opened = c->second.opened;
            while (!opened.empty() && now - opened.front() >= s_.newSiteWindowMs) opened.erase(opened.begin());
            if (opened.size() >= s_.newSitesPerWindow) return refuse(o, "too_many_places: you opened several robbery places just now");
            opened.push_back(now);
            Site s;
            s.ax = r.x, s.ay = r.y, s.az = r.z;
            it = sites_.emplace(key, std::move(s)).first;
        }
        Site &site = it->second;
        if (std::hypot(r.x - site.ax, r.y - site.ay) > s_.siteRadiusM || std::abs(r.z - site.az) > s_.siteRadiusM / 2)
            return refuse(o, "out_of_site: the fixture is too far from the place");
        State *f = nullptr;
        for (auto &x : site.fixtures) {
            if (x.model != model || x.kind != r.kind) continue;
            if (rworld::sitewide(r.kind) || (std::hypot(x.x - r.x, x.y - r.y) <= s_.sameM && std::abs(x.z - r.z) <= s_.sameM)) {
                f = &x;
                break;
            }
        }
        o.instance = key.first;
        o.site = key.second;
        if (!f) {
            if (site.fixtures.size() >= rworld::maxFixtures) return refuse(o, "full: too many fixtures at this place");
            State n;
            n.kind = r.kind;
            n.model = model;
            n.x = r.x, n.y = r.y, n.z = r.z;
            site.fixtures.push_back(n);
            f = &site.fixtures.back();
        }
        std::uint8_t incoming = r.flags;
        if (r.kind == rworld::charge && (incoming & rworld::exploded)) incoming |= rworld::planted;
        if (f->flags & rworld::gone) incoming &= std::uint8_t(~rworld::exploded);  // a removed charge stays removed
        const std::uint8_t added = std::uint8_t(incoming & ~f->flags);
        bool valueChanged = false;
        if (rworld::valued(r.kind) || (r.kind == rworld::charge && (added & rworld::planted))) {
            const float threshold = r.kind == rworld::entitySet ? 0.5f : r.kind == rworld::charge ? 0.f : 0.05f;
            if (std::abs(f->value - r.value) > threshold || (added && f->value != r.value)) valueChanged = true;
        }
        if (!added && valueChanged && f->actorSession != session && f->actorSession == site.owner && now - f->changedAt < s_.ownerHoldMs) {
            // Another game's different swing of a door the owner's game just moved: the owner's stands (every game,
            // this one included, is sent the owner's ratio).
            o.fixture = view(*f, now, session);
            return refuse(o, "owner_holds: the place's owner moved it just now");
        }
        if (!added && !valueChanged) {
            o.verdict = Verdict::unchanged;
            o.reason = "already";
            o.fixture = view(*f, now, session);
            return o;
        }
        if (site.owner.empty()) {
            site.owner = session;
            site.rev = ++serial_;
            handovers_.push_back({key, "", session, "first"});
        }
        f->flags |= added;
        if (valueChanged) f->value = r.value;
        f->actorSession = session;
        f->actorEntity = at->entity;
        f->anim = r.anim;
        f->changedAt = now;
        f->serial = ++serial_;
        site.rev = ++serial_;
        site.changedAt = now;
        site.emptySince = 0;
        o.verdict = Verdict::accepted;
        o.added = added;
        o.valueChanged = valueChanged;
        o.serial = f->serial;
        o.fixture = view(*f, now, session);
        return o;
    }

    /// Resets one site, every site of an instance (site 0), or every site ("" and 0 with all = true). Returns the sites reset.
    std::vector<SiteKey> reset(const std::string &instance, std::uint32_t site, Ms now, bool all = false) {
        std::vector<SiteKey> out;
        for (auto &[key, s] : sites_) {
            if (!all && (key.first != instance || (site && key.second != site))) continue;
            if (s.fixtures.empty()) continue;
            clear(s, now);
            out.push_back(key);
        }
        return out;
    }

    /// No idle reset of `site` (the game's site hash) until `until`: a resource keeps the place robbed for its own cooldown
    /// and puts it back itself. `instance` nullopt: every instance. A later hold replaces an earlier one; 0 lifts it.
    void hold(std::uint32_t site, const std::optional<std::string> &instance, Ms until) {
        if (!site) return;
        const SiteKey key{instance ? *instance : std::string(anyInstance), site};
        if (until) holds_[key] = until;
        else holds_.erase(key);
    }
    /// Until when an idle reset of the site waits (0: no hold).
    Ms heldUntil(const SiteKey &key) const {
        Ms until = 0;
        if (const auto it = holds_.find(key); it != holds_.end()) until = it->second;
        if (const auto it = holds_.find({std::string(anyInstance), key.second}); it != holds_.end()) until = std::max(until, it->second);
        return until;
    }
    std::size_t holds() const { return holds_.size(); }

    /// The tick: idle resets and charge timeouts; returns the sites reset by the book (for the log and resources).
    std::vector<Reset> tick(Ms now) {
        std::vector<Reset> out;
        for (auto h = holds_.begin(); h != holds_.end();) h = h->second <= now ? holds_.erase(h) : std::next(h);
        for (auto it = sites_.begin(); it != sites_.end();) {
            Site &s = it->second;
            for (auto &f : s.fixtures)
                if (f.kind == rworld::charge && (f.flags & rworld::planted) && !(f.flags & (rworld::exploded | rworld::gone)) &&
                    now - f.changedAt >= s_.chargeTimeoutMs) {
                    f.flags |= rworld::gone;
                    f.serial = ++serial_;
                    f.changedAt = now;
                    s.rev = ++serial_;
                    expired_.push_back({it->first, view(f, now, {}), "timeout"});
                }
            if (!s.owner.empty()) {
                const auto c = clients_.find(s.owner);
                const bool away = c == clients_.end() || !c->second.lastAt || c->second.lastAt->instance != it->first.first ||
                                  std::hypot(c->second.lastAt->x - s.ax, c->second.lastAt->y - s.ay, c->second.lastAt->z - s.az) > s_.leaveM;
                if (away) handover(it->first, s, "away");
            }
            if (!s.fixtures.empty() && now - s.changedAt >= s_.resetIdleMs && heldUntil(it->first) <= now) {
                clear(s, now);
                out.push_back({it->first, "idle"});
            }
            if (s.fixtures.empty() && s.emptySince && now - s.emptySince >= s_.tombstoneMs) {
                const auto key = it->first;
                it = sites_.erase(it);
                for (auto &[session, c] : clients_)
                    if (c.sent.contains(key)) c.gone.insert(key);
                continue;
            }
            ++it;
        }
        return out;
    }
    /// Owners that changed since the last call (for the log and resources).
    std::vector<Handover> takeHandovers() { return std::exchange(handovers_, {}); }
    std::optional<std::string> owner(const std::string &instance, std::uint32_t site) const {
        const auto it = sites_.find({instance, site});
        return it == sites_.end() ? std::nullopt : std::optional<std::string>(it->second.owner);
    }
    /// Charges the book marked gone since the last call (for the log and resources).
    std::vector<Expired> takeExpired() { return std::exchange(expired_, {}); }

    /// What `session` must be sent now, given where the server has it (nullopt: nowhere, e.g. not playing: every site it
    /// has goes).
    std::vector<Delivery> deliver(const std::string &session, const std::optional<Where> &at, Ms now) {
        std::vector<Delivery> out;
        auto c = clients_.find(session);
        if (c == clients_.end()) return out;
        c->second.lastAt = at;
        auto &sent = c->second.sent;
        for (const auto &key : c->second.gone) {
            if (sent.erase(key)) out.push_back(goneFor(key));
        }
        c->second.gone.clear();
        for (const auto &[key, s] : sites_) {
            const bool had = sent.contains(key);
            double d = 1e18;
            if (at && at->instance == key.first) d = std::hypot(at->x - s.ax, at->y - s.ay, at->z - s.az);
            const bool in = had ? d <= s_.leaveM : d <= s_.interestM;
            if (!in) {
                if (had) {
                    sent.erase(key);
                    out.push_back(goneFor(key));
                }
                continue;
            }
            if (had && sent[key] == s.rev) continue;
            if (!had && s.fixtures.empty() && !s.resets) continue;  // nothing to show yet
            sent[key] = s.rev;
            Delivery d2{key, s.rev, false, s.owner == session, s.resets, {}};
            for (const auto &f : s.fixtures) d2.fixtures.push_back(view(f, now, session));
            out.push_back(std::move(d2));
        }
        for (auto it = sent.begin(); it != sent.end();) {
            if (sites_.contains(it->first)) {
                ++it;
                continue;
            }
            out.push_back(goneFor(it->first));
            it = sent.erase(it);
        }
        return out;
    }

    /// Everything is sent to `session` again on its next deliver (its client may have missed notices while its game was
    /// not ready: a spawn, a respawn).
    void resend(const std::string &session) {
        if (auto c = clients_.find(session); c != clients_.end()) c->second.sent.clear();
    }
    /// The fixtures of a site as a viewer with no changes of its own would see them (resources, tests).
    std::vector<rworld::Fixture> fixtures(const std::string &instance, std::uint32_t site, Ms now) const {
        std::vector<rworld::Fixture> out;
        const auto it = sites_.find({instance, site});
        if (it == sites_.end()) return out;
        for (const auto &f : it->second.fixtures) out.push_back(view(f, now, {}));
        return out;
    }
    std::vector<SiteKey> sites() const {
        std::vector<SiteKey> out;
        for (const auto &[key, s] : sites_) out.push_back(key);
        return out;
    }
    std::optional<std::uint32_t> resets(const std::string &instance, std::uint32_t site) const {
        const auto it = sites_.find({instance, site});
        return it == sites_.end() ? std::nullopt : std::optional<std::uint32_t>(it->second.resets);
    }

  private:
    struct State {
        std::uint8_t kind{}, flags{};
        std::uint64_t model{};
        float x{}, y{}, z{}, value{};
        std::string actorSession;
        std::uint64_t actorEntity{};
        rworld::Anim anim{};
        Ms changedAt{};
        std::uint32_t serial{};
    };
    struct Site {
        double ax{}, ay{}, az{};
        std::vector<State> fixtures;
        std::uint64_t rev{};
        std::uint32_t resets{};
        Ms changedAt{}, emptySince{};
        std::string owner;  ///< the session that keeps the place ("" nobody)
    };
    struct Client {
        double tokens{};
        Ms at{};
        std::map<SiteKey, std::uint64_t> sent;
        std::set<SiteKey> gone;
        std::optional<Where> lastAt;  ///< where deliver last had it (owner handover)
        std::vector<Ms> opened;       ///< when it opened new places (newSitesPerWindow)
    };
    static Outcome &refuse(Outcome &o, std::string reason) {
        o.verdict = Verdict::refused;
        o.reason = std::move(reason);
        return o;
    }
    void clear(Site &s, Ms now) {
        s.fixtures.clear();
        s.rev = ++serial_;
        ++s.resets;
        s.changedAt = now;
        s.emptySince = now;
    }
    rworld::Fixture view(const State &f, Ms now, const std::string &viewer) const {
        rworld::Fixture v;
        v.kind = f.kind;
        v.flags = f.flags;
        v.model = f.model;
        v.x = f.x, v.y = f.y, v.z = f.z, v.value = f.value;
        v.actor = f.actorEntity;
        v.mine = !viewer.empty() && viewer == f.actorSession;
        v.ageMs = std::uint32_t(std::min<Ms>(now >= f.changedAt ? now - f.changedAt : 0, 0xFFFFFFFFull));
        v.serial = f.serial;
        v.anim = f.anim;
        return v;
    }
    static Delivery goneFor(const SiteKey &key) { return Delivery{key, 0, true, false, 0, {}}; }
    /// The place goes to the nearest client in range of it (by where deliver last had them), or to nobody.
    void handover(const SiteKey &key, Site &s, const std::string &reason) {
        std::string best;
        double bestD = s_.interestM;
        for (const auto &[session, c] : clients_) {
            if (session == s.owner || !c.lastAt || c.lastAt->instance != key.first) continue;
            const double d = std::hypot(c.lastAt->x - s.ax, c.lastAt->y - s.ay, c.lastAt->z - s.az);
            if (d <= bestD) best = session, bestD = d;
        }
        if (best == s.owner) return;
        handovers_.push_back({key, s.owner, best, reason});
        s.owner = best;
        s.rev = ++serial_;
    }

    static constexpr const char *anyInstance = "\x01*";  ///< a hold for every instance (no instance is named so)
    Settings s_;
    std::map<SiteKey, Site> sites_;
    std::map<SiteKey, Ms> holds_;
    std::map<std::string, Client> clients_;
    std::vector<Expired> expired_;
    std::vector<Handover> handovers_;
    std::uint32_t serial_{};
};

}  // namespace sixm
