#pragma once
// 0.2.43 shared robbery world state, between the network client and the game module (shared/robbery_world.hpp has the
// vocabulary, server/robbery_world.hpp the server's rules, robbery_world_host.inl the game side).
//
// Two new channels (an older game module or client never opens them: nothing changes for it):
//   * RobberyWorldV1 (client -> game module): the server's fixture catalogue and effects (robbery.world) and the fixtures
//     of every robbery place near the player (robbery.site), in the GAME's frame (the client converts with the session's
//     placement), each with whether it is this player's own change, the robber's wire entity, the change's age and the
//     clip the robber's game played. The game module puts each fixture into that state and undoes what it applied when a
//     fixture or a place goes (a reset, the player walked away).
//   * RobberyFixtureObservationV1 (game module -> client): the fixture changes this player's own game made (a ring of
//     the last 16, numbered), which the client sends as "robbery-fixture" commands in the server frame.
// RobberyWorldClient is the client's pure logic (tests/robbery_world.cpp "client"): notices -> the directive, the game
// module's ring -> commands.
#include "../../shared/robbery_world.hpp"

#include <msix/runtime/sdk/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace sixm::larp {

struct RobberyWorldV1 {
    static constexpr auto channelName = L"RobberyWorldV1";
    static constexpr std::size_t maxEntries = rworld::maxCatalogue, maxFixtures = 160, maxClips = rworld::maxActionAnims;
    struct Entry {
        std::uint64_t model{}, after{};
        float reach{};
        std::uint8_t kind{}, pad[3]{};
    };
    struct Fix {
        std::uint64_t model{}, actor{};  ///< actor: the robber's wire entity (0 unknown)
        float x{}, y{}, z{};             ///< game frame
        float value{};                   ///< door ratio; charge: game heading (radians); entity set 1/0
        std::uint32_t site{}, ageMs{};   ///< ageMs: the change's age when `stamp` was written
        std::uint32_t serial{}, reset{}; ///< reset: the site's reset count (it rose: the place was put back)
        std::uint32_t dict{}, clip{};    ///< the robber's clip (joaat), 0 none
        std::uint8_t kind{}, flags{}, mine{}, pad[5]{};
    };
    struct Clip {
        std::uint8_t action{}, pad[3]{};
        std::uint32_t dict{}, clip{}, ms{};
    };
    std::uint32_t layout{sizeof(RobberyWorldV1)}, enabled{};
    std::uint64_t stamp{};      ///< GetTickCount64 of the write
    std::uint32_t revision{};   ///< rises with every change of the content
    std::uint32_t entries{}, fixtures{}, clips{};
    std::int32_t explosion{-1}; ///< the game's explosion type for a charge (-1 none)
    float shake{};
    std::uint32_t freshMs{}, sites{};
    std::array<std::uint32_t, 16> siteHashes{};  ///< the places this directive covers (a place with no fixture left still counts)
    std::array<std::uint32_t, 16> siteResets{};
    std::array<std::uint8_t, 16> siteOwner{};    ///< 1: this player's game keeps the place now (server/robbery_world.hpp "Owner")
    std::array<Entry, maxEntries> catalogue{};
    std::array<Fix, maxFixtures> fix{};
    std::array<Clip, maxClips> clipList{};
    bool valid(std::uint64_t now) const {
        return layout == sizeof(RobberyWorldV1) && entries <= maxEntries && fixtures <= maxFixtures && clips <= maxClips && sites <= 16 &&
               stamp && stamp <= now && now - stamp <= 10000;
    }
};
static_assert(std::is_trivially_copyable_v<RobberyWorldV1>);
static_assert(sizeof(RobberyWorldV1::Fix) == 64 && sizeof(RobberyWorldV1::Entry) == 24 && sizeof(RobberyWorldV1::Clip) == 16);

struct RobberyFixtureObservationV1 {
    static constexpr auto channelName = L"RobberyFixtureObservationV1";
    static constexpr std::uint32_t currentVersion = 1;
    struct Item {
        std::uint64_t at{};  ///< GetTickCount64 when the game saw the change (an item older than maxItemAgeMs is not sent)
        std::uint32_t seq{}, site{};
        std::uint64_t model{};
        float x{}, y{}, z{}, value{};  ///< game frame; charge: game heading (radians)
        std::uint32_t dict{}, clip{};
        std::uint8_t kind{}, flags{}, pad[6]{};
    };
    std::uint32_t version{}, pid{}, interval{}, next{};  ///< next: the seq the next item gets (items[seq % 16])
    std::uint64_t epoch{}, stamp{};
    std::array<Item, 16> items{};
};
static_assert(std::is_trivially_copyable_v<RobberyFixtureObservationV1> && sizeof(RobberyFixtureObservationV1::Item) == 56);

