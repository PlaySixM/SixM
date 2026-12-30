#pragma once
#include "client/render_clock.hpp"
#include "shared/sync_cadence.hpp"
#include "client/replicas.hpp"
#include "client/npc_entities.hpp"
#include "client/vehicle_replicas.hpp"
#include "client/link_deadline.hpp"
#include "networking/endpoint.hpp"
#include "shared/host_profile.hpp"
#include "shared/release.hpp"
#include <algorithm>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <thread>

namespace sixm {
class ClientSession {
    Adapter &adapter;
    net::Endpoint &endpoint;
    net::Connection &io;
    const bool includeSelf;
    const bool requireRuntimeReady;
    const unsigned renderDelayMs;
    Id start, seq{}, nextInput{}, anchorTick{}, anchorTime{}, nextRequest{};
    client::LinkDeadline deadline;  // 0.2.43 test: the join waits joinMs, not 5 s from the connect
    Id vehicleSeq{}, nextVehicleSample{};  // C013 driver samples
    Id nextProbe{};                        // C016 latency probes
    double renderTick{};
    RenderClock clock;  // 0.2.41: smooth, jitter-adaptive render tick (client/render_clock.hpp)
    std::map<Id,Id> lastReceipt;
    std::vector<Message> baseline;
    enum class Phase { welcome, baseline, ready, active };
    Phase phase = Phase::welcome;
    Message hello{Kind::hello};

    void apply(const Message &m) {
        if (vehicles && vehicles->handles(m)) {
            vehicles->apply(m);  // C013: vehicle entities
            return;
        }
        if (includeSelf || m.entity != welcome.entity)
            replicas->apply(m);
    }

