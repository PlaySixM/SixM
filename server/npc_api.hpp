#pragma once
// Shared NPCs for resources (0.2.43): what the npcs.* Lua functions (server/gameplay.cpp, permission "sixm.npcs") call.
// PopulationWorld (server/population_world.hpp) implements it while [population] is on; without it every call answers
// "population is off". Entity ids are the wire ids every client knows (the same for everyone).
//
// Lua:
//   msix.npcs.sites()                              -> {{name, instance, x, y, z, radius, active, npcs = {id, ...}}, ...}
//   msix.npcs.list({site = "bank_x"})              -> {{entity, site, model, outfit, behaviour, state, x, y, z, heading,
//                                                       owner}, ...}   (site omitted: every site NPC)
//   msix.npcs.set_state({entity = id, state = "hands_up"|"cower"|"flee"|"dead"|"normal"}) -> true
//   msix.npcs.spawn({site = "bank_x", model = "<16 hex>" | "<creator model name>", outfit = n (optional, else random),
//                    x, y, z, heading, behaviour = "stand"|"guard"|"wander:<m>"|"scenario:<hash>"}) -> entity id
//                    (the site must be active: a player within its radius; extras go when the site deactivates)
//   msix.npcs.remove({entity = id})                -> true when it was a site NPC or a driver
//   People who drive (server/npc_drivers.hpp; [population] drivers = N; docs/developers/NPC_DRIVERS.md):
//   msix.npcs.spawn({vehicle, model, outfit, x, y, z, heading, order, ...}) -> entity id (the car with its driver)
//   msix.npcs.drive({entity, order = "to"|"wander"|"flee"|"stop", ...})     -> true
//   msix.npcs.drivers({resource | entity})                                  -> {{entity, x, y, z, heading, speed, order, ...}, ...}
//   Street business (online.underworld): the shared pedestrians and the shared street cars, never a garage or spawned car.
//   msix.npcs.near({session, radius = 1-30})       -> {{entity, model, x, y, z, distance}, ...}   calm pedestrians, nearest first
//   msix.npcs.street_car({session})                -> {entity, key, model, parked, x, y, z, heading, speed} | nil: the shared
//                                                     street car this session drives now
//   msix.npcs.take_car({session, entity})          -> true: that car is taken (sold). It never answers street_car again and
//                                                     leaves the street for everyone once nobody sits in it
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sixm {

class NpcApi {
  public:
    virtual ~NpcApi() = default;
    struct SiteInfo {
        std::string name, instance;
        float x{}, y{}, z{}, radius{};
        bool active{};
        std::vector<std::uint64_t> npcs;
    };
    struct NpcInfo {
        std::uint64_t entity{};
        std::string site;
        std::uint64_t model{};
        std::uint32_t outfit{};
        std::string behaviour, state;
        float x{}, y{}, z{}, heading{};
        std::uint64_t owner{};  ///< session running it (0: nobody yet)
    };
    struct SpawnRequest {
        std::string site;
        std::uint64_t model{};
        std::int32_t outfit{-1};
        float x{}, y{}, z{}, heading{};
        std::string behaviour{"stand"};
    };
    struct Result {
        std::uint64_t entity{};
        std::string error;  ///< empty: done
    };

    virtual std::vector<SiteInfo> npcSites() const = 0;
    /// `site` empty: every site NPC.
    virtual std::vector<NpcInfo> npcList(const std::string &site) const = 0;
    virtual Result npcSetState(std::uint64_t entity, const std::string &state) = 0;
    virtual Result npcSpawn(const SpawnRequest &request) = 0;
    virtual Result npcRemove(std::uint64_t entity) = 0;

    // ---- People who drive for a script (server/npc_drivers.hpp; [population] drivers).
    struct DriveRequest {
        std::string order;             ///< to, wander, flee, stop
        float x{}, y{}, z{};           ///< to: where; flee without `from`: the place to get away from
        std::uint64_t from{};          ///< flee: the player's session
        float speed{};                 ///< m/s (0: the style's)
        std::string style{"normal"};
        float arriveM{15.f};
    };
    struct DriverSpawn {
        std::string resource;
        std::uint32_t starts{};        ///< the resource's start this belongs to
        std::uint64_t vehicle{}, model{};
        std::int32_t outfit{-1};
        float x{}, y{}, z{}, heading{};
        std::string instance;
        DriveRequest drive;
    };
    struct DriverInfo {
        std::uint64_t entity{}, vehicle{}, model{};
        std::string resource, order, instance;
        std::uint32_t starts{};
        float x{}, y{}, z{}, heading{}, speed{};
        std::uint64_t owner{};         ///< the session whose game runs it (0: nobody near, it stands)
        bool taken{}, wrecked{};
    };
    struct DriverEvent {
        std::uint64_t entity{};
        std::string resource, what;    ///< arrived, taken (session), wrecked
        std::uint64_t session{};
        float x{}, y{}, z{};
    };
    virtual Result npcDriver(const DriverSpawn &) { return {0, "unsupported"}; }
    virtual Result npcDrive(std::uint64_t, const DriveRequest &) { return {0, "unsupported"}; }
    virtual std::vector<DriverInfo> npcDrivers() const { return {}; }
    virtual std::vector<DriverEvent> npcDriverEvents() { return {}; }  ///< since the last call

    // ---- Shared world v1 (feature/shared-world-v1): what server/combat.cpp's npc-* commands call. Sessions are the
    // wire sessions; entities the wire entities. The defaults answer "unsupported" (an implementation without them).
    struct CombatTarget {
        std::uint64_t entity{};
        float x{}, y{}, z{};
        std::string instance;      ///< "" for the open world (as players' instances)
        std::uint64_t owner{};     ///< the session whose game runs it (0: nobody)
        bool alive{};
    };
    /// A server NPC a player may fight (pedestrians, site NPCs, adopted clerks, police officers) while combat is on.
    virtual std::optional<CombatTarget> npcCombatTarget(std::uint64_t) const { return std::nullopt; }
    /// npc-engage: `session` aims at, shoots or swings at `entity` (reason 1 aim, 2 shot, 3 melee) from `x, y, z`.
    virtual Result npcEngage(std::uint64_t, std::uint64_t, float, float, float, const std::string &, int) { return {0, "unsupported"}; }
    /// A hit server/combat.cpp accepted: the session whose game must apply it (0: none; the attacker's own game did).
    virtual std::uint64_t npcHitRoute(std::uint64_t, std::uint64_t) { return 0; }
    struct BodyReport {
        std::uint64_t session{}, entity{}, grant{};
        int state{};                    ///< 0 normal, 4 dead, 5 down, 6 ragdoll (adopted clerks also 1-3)
        float x{}, y{}, z{}, heading{};
        std::uint64_t killer{};         ///< the killer's player entity (0: unknown)
    };
    struct BodyResult {
        bool ok{};
        std::string error;
        bool died{};
        std::uint64_t credit{};         ///< the session credited with the kill (once per entity id; 0: none)
    };
    virtual BodyResult npcBody(const BodyReport &) { return {false, "unsupported"}; }
    /// npc-adopt: the robber's game took the store's own clerk; it runs it, every capable game shows it.
    struct Adoption {
        std::uint64_t session{};
        std::uint32_t site{};           ///< the game's robbery-site hash
        std::uint64_t model{};
        float x{}, y{}, z{}, heading{};
    };
    virtual Result npcAdopt(const Adoption &) { return {0, "unsupported"}; }
    /// npc-release: the robber's game let its adopted clerk go (the robbery ended there).
    virtual Result npcRelease(std::uint64_t, std::uint64_t) { return {0, "unsupported"}; }
    /// The player entity of a session (0: unknown).
    virtual std::uint64_t playerEntityOf(std::uint64_t) const { return 0; }
    /// Crime witnesses (0.2.43 final review): whether the server runs shared NPCs now ([population] on), and a server NPC
    /// that can witness (a pedestrian, site NPC, adopted clerk or officer) as the server has it: where, which game runs it.
    struct Witness {
        float x{}, y{}, z{};
        std::string instance;      ///< "" for the open world (as players' instances)
        std::uint64_t owner{};     ///< the session whose game runs it (0: nobody)
        bool alive{};
    };
    virtual bool sharedNpcs() const { return false; }
    /// npc-zone (0.2.43 world-sync, area models): the session's game saw a person (`car` false) or a car of `model` in
    /// its own population at (x, y, z), server frame. True when it was taken.
    virtual bool npcZoneModel(std::uint64_t, bool, std::uint64_t, float, float, float) { return false; }
    virtual std::optional<Witness> npcWitness(std::uint64_t) const { return std::nullopt; }

    // ---- Street business (npcs.near, street_car, take_car). The world decides: the car is still a shared registry
    // entity, this session is its reported driver and owner now. Garage, dealer and spawned cars live in the vehicle
    // service and have no registry entity, so none of them can ever be answered here.
    struct NearPed {
        std::uint64_t entity{}, model{};
        float x{}, y{}, z{}, distance{};
    };
    /// Living, calm shared pedestrians within `radius` of the session's player, nearest first (at most 8).
    virtual std::vector<NearPed> npcNear(std::uint64_t, float) const { return {}; }
    struct StreetCar {
        std::uint64_t entity{}, model{};
        bool parked{};             ///< it stood at the kerb (else it came out of the traffic)
        float x{}, y{}, z{}, heading{}, speed{};
    };
    virtual std::optional<StreetCar> npcStreetCar(std::uint64_t) const { return std::nullopt; }
    virtual Result npcTakeCar(std::uint64_t, std::uint64_t) { return {0, "unsupported"}; }

    // ---- Super strength (server/power_moves.hpp): what a move may throw. Living street people and shared street cars
    // without a player in them; never a site's people, police, a robbery clerk, a taken car. Animals are not shared at all.
    struct Body {
        std::uint64_t entity{};
        bool car{};
        float x{}, y{}, z{}, vx{}, vy{}, vz{};
        std::string instance;      ///< "" for the open world
        std::uint64_t owner{};     ///< the session whose game runs it (0: nobody)
    };
    virtual std::vector<Body> npcBodies(const std::string &, float, float, float, float) const { return {}; }
    virtual std::optional<Body> npcBodyOf(std::uint64_t) const { return std::nullopt; }
    /// Hands one of those to a player's game for `holdMs`. False: another player's claim holds, or its game is full.
    virtual bool npcHand(std::uint64_t, std::uint64_t, std::int64_t) { return false; }
    /// Takes one of those people off the street for good (a hexlord's banishing). False: not one of them any more.
    virtual bool npcBanish(std::uint64_t) { return false; }
};

}  // namespace sixm