/// A point in the game's frame: heading in radians as the game reads it.
struct GamePoint {
    float x{}, y{}, z{}, heading{};
};
/// A point in the server's frame: heading in degrees (clockwise).
struct ServerPoint {
    float x{}, y{}, z{}, heading{};
};

class RobberyWorldClient {
  public:
    using ToGame = std::function<std::optional<GamePoint>(const ServerPoint &)>;
    using ToServer = std::function<std::optional<ServerPoint>(const GamePoint &)>;
    static constexpr std::uint64_t maxItemAgeMs = 4000, maxQueuedMs = 20000;
    /// At most five reports a second: under the server's eight a second (burst 16), so a burst is queued here and never
    /// refused there; the queue holds the last 64.
    static constexpr std::uint64_t reportGapMs = 200;

    /// A server notice (the wire JSON). True when what the game module must show changed.
    bool notice(std::string_view wire, std::uint64_t now) {
        if (wire.find("\"robbery.") == std::string_view::npos) return false;
        namespace json = msix::rt::json;
        json::Value msg;
        json::ParseError error;
        if (wire.size() > 16384 || !json::parse(wire, msg, error)) return false;
        const auto *name = msg.find("name");
        const auto *data = msg.find("data");
        if (!name || !name->is_string() || !data || !data->is_object()) return false;
        auto str = [&](const char *k) -> std::string {
            const auto *v = data->find(k);
            return v && v->is_string() ? v->string() : std::string{};
        };
        auto numb = [&](const char *k, double fallback) {
            const auto *v = data->find(k);
            return v && v->is_number() && std::isfinite(v->number()) ? v->number() : fallback;
        };
        if (name->string() == "robbery.world") {
            const auto *on = data->find("enabled");
            const auto catalogue = rworld::parseCatalogue(str("catalogue"));
            const auto anims = rworld::parseActionAnims(str("anims"));
            if (!on || !on->is_bool() || !catalogue || !anims) return false;
            Config c;
            c.enabled = on->boolean();
            c.catalogue = *catalogue;
            c.anims = *anims;
            c.explosion = int(std::clamp(numb("explosion", -1), -1.0, 100.0));
            c.shake = float(std::clamp(numb("shake", 0), 0.0, 2.0));
            c.freshMs = std::uint32_t(std::clamp(numb("fresh_ms", 2500), 0.0, 20000.0));
            if (c == config_) return false;
            config_ = std::move(c);
            if (!config_.enabled) sites_.clear();
            ++revision_;
            return true;
        }
        if (name->string() != "robbery.site") return false;
        std::uint64_t hash = 0;
        if (!rworld::detail::hex(str("site"), 8, hash) || !hash) return false;
        const Key key{str("instance"), std::uint32_t(hash)};
        if (const auto *g = data->find("gone"); g && g->is_bool() && g->boolean()) {
            const bool had = sites_.erase(key) > 0;
            pending_.erase(key);
            if (had) ++revision_;
            return had;
        }
        const auto rev = str("rev");
        const double part = numb("part", 0), parts = numb("parts", 0), reset = numb("reset", 0);
        const auto list = rworld::parseFixtures(str("fixtures"));
        if (rev.empty() || rev.size() > 20 || part < 1 || parts < 1 || part > parts || parts > 8 || !list || reset < 0 || reset > 4e9)
            return false;
        auto &p = pending_[key];
        if (p.rev != rev || std::uint32_t(part) == 1) p = Pending{rev, std::uint32_t(parts), 0, {}};
        if (std::uint32_t(part) != p.got + 1 || std::uint32_t(parts) != p.parts) {  // out of order: wait for the next whole state
            pending_.erase(key);
            return false;
        }
        p.got = std::uint32_t(part);
        for (const auto &f : *list) p.fixtures.push_back(f);
        if (p.got < p.parts) return false;
        std::uint64_t revNumber = 0;
        if (!rworld::detail::whole(rev, ~std::uint64_t(0), revNumber)) return false;
        if (const auto old = sites_.find(key); old != sites_.end() && revNumber < old->second.revNumber) return false;  // an older state
        Site s;
        s.rev = rev;
        s.revNumber = revNumber;
        if (const auto *o = data->find("owner"); o && o->is_bool()) s.owner = o->boolean();
        s.reset = std::uint32_t(reset);
        s.receivedAt = now;
        s.fixtures = std::move(p.fixtures);
        pending_.erase(key);
        auto &slot = sites_[key];
        if (slot.rev == s.rev && slot.reset == s.reset && slot.owner == s.owner && slot.fixtures == s.fixtures) {  // a resend
            slot.receivedAt = slot.receivedAt ? slot.receivedAt : now;
            return false;
        }
        slot = std::move(s);
        ++revision_;
        return true;
    }
    bool enabled() const { return config_.enabled; }
    std::uint32_t revision() const { return revision_; }
    std::size_t siteCount() const { return sites_.size(); }