  public:
    std::unique_ptr<Replicas> replicas;
    std::unique_ptr<VehicleReplicas> vehicles;  // C013, when vehicleCapability was negotiated
    std::unique_ptr<NpcEntities> npcs;          // 0.2.43 shared pedestrians, when populationCapability was negotiated
    Message welcome{};
    Id joined{};
    /// Gameplay (protocol minor 2): result and notice records from the server.
    std::function<void(const Message &)> onText;
    std::function<void(Pose)> onSelfPose;
    /// The server's last pose of this player (server frame), for nearest-first car ordering and test claims.
    Pose selfPose() const { return self_; }
    Pose self_{};
    bool haveSelf{};
    /// Proximity voice (voiceCapability): voiceRelay and voiceState records from the server.
    std::function<void(const Message &)> onVoice;
    /// Server content (contentCapability): blob records answering sendFetch.
    std::function<void(const Message &)> onBlob;
    /// A014: called with the reason and tag-8 detail before a reject is thrown.
    std::function<void(Id, const std::string &)> onReject;
    /// `extraCaps`: gameplayCapability to log in and send commands after joining.
    ClientSession(Adapter &adapter, net::Endpoint &endpoint, net::Connection &io, bool includeSelf, Id started,
                  Id extraCaps = 0, unsigned delayMs = 200, bool requireReady = false, std::string hostProfile = {})
        : adapter(adapter), endpoint(endpoint), io(io), includeSelf(includeSelf), requireRuntimeReady(requireReady), renderDelayMs(delayMs),
          start(started), deadline(started) {
        hello.major = majorVersion;
        hello.minor = minorVersion;
        hello.caps = adapter.describe().capabilities | extraCaps;
        hello.compat = std::move(hostProfile);  // A014: informational host name (tag 8)
        hello.release = release::clientRelease;  // 0.2.41.1: tag 10, for servers with a minimum client version
        io.enqueue(encode(hello));
    }
    bool gameplay() const { return (welcome.caps & gameplayCapability) != 0; }
    const RenderClock &renderClock() const { return clock; }
    /// Sends a login (credential) or command line once active; returns the request id the
    /// result will carry (a login's result carries 0).
    Id sendText(Kind kind, const std::string &text) {
        if (!active() || !gameplay())
            throw std::runtime_error("gameplay is not available on this connection");
        if (kind == Kind::login && text.starts_with("sixm:") && (!io.secure() || !io.verified()))
            throw std::runtime_error("account credential requires a verified TLS connection");
        if (text.size() > maxText)
            throw std::runtime_error("command longer than 4096 bytes");
        Message m{kind};
        m.session = welcome.session;
        m.request = kind == Kind::login ? 0 : ++nextRequest;
        m.text = text;
        io.enqueue(encode(m));
        return m.request;
    }
    /// Connection maintenance and native frontend reads use an independent correlation range.
    static constexpr Id backgroundBase = Id(1) << 48;
    Id sendBackgroundCommand(const std::string &text) {
        if (!active() || !gameplay())
            throw std::runtime_error("gameplay is not available on this connection");
        Message m{Kind::command};
        m.session = welcome.session;
        m.request = backgroundBase + ++nextProbe;
        m.text = text;
        io.enqueue(encode(m));
        return m.request;
    }
    bool active() const { return phase == Phase::active; }
    bool voice() const { return (welcome.caps & voiceCapability) != 0; }
    bool content() const { return (welcome.caps & contentCapability) != 0; }
    /// 0.2.43: the samples of the pedestrians this game runs (at most maxOwnedSamples; the rest next time).
    bool sendOwnedSamples(std::vector<OwnedSample> samples, bool attitude = false) {
        if (!active() || !npcs || samples.empty()) return false;
        if (samples.size() > maxOwnedSamples) samples.resize(maxOwnedSamples);
        Message m{Kind::ownedSamples};
        m.session = welcome.session;
        m.ownedAttitude = attitude && traffic();
        m.owned = std::move(samples);
        io.enqueue(encode(m));
        npcs->samplesSent += m.owned.size();
        return true;
    }
    bool weapons() const { return (welcome.caps & weaponCapability) != 0; }
    /// 0.2.43 cars: the server's NPC and parked cars (granted only while [population] has traffic or parked).
    /// The server has cars of its own: its street's, or only scripts' drivers.
    bool traffic() const { return (welcome.caps & (trafficCapability | npcDriverCapability)) != 0; }
    /// ...and they are the street: this game shows none of its own then.
    bool street() const { return (welcome.caps & trafficCapability) != 0; }
    bool pedestrians() const { return (welcome.caps & populationCapability) != 0; }
    /// Review fix 6: the server runs police of its own (its game turns the game's own cops off only then).
    bool police() const { return (welcome.caps & policeCapability) != 0 && pedestrians(); }
    /// 0.2.43 fix: the server wants to know where this game puts people and cars (spotCapability).
    bool spotReports() const { return (welcome.caps & spotCapability) != 0; }
    /// Places near the local player (server frame), at most maxSpotReports a record.
    bool sendSpots(std::vector<SpotReport> spots) {
        if (!active() || !npcs || !spotReports() || spots.empty()) return false;
        if (spots.size() > maxSpotReports) spots.resize(maxSpotReports);
        Message m{Kind::spotReport};
        m.session = welcome.session;
        m.spots = std::move(spots);
        io.enqueue(encode(m));
        spotsSent += m.spots.size();
        return true;
    }
    std::uint64_t spotsSent{};
    /// 0.2.43 cars: owner paint or a parked car's first sample. The server checks visibility and distance.
    bool sendCarLook(Id entity, const std::string &look) {
        if (!active() || !npcs || !traffic() || look.empty() || look.size() > maxDressLook) return false;
        const auto &all = npcs->all();
        auto it = all.find(entity);
        if (it == all.end() || !it->second.mayReportPaint()) return false;
        Message m{Kind::carUpdate};
        m.session = welcome.session;
        m.entity = entity;
        m.generation = it->second.generation;
        m.text = look;
        io.enqueue(encode(m));
        // This game's copy already wears it (the server sends it to everyone else; a refused report only happens when
        // the car already has a look, which then came with its enter).
        if (auto &n = npcs->mutableAll()[entity]; n.paint.empty()) n.paint = look;
        return true;
    }
    /// A script's car this game runs is a wreck (said once for each car).
    bool sendWreck(Id entity) {
        if (!active() || !npcs || !(welcome.caps & npcDriverCapability)) return false;
        auto &all = npcs->mutableAll();
        auto it = all.find(entity);
        if (it == all.end() || !it->second.owner || !it->second.scripted || it->second.wreckSent) return false;
        it->second.wreckSent = true;
        Message m{Kind::carUpdate};
        m.session = welcome.session;
        m.entity = entity;
        m.generation = it->second.generation;
        m.status = carWrecked;
        io.enqueue(encode(m));
        return true;
    }
    /// 0.2.43 cars: the local player's enter/jack/exit state (from the game), on every intent while fresh (1 s).
    void setEntering(const EnteringState &e, Id now) { localEntering = e, localEnteringMs = now; }
    EnteringState localEntering{};
    Id localEnteringMs{};
    /// Other players' enter/jack/exit states as the server forwards them (player entity -> state, when received).
    struct RemoteEntering { EnteringState state; Id ms{}; };
    std::map<Id, RemoteEntering> remoteEntering;
    /// 0.2.44: other players' states as the server forwards them (player entity -> state, when received).
    struct RemoteState { PlayerState state; Id ms{}; };
    std::map<Id, RemoteState> remoteStates;
    /// The local player took a server car (reason claimEntered / claimHit).
    bool sendClaim(Id entity, std::uint8_t reason) {
        if (!active() || !npcs || !traffic()) return false;
        const auto &all = npcs->all();
        auto it = all.find(entity);
        if (it == all.end() || !it->second.vehicle) return false;
        Message m{Kind::claim};
        m.session = welcome.session;
        m.entity = entity;
        m.generation = it->second.generation;
        m.reason = reason;
        io.enqueue(encode(m));
        return true;
    }
    /// Asks for a piece of server content by hash. False when not sent now (not joined, or the
    /// connection is backed up); the caller asks again later.
    bool sendFetch(Id request, const std::string &hash, std::uint32_t offset) {
        if (!active() || !content() || io.queuedRecords() > 32) return false;
        Message m{Kind::fetch};
        m.session = welcome.session;
        m.request = request;
        m.offset = offset;
        m.text = hash;
        io.enqueue(encode(m));
        return true;
    }
    /// Sends a voice or voiceState record. Audio is dropped rather than queued behind a slow
    /// connection: false when not sent.
    bool sendVoice(Message m) {
        if (!active() || !voice() || (m.kind == Kind::voice && io.queuedRecords() > 32)) return false;
        m.session = welcome.session;
        io.enqueue(encode(m));
        return true;
    }
    /// 0.2.44: another player's posture, scenario or carry as it arrives (a "remote_state" line when it changes).
    void noteState(const Message &m, Id now) {
        if (!m.hasPlayerState || m.entity == welcome.entity) return;
        auto &r = remoteStates[m.entity];
        const auto &n = m.playerState;
        if (!r.ms || r.state.posture != n.posture || r.state.arg != n.arg || r.state.link != n.link ||
            r.state.linkRole != n.linkRole || r.state.serial != n.serial || m.kind == Kind::enter)
            std::cout << "{\"event\":\"remote_state\",\"player\":" << m.entity << ",\"enter\":"
                      << (m.kind == Kind::enter ? "true" : "false") << ",\"posture\":\"" << pstate::postureName(n.posture)
                      << "\",\"serial\":" << n.serial << ",\"arg\":" << n.arg << ",\"elapsed_ms\":" << n.elapsedMs
                      << ",\"link\":" << n.link << ",\"role\":" << unsigned(n.linkRole) << ",\"kind\":" << unsigned(n.linkKind) << "}\n";
        r = {n, now ? now : 1};
    }
    std::uint64_t batchesReceived{};
    /// One record from the server (a pose batch's entries come here one by one as pose records).
    void handle(Message m, Id now) {
        if (m.kind == Kind::reject) {
            if (onReject) onReject(m.reason, m.compat);
            throw std::runtime_error(m.reason == Id(Reason::insecure)
                                         ? std::string("join rejected: the server requires TLS (use --tls-pin)")
                                     : !m.compat.empty() ? "join rejected: " + compat::explain(m.compat)
                                                         : "join rejected: " + std::to_string(m.reason));
        }
        if (phase == Phase::welcome) {
            if (m.kind == Kind::welcome && (hello.caps & gameplayCapability) && !(m.caps & gameplayCapability))
                throw std::runtime_error("server does not offer gameplay (start it with --data)");
            if (m.kind != Kind::welcome || m.major != majorVersion || m.minor > hello.minor ||
                !m.session || !m.entity || m.hz < 10 || m.hz > 120 ||
                (m.caps & hello.caps) != m.caps || m.inventory != hello.inventory)
                throw std::runtime_error("invalid selection");
            bool spatial = (m.caps & spatialCapability) != 0;
            if (spatial != bool(m.frameId) || (spatial && (m.minor < 2 || m.frameEpoch != m.world)) ||
                ((hello.caps & spatialCapability) && !spatial))
                throw std::runtime_error("shared world frame unavailable or inconsistent");
            if ((m.caps & vehicleCapability) && !spatial)
                throw std::runtime_error("vehicles need the shared world frame");
            if ((hello.caps & spawnTargetCapability) && !(m.caps & spawnTargetCapability))
                throw std::runtime_error("Server does not offer verified spawn placement");
            if (requireRuntimeReady && !(m.caps & runtimeReadyCapability))
                throw std::runtime_error("Server does not enforce world and character readiness");
            welcome = m;
            replicas = std::make_unique<Replicas>(adapter, m.session, static_cast<unsigned>(m.hz));
            if (m.caps & vehicleCapability)
                vehicles = std::make_unique<VehicleReplicas>(adapter, m.session, static_cast<unsigned>(m.hz));
            if (m.caps & (populationCapability | trafficCapability | npcDriverCapability))
                npcs = std::make_unique<NpcEntities>(static_cast<unsigned>(m.hz));
            Message accept{Kind::accept};
            accept.session = m.session;
            io.enqueue(encode(accept));
            phase = Phase::baseline;
            return;
        }
        if (m.session != welcome.session)
            throw std::runtime_error("wrong epoch");
        if ((m.kind == Kind::enter || m.kind == Kind::pose) &&
            (m.frameId != welcome.frameId || m.frameEpoch != welcome.frameEpoch))
            throw std::runtime_error("snapshot belongs to another world frame");
        if ((m.kind == Kind::enter || m.kind == Kind::pose) && (m.player || !m.playerName.empty()) && !(welcome.caps & playerTagCapability))
            throw ProtocolError("unnegotiated player tag");
        if (m.jump && !(welcome.caps & jumpCapability)) throw ProtocolError("unnegotiated jump");
        if (m.hasWeapon && !(welcome.caps & weaponCapability)) throw ProtocolError("unnegotiated weapon");
        if (m.hasPlayerState && !(welcome.caps & playerStateCapability)) throw ProtocolError("unnegotiated player state");
        if (m.hasPowerState && !(welcome.caps & powersCapability)) throw ProtocolError("unnegotiated power state");
        if (m.hasPowerAim && !(welcome.caps & powersCapability)) throw ProtocolError("unnegotiated power aim");
        // 0.2.43: a server car (tag 13 kind 6/7, or a pose of one) carries tag 5 with trafficCapability alone.
        const bool serverCar = traffic() && npcs && ((m.hasIdentity && (m.identity.kind == entityNpcVehicle || m.identity.kind == entityParkedVehicle)) ||
                                                     (m.kind == Kind::pose && npcs->all().count(m.entity)));
        if ((m.hasVehicle || m.vehicleSpawn || m.vehicleControl) && !vehicles && !serverCar) throw ProtocolError("unnegotiated vehicle");
        if ((m.hasDress || m.kind == Kind::own) && m.hasDress && !traffic()) throw ProtocolError("unnegotiated traffic");
        if (m.hasDriveOrder && !(welcome.caps & npcDriverCapability)) throw ProtocolError("unnegotiated driver");
        if ((m.hasIdentity || m.hasOwnership || m.kind == Kind::own) && !npcs) throw ProtocolError("unnegotiated population");
        if (phase == Phase::baseline) {
            if (m.kind == Kind::enter && baseline.size() < 32) {
                noteState(m, now);
                baseline.push_back(m);
                return;
            }
            if (m.kind != Kind::baselineEnd)
                throw std::runtime_error("invalid baseline");
            for (auto &entry : baseline)
                apply(entry);
            baseline.clear();
            anchorTick = m.tick;
            anchorTime = now;
            Message ack = m;
            ack.kind = Kind::ack;
            io.enqueue(encode(ack));
            phase = Phase::ready;
            return;
        }
        if (m.kind == Kind::ready && phase == Phase::ready) {
            phase = Phase::active;
            joined = now;
            std::cout << "{\"event\":\"active\",\"session\":" << m.session
                      << ",\"entity\":" << welcome.entity << ",\"player\":" << welcome.player
                      << ",\"frame\":\"" << welcome.frameId << "\",\"epoch\":\"" << welcome.frameEpoch << "\""
                      << ",\"awaiting_world\":" << ((welcome.caps & runtimeReadyCapability) ? "true" : "false")
                      << ",\"join_ms\":" << now - start << "}\n";
            return;
        }
        if (m.kind == Kind::blob) {
            if (!content()) throw ProtocolError("unnegotiated content");
            if (phase == Phase::active && onBlob) onBlob(m);
            deadline.heard(now, phase == Phase::active);
            return;
        }
        if (m.kind == Kind::voiceRelay || m.kind == Kind::voiceState) {
            if (!voice()) throw ProtocolError("unnegotiated voice");
            if (phase == Phase::active && onVoice) onVoice(m);
            return;
        }
        if ((m.kind == Kind::result || m.kind == Kind::notice) && phase == Phase::active && gameplay()) {
            if (onText)
                onText(m);
            deadline.heard(now, phase == Phase::active);
            return;
        }
        if (npcs && phase == Phase::active && npcs->handles(m)) {  // 0.2.43: server pedestrians, not players
            // The clock first: a pose is stamped with the time its tick is for, not with when it happened to arrive.
            if (m.tick && (m.kind == Kind::pose || m.kind == Kind::enter)) clock.observe(m.tick, now, welcome.hz);
            npcs->apply(m, now, m.tick && m.kind == Kind::pose ? clock.poseTime(m.tick, now, static_cast<unsigned>(welcome.hz)) : 0);
            deadline.heard(now, phase == Phase::active);
            return;
        }
        if (m.kind != Kind::enter && m.kind != Kind::leaveScope && m.kind != Kind::destroy &&
            m.kind != Kind::pose)
            throw std::runtime_error("unexpected server record");
        if ((m.kind==Kind::enter || m.kind==Kind::pose) && m.entity==welcome.entity) self_ = m.position, haveSelf = true;
        if (m.hasEntering && !traffic()) throw ProtocolError("unnegotiated entering state");
        if (m.hasEntering && m.entity != welcome.entity) {
            auto &r = remoteEntering[m.entity];
            if (!(r.state == m.entering))
                std::cout << "{\"event\":\"remote_entering\",\"player\":" << m.entity << ",\"car\":" << m.entering.car << ",\"seat\":"
                          << int(m.entering.seat) << ",\"flags\":" << int(m.entering.flags) << "}\n";
            r = {m.entering, now};
        }
        noteState(m, now);
        if (onSelfPose && (m.kind==Kind::enter || m.kind==Kind::pose) && m.entity==welcome.entity)
            onSelfPose(m.position);
        if (vehicles && (m.kind==Kind::enter || m.kind==Kind::pose) && m.entity==welcome.entity)
            vehicles->setViewer(m.position);  // 0.2.43: nearest cars first
        if (!includeSelf && m.kind==Kind::pose && m.entity!=welcome.entity && replicas->visible().contains(m.entity)) {
            auto& prior=lastReceipt[m.entity];
            std::cout<<"{\"event\":\"remote_snapshot_receipt\",\"entity\":"<<m.entity<<",\"tick\":"<<m.tick
                     <<",\"receive_ms\":"<<now<<",\"interval_ms\":"<<(prior ? now-prior : 0)<<"}\n";
            prior=now;
        }
        if(m.kind==Kind::destroy || m.kind==Kind::leaveScope) lastReceipt.erase(m.entity);
        apply(m);
        if (m.tick > anchorTick) {
            anchorTick = m.tick;
            anchorTime = now;
        }
        if (m.tick && (m.kind == Kind::pose || m.kind == Kind::enter)) clock.observe(m.tick, now, welcome.hz);
        deadline.heard(now, phase == Phase::active);
    }
    /// The main loop starts: the client's own slow start (adapter, voice, CEF) does not count against the server.
    void startWaiting(Id now) { deadline.restart(now, phase == Phase::active); }
    /// r3 review fix 5: in the session and nothing heard from the server for LinkDeadline::problemMs (shown on the HUD).
    bool linkTroubled(Id now) const { return phase == Phase::active && deadline.troubled(now); }
    Id linkSilentMs(Id now) const { return phase == Phase::active ? deadline.silentMs(now) : 0; }
    /// 0.2.43 fix 3: the client clock (millis) minus the server's (ms), as the render clock measures it; unknown before the
    /// first snapshot. The server's clock now is millis() minus this.
    std::optional<double> serverClockOffsetMs() const { return clock.started ? std::optional<double>(clock.offsetMs) : std::nullopt; }
    void receive(Id now) {
        endpoint.poll();
        for (auto &bytes : io.receive()) {
            if (phase != Phase::active) deadline.heard(now, false);  // joining: every record shows the server is there
            auto m = decode(bytes);
            if (m.kind == Kind::poseBatch) {
                // Smooth sync E: each entry is a pose record of the entity this client has in view with that generation.
                if (!(welcome.caps & poseBatchCapability)) throw ProtocolError("unnegotiated pose batch");
                if (m.session != welcome.session) throw std::runtime_error("wrong epoch");
                if (phase != Phase::ready && phase != Phase::active) throw std::runtime_error("unexpected pose batch");
                ++batchesReceived;
                for (const auto &b : m.batch) {
                    Message pose{Kind::pose};
                    pose.session = m.session;
                    pose.entity = b.entity;
                    pose.tick = m.tick;
                    pose.frameId = welcome.frameId;
                    pose.frameEpoch = welcome.frameEpoch;
                    pose.position = b.pose;
                    pose.teleport = (b.flags & batchTeleport) ? 1 : 0;
                    if (b.flags & batchVehicle) {
                        if (!vehicles) throw ProtocolError("unnegotiated vehicle");
                        const auto &all = vehicles->visible();
                        const auto it = all.find(b.entity);
                        if (it == all.end() || std::uint8_t(it->second.generation) != b.generation || it->second.control) continue;
                        pose.generation = it->second.generation;
                        pose.hasVehicle = true;
                        pose.vehicle = {b.pose, {b.pitch, b.roll, b.velocity.x, b.velocity.y, b.velocity.z, b.yawRate}};
                    } else {
                        const auto &all = replicas->visible();
                        const auto it = all.find(b.entity);
                        if (b.entity == welcome.entity && !includeSelf) {
                            pose.generation = 0;  // this player's own pose (never a replica here): no generation to match
                        } else if (it == all.end() || std::uint8_t(it->second.generation) != b.generation) {
                            continue;
                        } else {
                            pose.generation = it->second.generation;
                            pose.playerName = it->second.playerName;  // tags come on enter and on change, not in batches
                            pose.player = it->second.player;
                        }
                        pose.hasPlayerSample = true;
                        pose.playerSample.velocity = b.velocity;
                    }
                    handle(std::move(pose), now);
                }
                continue;
            }
            handle(std::move(m), now);
        }
        if (io.ended() || deadline.passed(now))
            throw std::runtime_error("connection closed or timed out");
    }
    void update(Id now) {
        const bool sampling = (welcome.caps & playerSampleCapability) != 0;
        if (syncDue(nextInput, now, sampling ? 33 : 50)) {
            Message input{Kind::intent};
            input.session = welcome.session;
            input.entity = welcome.entity;
            input.grant = welcome.grant;
            input.sequence = ++seq;
            input.stamp = now - start;
            input.frameId = welcome.frameId;
            input.frameEpoch = welcome.frameEpoch;
            input.motion = adapter.input(now - joined);
            if (welcome.caps & jumpCapability) input.jump = adapter.takeLocalJump() ? 1 : 0;
            if (traffic() && localEntering.flags && now - localEnteringMs <= 1000) {  // 0.2.43: entering/jacking a shared car
                input.hasEntering = true;
                input.entering = localEntering;
            }
            if (welcome.caps & weaponCapability)  // 0.2.43: what the player holds and does (WEAPONS.md 3b rates)
                if (const auto w = adapter.localWeapon(now)) {
                    input.hasWeapon = true;
                    input.weapon = *w;
                }
            if (welcome.caps & playerStateCapability)  // 0.2.44: posture, scenario, carry (on change, refreshed each second)
                if (const auto st = adapter.localState(now)) {
                    input.hasPlayerState = true;
                    input.playerState = *st;
                }
            if (welcome.caps & powersCapability)  // flying, a super jump (on change, refreshed each second)
                if (const auto st = adapter.localPower(now)) {
                    input.hasPowerState = true;
                    input.powerState = *st;
                }
            if (welcome.caps & powersCapability)  // heat vision: where it goes, on every intent while it is on
                if (const auto aim = adapter.localAim(now)) {
                    input.hasPowerAim = true;
                    input.powerAim = *aim;
                }
            if (sampling)  // smooth sync B: the game's own position and velocity, about 30 times a second
                if (const auto local = adapter.localSample(now - joined, haveSelf ? &self_ : nullptr)) {
                    input.hasPlayerSample = true;
                    input.playerSample = {local->pose, local->velocity};
                    if (!valid(input.playerSample)) input.hasPlayerSample = false;
                }
            io.enqueue(encode(input));
        }
        if (vehicles && syncDue(nextVehicleSample, now, 50)) {
            for (Id after = 0; const auto sample = vehicles->driverSample(welcome, ++vehicleSeq, now - start, after); after = sample->entity)
                io.enqueue(encode(*sample));
        }
        // Before the first live pose a stalled baseline must not advance
        // the monotone session clock past the prediction bound either.
        const double sinceAnchor = double(now - std::min(now, anchorTime)) - renderDelayMs;
        renderTick = std::max(renderTick, clock.started ? clock.advance(now, renderDelayMs, welcome.hz)
            : double(anchorTick) + std::min(sinceAnchor, RenderClock::predictionLimitMs) * welcome.hz / 1000);
        replicas->render(renderTick, now);
        // 0.2.42 desync counters: remote players' buffer lead, late and held frames, late-guess corrections.
        const auto hz = static_cast<unsigned>(welcome.hz);
        if (const auto line = replicas->report(now, hz, clock.delayMs(renderDelayMs, hz), clock.jitterMs, clock.snaps);
            !line.empty())
            std::cout << line;
        if (vehicles)
            vehicles->render(renderTick, now);
    }
    /// After an error: tell the server if the line still stands, and wait for nothing.
    void farewell() noexcept {
        try {
            if (!welcome.session || io.ended()) return;
            Message bye{Kind::bye};
            bye.session = welcome.session;
            io.enqueue(encode(bye));
            io.flush();
        } catch (...) {
        }
    }
    void leave() {
        Message bye{Kind::bye};
        bye.session = welcome.session;
        io.enqueue(encode(bye));
        // Same budget as every other session deadline: under CPU contention the server can take
        // longer than a second to drain the Bye and close (A009 flake investigation).
        auto end = millis() + 5000;
        while (!io.drained() && millis() < end) {
            endpoint.poll();
            io.flush();
            std::this_thread::yield();
        }
        if (!io.drained())
            throw std::runtime_error("leave timed out");
        while (!io.ended() && millis() < end) {
            endpoint.poll();
            (void)io.receive();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!io.ended())
            throw std::runtime_error("server did not close session");
    }
};
} // namespace sixm
