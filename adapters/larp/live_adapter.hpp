#pragma once
#include "shared/sample_time.hpp"
#include "adapters/mock/marker.hpp"
#include "shared/player_options.hpp"
#include "remote_placement.hpp"
#include "vehicle_client.hpp"
#include "hover_records.hpp"
#include "peer_models.hpp"
#include "spawn_offer.hpp"
#include "death_screen.hpp"
#include "resume_plan.hpp"
#include "gameplay_observation.hpp"
#include "downed_policy.hpp"
#include "combat_observation.hpp"
#include "weapon_observation.hpp"
#include "player_state_channel.hpp"
#include "power_records.hpp"
#include "power_move_records.hpp"
#include "hex_records.hpp"
#include "wallet_observation.hpp"
#include "wallet_sync.hpp"
#include "robbery_channel.hpp"
#include "robbery_world_channel.hpp"
#include "protocol/codec.hpp"
#include "shared/spawn_pose.hpp"
#include "shared/relocation.hpp"
#include "shared/prewarm.hpp"
#include "shared/self_sync.hpp"
#include "shared/presentation.hpp"
#include <cstring>
#include <iomanip>
#include <iostream>
#include <msix/runtime/sdk/consumer.hpp>

namespace sixm::larp {
msix::rt::Provider loadPinnedProvider(std::string_view hex);
// Retain the baseline marker presentation in client memory. No game entity capability.
class LiveAdapter final : public MarkerAdapter {
    DWORD pid;
    HANDLE process{};
    msix::rt::ConsumerCallbacks callbacks;
    msix::rt::Provider provider;
    const ObservationApi *api{};
    const GameplayObservationApi *gameplayApi{};
    const VehicleSeatObservationApi *vehicleSeats{};
    Id joinedAt{}, lastEpoch{}, lastSeq{}, lastStamp{};
    ObservationRecord previous{};
    uint32_t closedThrough{};
    Motion movement{};
    bool tracking{};
    bool spatial;
    std::optional<PlacementConfig> placement;
    RecordChannel<PresentationRecord> presentationChannel;
    PresentationRecord::Hud hud{};
    bool hudEnabled{};
    Presentation presentation;
    bool presentationOpen{};
    Id presentationStamp{};
    Id nextHealthReport{};
    RecordChannel<RemotePlacement> placementChannel;     // V7: for a game module of 0.2.42 or older
    RecordChannel<RemotePlacementV8> placementV8Channel; // smooth sync (0.2.43): every presentation pass
    // Each remote's presented velocity (world units per second) and when it was presented (QPC us), from presentMoving.
    std::map<Handle, std::pair<Velocity, std::uint64_t>> presentedMotion;
    std::uint64_t pedsPublishedUs{};
    bool frameMatches{}, vehicleTrial{};
    LiveVehicles ownedCars;
    std::uint64_t vehiclesPublishedUs{}, looksPublishedUs{};
    Id nextLookReport{};
    RemoteInterestChannel interestChannel;
    std::map<Handle, RemoteIdentity> membership;
    std::map<Handle, JumpCue> jumps;
    PeerModels peerModels;
    Id modelActivation{}, nextModelPoll{};
    bool runtimeRespawn{}, sawAlive{};
    std::string lastModelReport;
    PeerModelPolicy peerModelPolicy;
    Id lastLocalJump{}, nextVehiclePoll{};
    std::optional<LocalVehicleObservation> lastLocalVehicle;
    std::optional<VehicleSeatObservation> lastSeat;
    // SixM Online combat (combat_observation.hpp): the game module's hits and wanted level -> player commands.
    std::optional<RecordChannel<CombatObservation>> combatChannel;
    Id nextCombatOpen{};
    std::optional<RecordChannel<WalletObservation>> walletChannel;  // [economy] game_wallet (wallet_host.inl)
    Id nextWalletOpen{};
    WalletReports walletReports;
    SpendReports spendReports;  // game_wallet = "sync": "wallet-spend <run> <total>" (wallet_sync.hpp)
    CombatReports combatReports;
    // 0.2.43 shared robberies (robbery_channel.hpp): the robbery site the game module sees -> "rob-site"; the server's
    // robberies near this player -> the game module (alarm, calm, reset).
    std::optional<RecordChannel<RobberyObservation>> robberyChannel;
    Id nextRobberyOpen{};
    RecordChannel<RobberyDirectiveV1> robberyDirectiveChannel;
    bool robberyDirectiveOpen{};
    RobberyReports robberyReports;
    // 0.2.43 shared robbery world state (robbery_world_channel.hpp): robbery.world / robbery.site -> the game module; its
    // fixture changes -> "robbery-fixture". Only with robberyWorldCapability (enableRobberyWorld).
    RobberyWorldClient robberyWorld;
    RecordChannel<RobberyWorldV1> robberyWorldChannel;
    std::optional<RecordChannel<RobberyFixtureObservationV1>> robberyFixtureChannel;
    std::unique_ptr<RobberyWorldV1> robberyWorldRecord{std::make_unique<RobberyWorldV1>()};
    std::unique_ptr<RobberyFixtureObservationV1> robberyFixtureRecord{std::make_unique<RobberyFixtureObservationV1>()};
    bool robberyWorldOpen{}, robberyWorldOn{};
    Id nextRobberyFixtureOpen{};
    std::uint32_t robberyWorldRevision{~0u};
    std::uint64_t robberyWorldStamp{};
    // 0.2.43 weapon sync (weapon_observation.hpp): the local player's weapon from the game module, other players' to it.
    // Smooth sync B (observation_wire.hpp ObservationRecordV2): the game module's per-frame reading of the local player.
    std::optional<RecordChannel<ObservationRecordV2>> motionChannel;
    Id nextMotionOpen{};
    std::uint64_t lastMotionSequence{};
    std::optional<RecordChannel<WeaponObservation>> weaponChannel;
    Id nextWeaponOpen{};
    WeaponReports weaponReports;
    RecordChannel<RemoteWeaponsV1> remoteWeaponsChannel;
    bool remoteWeaponsOpen{};
    // Skyhook (hover_records.hpp): what the server told about rockets, to the game module; the rider's own asks from it.
    RecordChannel<HoverEventsV1> hoverEventsChannel;
    bool hoverEventsOpen{};
    HoverEventsV1 hoverEvents{};
    std::optional<RecordChannel<HoverAsksV1>> hoverAsksChannel;
    Id nextHoverOpen{};
    HoverAsksV1 hoverAsks{};
    HoverRingReader<HoverAsksV1> hoverReader;
    void hoverPlace(HoverEvent &e, const hover::Vec &at, float heading = 0, float pitch = 0) const {
        constexpr double rad = std::numbers::pi / 180.;
        const auto n = placement->native({float(at.x), float(at.y), heading, float(at.z)});
        e.x = n.x, e.y = n.y, e.z = n.z, e.yaw = n.radians, e.pitch = float(pitch * rad);
    }
    void addHover(HoverEvent e) {
        if (!hoverEventsOpen || !previous.epoch) return;
        e.received = GetTickCount64();
        hoverEvents.epoch = previous.epoch;
        hoverEvents.stamp = e.received;
        hoverEvents.add(e);
        (void)hoverEventsChannel.transfer(hoverEvents, true);
    }
    // 0.2.44 player states (player_state_channel.hpp): the local player's from the game module, other players' to it.
    std::optional<RecordChannel<PlayerStateObservation>> stateChannel;
    std::optional<RecordChannel<injury::Observation>> injuryChannel;
    std::uint64_t nextInjuryOpen{}, lastInjurySent{}, awaitFreshVitals{}, lastRecovery{};
    bool observedDown{};
    Id nextStateOpen{};
    StateReports stateReports;
    RecordChannel<RemoteStatesV1> remoteStatesChannel;
    bool remoteStatesOpen{};
    struct ShownState { PlayerState state{}; std::uint32_t epoch{}; std::uint64_t received{}; };
    std::map<Handle, ShownState> remoteStates;
    std::uint32_t stateEpochs{};
    // Powers (power_records.hpp): the local player's from the game module, the server's grant and other players' to it.
    std::optional<RecordChannel<PowerObservation>> powerChannel;
    Id nextPowerOpen{};
    PowerReports powerReports;
    RecordChannel<RemotePowersV1> remotePowersChannel;
    bool remotePowersOpen{};
    struct ShownPower { PowerState state{}; std::uint32_t epoch{}; std::uint64_t received{}; PowerAim aim{}; std::uint32_t aims{}; };
    std::map<Handle, ShownPower> remotePowers;
    std::uint32_t powerEpochs{};
    power::ClientGrant powerGrant{};
    // Super strength (power_move_records.hpp): what the server told, to the game module; the player's moves from it.
    RecordChannel<PowerMovesV1> powerMovesChannel;
    bool powerMovesOpen{};
    PowerMovesV1 powerMoves{};
    std::uint32_t powerMovesSent{};
    std::uint64_t powerMovesEpoch{};
    std::optional<RecordChannel<PowerMoveAsksV1>> powerAsksChannel;
    Id nextAsksOpen{};
    PowerMoveAsksV1 powerAsks{};
    PowerAskReader powerAskReader;
    // The hexlord's powers (hex_records.hpp): the player's asks from the game module; what happened and what stands to it.
    std::optional<RecordChannel<HexAsksV1>> hexAsksChannel;
    Id nextHexOpen{};
    HexAsksV1 hexAsks{};
    HexAskReader hexAskReader;
    RecordChannel<HexEventsV1> hexEventsChannel;
    RecordChannel<HexShownV1> hexShownChannel;
    bool hexOpen{};
    HexEventsV1 hexEvents{};
    std::uint32_t hexEventsSent{};
    std::uint64_t hexEventsEpoch{}, hexEnergyAt{};
    struct HexStanding { hex::Shown s; std::uint64_t since{}, until{}; };
    std::map<std::uint64_t, HexStanding> hexThings;
    std::array<std::uint64_t, hex::spells> hexReadyAt{};
    float hexEnergy{hex::energyMost};
    void addHex(HexEvent e) {
        e.received = GetTickCount64();
        hexEvents.add(e);
        publishHexEvents();
    }
    void publishHexEvents() noexcept {
        if (!hexOpen || (hexEvents.last == hexEventsSent && hexEvents.epoch == hexEventsEpoch)) return;
        hexEvents.stamp = GetTickCount64();
        if (!hexEventsChannel.transfer(hexEvents, true)) return;
        hexEventsSent = hexEvents.last;
        hexEventsEpoch = hexEvents.epoch;
    }
    /// All that stands now, every time: a game module that starts late draws it as it is.
    void publishHex(std::uint64_t epoch) noexcept {
        if (!hexOpen) return;
        const auto now = GetTickCount64();
        HexShownV1 out{};
        out.epoch = epoch;
        out.stamp = now;
        out.glow = powerGrant.glow;
        if (frameMatches) {
            const double scale = std::max(placement->scale, 0.001);
            out.powers = powerGrant.powers & power::hexPowers;
            out.energy = hexEnergy, out.energyAt = hexEnergyAt, out.readyAt = hexReadyAt;
            for (auto it = hexThings.begin(); it != hexThings.end();) {
                const auto &[s, since, until] = it->second;
                if (until && now > until + 1500) { it = hexThings.erase(it); continue; }  // its end should have been told
                ++it;
                if (out.count == out.things.size() || out.memberCount + s.members.size() > out.members.size()) continue;
                auto &to = out.things[out.count++];
                to.id = s.id, to.actor = s.actor, to.since = since, to.until = until, to.glow = s.glow;
                to.kind = std::uint8_t(s.kind), to.mine = s.actor == selfEntity, to.ask = to.mine ? s.serial : 0;
                nativeSpot({s.x, s.y, s.yaw, s.z}, to.x, to.y, to.z, to.heading);
                float none{};
                nativeSpot({s.tx, s.ty, 0, s.tz}, to.tx, to.ty, to.tz, none);
                to.radius = float(s.radius / scale), to.share = s.share;
                to.first = out.memberCount, to.members = std::uint8_t(s.members.size());
                for (const auto m : s.members) out.members[out.memberCount++] = m;
            }
        }
        hexShownChannel.transfer(out, true);
        hexEvents.epoch = epoch;
        publishHexEvents();
    }
    void nativeSpot(Pose p, float &x, float &y, float &z, float &heading) const {
        const auto n = placement->native(p);
        x = n.x, y = n.y, z = n.z, heading = n.radians;
    }
    void addMove(PowerMoveEvent e) {
        e.received = GetTickCount64();
        powerMoves.add(e);
        publishMoves();
    }
    void publishMoves() noexcept {
        if (!powerMovesOpen || (powerMoves.last == powerMovesSent && powerMoves.epoch == powerMovesEpoch)) return;
        powerMoves.stamp = GetTickCount64();
        if (!powerMovesChannel.transfer(powerMoves, true)) return;
        powerMovesSent = powerMoves.last;
        powerMovesEpoch = powerMoves.epoch;
    }
    Id selfEntity{};
    // 0.2.44 (report: every body change of the creator released and made again every other player's replica): a
    // change of character or interval in the same game session (a body change, a respawn, a pause, a loading screen)
    // holds the world and every replica for up to worldHoldMs instead of losing them. The game module keeps its leases
    // as long (RemoteReservations). Back in time: nothing was released; past it, or a new game session: as before.
    static constexpr Id worldHoldMs = 30000;
    Id worldHeldSince{};
    struct ShownWeapon { WeaponState state{}; std::uint32_t epoch{}; };
    std::map<Handle, ShownWeapon> remoteWeapons;
    std::uint32_t weaponEpochs{};
    /// Reads the game module's record (opened when the game module has created it).
    void readWeapon(Id now) {
        if (!weaponChannel && now >= nextWeaponOpen) {
            nextWeaponOpen = now + 2000;
            weaponChannel.emplace();
            if (!weaponChannel->open(pid, false)) weaponChannel.reset();
        }
        if (!weaponChannel) return;
        WeaponObservation rec{};
        if (weaponChannel->transfer(rec, false)) weaponReports.take(rec, pid, previous.epoch, previous.interval, now);
    }