    /// Writes the directive into `d` (game frame through `toGame`; a fixture that cannot be converted is left out).
    void directive(RobberyWorldV1 &d, std::uint64_t now, const ToGame &toGame) const {
        d = RobberyWorldV1{};
        d.enabled = config_.enabled ? 1u : 0u;
        d.stamp = now ? now : 1;
        d.revision = revision_;
        d.explosion = config_.explosion;
        d.shake = config_.shake;
        d.freshMs = config_.freshMs;
        for (const auto &e : config_.catalogue) {
            if (d.entries >= d.catalogue.size()) break;
            d.catalogue[d.entries++] = {e.model, e.after, e.reach, e.kind, {}};
        }
        for (const auto &a : config_.anims) {
            if (d.clips >= d.clipList.size()) break;
            d.clipList[d.clips++] = {a.action, {}, a.anim.dict, a.anim.clip, a.ms};
        }
        if (!config_.enabled) return;
        for (const auto &[key, s] : sites_) {
            if (d.sites < d.siteHashes.size()) {
                d.siteHashes[d.sites] = key.second;
                d.siteResets[d.sites] = s.reset;
                d.siteOwner[d.sites] = s.owner ? 1 : 0;
                ++d.sites;
            }
            const std::uint64_t held = now >= s.receivedAt ? now - s.receivedAt : 0;
            for (const auto &f : s.fixtures) {
                if (d.fixtures >= d.fix.size()) return;
                const bool heading = f.kind == rworld::charge;
                const auto g = toGame ? toGame({f.x, f.y, f.z, heading ? f.value : 0.f}) : std::nullopt;
                if (!g) continue;
                auto &o = d.fix[d.fixtures++];
                o.model = f.model;
                o.actor = f.actor;
                o.x = g->x, o.y = g->y, o.z = g->z;
                o.value = heading ? g->heading : f.value;
                o.site = key.second;
                o.ageMs = std::uint32_t(std::min<std::uint64_t>(std::uint64_t(f.ageMs) + held, 0xFFFFFFFFull));
                o.serial = f.serial;
                o.reset = s.reset;
                o.dict = f.anim.dict, o.clip = f.anim.clip;
                o.kind = f.kind, o.flags = f.flags, o.mine = f.mine ? 1 : 0;
            }
        }
    }

