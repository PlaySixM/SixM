#pragma once
// SixM Arcade: every arena of the server, and msix.arena.* (docs/developers/ARENA.md, permission sixm.arena). It ties the
// pure rules of server/arena.hpp to the server through Host: places, instances, health, cars and notices are the
// gameplay layer's (server/arena_host.cpp); the tests bring their own (tests/arena_service_tests.cpp).
//
//   [arena]
//   enabled = true       # off by default: no client is offered arenas and nothing else changes
//   max_arenas = 24      # 1-64 at one time
//   max_ai = 48          # 0-128 AI players in all arenas together
#include "server/arena_ai.hpp"
#include <memory>
#include <msix/scripting/resource_manager.hpp>

namespace sixm::arena {

/// A place in the world: a body's origin, heading clockwise from north.
struct Where { V3 at{}; float heading{}; };

struct Settings {
    bool enabled{};
    int maxArenas = 24;
    int maxAi = 48;
    /// Throws std::runtime_error naming what is wrong.
    static Settings parse(const msix::script::Value *table);
};

/// What the service needs of the server round it (server/arena_host.cpp, gameplay.cpp).
struct ServiceHost {
    using Value = msix::script::Value;
    /// Where a player was before their first arena.
    struct Stay { std::string instance, interior, property; };
    struct CarRef {
        std::string id;           ///< the vehicle service's
        std::uint64_t spawn{};
    };
    std::function<std::int64_t()> now;  ///< msix.time.now_ms
    /// How often a resource has started, 0 while it does not run.
    std::function<std::uint32_t(const std::string &resource)> running;
    /// Nothing while the player is not in the world (loading, pausing, gone).
    std::function<std::optional<Seen>(const std::string &session)> seen;
    std::function<void(const std::string &session, std::string text)> notice;
    std::function<void(std::string_view event, const Value &)> emit;
    std::function<Stay(const std::string &session)> stay;
    std::function<bool(const std::string &session, const Stay &)> move;     ///< into that instance
    std::function<void(const std::string &session, const Where &at)> stand; ///< the server has them there now
    /// Of a thousand, -1: as it is. Never kills.
    std::function<void(const std::string &session, int health, int armour)> health;
    std::function<int(const std::string &session)> armour;
    /// A player the server holds for dead is alive again and comes back at `at`. False: they were not dead.
    std::function<bool(const std::string &session, const Where &at)> revive;
    std::function<void(const std::string &session, std::string text)> tell;  ///< a line for the player to read
    std::function<void(const std::string &session, bool in)> crossed;       ///< into or out of the arenas: no stars, no protections
    std::function<std::optional<CarRef>(const std::string &resource, const std::string &session, const std::string &model, const std::string &instance,
                                        const Where &at, std::string &why)> car;
    std::function<void(const std::string &vehicle)> uncar;
    std::function<std::uint64_t(const std::string &vehicle)> carEntity;     ///< 0: not in the world yet
    std::function<void(const std::string &viewer, const std::string &target)> watch;  ///< "" : back to themselves

    // ---- AI players (server/arena_ai.hpp): everything above is only ever asked about people ----
    int mostHealth = 200, mostArmour = 100, armourShare = 100;  ///< as everybody has them; share: of a hit, in percent
    std::function<std::uint64_t()> entity;                      ///< a new one for the world
    /// What everybody near sees of one, once a tick; `placed`: it did not walk there.
    struct Puppet {
        const ai::Member *who{};
        Where at;
        V3 velocity{};
        bool placed{}, jumped{}, dead{}, down{}, rises{};
        WeaponState weapon{};
    };
    std::function<void(const Puppet &)> show;
    std::function<void(const ai::Member &)> hide;
    struct Dressed { std::uint64_t session{}, entity{}; const ai::Look *look{}; };  ///< look: nullptr when it is gone
    std::function<void(const std::string &viewer, const std::vector<Dressed> &)> dress;
    /// One shot or blow of an AI player that hit: damage by the server's weapons, armour and the arena's rules.
    std::function<void(const std::string &by, const std::string &whom, std::uint32_t weapon, bool melee)> strike;
    std::function<std::optional<CarRef>(const std::string &resource, const std::string &model, const std::string &instance, const Where &at, std::string &why)> aiCar;
    std::function<void(const CarRef &car, const std::string &instance, const Where &at)> carAt;  ///< now and then, for the record
};
class Service {
  public:
    using Value = msix::script::Value;
    using Host = ServiceHost;
    using Stay = Host::Stay;
    using CarRef = Host::CarRef;

    Service(Settings settings, Host host) : settings_(settings), host_(std::move(host)) { crewSeam(); }

    const Settings &settings() const { return settings_; }
    void bind(msix::script::ResourceManager &resources);
    /// One function of msix.arena, by its name there.
    msix::script::Result<Value> call(std::string_view name, const std::string &resource, const Value &args);