    void recordSeat(VehicleSeatObservation s) {
        if (lastSeat && lastSeat->state==s.state && lastSeat->model==s.model &&
            lastSeat->seat==s.seat && lastSeat->passengers==s.passengers) return;
        lastSeat=s;
        using State=VehicleSeatObservation::State;
        const char *state=s.state==State::onFoot ? "on_foot" : s.state==State::occupied ? "occupied" : "unknown";
        std::cout << "{\"event\":\"local_vehicle_seat\",\"epoch\":" << previous.epoch
                  << ",\"interval\":" << previous.interval << ",\"state\":\"" << state << "\",\"native_seat\":";
        if (s.seat!=VehicleSeatObservation::unknownSeat) std::cout << s.seat;
        else std::cout << "null";
        std::cout << ",\"passengers_max\":";
        if (s.passengers>=0) std::cout << s.passengers;
        else std::cout << "null";
        std::cout << ",\"model_key\":";
        if (s.model) std::cout << "\"0x" << std::hex << s.model << std::dec << "\"";
        else std::cout << "null";
        std::cout << "}\n";
    }

    void observeLocalVehicle(Id now) {
        if (!tracking || !gameplayApi || now < nextVehiclePoll) return;
        nextVehiclePoll = now + 1000;
        if (vehicleSeats) {
            VehicleSeatObservation seat{};
            if (!vehicleSeats->read(pid,previous.epoch,previous.interval,joinedAt,&seat)) seat={};
            recordSeat(seat);
        }
        GameplayObservation sample{};
        auto observation = gameplayApi->read(pid, &sample)
            ? localVehicleObservation(sample, previous.epoch, previous.interval, joinedAt, now) : std::nullopt;
        if (observation == lastLocalVehicle) return;
        lastLocalVehicle = observation;
        std::cout << "{\"event\":\"local_vehicle_observation\",\"epoch\":" << previous.epoch
                  << ",\"interval\":" << previous.interval << ",\"occupied\":"
                  << (observation ? (observation->occupied ? "true" : "false") : "null") << ",\"model_key\":";
        if (observation && observation->model)
            std::cout << "\"0x" << std::hex << observation->model << std::dec << "\"";
        else std::cout << "null";
        std::cout << "}\n";
    }
    std::map<Handle, std::pair<std::string, Id>> playerNames;
    unsigned tagRange, showIds;
    WorldSettings environment{};
    bool requireSpawn{};
    Id spawnSession{}, suspendedSelection{};
    SpawnOffer offer{};
    Id offerAt{};  ///< when it came
    SpawnPlacement pending{};
    HANDLE placementPermit{};
    RecordChannel<SpawnPlacement> spawnRequests;
    RecordChannel<SpawnGuide> spawnGuides;
    Id nextGuide{};
    RecordChannel<SpawnReceipt> spawnReceipts;
    std::optional<Pose> checkedSpawn;
    Pose authorityPose{};
    Id authorityStamp{};
    relocation::Watch relocationWatch;  // 0.2.41.3: the game far from the server's position (relocationReport)
    // 0.2.42 desync: the game's recent positions for the lag-matched comparison with the server's (shared/self_sync.hpp),
    // the round trip it is matched by, and the "self_sync" counters.
    selfsync::History selfHistory;
    selfsync::Stats selfStats;
    long roundTripMs{-1};
    float motionLimit{1};  // 0.2.42: the longest intent the server takes (fastMotionCapability: fastMotionLimit)
    /// The server's position of the player against the game's: convergeStationary while standing, convergeMoving
    /// (0.2.42) while moving; both counted.
    void steerAuthority(Pose observed) {
        const bool moving = std::hypot(movement.dx, movement.dy, movement.dz) > .005f;
        if (!moving) convergeStationary(movement, observed, authorityPose);
        const auto error = selfsync::lagMatched(selfHistory, authorityPose, authorityStamp, roundTripMs, spatial);
        if (!error) {
            ++selfStats.unmatched;
            return;
        }
        selfStats.sample(error->length(), moving);
        if (moving && selfsync::convergeMoving(movement, *error, motionLimit)) ++selfStats.corrected;
    }
    // C016: the character was admitted and then stopped being observed in this game session (pause menu,
    // loading screen, fade, death). It comes back where it is: the server accepts that within
    // withinResume() of where it last was. After two refusals the first-spawn guide applies again.
    Id resumeEpoch{}, resumeSelection{};
    ResumePlan resumePlan;  // owner's live test: a refused resume is asked again, then placed back, never the marina first
    unsigned admitDeclines{};  // SixM Online: refusals of a current-location entry before the walk-in guide applies
    bool confirmSpawn(Id now) {
        if (checkedSpawn) return true;
        if (offer.selection!=modelActivation || !spawnSession || !placement) return false;
        if (resumeEpoch && resumeEpoch==previous.epoch && resumeSelection==modelActivation && resumePlan.resuming() &&
            tracking && previous.interval && now>=previous.captureMs && now-previous.captureMs<=600) {
            auto p=placement->server(previous.x,previous.y,previous.z,previous.heading);
            checkedSpawn=p;
            movement={0,0,p.heading};
            std::cout << "{\"event\":\"runtime_resume_observed\",\"selection\":" << modelActivation <<
                ",\"sequence\":" << previous.sequence << ",\"x\":" << p.x << ",\"y\":" << p.y <<
                ",\"z\":" << p.z << ",\"heading\":" << p.heading << "}\n";
            return true;
        }
        // SixM Online: the server lets this character enter where it stands (within its admission area).
        // Not when the target is the character's own spawn (home): then the player is always placed there
        // (report 2026-12-12: joining within 300 m of home kept the save's position instead).
        if (!resumePlan.anchoring() && offer.admitRadius > 0 && !offer.placeAnywhere && admitDeclines < 2 && !pending.session && tracking && previous.interval &&
            now >= previous.captureMs && now - previous.captureMs <= 600) {
            auto p=placement->server(previous.x,previous.y,previous.z,previous.heading);
            if (withinAdmission(p, offer.target, offer.admitRadius)) {
                checkedSpawn=p;
                movement={0,0,p.heading};
                std::cout << "{\"event\":\"runtime_current_admission\",\"selection\":" << offer.selection <<
                    ",\"sequence\":" << previous.sequence << ",\"from_spawn_m\":" <<
                    std::ceil(std::hypot(p.x-offer.target.x,p.y-offer.target.y)) << "}\n";
                return true;
            }
        }
        if (!pending.session) {
            if (now < nextPlacement) return false;  // C016: a retry waits a moment
            // Owner's live test: after a refused resume, back where the server last had the player (ResumePlan's anchor),
            // placed as a far spawn (the area loaded, collision checked); else the offer's target as before.
            const bool anchored = resumePlan.anchoring();
            const Pose target = anchored ? *resumePlan.anchor() : offer.target;
            SpawnPlacement request{spawnSession,modelActivation,previous.epoch,now,previous.interval,previous.character,placement->native(target)};
            // SixM Online: a far spawn the server allows (home, respawn point) is placed after the area loads.
            request.farPlacement = offer.placeAnywhere || anchored ? 1 : 0; // Check destination collision even if already close.
            if (!request.farPlacement && !request.withinLoadedArea(previous)) {
                if(now>=nextGuide) {
                    SpawnGuide guide{request};
                    if(spawnGuides.transfer(guide,true)) {
                        const auto& p=request.target;
                        auto distance=std::hypot(previous.x-p.x,previous.y-p.y,previous.z-p.z);
                        std::cout << "{\"event\":\"spawn_approach\",\"distance_m\":" << std::ceil(distance) << "}" << std::endl;
                    }
                    nextGuide=now+750;
                }
                return false;
            }
            placementPermit=CreateEventW(nullptr,TRUE,TRUE,request.permitName(pid).c_str());
            if (!placementPermit) throw std::runtime_error("Cannot arm local spawn placement");
            if (!spawnRequests.transfer(request,true)) {
                withdrawPlacement();
                return false;
            }
            pending=request;
            stoodBefore=previous;
            answeredAt=0;
            pendingSeenAt=0;
            receiptSeen=0;
        }
        // The game answers "pending" while it loads a far destination or waits for a cutscene after a save loads
        // (test 2026-12-14: a 30 s intro cutscene used up the 35 s and the join failed). Each such answer
        // restarts the reply window, up to SpawnPlacement::farLimitMs in all. A pending receipt can remain in shared
        // memory after a streaming job stops ticking: then the window runs out as before.
        SpawnReceipt receipt{};
        const bool answered = spawnReceipts.transfer(receipt,false) && receipt.matches(pending);
        if (answered && receipt.pending && pending.farPlacement && receiptSeen != receipt.sequence + 1) {
            receiptSeen = receipt.sequence + 1;
            pendingSeenAt = now;
        }
        const Id since = std::max<Id>(pending.timestamp, pendingSeenAt);
        if (!answered || receipt.pending || previous.sequence <= receipt.sequence) stoodBefore = previous;
        else if (!answeredAt) answeredAt = now;
        if (now < pending.timestamp || now - since > pending.replyWindow() || (pending.farPlacement && pending.farExpired(now)))
            return placementFailed("no_readback", "No fresh matching game readback after local spawn placement");
        if (answered) {
            if (receipt.pending) { farWatch = {}; return false; }  // still streaming
            if (!receipt.submitted) return placementFailed("declined", "Title declined local spawn placement");
            if (previous.epoch==pending.epoch && previous.interval==pending.interval && previous.character==pending.character &&
                previous.sequence>receipt.sequence) {
                auto p=placement->server(previous.x,previous.y,previous.z,previous.heading);
                const bool anchored = resumePlan.anchoring();
                const Pose place = anchored ? *resumePlan.anchor() : offer.target;
                if (const auto at = placedPose(p, place, pending.farPlacement != 0, receipt.seenThere == SpawnReceipt::seenMark,
                        placement->server(stoodBefore.x, stoodBefore.y, stoodBefore.z, stoodBefore.heading),
                        previous.captureMs > since ? previous.captureMs - since : 0,
                        previous.captureMs > answeredAt ? previous.captureMs - answeredAt : 0)) {
                    placementFailures=0;
                    checkedSpawn=*at;
                    withdrawPlacement();
                    movement={0,0,p.heading};
                    std::cout << "{\"event\":\"" << (anchored ? "runtime_anchor_observed" : "runtime_spawn_observed") << "\",\"selection\":" << offer.selection <<
                        ",\"sequence\":" << previous.sequence << ",\"x\":" << p.x << ",\"y\":" << p.y <<
                        ",\"z\":" << p.z << ",\"heading\":" << p.heading <<
                        ",\"from_place_m\":" << std::round(std::hypot(p.x - place.x, p.y - place.y) * 10) / 10 << "}\n";
                    return true;
                }
                if (farWatch.stalled(pending, previous, now, placementFailures))
                    return placementFailed("far_pose_unchanged", "The game did not reach the shared spawn");
            }
        }
        return false;
    }
    // C016: a placement the game declined or did not confirm (a stutter, a cutscene, a menu) is tried again
    // from a fresh observation; only the third failure in a row ends the session.
    FarSpawnWatch farWatch{};
    unsigned placementFailures{};
    Id pendingSeenAt{};  ///< when the game last answered "pending" for the current far placement
    Id answeredAt{};     ///< when the first reading after the current placement's answer was looked at
    ObservationRecord stoodBefore{};  ///< the last reading before that answer
    Id receiptSeen{};    ///< that answer's sequence + 1 (a stale answer left in shared memory does not count twice)
    Id nextPlacement{};
    void withdrawPlacement() noexcept {
        farWatch = {};
        if (placementPermit) {
            ResetEvent(placementPermit);
            CloseHandle(placementPermit);
            placementPermit=nullptr;
        }
        pending={};
    }
    bool placementFailed(const char *reason, const char *fatal) {
        withdrawPlacement();
        if (++placementFailures >= 3) throw std::runtime_error(fatal);
        nextPlacement = GetTickCount64() + 1000;
        std::cout << "{\"event\":\"spawn_placement_retry\",\"reason\":\"" << reason << "\",\"attempt\":" << placementFailures << "}\n";
        return false;
    }
    void publishInterest() noexcept { publishRemotes(true); }
    /// `membershipToo`: the RemoteInterest and V7 records as well (each input tick and membership change, as before);
    /// false: only the V8 record (every presentation pass, replicasPresented).
    void publishRemotes(bool membershipToo) noexcept {
        RemoteInterest snapshot{};
        snapshot.epoch = previous.epoch;
        snapshot.interval = tracking ? previous.interval : 0;
        snapshot.timestamp = GetTickCount64();
        RemotePlacementV8 out{};
        if (placement && frameMatches) {
            out.model=placement->model;
            out.tagRange=tagRange;
            out.showIds=showIds;
            out.environment=environment;
        }
        // 0.2.44: while the observation is suspended (a world held through a body change) no member is published, as
        // after a world loss; the game module keeps its leases through the gap (RemoteReservations::leaseGraceMs).
        for (const auto& [key,id] : membership) {
            if (!snapshot.interval) break;
            if (snapshot.count == snapshot.visible.size()) break;
            const auto model = peerModels.presentationModel(id.entity, id.generation, peerModelPolicy, snapshot.timestamp);
            if (!model) continue;
            const size_t i = snapshot.count;
            if (!out.model) {
                snapshot.visible[snapshot.count++] = id;
                continue;
            }
            const auto found = bindings().find(key);
            if (found == bindings().end() ||
                !out.appendPose(snapshot, id, placement->native(found->second))) continue;
            if (auto name=playerNames.find(key); name!=playerNames.end()) {
                out.players[i] = name->second.second;
                std::copy(name->second.first.begin(), name->second.first.end(), out.names[i].begin());
            }
            if (auto cue=jumps.find(key); cue!=jumps.end()) out.jumps[i]=cue->second;
            out.models[i]=*model;
            if (auto m=presentedMotion.find(key); m!=presentedMotion.end()) {
                Vec3f v{}; float yawRate{};
                placement->nativeMotion(m->second.first.x,m->second.first.y,m->second.first.z,0,v.x,v.y,v.z,yawRate);
                // A velocity the game would refuse makes the whole record invalid: such a remote is shown unled.
                if (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) &&
                    std::hypot(v.x,v.y,v.z)<=RemotePlacementV8::maxSpeed) {
                    out.velocities[i]=v;
                    out.poseUs[i]=m->second.second;
                }
            }
        }
        if (membershipToo) interestChannel.transfer(snapshot, true);
        if (placement && remoteWeaponsOpen) publishWeapons(snapshot);
        if (placement && remoteStatesOpen) publishStates(snapshot);
        if (placement && remotePowersOpen) publishPowers(snapshot);
        if (placement) {
            if (frameMatches) out.interest=snapshot;
            if (membershipToo) {
                RemotePlacement v7=out;
                placementChannel.transfer(v7,true);
            }
            placementV8Channel.transfer(out,true);
        }
    }
    /// 0.2.43: other players' weapon states for the game module, the aim turned into the game's frame (RemoteWeaponsV1).
    void publishWeapons(const RemoteInterest &snapshot) noexcept {
        RemoteWeaponsV1 out{};
        out.epoch = snapshot.epoch;
        out.interval = snapshot.interval;
        out.stamp = GetTickCount64();
        if (frameMatches)
            for (const auto &[key, id] : membership) {
                if (out.count == out.slots.size()) break;
                const auto shown = remoteWeapons.find(key);
                if (shown == remoteWeapons.end()) continue;
                const auto &w = shown->second.state;
                auto &slot = out.slots[out.count];
                slot.entity = id.entity;
                slot.generation = id.generation;
                slot.epoch = shown->second.epoch;
                slot.weapon = w.weapon;
                slot.flags = w.flags;
                slot.shots = w.shots;
                slot.reloads = w.reloads;
                slot.aimsAtViewer = w.has(WeaponState::aimsAtPlayer) ? 1 : 0;
                // The frame transform is a rotation about the vertical and one scale: pitch is unchanged, yaw turns, and
                // distances divide by the scale.
                const auto n = placement->native({0, 0, weapon::yawFromWire(w.aimYaw), 0});
                slot.aimYaw = std::isfinite(n.radians) ? n.radians : 0.f;
                slot.aimPitch = weapon::pitchFromWire(w.aimPitch) * 3.14159265f / 180.f;
                slot.aimDist = float(weapon::distFromWire(w.aimDistDm) / std::max(placement->scale, 0.001));
                ++out.count;
            }
        remoteWeaponsChannel.transfer(out, true);
    }
    /// 0.2.44: other players' states for the game module, offsets and rotations in the game's frame (RemoteStatesV1).
    void publishStates(const RemoteInterest &snapshot) noexcept {
        RemoteStatesV1 out{};
        out.epoch = snapshot.epoch;
        out.interval = snapshot.interval;
        out.stamp = GetTickCount64();
        out.self = selfEntity;
        const double scale = std::max(placement->scale, 0.001);
        if (frameMatches)
            for (const auto &[key, id] : membership) {
                if (out.count == out.slots.size()) break;
                const auto shown = remoteStates.find(key);
                if (shown == remoteStates.end()) continue;
                const auto &st = shown->second.state;
                auto &slot = out.slots[out.count];
                slot.entity = id.entity;
                slot.generation = id.generation;
                slot.epoch = shown->second.epoch;
                slot.elapsedMs = st.elapsedMs;
                slot.received = shown->second.received;
                slot.posture = st.posture;
                slot.flags = st.flags;
                slot.serial = st.serial;
                slot.arg = st.arg;
                slot.link = st.link;
                slot.linkRole = st.linkRole;
                slot.linkKind = st.linkKind;
                for (int i = 0; i < 3; ++i) {
                    slot.offset[i] = float(double(pstate::metres(st.offset[i])) / scale);  // the body frame turns with the body
                    slot.rotation[i] = pstate::degrees(st.rotation[i]) * 3.14159265f / 180.f;
                }
                if (const auto found = bindings().find(key); found != bindings().end()) {
                    const auto n = placement->native(found->second);
                    slot.heading = std::isfinite(n.radians) ? n.radians : 0.f;
                }
                ++out.count;
            }
        remoteStatesChannel.transfer(out, true);
    }
    /// What the server granted this player and what other players do with their powers, for the game module.
    void publishPowers(const RemoteInterest &snapshot) noexcept {
        RemotePowersV1 out{};
        out.epoch = snapshot.epoch;
        out.interval = snapshot.interval;
        out.stamp = GetTickCount64();
        if (frameMatches) {
            const double scale = std::max(placement->scale, 0.001);
            out.rev = powerGrant.rev;
            out.powers = powerGrant.powers;
            out.look = powerGrant.look;
            out.flightSpeed = float(powerGrant.flightMps / scale);
            out.jumpHeight = float(powerGrant.jumpM / scale);
            for (const auto &[key, id] : membership) {
                if (out.count == out.slots.size()) break;
                const auto shown = remotePowers.find(key);
                if (shown == remotePowers.end()) continue;
                const auto &st = shown->second.state;
                auto &slot = out.slots[out.count++];
                slot = {id.entity, id.generation, shown->second.received, st.elapsedMs, shown->second.epoch, st.active, st.look, st.serial};
                if (!st.has(PowerState::beam) || !shown->second.aims) continue;
                const auto &aim = shown->second.aim;
                slot.aims = shown->second.aims;
                slot.aimHeading = float(placement->native({0, 0, aim.yawDeg(), 0}).radians);
                slot.aimPitch = aim.pitchDeg() * std::numbers::pi_v<float> / 180.f;
                slot.aimReach = float(aim.reachM() / scale);
            }
        }
        remotePowersChannel.transfer(out, true);
        powerMoves.epoch = snapshot.epoch;
        publishMoves();
        publishHex(snapshot.epoch);
    }
    /// The world and the replicas were held through a gap (worldHoldMs): let them go now, as a lost world.
    void releaseHeldWorld() {
        if (!worldHeldSince) return;
        worldHeldSince = 0;
        ownedCars.suspend();
        jumps.clear();
        playerNames.clear();
        membership.clear();
        presentedMotion.clear();
        remoteWeapons.clear();
        remoteStates.clear();
        remotePowers.clear();
        std::cout << "{\"event\":\"world_hold_expired\"}\n";
        loseWorld();
        publishInterest();
    }
    /// `hold` (0.2.44): the same game session went away for a moment (a body change, a respawn, a pause): the world and
    /// every replica are kept for worldHoldMs (releaseHeldWorld); false: lost now, as before.
    void suspend(bool hold = false) {
        const bool authorityKnown = authorityStamp != 0;  // the server's own pose of this player was heard
        if (!hold || !world()) {
            worldHeldSince = 0;
            ownedCars.suspend();
        }
        authorityStamp=0;
        if (tracking && requireSpawn && (pending.session || checkedSpawn)) {
            if (checkedSpawn) {  // admitted in this game session: it may come back where it is
                resumeEpoch=previous.epoch;
                resumeSelection=modelActivation;
                std::optional<Pose> anchor;
                if (authorityKnown) anchor = authorityPose;
                else if (placement && previous.interval) anchor = placement->server(previous.x,previous.y,previous.z,previous.heading);
                resumePlan.suspended(anchor);
            }
            suspendedSelection=modelActivation;
            withdrawPlacement();
            checkedSpawn.reset();
            lastModelReport.clear();
            nextModelPoll=0;
        }
        lastLocalVehicle.reset();
        selfHistory.clear();
        if (tracking && lastSeat) recordSeat({});
        lastSeat.reset();
        nextVehiclePoll = 0;
        jumps.clear();
        weaponReports.reset();
        stateReports.reset();
        powerReports.reset();
        const bool holding = hold && world();
        if (!holding) {
            playerNames.clear();
            membership.clear();
            presentedMotion.clear();
            remoteWeapons.clear();
            remoteStates.clear();
        remotePowers.clear();
        }
        if (tracking)
            std::cout << "{\"event\":\"observation_suspended\",\"sequence\":" << lastSeq << ",\"world_held\":"
                      << (holding ? "true" : "false") << "}\n";
        if (holding && !worldHeldSince) worldHeldSince = GetTickCount64();
        tracking = false;
        movement = {0, 0, movement.heading};
        if (!holding) loseWorld();
        publishInterest();
    }
    void accept(const ObservationRecord &r, Id now) {
        if (r.version != 1 || r.pid != pid || !r.sequence || !r.epoch || r.epoch < lastEpoch ||
            (r.epoch == lastEpoch && r.sequence <= lastSeq) || r.captureMs < joinedAt ||
            (r.interval && r.captureMs <= lastStamp) || r.captureMs < lastStamp || r.captureMs > now ||
            now - r.captureMs > 600)
            return;
        if (r.epoch != lastEpoch)
            closedThrough = 0;
        if (r.interval && r.interval <= closedThrough)
            return;
        if (!r.interval && previous.epoch == r.epoch)
            closedThrough = std::max(closedThrough, previous.interval);
        if (r.epoch == lastEpoch && r.interval && previous.epoch == r.epoch && r.interval < previous.interval)
            return;
        if (r.epoch != lastEpoch || r.interval != previous.interval || r.character != previous.character ||
            (r.captureMs - lastStamp > 1500 && sampleLeaseExpired(r.captureMs - lastStamp, pairCaptureEnabled(pid))))
            suspend(r.epoch == lastEpoch && lastEpoch != 0);  // 0.2.44: the same game session: held, not lost
        lastEpoch = r.epoch;
        lastSeq = r.sequence;
        lastStamp = r.captureMs;
        if (!r.interval || !r.character || !std::isfinite(r.x) || !std::isfinite(r.y) ||
            !std::isfinite(r.z) || !std::isfinite(r.heading) || std::abs(r.heading) > 180 ||
            std::abs(r.x) > 1e7 || std::abs(r.y) > 1e7 || std::abs(r.z) > 1e7) {
            suspend(true);  // 0.2.44: the game says the character is unavailable for now (a body change, a fade)
            return;
        }
        movement = {0, 0, float(r.heading)};
        if (tracking && r.captureMs > previous.captureMs + 600) ++selfStats.gaps;  // no movement sent for that time
        if (tracking && r.captureMs > previous.captureMs && r.captureMs - previous.captureMs <= 600) {
            // Server integrates unit input at 10 units/s. A new interval always starts at rest.
            double scale = 100.0 / double(r.captureMs - previous.captureMs);
            double dx = (r.x - previous.x) * scale, dy = (r.y - previous.y) * scale;
            double dz = spatial ? (r.z - previous.z) * scale : 0.0;
            if (requireSpawn && placement) {
                const double a=placement->yaw*std::numbers::pi/180;
                const double x=dx, y=dy;
                dx=placement->scale*(std::cos(a)*x+std::sin(a)*y);
                dy=placement->scale*(-std::sin(a)*x+std::cos(a)*y);
                dz*=placement->scale;
            }
            const double speed = std::hypot(dx, dy, dz);
            if (speed > motionLimit) ++selfStats.saturated;  // faster than the server follows (10 m/s, or the granted limit)
            double length = std::max(1.0, speed / motionLimit);
            movement = {float(dx / length), float(dy / length), float(r.heading), float(dz / length)};
        }
        if (requireSpawn && placement) {
            const auto p=placement->server(r.x,r.y,r.z,r.heading);
            movement.heading=p.heading;
            selfHistory.observed(p, now);
            if (tracking && checkedSpawn && authorityStamp && now-authorityStamp<=350)
                steerAuthority(p);
        }
        if (!tracking && !world())
            loadWorld();
        if (!tracking && worldHeldSince)
            std::cout << "{\"event\":\"world_hold_kept\",\"held_ms\":" << GetTickCount64() - worldHeldSince << ",\"replicas\":"
                      << membership.size() << "}\n";
        worldHeldSince = 0;
        tracking = true;
        previous = r;
        std::cout << std::setprecision(12) << "{\"event\":\"runtime_observation\",\"epoch\":" << r.epoch
                  << ",\"sequence\":" << r.sequence << ",\"receipt_clock_ms\":" << millis() << ",\"host_clock_ms\":" << now << ",\"capture_ms\":" << r.captureMs
                  << ",\"character\":" << r.character << ",\"interval\":" << r.interval
                  << ",\"world\":" << world() << ",\"x\":" << r.x << ",\"y\":" << r.y << ",\"z\":" << r.z
                  << ",\"heading\":" << r.heading << ",\"dx\":" << movement.dx << ",\"dy\":" << movement.dy
                  << ",\"dz\":" << movement.dz << "}\n";
    }
    std::optional<LocalObservation> readLocal() const override {
        // The common LocalObservation contract requires metres. Native distances are uncalibrated.
        return {};
    }