    /// Reads the game module's ring. `epoch`/`interval`: the observation the client tracks; `pid`: the game process.
    void take(const RobberyFixtureObservationV1 &r, std::uint32_t pid, std::uint64_t epoch, std::uint32_t interval, std::uint64_t now) {
        if (r.version != RobberyFixtureObservationV1::currentVersion || r.pid != pid || !epoch || r.epoch != epoch || !interval ||
            r.interval != interval || !r.stamp || r.stamp > now || now - r.stamp > 5000)
            return;
        if (!seenRing_ || r.next < nextSeq_) {  // the first read, or the game module started again: the ring's recent items
            seenRing_ = true;
            nextSeq_ = 0;
        }
        if (r.next - nextSeq_ > r.items.size()) nextSeq_ = r.next - std::uint32_t(r.items.size());  // missed some: the newest 16
        for (; nextSeq_ < r.next; ++nextSeq_) {
            const auto &it = r.items[nextSeq_ % r.items.size()];
            // Only fresh changes: a client that joins again must never replay an old change onto a place that was reset since.
            if (it.seq != nextSeq_ || !it.at || it.at > now || now - it.at > maxItemAgeMs) continue;
            // (A queued item is still sent later, up to maxQueuedMs old: a respawn or a load screen does not lose it.)
            if (queue_.size() >= 64) queue_.pop_front();
            queue_.push_back(it);
        }
    }
    /// The next "robbery-fixture" command ("" none), at most one every reportGapMs.
    std::string next(std::uint64_t now, const ToServer &toServer) {
        if (!config_.enabled || queue_.empty() || (sentAt_ && now - sentAt_ < reportGapMs)) return {};
        while (!queue_.empty()) {
            const auto it = queue_.front();
            queue_.pop_front();
            if (now < it.at || now - it.at > maxQueuedMs) continue;  // too old to be true of the place any more
            const bool heading = it.kind == rworld::charge;
            const auto p = toServer ? toServer({it.x, it.y, it.z, heading ? it.value : 0.f}) : std::nullopt;
            if (!p || !it.site || !it.model || !it.kind || it.kind > rworld::maxKind) continue;
            rworld::Report r;
            r.site = it.site;
            r.kind = it.kind;
            r.model = it.model;
            r.x = p->x, r.y = p->y, r.z = p->z;
            r.value = heading ? p->heading : it.value;
            if (!std::isfinite(r.value) || std::abs(r.value) > rworld::maxValue) continue;
            r.flags = std::uint8_t(it.flags & rworld::allowedFlags(it.kind));
            if (!r.flags) continue;
            if (it.dict && it.clip) r.anim = {it.dict, it.clip};
            sentAt_ = now ? now : 1;
            return rworld::format(r);
        }
        return {};
    }
    /// Not in the world for a moment (a respawn, a load screen): nothing changes here. Reports wait in the queue (up to
    /// maxQueuedMs old) and the ring keeps its place (re-reading it would send its recent items twice); a game module that
    /// started again is seen by its ring numbering from 0 again.
    void reset() {}
    void disconnect() {
        reset();
        queue_.clear();
        sites_.clear();
        pending_.clear();
        config_ = {};
        ++revision_;
    }

  private:
    struct Config {
        bool enabled{};
        std::vector<rworld::Entry> catalogue;
        std::vector<rworld::ActionAnim> anims;
        int explosion{-1};
        float shake{};
        std::uint32_t freshMs{2500};
        bool operator==(const Config &) const = default;
    };
    using Key = std::pair<std::string, std::uint32_t>;
    struct Site {
        std::string rev;
        std::uint64_t revNumber{};
        std::uint32_t reset{};
        bool owner{};
        std::uint64_t receivedAt{};
        std::vector<rworld::Fixture> fixtures;
    };
    struct Pending {
        std::string rev;
        std::uint32_t parts{}, got{};
        std::vector<rworld::Fixture> fixtures;
    };
    Config config_;
    std::map<Key, Site> sites_;
    std::map<Key, Pending> pending_;
    std::deque<RobberyFixtureObservationV1::Item> queue_;
    std::uint32_t revision_{}, nextSeq_{};
    bool seenRing_{};
    std::uint64_t sentAt_{};
};

/// A charge that went off on another player's screen (0.2.43 final review #13), shown, never a real explosion:
/// ADD_EXPLOSION on this build has no "no damage" argument (VISE natives-verified: v3, i32 tag, f32 damageScale, BOOL
/// audible, BOOL invisible, f32 shake), and a damage scale of 0 still pushes, ragdolls and can set fires. So the game
/// side plays the game's one-shot explosion particle (exp_air_grenade in the always-loaded core asset, Kerosene's
/// in-game checked _TRIGGER_PARTICLE_FX_NON_LOOPED_AT_COORD) and a camera jolt that fades with distance.
struct ChargeFx {
    static constexpr std::uint32_t asset = 0xC27BFEA1u;  ///< joaat("core")
    static constexpr const char *effect = "exp_air_grenade";
    static constexpr const char *shakeName = "JOLT_SHAKE";
    static constexpr float scale = 2.0f;
    static constexpr float shakeReach = 60.f;  ///< no jolt beyond this many metres
    /// The jolt's amplitude for a configured `shake` (0..2) seen from `distance` metres (0: none).
    static float shakeAt(float shake, float distance) {
        if (!(shake > 0.f) || !std::isfinite(distance) || distance < 0.f || distance >= shakeReach) return 0.f;
        return std::min(shake, 2.0f) * (1.f - distance / shakeReach);
    }
};

}  // namespace sixm::larp