    void setClient(const std::string &session, bool on);  ///< their client knows arenas; off when the connection ends
    /// "" or why it was left out.
    std::string ask(const std::string &session, const wire::Ask &a);
    /// Once a tick: what happened goes to the resources, then what is to be said to the games.
    void step();
    /// The player stopped playing: a lost connection, or (`connected`) another character.
    void gone(const std::string &session, bool connected);
    /// Everybody back, everything away, and said at once: the server stops.
    void closeAll();

    bool inside(const std::string &session) const { return where_.contains(session); }
    /// The others in the same arena, whose entities stay in view however far apart they stand.
    template <class Fn> void others(const std::string &session, Fn &&fn) const {
        if (const auto *a = arenaOf(session))
            for (const auto &[who, p] : a->players())
                if (who != session) fn(p.entity);
    }
    std::optional<wire::Rules> rules(const std::string &session) const;
    bool mayHurt(const std::string &by, const std::string &whom) const;
    void hurt(const std::string &by, const std::string &whom, int damage);
    bool died(const std::string &session, const std::string &by, const std::string &cause, std::uint32_t weapon = 0);
    /// Where a player inside comes back to life: the spot the arena gave them last (world).
    std::optional<Where> home(const std::string &session) const;

    // ---- AI players ----
    static bool isAi(std::string_view session) { return session.starts_with("ai:"); }
    const ai::Member *ai(const std::string &session) const { return crew_.find(session); }
    /// By the number that stands where a person's session does.
    const ai::Member *aiById(std::uint64_t session) const { return crew_.byId(session); }
    /// The one who drives this car.
    const ai::Member *aiAt(const std::string &vehicle) const;
    template <class Fn> void eachAi(Fn &&fn) const {
        for (const auto &[who, m] : crew_.all())
            if (!m.instance.empty()) fn(m);
    }
    /// Damage to one, in points. True: that was the last one.
    bool wound(const std::string &session, const std::string &by, int damage, const std::string &cause, std::uint32_t weapon = 0);
    const std::vector<std::uint32_t> &aiStepUs() const { return aiUs_; }  ///< for arena_stats

    struct Counters { std::uint64_t notices{}, bytes{}, largest{}, asks{}, refused{}; };
    const Counters &counters() const { return counters_; }
    std::size_t arenas() const { return arenas_.size(); }

  private:
    struct Car { CarRef ref; Colour colour{}; bool locked{}, strong{}, told{}; };
    struct Guest {
        std::uint32_t arena{};
        Stay stay;
        Where back{};
        int armour{};
        std::optional<Car> car;
        std::string watching;           ///< whom they look at while they spectate
        std::optional<wire::Loadout> loadout;  ///< said again after their body was made new
    };
    struct Room {
        std::unique_ptr<Arena> arena;
        std::string resource, name, instance;
        std::uint32_t starts{};
        std::int64_t dressAt{};  ///< the AI players' clothes are told (again) then, 0: everybody knows
    };
    struct Meter { double left{60}; std::int64_t at{}; };
    /// Sent home, but for the server still on the stage: their avatar follows when their game asks for it
    /// (shared/relocation.hpp), which may take seconds. Until then this is where they came from.
    struct Homeward { Where back; V3 from, last; std::int64_t at{}; };

    Room *room(std::uint32_t id) {
        const auto it = arenas_.find(id);
        return it == arenas_.end() ? nullptr : &it->second;
    }
    Arena *arenaOf(const std::string &session) const;
    Where world(const Arena &a, const Spot &s) const;
    void leave(const std::string &session, wire::Why why, bool connected = true);
    bool homeward(const std::string &session, const Seen &seen);
    static wire::Leave wayBack(const Guest &g, wire::Why why);
    void close(std::uint32_t id, wire::Why why);
    void dropCar(const std::string &session, bool tell);
    void focus(const std::string &session, Guest &g, const std::string &target);
    void raise(std::uint32_t arena, Happened h);
    void events();
    void flush();
    void crewSeam();
    void crewStep(std::int64_t now);
    void crewShow(std::int64_t now);
    void ranOver(Arena &a, const Happened &h);
    void dismiss(const std::string &session, wire::Why why);

    Settings settings_;
    Host host_;
    std::map<std::uint32_t, Room> arenas_;
    std::map<std::string, Guest> where_;
    std::map<std::string, Homeward> homeward_;
    std::set<std::string> clients_;
    std::map<std::string, Meter> meters_;
    std::vector<std::pair<std::string, wire::Message>> direct_;
    std::vector<std::pair<std::uint32_t, Happened>> pending_;
    std::uint32_t lastId_{};
    Counters counters_;
    ai::Crew crew_;
    std::int64_t crewAt_{};
    std::vector<std::uint32_t> aiUs_;
};

}  // namespace sixm::arena