  public:
    /// A place of the server's world in the game's (client/arena_link.hpp). nullopt: the frame is not known yet.
    std::optional<NativePose> gameSpot(Pose p) const {
        if (!placement) return std::nullopt;
        const auto n = placement->native(p);
        return n.valid() ? std::optional(n) : std::nullopt;
    }
    std::string vehicleSeatReport() { return tracking && checkedSpawn ? ownedCars.occupancy(previous.epoch,previous.interval) : std::string{}; }
    /// 0.2.43: a "vehicle-look" command from the game's readbacks (LiveVehicles::lookReport), or "".
    std::string vehicleLookReport() {
        const auto now=GetTickCount64();
        if(!tracking || !checkedSpawn || now<nextLookReport) return {};
        nextLookReport=now+250;  // the game re-reads a car every 2 s at most: four checks a second are plenty
        return ownedCars.lookReport(previous.epoch,previous.interval,now);
    }
    void enableVehicleLooks(bool on) { ownedCars.enableLooks(on); }
    void setVehicleServerClock(std::optional<std::int64_t> serverMinusTick) { ownedCars.setServerClock(serverMinusTick); }
    void vehicleNotice(std::string_view text,Id self) { ownedCars.notice(text,self); }
    Handle createVehicle(const VehicleIdentity &id, const VehicleSample &s) override {
        if (!tracking || !checkedSpawn || !placement || !frameMatches) return {};
        return ownedCars.create(spawnSession,world(),id,placement->native(s.pose));
    }
    void presentVehicle(Handle h, const VehicleSample &s) override {
        if(!placement) return;
        Vec3f v{}; float yawRate{};
        placement->nativeMotion(s.motion.vx,s.motion.vy,s.motion.vz,s.motion.yawRate,v.x,v.y,v.z,yawRate);
        // Smooth sync C: pitch and roll as they are (the frame turns about the vertical only, so they do not change).
        ownedCars.move(h,placement->native(s.pose),v,yawRate,presentationMicros(),s.motion.pitch,s.motion.roll,s.flying,s.boosting,
                       s.hasHover ? std::optional(s.hover) : std::nullopt);
    }
    // 0.2.41.1: every presentation pass reaches the game at once (it was written only with the 20 Hz input tick, so the
    // game moved remote cars 20 times a second). At most every 4 ms.
    void vehiclesPresented() override {
        const auto now=presentationMicros();
        if(!tracking || now-vehiclesPublishedUs<4000) return;
        vehiclesPublishedUs=now;
        ownedCars.publish(previous.epoch,previous.interval);
        if(now-looksPublishedUs>=100000) {  // 0.2.43: the server's looks, checked ten times a second, written on change
            looksPublishedUs=now;
            ownedCars.publishLooks(previous.epoch,previous.interval);
        }
    }
    void retireVehicle(Handle h) noexcept override { ownedCars.retire(h); }
    void vehicleControl(Id, Handle h, bool active) override { ownedCars.control(h,active); }
    void vehicleFlight(Id entity, Handle h, std::uint8_t speed) override { ownedCars.flight(entity,h,speed); }
    void vehicleHover(Id entity, Handle h, std::uint8_t flags) override { ownedCars.hover(entity,h,flags); }
    void hoverLaunched(const hover::Launch &l) override {
        if (!placement || !frameMatches) return;
        HoverEvent e{};
        e.type = HoverEvent::launch;
        e.id = l.id, e.serial = l.serial, e.bike = l.bike, e.target = l.target, e.pod = l.pod;
        hoverPlace(e, l.at, l.heading, l.pitch);
        e.speed = float(l.speed / std::max(placement->scale, .001));
        addHover(e);
    }
    void hoverFlares(const hover::Decoy &d) override {
        if (!placement || !frameMatches) return;
        HoverEvent e{};
        e.type = HoverEvent::flares;
        e.bike = d.bike;
        hoverPlace(e, d.at);
        for (const Id id : d.fooled)
            if (e.count < e.ids.size()) e.ids[e.count++] = id;
        addHover(e);
    }
    void hoverEnded(const hover::End &d) override {
        if (!placement || !frameMatches) return;
        HoverEvent e{};
        e.type = HoverEvent::end;
        e.id = d.id, e.target = d.entity;
        if (d.entity) {  // the offset from that vehicle: turned, not moved
            float x{}, y{}, z{}, none{};
            placement->nativeMotion(float(d.at.x), float(d.at.y), float(d.at.z), 0, x, y, z, none);
            e.x = x, e.y = y, e.z = z;
        } else hoverPlace(e, d.at);
        for (const auto &h : d.hits)
            if (e.count < e.damage.size()) e.ids[e.count] = h.entity, e.damage[e.count++] = h.damage;
        addHover(e);
    }
    void hoverAmmo(const hover::Ammo &a) override {
        HoverEvent e{};
        e.type = HoverEvent::ammo;
        e.rockets = a.rockets, e.left = a.flares, e.reloadMs = a.reloadMs, e.cooldownMs = a.cooldownMs, e.lockM = a.lockM;
        addHover(e);
    }
    void hoverRefused(const hover::Refused &r) override {
        HoverEvent e{};
        e.type = HoverEvent::refused;
        e.serial = r.serial;
        addHover(e);
    }
    std::vector<hover::Ask> takeHoverAsks() override {
        std::vector<hover::Ask> out;
        const auto now = GetTickCount64();
        if (hoverEventsOpen && previous.epoch && hoverEvents.epoch != previous.epoch) {  // so the game has seen the ring before its first event
            hoverEvents.epoch = previous.epoch;
            hoverEvents.stamp = now;
            (void)hoverEventsChannel.transfer(hoverEvents, true);
        }
        if (!hoverAsksChannel && now >= nextHoverOpen) {
            nextHoverOpen = now + 2000;  // the game module creates it with its first record of the player
            hoverAsksChannel.emplace();
            if (!hoverAsksChannel->open(pid, false)) hoverAsksChannel.reset();
        }
        if (!hoverAsksChannel || !tracking || !placement || !frameMatches || !hoverAsksChannel->transfer(hoverAsks, false) ||
            hoverAsks.epoch != previous.epoch) return out;
        hoverReader.read(hoverAsks, [&](const HoverAskRecord &r) {
            constexpr double degrees = 180. / std::numbers::pi;
            const Pose p = placement->server(r.x, r.y, r.z, -r.yaw * degrees);
            hover::Ask a;
            a.kind = r.kind, a.serial = r.serial, a.bike = r.bike, a.pod = r.pod, a.target = r.target, a.ageMs = r.ageMs;
            a.at = {p.x, p.y, p.z}, a.heading = p.heading, a.pitch = float(r.pitch * degrees);
            if (a.kind >= hover::Ask::fire && a.kind <= hover::Ask::down && a.serial && a.at.finite() && std::isfinite(a.heading) && std::isfinite(a.pitch))
                out.push_back(a);
        });
        return out;
    }
    std::optional<VehicleSample> controlledVehicle(Id, Handle h, const VehicleSample &) override {
        if(!tracking || !checkedSpawn || !placement || !frameMatches) return {};
        return ownedCars.readDriver(h,previous.epoch,previous.interval,*placement);
    }
    void correctVehicle(Id, Handle h, const VehicleSample &s) override { if(placement) ownedCars.move(h,placement->native(s.pose),true); }
    std::optional<VehicleCondition> vehicleCondition(Id, Handle) override { return {}; }

