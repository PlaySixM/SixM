#pragma once
// SixM Online: what the game-side presenter shows (see shared/presentation.hpp). Plain data only:
// no handles, no pointers, bounded text. Positions are in the game's own coordinates once the
// client publishes it (the Larp adapter converts them from the server frame).
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include "ambient_record.hpp"
#include "body_look.hpp"
#include "look_pieces.hpp"
#include "player_orders.hpp"

namespace sixm {
/// If the game gives no blip for a style (several of map_legend::kinds are not seen on screen yet), the presenter uses
/// this one for that blip instead of turning every blip off.
inline constexpr std::uint32_t blipFallbackStyle = 0x0C19DA63u;  // blip_style_objective_minor

/// A blip's stable id: FNV-1a of "<layer>/<id>" (never 0). The menu finds a player's blip ("players"/"p<session>",
/// online.social's player blips) by it.
inline std::uint32_t presentationBlipId(const char *layer, std::size_t layerSize, const char *id, std::size_t idSize) {
    std::uint32_t h = 2166136261u;
    for (std::size_t i = 0; i < layerSize; ++i) h = (h ^ std::uint8_t(layer[i])) * 16777619u;
    h = (h ^ std::uint8_t('/')) * 16777619u;
    for (std::size_t i = 0; i < idSize; ++i) h = (h ^ std::uint8_t(id[i])) * 16777619u;
    return h ? h : 1;
}

struct PresentationRecord {
    static constexpr auto channelName = L"Presentation";
    static constexpr std::uint32_t currentVersion = 26;  // 2: map blips; 3: home door; 4: shared world; 5: player options; 6: HUD panel;
                                                        // 7: race results, best lap, lobby timer, respawn placement;
                                                        // 8: the character creator's look, world admission; 9: combat;
                                                        // 10: body shape (the look's and everyone else's, by entity)
                                                        // 11: outfits (everyone else's, by entity)
                                                        // 12: body type, per-part body and face shape (look::ShapeDetail)
                                                        // 13: 96 map blips (the session's players on the map)
                                                        // 14: player actions (waypoint, teleport, spectate; online.chat)
                                                        // 15: apartment interiors (the door's interior and entity sets, server moves)
                                                        // 16: creator pieces and tattoos (the look's and everyone else's)
                                                        // 17: pool hall doors (online.pool_door)
                                                        // 18: the server's cash for the HUD (wallet.changed), loot float
                                                        // 19: race start gate, aim, first checkpoint, finish flag, grid
                                                        // 20: the game's wallet ([economy] game_wallet: read or mirror)
                                                        // 21: the race start circles (online.race.areas, joining like GTA Online)
                                                        // 22: contact between players ([combat] players_takedowns / players_push,
                                                        //     "player.struck": the victim's flinch for a punch)
                                                        // 23: the largest purchase the game's wallet may be charged (sync)
                                                        // 24: the server's [client.world] and [client.hud] rules
                                                        // 25: 256 map blips (was 96)
                                                        // 26: map areas, weapons, restraints and the engine by script
    enum Flag : std::uint32_t {
        gameText = 1,        ///< draw objective, checkpoints, race box and notifications in game
        gameWaypoint = 2,    ///< set the game's own GPS waypoint to the destination
        gameHealth = 4,      ///< keep the game's health bar at the server's health
        gameBlips = 8,       ///< show SixM places and players as the game's own map blips
        gameHud = 16,        ///< draw the multiplayer panel by the minimap, the session card and the key hint
        gameMinimap = 32,    ///< keep the game's minimap shown during gameplay (SixM Online; adapters/larp/minimap_keeper.hpp)
    };
    /// The multiplayer panel and the session card (gameHud). Unlike everything else this is shown before the
    /// session is admitted (connecting, a refused join) too: a record with session 0 carries only this.
    struct Hud {
        std::uint8_t link{};       ///< client::Link + 1 (connecting 1 ... failed 9); 0: nothing to show
        std::uint8_t pingState{};  ///< 0 unknown, 1 measured, 2 stale (no reply for a while)
        std::uint8_t wasConnected{};  ///< 1: the player had been in this session (a failure is a lost connection)
        std::uint8_t reserved{};
        std::int32_t pingMs{-1};
        std::int32_t players{-1}, capacity{-1};
        std::uint32_t chatKey{}, playersKey{};  ///< the bindings in effect (Windows virtual keys; 0: none)
        std::uint64_t hintAt{};    ///< presenter clock when the key hint was shown first (0: not yet); it shows 12 s
        char server[64]{};         ///< the server's name
        char message[160]{};       ///< why the session failed or ended (UTF-8), shown with those states
    };
    /// A map blip: the game's blip style hash (shared/presentation.hpp blipStyle) at a position.
    struct Blip {
        std::uint32_t id{};     ///< stable id (FNV-1a of layer and id); 0: empty slot
        std::uint32_t style{};  ///< the game's blip style hash
        float x{}, y{}, z{};
        float radius{};         ///< above 0: an area this wide instead of an icon
    };
    /// Room for every SixM place and the other players of the session (players on the map;
    /// pool tables alone can be 40). 0.2.47: 256 for 63 other players, 36 pool tables and doors, 43 banks and jewellers,
    /// 17 street places, homes, businesses, races, golf, missions (about 180) and a server's own.
    static constexpr std::size_t maxBlips = 256;
    struct Point {
        std::uint8_t set{};
        float x{}, y{}, z{}, radius{};
    };
    struct Note {
        std::uint64_t at{};  ///< presenter clock (ms) it was posted; 0: empty slot
        char text[96]{};
    };
    std::uint32_t version{currentVersion}, pid{}, flags{};
    std::uint64_t session{}, stamp{};  ///< stamp: presenter clock (ms) of the last publish; stale after 5 s
    char objective[128]{};
    Point destination{};               ///< where the GPS leads (objective position or next checkpoint)
    std::uint32_t destinationRevision{};
    Point next{}, after{};             ///< race checkpoints in world space
    std::uint8_t raceActive{}, raceFoot{};
    char raceName[48]{};
    std::int32_t position{}, racers{}, lap{}, laps{}, checkpoint{}, checkpoints{};
    std::uint64_t raceStart{};         ///< presenter clock when the race timer read 0 (0: not running)
    std::int32_t countdown{-1};        ///< 3, 2, 1, 0 = go; -1 none
    std::uint64_t countdownAt{};
    char result[96]{};
    std::uint64_t resultAt{};
    std::array<Note, 4> notes{};       ///< newest first
    std::uint32_t healthRevision{};
    float health{-1}, armor{-1};       ///< fractions 0..1 of the server's maxima; -1 unknown
    std::array<Blip, maxBlips> blips{};
    std::uint32_t blipsRevision{};
    /// The character's home door: where the Enter prompt shows, and the point inside its apartment interior.
    Point doorEntrance{}, doorInside{};
    float doorEntranceHeading{}, doorInsideHeading{};
    std::uint32_t doorRevision{};
    /// Shared world: this game's role (0 not decided, 1 world host: supplies the ambient population,
    /// 2 mirror: shows the host's), and the host's pedestrians and vehicles to show when mirroring.
    std::uint32_t worldRole{};
    /// Personal options from the F8 menu (shared/player_options.hpp): toggles, and a one-shot action per serial.
    std::uint32_t playerToggles{}, playerActionSerial{}, playerAction{};
    Hud hud{};
    std::array<AmbientItem, AmbientSnapshot::maxItems> ambient{};
    std::uint32_t ambientRevision{};
    /// Races (7). TIME shows raceTimeMs once the racer finished (frozen), else the clock from raceStart.
    std::int32_t raceTimeMs{-1};       ///< the racer's finish time (ms); -1 while racing
    std::int32_t bestLapMs{-1};        ///< best lap so far (lap races); -1 none yet
    std::int32_t maxRacers{};          ///< the lobby's capacity
    std::uint64_t lobbyEndsAt{};       ///< presenter clock when the lobby closes and the countdown starts (0: unknown)
    std::uint64_t missedAt{};          ///< presenter clock of the last "missed checkpoint" hint
    /// The result card: a heading (WINNER, FINISHED, DNF), the player's own line (result) and the table.
    struct ResultRow {
        std::int32_t position{}, timeMs{-1};  ///< timeMs -1: DNF
        char name[28]{};
    };
    static constexpr std::size_t maxResultRows = 8;
    char resultTitle[16]{};
    std::array<ResultRow, maxResultRows> resultRows{};
    std::uint32_t resultRowCount{};
    std::uint64_t resultsAt{};         ///< presenter clock when the final results arrived (the card shows again)
    /// Respawn at the last checkpoint: the game places the racer (and the vehicle it drives) here, once per serial,
    /// only while respawnStamp is fresh. Heading: clockwise degrees in the server frame; published as the game's own.
    Point respawnAt{};
    float respawnHeading{};
    std::uint32_t respawnSerial{};
    std::uint64_t respawnStamp{};
    /// The character creator (8, online.creator): the person the server keeps as this character's look (online.look).
    /// lookRevision 0: no look notice yet (the game keeps the body it has); lookModel 0 with a revision: the game's own
    /// story character. The game moves the player into the person once worldAdmitted (creator_host.inl).
    std::uint64_t lookModel{};
    std::uint32_t lookRevision{};
    std::uint32_t lookOutfit{};        ///< the look's outfit: one of the person's own looks (creator_outfits.hpp; 0: none)
    /// 1 while the client has this player admitted into the shared world (runtime-ready accepted, observed).
    std::uint32_t worldAdmitted{};
    /// Combat (9, feature/combat: server/combat.cpp). The server's wanted level for this player: the game is given at
    /// least that many stars; on a server clear (wantedClear) the game's stars go, unless its own are above
    /// wantedClearBelow (a crime of its own the server has not heard of yet).
    enum CombatFlag : std::uint32_t {
        combatOn = 1,      ///< this server decides combat ([combat] enabled)
        serverRegen = 2,   ///< the server regenerates health: the game's own recharge is off
        lootFloat = 4,     ///< NPC loot is credited: the game module keeps the game's wallet low (wallet_float.hpp)
        /// Not combat: the session's world rule from gameplay.toml [world] open_places ("world.places" event). The game
        /// module opens the same places for every player (adapters/larp/open_places.hpp). A game module that predates
        /// it ignores the bit; a server that predates it never sets it.
        openPlaces = 8,
        /// PvP protection (0.2.43, "player.pvp_protection"; server/combat.cpp): the player takes and deals no damage
        /// between players; the game module undoes damage from another player's replica or a car one drives.
        pvpProtected = 16,
        pvpAvailable = 32,  ///< the server lets this player switch it (combat on, allowed by the menu policy)
        /// Contact between players (0.2.43 fix, adapters/larp/player_contact.hpp): permissions, set only when the server's
        /// "player.combat" allows them ([combat] players_takedowns / players_push, default false). Without them the game
        /// module keeps takedowns, grapples, finishers and knockouts off other players' replicas, and bumps and melee
        /// from knocking players over.
        playersTakedowns = 64,
        playersPush = 128,
        /// 0.2.43 review fix 8: the server takes the victim's report of another player's car hitting it ("player.combat"
        /// vehicle_hits, "combat-struck"). Without it (an older server) the game module undoes car damage from other
        /// players, as before.
        vehicleHits = 256,
        /// 2026-12-18 follow-up: the server takes "crime-witnessed" from the game that owns a witnessing NPC
        /// ("player.combat" witness_reports): the game module reports remote players' crimes near its NPCs.
        witnessReports = 512,
        downedMode = 1024,  ///< Opt-in roleplay incapacitation, held until server vitals recover.
        respawnPlaced = 2048,  ///< Client only: the server's offer after the last death places the player (death_screen.hpp).
    };
    std::uint32_t combatFlags{};
    std::int32_t wantedLevel{-1};      ///< 0..5; -1: no word from the server yet
    std::uint32_t wantedSerial{};      ///< bumps on every change
    std::uint8_t wantedClear{};        ///< the last change was a server clear (1: shared stars ended, death; 2: arrested)
    std::uint8_t wantedShared{};       ///< the level is shared from another player (the game is given it back if it drops)
    std::int32_t wantedClearBelow{};   ///< the level that was cleared
    /// Death (the server's): the game's own player dies once per serial while deathStamp is fresh, and the death card
    /// shows until the respawn notice (respawnedAt).
    std::uint32_t deathSerial{};
    std::uint64_t deathStamp{}, respawnedAt{};
    char killer[32]{};                 ///< display name of the player who killed this one ("" otherwise)
    std::uint64_t protectedUntil{};    ///< presenter clock: spawn protection after a respawn
    /// Body shape (10, online.creator): the look's fat (-100 lean .. 100 heavy) and muscle (-40 .. 100), on top of the
    /// person's own body; 0, 0 is the person as the game draws them. Carried with online.look (lookRevision).
    std::int16_t lookFat{}, lookMuscle{};
    /// Body type, per-part body and face (11, shared/body_look.hpp), with online.look like fat and muscle.
    look::ShapeDetail lookDetail{};
    /// Everyone else's body shape (online.bodies): only bodies other than the person's own. The game module applies an
    /// entry to the replica of that player's network entity (a replica carries the viewer's own session, never the
    /// remote player's: audit 0.2.40 B1). Only the server's word: a client never reports a body.
    struct PeerBody {
        std::uint64_t session{};  ///< 0: empty slot
        std::uint64_t entity{};   ///< the player's network entity; 0: not in the world yet (nothing to match)
        std::int16_t fat{}, muscle{};
        std::uint32_t reserved{};
        look::ShapeDetail detail{};  ///< body type, parts and face (11)
    };
    static constexpr std::size_t maxPeerBodies = 32;
    std::array<PeerBody, maxPeerBodies> peerBodies{};
    std::uint32_t peerBodiesRevision{};
    /// Everyone else's outfit (11, online.outfits): one of their person's own looks, by the replica's network entity like
    /// peerBodies. `model` is the person the outfit belongs to: the game dresses a replica only while it shows that model.
    struct PeerOutfit {
        std::uint64_t session{};  ///< 0: empty slot
        std::uint64_t entity{};   ///< the player's network entity; 0: not in the world yet
        std::uint64_t model{};    ///< the person's 64-bit model key
        std::uint32_t outfit{};   ///< the outfit (32-bit look hash)
        std::uint32_t reserved{};
    };
    static constexpr std::size_t maxPeerOutfits = 32;
    std::array<PeerOutfit, maxPeerOutfits> peerOutfits{};
    std::uint32_t peerOutfitsRevision{};
    /// Player actions (14, online.chat: F8 > Online > Players > a player). Positions are the server's own, so they work at
    /// any distance; the client publishes them in the game's frame (heading: the game's radians).
    /// Set Waypoint: the game sets its GPS waypoint here once per serial, while waypointStamp is fresh.
    Point waypointAt{};
    std::uint32_t waypointSerial{};
    std::uint64_t waypointStamp{};
    /// Teleport to Player: the game places the player (and the vehicle it drives) near this point, behind someone facing
    /// teleportHeading, once per serial while teleportStamp is fresh.
    Point teleportAt{};
    float teleportHeading{};
    std::uint32_t teleportSerial{};
    std::uint64_t teleportStamp{};
    /// Spectate: while spectateActive the game's camera follows the player of network entity spectateEntity: its replica
    /// when this game has one (the server moves this player's interest to them), else spectateAt, the server's position,
    /// renewed every 0.5 s (spectateAtStamp). spectateSerial changes with every new spectate.
    std::uint8_t spectateActive{};
    std::uint8_t teleportExact{};  ///< 0.2.49 (was reserved): 1: teleportAt itself, not behind somebody standing there
    std::uint8_t spectateReserved[2]{};
    std::uint32_t spectateSerial{};
    std::uint64_t spectateEntity{}, spectateAtStamp{};
    Point spectateAt{};
    float spectateHeading{};
    char spectateName[48]{};
    char spectateSession[24]{};      ///< the spectated player's session (decimal digits), for the menu's rows
    /// Apartment interiors (15, online.home_door; adapters/larp/home_door.hpp). The interior the game must find at
    /// doorInside (its name hash as the game reports it: the low 32 bits of murmur64 of the name, interiorNameHash in
    /// shared/presentation.hpp; 0: not said), the entity sets it turns on there before placing the player (its
    /// furniture), and the server's own moves through the door (Let In, Start Inside, Leave Apartment, guests asked to
    /// leave, a surveyor's home-try): once per doorMoveSerial while doorMoveStamp is fresh. doorMoveTo 1 inside, 2 out.
    static constexpr std::size_t maxDoorSets = 16;
    std::uint32_t doorInteriorHash{};
    std::uint32_t doorSetCount{};
    std::array<std::uint32_t, maxDoorSets> doorSets{};
    std::uint32_t doorMoveSerial{};
    std::uint32_t doorMoveTo{};
    std::uint64_t doorMoveStamp{};
    char doorLabel[48]{};            ///< the apartment's name, for the door prompt
    /// Creator pieces (16, online.creator: shared/look_pieces.hpp): the clothing pieces and tattoos the look wears over
    /// its person's outfit (with online.look, lookRevision), and everyone else's (with online.outfits, by entity).
    look::Pieces lookPieces{};
    struct PeerPieces {
        std::uint64_t session{};  ///< 0: empty slot
        std::uint64_t entity{};
        look::Pieces pieces{};
    };
    std::array<PeerPieces, maxPeerOutfits> peerPieces{};
    /// Pool hall doors (17, online.pool_door; online.pool config [[tables]] entrance/inside): the nearest pool table's
    /// street entrance and the point beside the table, walked through like an apartment door (home_door.hpp). Most
    /// tables stand in rooms of the ordinary map with no way in (no door entity, a sealed room, a floor only a scripted
    /// lift reaches), so the prompt is the way in. poolDoorInterior 1: the inside point is in an interior the game must
    /// load and pin first (poolDoorInteriorHash its name hash, 0: any); 0: collision there is enough. Server moves as
    /// for the apartment door (poolDoorMove*, 1 inside, 2 out).
    Point poolDoorEntrance{}, poolDoorInside{};
    float poolDoorEntranceHeading{}, poolDoorInsideHeading{};
    std::uint32_t poolDoorRevision{};
    std::uint32_t poolDoorInterior{};
    std::uint32_t poolDoorInteriorHash{};
    std::uint32_t poolDoorMoveSerial{};
    std::uint32_t poolDoorMoveTo{};
    std::uint32_t poolDoorReserved{};
    std::uint64_t poolDoorMoveStamp{};
    char poolDoorLabel[48]{};        ///< the hall's name, for the prompt ("Pool hall")
    /// The character's cash on this server (18, wallet.changed), in dollars; -1 unknown. The HUD panel shows it in SixM
    /// Online instead of the game's own wallet, which only holds the loot float there (adapters/larp/wallet_float.hpp).
    std::int64_t serverCash{-1};
    /// Race start and direction (19, online.races 0.2.42).
    /// Points only, no headings: the client converts them to the game's frame like every other point, and the presenter
    /// takes directions from pairs of points. raceStartAt: the start line's centre (radius: the start area);
    /// raceStartAim: a point down the road from it (the gate stands across the road, the grid and the arrows face it);
    /// raceFirstAt: checkpoint 1, shown from the lobby on. raceNextFrom: the point before `next` (the start or the
    /// previous checkpoint), so a gate at `next` stands across the leg; raceNextFinish: `next` is the finish line.
    Point raceStartAt{}, raceStartAim{}, raceFirstAt{}, raceNextFrom{};
    std::uint8_t raceNextFinish{};
    std::uint8_t raceReserved[3]{};
    /// What the last respawnAt placement is: 0 a checkpoint respawn (online.race.respawn), 1 the start grid slot at the
    /// countdown (online.race.grid). The placement itself is the same.
    std::uint32_t respawnKind{};
    /// [economy] game_wallet (20, "player.wallet", docs/developers/GAME_WALLET.md): 0 off, 1 read (the game reports its
    /// wallet and BuckMe), 2 mirror (the game's wallet shows serverCash, at most walletCap dollars: wallet_mirror.hpp),
    /// 3 sync. walletCap above 20000: the game module raises the game's own pocket limit (pocket_limit.hpp).
    std::uint32_t walletMode{};
    std::uint32_t walletBank{};   ///< 1: report BuckMe too ([economy] game_bank = "read" or any game_wallet)
    std::int64_t walletCap{20000};
    /// Race start circles (21, online.race.areas, online.races 0.2.43 [auto_join]): joining like GTA Online. The game
    /// draws a circle of `at.radius` on the ground at each start near the player (not while in a race), with the race's
    /// name; the server joins a driver who stays stopped in one for a few seconds and says so on the objective line.
    struct RaceArea {
        Point at{};
        char name[32]{};
    };
    static constexpr std::size_t maxRaceAreas = 12;
    std::array<RaceArea, maxRaceAreas> raceAreas{};
    std::uint32_t raceAreaCount{};
    /// The latest ordinary punch or kick on this player that the server accepted (22, "player.struck"): the game module
    /// plays a flinch towards the attacker's replica (struckEntity, the network entity; 0 unknown) on a new serial.
    std::uint32_t struckSerial{};
    std::uint32_t struckKind{};  ///< 1 melee, 2 firearm (player_contact.hpp)
    std::uint64_t struckStamp{}, struckEntity{};
    /// [economy] game_wallet = "sync" (23, "player.wallet" spend_most, 0.2.43 r3 review): the largest fall of the game's
    /// wallet charged as one purchase (adapters/larp/wallet_sync.hpp WalletSpends::purchaseMost); 0: the module's default.
    std::int64_t walletSpendMost{};
    /// gameplay.toml [client.world] and [client.hud] (24, shared/server_rules.hpp rules::Rule); 0: the game as it is.
    std::uint32_t serverRules{};
    std::uint32_t serverRulesReserved{};
    /// Orders of the server's scripts for this player (26, shared/player_orders.hpp).
    std::uint32_t control{};           ///< orders::Control
    std::uint32_t engineSerial{};      ///< player.engine: once per serial while engineStamp is fresh
    std::uint64_t engineStamp{};
    std::uint32_t engineOn{};
    std::uint32_t peerPoseCount{};
    orders::KeepOut keepOut{};  ///< the game parks nothing of its own there
    struct PeerPose {
        std::uint64_t entity{};        ///< the other player's network entity
        orders::Pose pose{};
        std::uint32_t reserved{};
    };
    std::array<PeerPose, 32> peerPoses{};
    orders::Loadouts loadouts{};
};

/// The pieces for the replica of network entity `entity` (false when the server lists none for it).
inline bool peerPiecesOf(const PresentationRecord &r, std::uint64_t entity, look::Pieces &out) {
    out = {};
    if (!entity) return false;
    for (const auto &o : r.peerPieces)
        if (o.session && o.entity == entity && !o.pieces.empty()) {
            out = o.pieces;
            return true;
        }
    return false;
}

/// The outfit for the replica of network entity `entity` (model and outfit; false when the server lists none for it).
inline bool peerOutfitOf(const PresentationRecord &r, std::uint64_t entity, std::uint64_t &model, std::uint32_t &outfit) {
    model = 0;
    outfit = 0;
    if (!entity) return false;
    for (const auto &o : r.peerOutfits)
        if (o.session && o.entity == entity && o.outfit && o.model) {
            model = o.model;
            outfit = o.outfit;
            return true;
        }
    return false;
}

/// The body for the replica of network entity `entity` (all 0 when the server lists none for it).
inline bool peerBodyOf(const PresentationRecord &r, std::uint64_t entity, look::Shape &out) {
    out = {};
    if (!entity) return false;
    for (const auto &b : r.peerBodies)
        if (b.session && b.entity == entity) {
            out.fat = b.fat;
            out.muscle = b.muscle;
            out.d = b.detail;
            return true;
        }
    return false;
}
inline bool peerBodyOf(const PresentationRecord &r, std::uint64_t entity, int &fat, int &muscle) {
    look::Shape s;
    const bool found = peerBodyOf(r, entity, s);
    fat = s.fat;
    muscle = s.muscle;
    return found;
}
/// The look's own shape (online.look).
inline look::Shape lookShapeOf(const PresentationRecord &r) {
    look::Shape s;
    s.fat = r.lookFat;
    s.muscle = r.lookMuscle;
    s.d = r.lookDetail;
    return s;
}

/// The body shape ranges (online.creator clamps to them; the client drops anything outside).
inline constexpr int bodyFatMin = -100, bodyFatMax = 100, bodyMuscleMin = -40, bodyMuscleMax = 100;

/// A race time as the race HUD shows it: minutes, seconds and hundredths ("01:23.45").
inline void formatRaceTime(char (&out)[16], std::uint64_t ms) {
    std::snprintf(out, sizeof(out), "%02llu:%02llu.%02llu", (unsigned long long)(ms / 60000 % 100), (unsigned long long)(ms / 1000 % 60),
                  (unsigned long long)(ms / 10 % 100));
}

}  // namespace sixm