    LiveAdapter(DWORD hostPid, std::string_view sha, bool sharedWorld, const std::string& config, unsigned range, bool ids, PeerModelPolicy modelPolicy, bool automaticSpawn, bool enableVehicleTrial=false)
        : MarkerAdapter(false), pid(hostPid), provider(loadPinnedProvider(sha)), spatial(sharedWorld), peerModelPolicy(modelPolicy), tagRange(range), showIds(ids) {
        requireSpawn=automaticSpawn;
        vehicleTrial=enableVehicleTrial;
        if (!config.empty()) placement=PlacementConfig::load(config);
    }
    Id spawnGrant(std::string_view text, Id entity) const { return checkedSpawn ? readSpawnGrant(text,entity,modelActivation) : 0; }
    void onSelfPose(Pose p) { authorityPose=p; authorityStamp=GetTickCount64(); }
    /// 0.2.42: the connection's smoothed round trip (client/rtt.hpp), for the lag-matched self comparison.
    void setRoundTrip(long ms) { roundTripMs=ms; }
    /// 0.2.42: fastMotionCapability negotiated: intents up to `units` x 10 m/s.
    void setMotionLimit(float units) { motionLimit=std::max(1.f, units); }
    void onSpawnOffer(std::string_view text, Id session, Id frame, Id epoch) {
        std::string why;
        auto parsed=readSpawnOffer(text,frame,epoch,&why);
        if (!parsed && !why.empty()) {  // never silent: a refused offer leaves the player at "joining"
            std::cout << "{\"event\":\"spawn_offer_refused\",\"why\":\"" << why << "\"}\n";
            std::cout.flush();
        }
        if (!requireSpawn || !parsed || !session || !parsed->replaces(offer)) return;
        spawnSession=session;
        if(offer.selection==parsed->selection && parsed->serial>offer.serial) resumeSelection=resumeEpoch=0;
        if(parsed->selection!=offer.selection || parsed->serial!=offer.serial) resumePlan.newOffer();  // the server's decision wins
        lastModelReport.clear();
        nextModelPoll=0;
        offer=*parsed;
        offerAt=GetTickCount64();
        admitDeclines=0;
        placementFailures=0;
        withdrawPlacement();
        checkedSpawn.reset();
        publishPresentation();  // the game module keeps the screen dark until a placement after a death
    }
    void onPeerAppearance(std::string_view text) { if (peerModels.receive(text, GetTickCount64())) publishInterest(); }
    /// SixM Online: a server notice for the game-side presenter.
    void onPresentationNotice(std::string_view text) {
        if (robberyReports.notice(text, GetTickCount64())) publishRobbery();
        if (robberyWorldOn && robberyWorld.notice(text, GetTickCount64())) publishRobberyWorld();
        if (presentationOpen && presentation.apply(text, GetTickCount64())) publishPresentation();
    }
    void publishRobbery() {
        if (!robberyDirectiveOpen) return;
        auto d = robberyReports.directive(GetTickCount64());
        if (d.stamp == robberyPublished) return;  // written on a change and every 2 s
        robberyPublished = d.stamp;
        robberyDirectiveChannel.transfer(d, true);
    }
    std::uint64_t robberyPublished{};
    /// 0.2.43 shared robberies: "rob-site <site hex> <flags hex>" when the robbery site the game module sees, or the
    /// player's flags there, change (only while the server has robberies on). "" when there is nothing to send.
    std::string robberyReport() {
        const auto now = GetTickCount64();
        publishRobbery();  // stamped every 2 s: the game module drops a stale directive
        if (!robberyReports.enabled()) return {};
        if (!robberyChannel && now >= nextRobberyOpen) {
            nextRobberyOpen = now + 2000;  // the game module creates it once the server has robberies on
            robberyChannel.emplace();
            if (!robberyChannel->open(pid, false)) robberyChannel.reset();
        }
        if (!robberyChannel) return {};
        RobberyObservation rec{};
        if (robberyChannel->transfer(rec, false)) robberyReports.take(rec, pid, previous.epoch, previous.interval, now);
        if (!tracking || !checkedSpawn) {
            robberyReports.reset();
            return {};
        }
        return robberyReports.next(now);
    }
    /// 0.2.43 shared robbery world state: the session negotiated robberyWorldCapability (else nothing is applied or sent).
    void enableRobberyWorld(bool on) {
        if (robberyWorldOn == on) return;
        robberyWorldOn = on;
        if (!on) {
            robberyWorld.disconnect();
            publishRobberyWorld();
        }
    }
    /// Writes the directive on a change and every second (the game module drops one older than 10 s).
    void publishRobberyWorld() {
        if (!robberyWorldOpen) return;
        const auto now = GetTickCount64();
        if (robberyWorld.revision() == robberyWorldRevision && now - robberyWorldStamp < 1000) return;
        robberyWorldRevision = robberyWorld.revision();
        robberyWorldStamp = now;
        robberyWorld.directive(*robberyWorldRecord, now, [this](const ServerPoint &p) -> std::optional<GamePoint> {
            if (!placement || !frameMatches) return std::nullopt;
            const auto n = placement->native(Pose{p.x, p.y, p.heading, p.z});
            if (!n.valid()) return std::nullopt;
            return GamePoint{n.x, n.y, n.z, n.radians};
        });
        robberyWorldChannel.transfer(*robberyWorldRecord, true);
    }
    /// 0.2.43 shared robbery world state: the next "robbery-fixture" command from this game's own fixture changes, or "".
    std::string robberyWorldReport() {
        if (!robberyWorldOn) return {};
        const auto now = GetTickCount64();
        publishRobberyWorld();
        if (!robberyWorld.enabled()) return {};
        if (!robberyFixtureChannel && now >= nextRobberyFixtureOpen) {
            nextRobberyFixtureOpen = now + 2000;  // the game module creates it once the server's robbery.world arrived
            robberyFixtureChannel.emplace();
            if (!robberyFixtureChannel->open(pid, false)) robberyFixtureChannel.reset();
        }
        if (!robberyFixtureChannel) return {};
        if (robberyFixtureChannel->transfer(*robberyFixtureRecord, false))
            robberyWorld.take(*robberyFixtureRecord, pid, previous.epoch, previous.interval, now);
        if (!tracking || !checkedSpawn || !placement || !frameMatches) return {};  // reports wait (a respawn, a load screen)
        return robberyWorld.next(now, [this](const GamePoint &g) -> std::optional<ServerPoint> {
            if (!std::isfinite(g.x) || !std::isfinite(g.y) || !std::isfinite(g.z) || !std::isfinite(g.heading)) return std::nullopt;
            const auto p = placement->server(g.x, g.y, g.z, -g.heading * 180.0 / 3.14159265358979323846);
            return ServerPoint{p.x, p.y, p.z, p.heading};
        });
    }
    /// Which elements the game draws (PresentationRecord::Flag), for this session; 0 when there is no presenter.
    std::uint32_t setPresentation(Id session, std::uint32_t flags) {
        if (!presentationOpen) flags = 0;
        presentation.setSession(session);
        presentation.setFlags(flags);
        publishPresentation();
        return flags;
    }
    /// Keeps the record fresh (a presenter treats a record older than 5 s as gone) and republishes changes.
    void presentationTick() {
        if (robberyWorldOn) publishRobberyWorld();  // 0.2.43: the robbery directive stays fresh whatever the command queue does
        if (!presentationOpen) return;
        const auto now = GetTickCount64();
        if (now - presentationStamp >= 500) publishPresentation();
        else if (now >= nextMapSample && refreshPlayerBlips(now)) publishPresentation(true);
    }
    /// SixM Online panel, session card and key hint (PresentationRecord::Hud, gameHud): shown from before admission
    /// to after a failed join, so it is published with every presentation record while enabled.
    void enableHud(bool on) {
        if (hudEnabled == on) return;
        hudEnabled = on;
        publishPresentation();
    }
    [[nodiscard]] bool hudActive() const { return presentationOpen && hudEnabled; }
    void setHud(const PresentationRecord::Hud &h) {
        if (std::memcmp(&h, &hud, sizeof(h)) == 0) return;
        hud = h;
        publishPresentation();
    }
    /// Both a live marker and the waypoint set from it follow the vehicle of
    /// a seated player. A seat alone cannot add a player outside membership.
    std::optional<Pose> playerMapPose(Handle key, Id entity) const {
        if (!placement || !frameMatches) return {};
        const auto body = bindings().find(key);
        if (body == bindings().end()) return {};
        const NativePose here{float(previous.x), float(previous.y), float(previous.z), 0.f};
        if (tracking) {
            if (auto car = ownedCars.riderBlip(entity, here))
                return placement->server(car->x, car->y, car->z, 0);
        }
        return body->second;
    }
    /// The game position of a nearby player by their name (Online > Players' waypoint). False when this game
    /// has no such player in view.
    bool locatePlayer(const std::string &name, float &x, float &y, float &z) const {
        if (!placement || !frameMatches || name.empty()) return false;
        for (const auto &[key, id] : membership) {
            const auto tag = playerNames.find(key);
            if (tag == playerNames.end() || tag->second.first != name) continue;
            const auto pos = playerMapPose(key, id.entity);
            if (!pos) continue;
            const auto n = placement->native(*pos);
            if (!n.valid()) continue;
            x = n.x; y = n.y; z = n.z;
            return true;
        }
        return false;
    }
    /// Leaving: the presenter clears the waypoint and everything it drew.
    void clearPresentation() {
        combatReports.reset();
        robberyReports.disconnect();
        publishRobbery();
        robberyWorld.disconnect();
        publishRobberyWorld();
        presentation.clear();
        publishPresentation();
    }
    void onOwnAppearance(std::string_view text) {
        namespace json=msix::rt::json;
        if (text.find("player.appearance")==std::string_view::npos) return;
        json::Value msg;
        json::ParseError error;
        if (!json::parse(text,msg,error)) return;
        auto name=msg.find("name"), tag=msg.find("t"), script=msg.find("script"), data=msg.find("data");
        if (!name || !name->is_string() || name->string()!="player.appearance" || !tag || !tag->is_string() ||
            tag->string()!="event" || !script || !script->is_bool() || script->boolean() || !data) return;
        auto cat=data->find("catalogue"), activation=data->find("model_activation");
        if (!cat || !cat->is_string() || !knownModelCatalogue(cat->string()) || !activation || !activation->is_integer() ||
            activation->number()<=0 || activation->number()>9007199254740991.) return;
        auto value=static_cast<Id>(activation->number());
        if (value>modelActivation) {
            auto flag=data->find("runtime_respawn");
            runtimeRespawn=flag && flag->is_bool() && flag->boolean();
            sawAlive=false; modelActivation=value; lastModelReport.clear(); nextModelPoll=0;
        }
    }
    std::string sourceModelCommand(bool gated) {
        const auto now=GetTickCount64();
        if (suspendedSelection && placement && frameMatches) {
            auto selection=std::exchange(suspendedSelection,0);
            return "runtime-suspend "+std::to_string(selection)+" "+std::to_string(placement->frame)+" "+std::to_string(placement->generation);
        }
        if (!modelActivation || !tracking || now<nextModelPoll) return {};
        if (gated && (!frameMatches || !environment.valid() || now-previous.captureMs>600)) return {};
        if (requireSpawn && (!gated || offer.selection!=modelActivation || !confirmSpawn(now))) return {};
        nextModelPoll=now+1000;
        GameplayObservation sample{};
        if (!gameplayApi || !gameplayApi->read(pid,&sample) || sample.epoch!=previous.epoch || sample.interval!=previous.interval ||
            sample.stamp<joinedAt || sample.stamp>now || now-sample.stamp>2000 || !sample.playerModel) return {};
        auto name=modelName(sample.playerModel);
        if (name==lastModelReport) return {};
        lastModelReport=name;
        const auto report=std::to_string(modelActivation)+" "+lastModelReport;
        if (gated) return "runtime-ready "+report+" "+std::to_string(placement->frame)+" "+std::to_string(placement->generation)+
            (requireSpawn ? " "+std::to_string(checkedSpawn->x)+" "+std::to_string(checkedSpawn->y)+" "+
                std::to_string(checkedSpawn->z)+" "+std::to_string(checkedSpawn->heading) : "");
        return "runtime-model "+report;
    }
    /// The server took the model report (admitted again): a placement back at the anchor is over.
    void modelReportAccepted() { resumePlan.admitted(); }
    void modelReportDeclined() {
        lastModelReport.clear();
        nextModelPoll=GetTickCount64()+3000;
        const bool anchorReport = !resumeEpoch && resumePlan.anchoring() && checkedSpawn;
        if ((resumeEpoch && checkedSpawn) || anchorReport) {
            const auto next = resumePlan.declined();
            if (next != ResumePlan::Next::resume) {
                std::cout << "{\"event\":\"" << (anchorReport ? "runtime_anchor_declined" : "runtime_resume_declined") << "\",\"selection\":"
                          << modelActivation << ",\"next\":\"" << (next == ResumePlan::Next::anchor ? "anchor" : "spawn") << "\"}\n";
                resumeEpoch=0;
            }
        }
        if (!resumeEpoch && !anchorReport && offer.admitRadius > 0 && checkedSpawn && !pending.session && ++admitDeclines >= 2)
            std::cout << "{\"event\":\"runtime_admission_declined\",\"selection\":" << modelActivation << "}\n";
        if (resumeEpoch || !pending.session) checkedSpawn.reset();  // try again with a fresh position
    }
    void forgetPeer(Id entity,Id generation) override { peerModels.forget(entity,generation); }
    /// 0.2.41.3: "relocate <frame> <epoch> <x> <y> <z> <heading>" while the game has the admitted player more than
    /// relocation::divergedM from the server's own position of it (its pose record, fresh). Bounded movement cannot
    /// follow a teleport (Teleport to Player, the F8 menu's waypoint and places, an apartment door): without this the
    /// server kept the player where they had been, for minutes, and with it what they see. Every source of the jump is
    /// covered, because only the two positions are compared. Asked again every relocation::retryMs while still apart.
    std::string relocationReport() {
        const auto now = GetTickCount64();
        if (!requireSpawn || !placement || !frameMatches || !tracking || !checkedSpawn || !authorityStamp ||
            now < authorityStamp || now - authorityStamp > 350 || now < previous.captureMs || now - previous.captureMs > 600) {
            relocationWatch.idle();
            return {};
        }
        const auto at = placement->server(previous.x, previous.y, previous.z, previous.heading);
        if (!relocationWatch.due(at, authorityPose, now)) return {};
        ++selfStats.relocations;
        std::cout << "{\"event\":\"relocation_requested\",\"gap_m\":"
                  << std::round(std::hypot(at.x - authorityPose.x, at.y - authorityPose.y, at.z - authorityPose.z) * 10) / 10
                  << ",\"x\":" << at.x << ",\"y\":" << at.y << ",\"z\":" << at.z << "}\n";
        return relocation::command(placement->frame, placement->generation, at);
    }
    /// 0.2.43 teleport prewarm (shared/prewarm.hpp): "prewarm <frame> <epoch> <x> <y> <z> <heading>" the moment the game's
    /// player has jumped (prewarm::jumped: 40 m between two looks, faster than 150 m/s), before the
    /// relocation's hold, so the server fills the destination while the game module holds the screen dark. One per
    /// prewarm::everyMs; a jump that has to wait is sent with the latest position.
    bool readyForPrewarm() const {
        const auto now = GetTickCount64();
        return requireSpawn && placement && frameMatches && tracking && checkedSpawn &&
               now >= previous.captureMs && now - previous.captureMs <= 600;
    }
    std::string prewarmReport(bool coveredParking = false) {
        if (!readyForPrewarm()) return {};
        const auto now = GetTickCount64();
        const auto at = placement->server(previous.x, previous.y, previous.z, previous.heading);
        const float dt = prewarmSeen_ && now > prewarmSeenMs_ ? float(now - prewarmSeenMs_) / 1000.f : 0.f;
        const float moved = prewarmSeen_ ? std::hypot(at.x - prewarmLast_.x, at.y - prewarmLast_.y) : 0.f;
        // A join without a jump needs a fresh opaque-frame acknowledgement from the game.
        if (prewarmSeen_ && prewarm::jumped(true, prewarmLast_.x, prewarmLast_.y, at.x, at.y) && (dt <= 0.f || moved / dt > 150.f))
            prewarmPending_ = true;
        prewarmLast_ = at, prewarmSeen_ = true, prewarmSeenMs_ = now;
        if (prewarmSentMs_ && now - prewarmSentMs_ < prewarm::everyMs) return {};
        const bool settled = !prewarmPending_ && !coveredParking && prewarmSettle_.due(at, now);
        if (!prewarmPending_ && !coveredParking && !settled) return {};
        if (prewarmPending_) prewarmSettle_.jumped(at, now);
        prewarmPending_ = false;
        prewarmSentMs_ = now;
        std::cout << "{\"event\":\"prewarm_requested\",\"x\":" << at.x << ",\"y\":" << at.y << ",\"z\":" << at.z << "}\n";
        return prewarm::command(placement->frame, placement->generation, at);
    }
    Pose prewarmLast_{};
    bool prewarmSeen_{}, prewarmPending_{};
    prewarm::Settle prewarmSettle_{};  ///< the height a jump ends at (the menu holds the player high up first)
    unsigned long long prewarmSeenMs_{}, prewarmSentMs_{};
    /// SixM Online: when the game's own health has dropped below the server's (falls, gunfire, crashes),
    /// "vitals-observed <permille>" so the server's health follows; at most once a second. The server only
    /// ever lowers health from this report; heals come from the server alone.
    /// SixM Online HUD: the game's own cash for the bottom-left panel (the game itself only redraws it on a purchase).
    void refreshCash() {
        const auto now = GetTickCount64();
        if (now < nextCashRead || !gameplayApi) return;
        nextCashRead = now + 500;
        player_options::serverCash.store(presentationOpen ? presentation.record().serverCash : -1);
        GameplayObservation s{};
        using G = GameplayObservation;
        if (!gameplayApi->read(pid, &s) || !(s.known & (1u << G::cash)) || now - s.stamp > 3000) {
            player_options::nativeCash.store(-1);
            combatReports.setGameCash(-1);
            return;
        }
        player_options::nativeCash.store(s.values[G::cash]);
        combatReports.setGameCash(s.values[G::cash]);
    }
    uint64_t nextCashRead{};
    /// SixM Online combat: "combat-hit ..." for this player's hits on other players, "wanted-observed <n>" when the
    /// game's wanted level changes (server/combat.cpp decides what they mean). "" when there is nothing to send.
    /// Crime witnesses: the server takes the game's reports (and combat is on).
    bool witnessReports() const {
        if (!presentationOpen) return false;
        const auto &r = presentation.record();
        return (r.combatFlags & PresentationRecord::combatOn) && (r.combatFlags & PresentationRecord::witnessReports);
    }
    std::string combatReport() {
        const auto now = GetTickCount64();
        if (!combatChannel && now >= nextCombatOpen) {
            nextCombatOpen = now + 2000;  // the game module creates it; until then, try again now and then
            combatChannel.emplace();
            if (!combatChannel->open(pid, false)) combatChannel.reset();
        }
        if (!combatChannel) return {};
        CombatObservation rec{};
        if (combatChannel->transfer(rec, false)) combatReports.take(rec, pid, previous.epoch, previous.interval, now);
        const auto &r = presentation.record();
        // Combat needs the game to show the server's health (gameHealth: the online profile with the overlay link):
        // otherwise this client takes no part, and says so if it had declared itself (audit 0.2.40 S1).
        if (!(r.combatFlags & PresentationRecord::combatOn) || !(r.flags & PresentationRecord::gameHealth)) return combatReports.withdraw();
        if (!tracking || !checkedSpawn) {
            combatReports.reset();
            return {};
        }
        return combatReports.next(now);
    }
    /// 0.2.43 weapon sync: "weapon-aim <entity> <generation>" when the replica the player aims at changes ("" none).
    std::string weaponAimReport() {
        const auto now = GetTickCount64();
        readWeapon(now);
        if (!tracking || !checkedSpawn) return {};
        return weaponReports.aimCommand(now);
    }
    /// [economy] game_wallet: "wallet-observed <cash> <bank> <state>" from the game module's record while the server asks
    /// for it (PresentationRecord::walletMode, "player.wallet"). "" when there is nothing to send.
    std::string walletReport() {
        const auto now = GetTickCount64();
        if (!presentationOpen || !presentation.record().walletMode) return {};
        if (!walletChannel && now >= nextWalletOpen) {
            nextWalletOpen = now + 2000;  // the game module creates it
            walletChannel.emplace();
            if (!walletChannel->open(pid, false)) walletChannel.reset();
        }
        if (!walletChannel) return {};
        WalletObservation rec{};
        if (!walletChannel->transfer(rec, false) || rec.pid != pid || !rec.stamp || rec.stamp > now || now - rec.stamp > 3000) return {};
        // sync: the game's spends first (the server charges each dollar once, whatever arrives twice).
        if (rec.version == WalletObservation::currentVersion && rec.syncing && presentation.record().walletMode == 3)
            if (auto spend = spendReports.next(rec.run, rec.spent, true, now); !spend.empty()) return spend;
        return walletReports.next(rec, true, now);
    }
    static constexpr std::uint64_t kDeathHoldMs = 400, kDeathHoldMaxMs = 2000;
    std::uint64_t deadSeenAt{};
    std::string healthReport() {
        const auto now = GetTickCount64();
        const auto &r = presentation.record();
        if (!(r.flags & PresentationRecord::gameHealth) || r.health < 0) return {};
        const bool downedMode = (r.combatFlags & PresentationRecord::downedMode) != 0;
        if (downedMode) {
            if (injury::down(true, r.healthRevision, r.health)) {
                observedDown = true;
                deadSeenAt = 0;
                return {};
            }
            if (observedDown || (r.respawnedAt && r.respawnedAt != lastRecovery)) {
                observedDown = false;
                lastRecovery = r.respawnedAt;
                awaitFreshVitals = now + 1200;
                sawAlive = false;
                deadSeenAt = 0;
            }
            if (!injuryChannel && now >= nextInjuryOpen) {
                nextInjuryOpen = now + 500;
                injuryChannel.emplace();
                if (!injuryChannel->open(pid, false)) injuryChannel.reset();
            }
            injury::Observation observation{};
            if (injuryChannel && tracking && checkedSpawn && r.health > 0 &&
                injuryChannel->transfer(observation, false) && observation.stamp >= awaitFreshVitals &&
                observation.valid(pid, r.session, previous.epoch, previous.interval, r.healthRevision, r.health,
                                  joinedAt, r.respawnedAt, now)) {
                if (!observation.ready(now, combatReports.struckPending(), lastInjurySent)) return {};
                lastInjurySent = now;
                nextHealthReport = now + 1000;
                return std::string("vitals-observed 0 ") + injury::name(observation.cause);
            }
        }
        if (now < nextHealthReport || !gameplayApi) return {};
        GameplayObservation s{};
        using G = GameplayObservation;
        const auto need = (1u << G::health) | (1u << G::maxHealth) | (1u << G::dead);
        if (!gameplayApi->read(pid, &s) || (s.known & need) != need || s.values[G::maxHealth] <= 0 ||
            s.stamp < joinedAt || s.stamp > now || now - s.stamp > 600 ||
            s.epoch != previous.epoch || s.interval != previous.interval || !tracking ||
            (downedMode && s.stamp < awaitFreshVitals)) return {};
        if(s.values[G::dead]) {
            if((!runtimeRespawn && !downedMode) || !sawAlive || r.health<=0 || !checkedSpawn) return {};
            // Follow-up (a one-hit kill by another player's car credited): the game's own death waits a moment, and while
            // a car hit is still to be sent, so the server judges the hit (and credits the driver) first.
            if(!deadSeenAt) deadSeenAt=now;
            if(now-deadSeenAt<kDeathHoldMs || (combatReports.struckPending() && now-deadSeenAt<kDeathHoldMaxMs)) return {};
            nextHealthReport=now+1000;
            return downedMode ? "vitals-observed 0 game" : "vitals-observed 0";
        }
        deadSeenAt=0;
        if(s.values[G::health]<=0 || !checkedSpawn) return {};
        sawAlive=true;
        const double native = std::clamp(double(s.values[G::health]) / s.values[G::maxHealth], 0.0, 1.0);
        if (native >= r.health - 0.015) return {};
        nextHealthReport = now + 1000;
        return "vitals-observed " + std::to_string(int(std::lround(native * 1000)));
    }
    Id nextMapSample{};
    bool refreshPlayerBlips(Id now) {
        nextMapSample = now + 40;
        if (!tracking || !placement || !frameMatches || !(presentation.record().flags & PresentationRecord::gameBlips))
            return false;
        return presentation.followPlayerBlips([&](Id entity, float &x, float &y, float &z) {
            for (const auto &[key, id] : membership) {
                if (id.entity != entity) continue;
                const auto pos = playerMapPose(key, entity);
                if (!pos) return false;
                x = pos->x; y = pos->y; z = pos->z;
                return true;
            }
            return false;
        });
    }
    /// gameplay.toml [client.world] and [client.hud] (SessionStatus::rules), published with the presentation.
    std::uint32_t serverRules{};
    void publishPresentation(bool refreshed = false) {
        if (!presentationOpen) return;
        if (!refreshed) refreshPlayerBlips(GetTickCount64());
        presentation.expireAmbient(GetTickCount64());
        PresentationRecord out = presentation.record();
        out.playerToggles = player_options::toggles.load();
        out.playerActionSerial = player_options::actionSerial.load();
        out.playerAction = player_options::action.load();
        out.hud = hud;
        out.serverRules = serverRules;
        if (death::offerPlaces(offer.placeAnywhere, checkedSpawn.has_value(), offerAt, out.deathStamp)) out.combatFlags |= PresentationRecord::respawnPlaced;
        if (hudEnabled) out.flags |= PresentationRecord::gameHud;
        out.pid = pid;
        out.stamp = GetTickCount64();
        // The character creator (creator_host.inl) changes the body only once the server admitted this player into the
        // world: a change of body suspends the observation, and the player comes back where it was (C016 resume).
        out.worldAdmitted = checkedSpawn.has_value() && tracking ? 1 : 0;
        // Positions arrive in the server frame; the game draws in its own. Without a frame, no positions.
        auto toNative = [&](PresentationRecord::Point &p, float* heading = nullptr) {
            if (!p.set) return;
            if (!placement) { p = {}; return; }
            const auto n = placement->native({p.x, p.y, heading ? *heading : 0.f, p.z});
            if (!n.valid()) { p = {}; return; }
            p.x = n.x; p.y = n.y; p.z = n.z;
            if (heading) *heading = n.radians;
            p.radius = float(p.radius / std::max(placement->scale, 0.001));
        };
        toNative(out.destination);
        toNative(out.next);
        toNative(out.after);
        // The race start gate, its aim down the road, checkpoint 1 and the leg into `next` (directions from point pairs).
        toNative(out.raceStartAt);
        toNative(out.raceStartAim);
        toNative(out.raceFirstAt);
        toNative(out.raceNextFrom);
        for (std::uint32_t i = 0; i < out.raceAreaCount && i < out.raceAreas.size(); ++i) toNative(out.raceAreas[i].at);  // circles
        toNative(out.doorEntrance, &out.doorEntranceHeading);
        toNative(out.doorInside, &out.doorInsideHeading);
        if (!out.doorEntrance.set || !out.doorInside.set) { out.doorEntrance = {}; out.doorInside = {}; }
        toNative(out.poolDoorEntrance, &out.poolDoorEntranceHeading);
        toNative(out.poolDoorInside, &out.poolDoorInsideHeading);
        if (!out.poolDoorEntrance.set || !out.poolDoorInside.set) { out.poolDoorEntrance = {}; out.poolDoorInside = {}; }
        toNative(out.respawnAt, &out.respawnHeading);  // race respawn: the game's position and heading
        // Player actions (online.chat): the waypoint, the teleport target and the spectated player, in the game's frame.
        toNative(out.waypointAt);
        toNative(out.teleportAt, &out.teleportHeading);
        toNative(out.spectateAt, &out.spectateHeading);
        for (auto &b : out.blips) {
            if (!b.id) continue;
            PresentationRecord::Point p{};
            p.set = true; p.x = b.x; p.y = b.y; p.z = b.z; p.radius = b.radius;
            toNative(p);
            if (!p.set) { b = {}; continue; }
            b.x = p.x; b.y = p.y; b.z = p.z; b.radius = p.radius;
        }
        if (presentationChannel.transfer(out, true)) presentationStamp = out.stamp;
    }
    void onWorldSettings(std::string_view text) { acceptWorldSettings(text,GetTickCount64(),environment); }
    void checkFrame(Id id, Id epoch) {
        // Epoch zero in the trial profile binds this adapter instance to its first welcome.
        if (placement && !placement->generation && epoch) placement->generation=epoch;
        frameMatches=epoch && placement && placement->frame==id && placement->generation==epoch;
        if (placement && !frameMatches) throw std::runtime_error("C007 configured frame differs from server welcome");
    }
    Descriptor describe() const override { return {"larp-observation", adapterMajor, 0, markerCapability | playerTagCapability | jumpCapability}; }
    void start() override {
        process = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (!process)
            throw std::runtime_error("Larp host PID unavailable");
        if (provider.info().name != "win.sixm.larp")
            throw std::runtime_error("unexpected provider");
        auto started = provider.start(callbacks);
        if (!started)
            throw std::runtime_error(started.message());
        api = static_cast<const ObservationApi *>(
            provider.query(observationCapability, 1, sizeof(ObservationApi)).value());
        if (auto capability=provider.query(gameplayObservationCapability,1,sizeof(GameplayObservationApi)))
            gameplayApi=static_cast<const GameplayObservationApi*>(*capability);
        if (auto capability=provider.query(vehicleSeatCapability,1,sizeof(VehicleSeatObservationApi)))
            vehicleSeats=static_cast<const VehicleSeatObservationApi*>(*capability);
        if (!api->bind(api->self, pid))
            throw std::runtime_error("cannot open exclusive observation receiver for host PID");
        // openReceiver: the game may still hold the previous session's mailboxes for one of its ticks (HeldChannel).
        if (!interestChannel.openReceiver(pid)) throw std::runtime_error("cannot open remote interest mailbox");
        if (placement && (!placementChannel.openReceiver(pid) || !placementV8Channel.openReceiver(pid)))
            throw std::runtime_error("remote pose mailbox unavailable");
        // 0.2.43 weapon sync: without this mailbox other players are shown unarmed, as before.
        remoteWeaponsOpen = placement && remoteWeaponsChannel.openReceiver(pid, 500);
        if (placement && !remoteWeaponsOpen) std::cout << "{\"event\":\"remote_weapons_unavailable\"}\n";
        // 0.2.44 player states: without this mailbox other players' postures, scenarios and carries are not shown.
        remoteStatesOpen = placement && remoteStatesChannel.openReceiver(pid, 500);
        if (placement && !remoteStatesOpen) std::cout << "{\"event\":\"remote_states_unavailable\"}\n";
        // Skyhook: without this mailbox other riders' rockets and blasts are not shown; their bikes are.
        hoverEventsOpen = placement && hoverEventsChannel.openReceiver(pid, 500);
        if (placement && !hoverEventsOpen) std::cout << "{\"event\":\"hover_events_unavailable\"}\n";
        // Powers: without this mailbox the player has none and other players' are not shown.
        remotePowersOpen = placement && remotePowersChannel.openReceiver(pid, 500);
        if (placement && !remotePowersOpen) std::cout << "{\"event\":\"remote_powers_unavailable\"}\n";
        powerMovesOpen = placement && powerMovesChannel.openReceiver(pid, 500);
        if (placement && !powerMovesOpen) std::cout << "{\"event\":\"power_moves_unavailable\"}\n";
        // Without these the hexlord's powers are neither his nor shown (a game module from before them).
        hexOpen = placement && hexEventsChannel.openReceiver(pid, 500) && hexShownChannel.openReceiver(pid, 500);
        if (placement && !hexOpen) std::cout << "{\"event\":\"hex_unavailable\"}\n";
        // 0.2.43 shared robberies: without this mailbox other players' robberies sound no alarm in this game.
        robberyDirectiveOpen = robberyDirectiveChannel.openReceiver(pid, 500);
        // 0.2.43 shared robbery world state: without this mailbox other players' broken cases and taken loot are not shown.
        robberyWorldOpen = robberyWorldChannel.openReceiver(pid, 500);
        if (requireSpawn && (!spawnRequests.openReceiver(pid) || !spawnReceipts.openReceiver(pid) || !spawnGuides.openReceiver(pid)))
            throw std::runtime_error("Local shared spawn channels unavailable");
        // SixM Online: the game-side presenter reads what to show from here. Without it the CEF HUD shows it.
        presentationOpen = presentationChannel.openReceiver(pid);
        if (!presentationOpen) std::cout << "{\"event\":\"presentation_unavailable\"}\n";
        if(vehicleTrial) ownedCars.start(pid);
        MarkerAdapter::start();
        loseWorld();
        joinedAt = GetTickCount64();
    }
    Motion input(Id) override {
        if (WaitForSingleObject(process, 0) != WAIT_TIMEOUT) {
            suspend();
            return {};
        }
        ObservationRecord record{};
        if (api->read(api->self, &record))
            accept(record, GetTickCount64());
        const auto age = GetTickCount64() - lastStamp;
        if (tracking && age > 1500 && sampleLeaseExpired(age, pairCaptureEnabled(pid)))
            suspend(true);
        if (!tracking && worldHeldSince && GetTickCount64() - worldHeldSince > worldHoldMs)
            releaseHeldWorld();
        else if (tracking && age > 600)
            movement = {0, 0, movement.heading};
        observeLocalVehicle(GetTickCount64());
        if(tracking) ownedCars.publish(previous.epoch,previous.interval);
        publishInterest();
        if (const auto line = selfStats.take(GetTickCount64(), roundTripMs); !line.empty()) std::cout << line;
        return movement;
    }
    bool takeLocalJump() override {
        if (!tracking) return false;
        RecordChannel<LocalJump> channel;
        LocalJump edge{};
        if (!channel.open(pid,false) || !channel.transfer(edge,false)) return false;
        const auto now=GetTickCount64();
        if (edge.epoch!=previous.epoch || edge.interval!=previous.interval || edge.stamp<=lastLocalJump ||
            edge.stamp<joinedAt || edge.stamp>now || now-edge.stamp>350) return false;
        lastLocalJump=edge.stamp;
        return true;
    }
    void presentJump(Handle key, Id tick) override {
        if (!tick) { jumps.erase(key); return; }
        if (membership.contains(key)) jumps[key]={tick,GetTickCount64()};
    }
    Handle createReplica(Id session, Id entity, Id generation, Pose p) override {
        auto key = MarkerAdapter::create(p);
        if (key) {
            membership.emplace(key, RemoteIdentity{session, entity, key.world, generation});
            publishInterest();
        }
        return key;
    }
    void setPlayerName(Handle key, std::string_view name, Id player) override {
        if (!membership.contains(key)) return;
        if (player || usablePlayerName(name)) playerNames[key] = {usablePlayerName(name) ? std::string(name) : std::string{}, player};
        else playerNames.erase(key);
        publishInterest();
    }
    void presentWeapon(Handle key, const WeaponState &w, bool rebase) override {
        if (!membership.contains(key)) return;
        auto &shown = remoteWeapons[key];
        if (rebase || !shown.epoch) shown.epoch = ++weaponEpochs;
        shown.state = w;
    }
    void presentState(Handle key, const PlayerState &s, bool rebase) override {
        if (!membership.contains(key)) return;
        auto &shown = remoteStates[key];
        if (rebase || !shown.epoch) shown.epoch = ++stateEpochs;
        shown.state = s;
        shown.received = GetTickCount64();
    }
    /// 0.2.44: the local player's state from the game module (PlayerStateObservation), on change and every second.
    std::optional<PlayerState> localState(Id) override {
        const auto now = GetTickCount64();
        if (!stateChannel && now >= nextStateOpen) {
            nextStateOpen = now + 2000;  // the game module creates it with its first reading
            stateChannel.emplace();
            if (!stateChannel->open(pid, false)) stateChannel.reset();
        }
        if (!stateChannel || !tracking || !placement || !frameMatches) return std::nullopt;
        PlayerStateObservation rec{};
        if (stateChannel->transfer(rec, false)) stateReports.take(rec, pid, previous.epoch, previous.interval, now);
        return stateReports.next(now, placement->scale);
    }
    void presentPower(Handle key, const PowerState &s, bool rebase) override {
        if (!membership.contains(key)) return;
        auto &shown = remotePowers[key];
        if (rebase || !shown.epoch) shown.epoch = ++powerEpochs;
        shown.state = s;
        shown.received = GetTickCount64();
    }
    std::optional<PowerState> localPower(Id) override {
        const auto now = GetTickCount64();
        if (!powerChannel && now >= nextPowerOpen) {
            nextPowerOpen = now + 2000;  // the game module creates it once a server granted something
            powerChannel.emplace();
            if (!powerChannel->open(pid, false)) powerChannel.reset();
        }
        if (!powerChannel || !tracking || !placement || !frameMatches) return std::nullopt;
        PowerObservation rec{};
        if (powerChannel->transfer(rec, false)) powerReports.take(rec, pid, previous.epoch, previous.interval, now);
        return powerReports.next(now);
    }
    void presentAim(Handle key, const PowerAim &aim) override {
        if (!membership.contains(key)) return;
        auto &shown = remotePowers[key];
        shown.aim = aim;
        ++shown.aims;
    }
    std::optional<PowerAim> localAim(Id) override {  // after localPower, on the same reading
        const auto *r = placement && frameMatches ? powerReports.aiming(GetTickCount64()) : nullptr;
        if (!r) return std::nullopt;
        constexpr double degrees = 180. / std::numbers::pi;
        const Pose p = placement->server(0, 0, 0, -r->aimHeading * degrees);
        return PowerAim::of(p.heading, float(r->aimPitch * degrees), float(r->aimReach * placement->scale));
    }
    void setPowerGrant(const power::ClientGrant &g) override { powerGrant = g; }
    void moveBegun(const power::MoveStart &s) override {
        if (!placement || !frameMatches) return;
        PowerMoveEvent e{};
        e.type = PowerMoveEvent::begun;
        e.move = std::uint8_t(s.move), e.flags = s.flags;
        e.id = s.id, e.actor = s.actor, e.target = s.target;
        nativeSpot({s.x, s.y, s.yaw, s.z}, e.x, e.y, e.z, e.heading);
        e.inMs = s.inMs;
        e.mine = s.actor == selfEntity;
        e.ask = e.mine ? s.serial : 0;
        addMove(e);
    }
    void moveLanded(const power::MoveImpact &i) override {
        if (!placement || !frameMatches) return;
        PowerMoveEvent e{};
        e.type = PowerMoveEvent::landed;
        e.move = std::uint8_t(i.move), e.flags = i.flags;
        e.id = i.id, e.actor = i.actor;
        nativeSpot({i.x, i.y, 0, i.z}, e.x, e.y, e.z, e.heading);
        e.radius = float(i.radius / std::max(placement->scale, 0.001));
        e.mine = i.actor == selfEntity;
        for (const auto &h : i.hits) {
            if (e.count == e.hits.size()) break;
            auto &to = e.hits[e.count++];
            to.entity = h.entity, to.kind = std::uint8_t(h.kind), to.mine = h.by == selfEntity;
            to.ms = std::uint16_t(std::min<std::uint32_t>(h.ms, 10000)), to.damage = h.damage;
            float none{};
            placement->nativeMotion(h.vx, h.vy, h.vz, 0, to.vx, to.vy, to.vz, none);
        }
        addMove(e);
    }
    void moveRefused(const power::MoveRefused &r) override {
        PowerMoveEvent e{};
        e.type = PowerMoveEvent::refused;
        e.ask = r.serial;
        e.mine = 1;
        addMove(e);
    }
    void hexBolt(const hex::Bolt &b) override {
        if (!placement || !frameMatches) return;
        HexEvent e{};
        e.type = HexEvent::bolt;
        e.id = b.id, e.actor = b.actor, e.storm = b.storm, e.glow = b.glow, e.seed = hex::seedOf(b.id);
        e.mine = b.actor == selfEntity;
        e.ask = e.mine ? b.serial : 0;
        float none{};
        nativeSpot({b.x, b.y, 0, b.z}, e.x, e.y, e.z, none);
        for (const auto &h : b.hits) {
            if (e.count == e.hits.size()) break;
            auto &to = e.hits[e.count++];
            to.entity = h.entity, to.kind = std::uint8_t(h.kind), to.mine = h.by == selfEntity;
            to.ms = std::uint16_t(std::min<std::uint32_t>(h.ms, 10000)), to.damage = h.damage;
            nativeSpot({h.x, h.y, 0, h.z}, to.x, to.y, to.z, none);
            placement->nativeMotion(h.vx, h.vy, h.vz, 0, to.vx, to.vy, to.vz, none);
        }
        addHex(e);
    }
    void hexShown(const hex::Shown &s) override {
        const auto now = GetTickCount64();
        const auto it = hexThings.find(s.id);
        const auto since = it != hexThings.end() ? it->second.since : now - std::min<std::uint64_t>(s.sinceMs, now);
        if (it == hexThings.end() && hexThings.size() >= 128) return;
        hexThings[s.id] = {s, since, s.leftMs ? now + s.leftMs : 0};
        if (previous.epoch) publishHex(previous.epoch);
    }
    void hexEnded(const hex::Ended &x) override {
        const auto it = hexThings.find(x.id);
        if (it == hexThings.end()) return;
        const auto &s = it->second.s;
        HexEvent e{};
        e.type = HexEvent::ended;
        e.kind = std::uint8_t(x.kind), e.how = std::uint8_t(x.how), e.id = x.id, e.actor = x.actor, e.glow = s.glow;
        e.mine = x.actor == selfEntity;
        if (placement && frameMatches) {
            float none{};
            nativeSpot({s.x, s.y, 0, s.z}, e.x, e.y, e.z, none);
        }
        hexThings.erase(it);
        addHex(e);
    }
    void hexStruck(const hex::Struck &k) override {
        if (!placement || !frameMatches) return;
        HexEvent e{};
        e.type = HexEvent::struck;
        e.kind = hex::Shown::ward, e.id = k.id, e.actor = k.actor, e.share = k.share;
        e.mine = k.actor == selfEntity;
        float none{};
        nativeSpot({k.x, k.y, 0, k.z}, e.x, e.y, e.z, none);
        if (const auto it = hexThings.find(k.id); it != hexThings.end()) it->second.s.share = k.share, e.glow = it->second.s.glow;
        addHex(e);
    }
    void hexRefused(const hex::Refused &r) override {
        HexEvent e{};
        e.type = HexEvent::refused;
        e.ask = r.serial, e.leftMs = r.leftMs, e.mine = 1;
        r.why.copy(e.why, sizeof e.why - 1);
        addHex(e);
    }
    void hexOwn(const hex::Own &o) override {
        hexEnergyAt = GetTickCount64();
        hexEnergy = o.energy;
        for (std::size_t i = 0; i < hexReadyAt.size(); ++i) hexReadyAt[i] = o.coolingMs[i] ? hexEnergyAt + o.coolingMs[i] : 0;
    }
    std::vector<hex::Ask> takeHexAsks() override {
        std::vector<hex::Ask> out;
        const auto now = GetTickCount64();
        if (!hexAsksChannel && now >= nextHexOpen) {
            nextHexOpen = now + 2000;  // the game module creates it once a server granted something
            hexAsksChannel.emplace();
            if (!hexAsksChannel->open(pid, false)) hexAsksChannel.reset();
        }
        if (!hexAsksChannel || !tracking || !placement || !frameMatches || !hexAsksChannel->transfer(hexAsks, false) || hexAsks.layout != sizeof(HexAsksV1) ||
            hexAsks.epoch != previous.epoch) return out;
        hexAskReader.read(hexAsks, hexAsks.asks, [&](const HexAsk &a) {
            constexpr double degrees = 180. / std::numbers::pi;
            const Pose p = placement->server(a.x, a.y, a.z, -a.heading * degrees), to = placement->server(a.tx, a.ty, a.tz, 0);
            if (a.spell > std::uint8_t(hex::Spell::struck)) return;
            hex::Ask u;
            u.spell = hex::Spell(a.spell), u.serial = a.serial;
            u.x = p.x, u.y = p.y, u.z = p.z, u.yaw = p.heading, u.pitch = float(a.pitch * degrees);
            u.tx = to.x, u.ty = to.y, u.tz = to.z;
            u.amount = std::min(a.amount, hex::amountMost);
            if (hex::valid(u)) out.push_back(u);
        });
        return out;
    }
    std::vector<power::MoveUse> takeMoves() override {
        std::vector<power::MoveUse> out;
        const auto now = GetTickCount64();
        if (!powerAsksChannel && now >= nextAsksOpen) {
            nextAsksOpen = now + 2000;  // the game module creates it once a server granted something
            powerAsksChannel.emplace();
            if (!powerAsksChannel->open(pid, false)) powerAsksChannel.reset();
        }
        if (!powerAsksChannel || !tracking || !placement || !frameMatches || !powerAsksChannel->transfer(powerAsks, false) ||
            powerAsks.layout != sizeof(PowerMoveAsksV1) || powerAsks.epoch != previous.epoch) return out;
        powerAskReader.read(powerAsks, powerAsks.asks, [&](const PowerMoveAsk &a) {
            constexpr double degrees = 180. / std::numbers::pi;
            const Pose p = placement->server(a.x, a.y, a.z, -a.heading * degrees);
            power::MoveUse u;
            u.move = power::Move(a.move), u.flags = a.flags, u.serial = a.serial;
            u.x = p.x, u.y = p.y, u.z = p.z, u.yaw = p.heading, u.pitch = float(a.pitch * degrees), u.entity = a.entity;
            if (power::mayAsk(a.move) && power::finite(u)) out.push_back(u);
        });
        return out;
    }
    /// 0.2.44: the local player's own server entity (a remote player's carry link may name it).
    void setSelfEntity(Id entity) { selfEntity = entity; }
    std::optional<WeaponState> localWeapon(Id) override {
        const auto now = GetTickCount64();
        readWeapon(now);
        if (!tracking || !checkedSpawn || !placement) return std::nullopt;
        const auto record = previous;
        return weaponReports.next(now, [&](float yawDeg, float dist, float &serverYaw, float &metres) {
            const auto p = placement->server(record.x, record.y, record.z, yawDeg);
            if (!std::isfinite(p.heading)) return false;
            serverYaw = p.heading;
            metres = float(double(dist) * placement->scale);
            return std::isfinite(metres);
        });
    }
    /// Smooth sync B: the game module's newest per-frame reading of the player (ObservationRecordV2) in the server frame,
    /// while it belongs to the interval this client admitted and is fresh (250 ms). nullopt: none (an older game module,
    /// not admitted, or no new reading): the intent then goes without tag 11, as before.
    std::optional<LocalSample> localSample(Id, const Pose *) override {
        const auto now = GetTickCount64();
        if (!motionChannel && now >= nextMotionOpen) {
            nextMotionOpen = now + 2000;  // the game module creates it with its first reading
            motionChannel.emplace();
            if (!motionChannel->open(pid, false)) motionChannel.reset();
        }
        if (!motionChannel || !tracking || !checkedSpawn || !placement || !frameMatches || !requireSpawn) return std::nullopt;
        ObservationRecordV2 r{};
        if (!motionChannel->transfer(r, false)) return std::nullopt;
        const auto us = presentationMicros();
        if (r.version != 2 || r.pid != pid || r.epoch != previous.epoch || r.interval != previous.interval || !r.interval ||
            r.character != previous.character || r.sequence <= lastMotionSequence || r.captureUs > us || us - r.captureUs > 250000 ||
            !std::isfinite(r.x) || !std::isfinite(r.y) || !std::isfinite(r.z) || !std::isfinite(r.heading) ||
            !std::isfinite(r.vx) || !std::isfinite(r.vy) || !std::isfinite(r.vz))
            return std::nullopt;
        lastMotionSequence = r.sequence;
        LocalSample out;
        out.pose = placement->server(r.x, r.y, r.z, r.heading);
        // The inverse of PlacementConfig::nativeMotion: a native velocity in the server frame (m/s).
        const double a = placement->yaw * std::numbers::pi / 180;
        out.velocity = {float(placement->scale * (std::cos(a) * r.vx + std::sin(a) * r.vy)),
                        float(placement->scale * (-std::sin(a) * r.vx + std::cos(a) * r.vy)), float(placement->scale * r.vz)};
        if (!r.velocitySource) out.velocity = {};
        // The reading is one game frame and one client pass old: sent as where it puts the player now (sample_time.hpp).
        if (synctime::believable(out.velocity, r.velocitySource == 1)) out.pose = synctime::projectSample(out.pose, out.velocity, us - r.captureUs);
        return out;
    }
    void presentMoving(Handle key, Pose p, Velocity v) override {
        MarkerAdapter::present(key, p);
        if (membership.contains(key)) presentedMotion[key] = {v, presentationMicros()};
    }
    // Smooth sync (0.2.43): the presented remotes reach the game at once, at most every 4 ms (as vehiclesPresented).
    void replicasPresented() override {
        const auto now = presentationMicros();
        if (!placement || now - pedsPublishedUs < 4000) return;
        pedsPublishedUs = now;
        publishRemotes(false);
    }
    void retire(Handle key) noexcept override {
        presentedMotion.erase(key);
        remoteWeapons.erase(key);
        remoteStates.erase(key);
        remotePowers.erase(key);
        jumps.erase(key);
        playerNames.erase(key);
        if (membership.erase(key)) publishInterest();
        MarkerAdapter::retire(key);
    }
    void stop() noexcept override {
        ownedCars.clear();
        withdrawPlacement();
        playerNames.clear();
        membership.clear();
        presentedMotion.clear();
        remoteWeapons.clear();
        remoteStates.clear();
        remotePowers.clear();
        worldHeldSince = 0;
        publishInterest();
        MarkerAdapter::stop();
    }
    bool hostExited() const { return WaitForSingleObject(process, 0) != WAIT_TIMEOUT; }
    ~LiveAdapter() override {
        withdrawPlacement();
        playerNames.clear();
        membership.clear();
        publishInterest();
        provider.stop();
        provider.shutdown();
        if (process)
            CloseHandle(process);
    }
};
} // namespace sixm::larp
