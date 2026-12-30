#include "protocol/codec.hpp"
#include "shared/drive_style.hpp"
#include "shared/hoverbike.hpp"
#include "shared/player_tag.hpp"
#include <algorithm>
#include <bit>
#include <type_traits>
namespace sixm {
namespace {
struct Writer {
    Bytes bytes;
    template <class T> void operator()(T &value) {
        if constexpr (std::is_same_v<T, std::string>) {
            if (value.size() > maxText)
                throw ProtocolError("text too long");
            auto n = static_cast<uint16_t>(value.size());
            (*this)(n);
            bytes.append(value.begin(), value.end());
        } else if constexpr (std::is_same_v<T, float>) {
            auto bits = std::bit_cast<uint32_t>(value);
            (*this)(bits);
        } else
            for (size_t i = 0; i < sizeof(T); ++i)
                bytes.push_back(static_cast<unsigned char>(value >> (8 * i)));
    }
};
struct Reader {
    const Bytes &bytes;
    size_t pos{};
    template <class T> void operator()(T &value) {
        if constexpr (std::is_same_v<T, std::string>) {
            uint16_t n{};
            (*this)(n);
            if (n > maxText || n > bytes.size() - pos)
                throw ProtocolError("invalid text size");
            value.assign(bytes.begin() + pos, bytes.begin() + pos + n);
            pos += n;
        } else if constexpr (std::is_same_v<T, float>) {
            uint32_t bits{};
            (*this)(bits);
            value = std::bit_cast<float>(bits);
        } else {
            if (bytes.size() - pos < sizeof(T))
                throw ProtocolError("truncated record");
            value = 0;
            for (size_t i = 0; i < sizeof(T); ++i)
                value |= static_cast<T>(bytes[pos++]) << (8 * i);
        }
    }
};
bool validContentHash(const std::string &s) {
    if (s.size() != 64) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}
bool validReleaseText(const std::string &s) {
    if (s.empty() || s.size() > 32 || s.front() == '.' || s.back() == '.') return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || c == '.')) return false;
    return true;
}
bool validCompat(const std::string &s) {
    if (s.empty() || s.size() > 256) return false;
    for (unsigned char c : s)
        if (c < 0x20 || c > 0x7e) return false;
    return true;
}
// Voice frames: a count (u8, at most maxVoiceFrames), then each frame as u16 length and bytes.
// A record without frames is only valid as the end of a talk spurt.
bool validDriveOrder(const DriveOrder &o) {
    return o.order < DriveOrder::count && o.style < drive::styleCount && o.speed >= 0.f && o.speed <= drive::maxSpeed &&
           std::isfinite(o.x) && std::isfinite(o.y) && std::isfinite(o.z) && std::abs(o.x) < 1e6f && std::abs(o.y) < 1e6f && std::abs(o.z) < 1e6f;
}
template <class Archive> void voiceFrames(Message &m, Archive &ar) {
    if constexpr (std::is_same_v<Archive, Writer>) {
        if (m.voiceFrames.size() > maxVoiceFrames || (m.voiceFrames.empty() && !(m.voiceFlags & voiceEnd)))
            throw ProtocolError("invalid voice frame count");
        auto count = static_cast<uint8_t>(m.voiceFrames.size());
        ar(count);
        for (const auto &frame : m.voiceFrames) {
            if (frame.empty() || frame.size() > maxVoiceFrameBytes)
                throw ProtocolError("invalid voice frame size");
            auto n = static_cast<uint16_t>(frame.size());
            ar(n);
            ar.bytes.append(frame);
        }
    } else {
        uint8_t count{};
        ar(count);
        if (count > maxVoiceFrames || (!count && !(m.voiceFlags & voiceEnd)))
            throw ProtocolError("invalid voice frame count");
        m.voiceFrames.clear();
        for (uint8_t i = 0; i < count; ++i) {
            uint16_t n{};
            ar(n);
            if (!n || n > maxVoiceFrameBytes || n > ar.bytes.size() - ar.pos)
                throw ProtocolError("invalid voice frame size");
            m.voiceFrames.emplace_back(ar.bytes.begin() + ar.pos, ar.bytes.begin() + ar.pos + n);
            ar.pos += n;
        }
    }
}
// A blob's bytes: u32 length (at most maxBlobBytes) then the bytes. The piece must lie inside the
// file: offset + length <= total, and only an empty file has an empty piece.
template <class Archive> void blobBytes(Message &m, Archive &ar) {
    if constexpr (std::is_same_v<Archive, Writer>) {
        if (m.blob.size() > maxBlobBytes || m.offset > m.total || m.blob.size() > m.total - m.offset)
            throw ProtocolError("invalid blob size");
        auto n = static_cast<uint32_t>(m.blob.size());
        ar(n);
        ar.bytes.append(m.blob);
    } else {
        uint32_t n{};
        ar(n);
        if (n > maxBlobBytes || n > ar.bytes.size() - ar.pos || m.offset > m.total || n > m.total - m.offset)
            throw ProtocolError("invalid blob size");
        m.blob.assign(ar.bytes.begin() + ar.pos, ar.bytes.begin() + ar.pos + n);
        ar.pos += n;
    }
}
// ownedSamples: count (u8, 1..maxOwnedSamples), then each sample: entity, grant (u64), x, y, z, heading, vx, vy, vz (f32).
template <class Archive> void ownedSamples(Message &m, Archive &ar) {
    std::uint8_t count = static_cast<std::uint8_t>(m.owned.size());
    if constexpr (std::is_same_v<Archive, Writer>) {
        if (m.owned.empty() || m.owned.size() > maxOwnedSamples) throw ProtocolError("invalid owned sample count");
    }
    ar(count);
    if constexpr (!std::is_same_v<Archive, Writer>) {
        if (!count || count > maxOwnedSamples) throw ProtocolError("invalid owned sample count");
        m.owned.assign(count, {});
    }
    for (auto &s : m.owned) {
        ar(s.entity); ar(s.grant);
        ar(s.x); ar(s.y); ar(s.z); ar(s.heading); ar(s.vx); ar(s.vy); ar(s.vz);
        if (!s.entity || !s.grant) throw ProtocolError("invalid owned sample");
        for (float v : {s.x, s.y, s.z, s.heading, s.vx, s.vy, s.vz})
            if (!std::isfinite(v)) throw ProtocolError("invalid owned sample");
    }
}
// spotReport: count (u8, 1..maxSpotReports), then each spot: kind (u8: sidewalk, road, kerb), x, y, z, heading (f32).
template <class Archive> void spotReports(Message &m, Archive &ar) {
    std::uint8_t count = static_cast<std::uint8_t>(m.spots.size());
    if constexpr (std::is_same_v<Archive, Writer>) {
        if (m.spots.empty() || m.spots.size() > maxSpotReports) throw ProtocolError("invalid spot count");
    }
    ar(count);
    if constexpr (!std::is_same_v<Archive, Writer>) {
        if (!count || count > maxSpotReports) throw ProtocolError("invalid spot count");
        m.spots.assign(count, {});
    }
    for (auto &s : m.spots) {
        ar(s.kind); ar(s.x); ar(s.y); ar(s.z); ar(s.heading);
        if (s.kind < spotSidewalk || s.kind > spotKerb) throw ProtocolError("invalid spot");
        for (float v : {s.x, s.y, s.z, s.heading})
            if (!std::isfinite(v)) throw ProtocolError("invalid spot");
    }
}
// Smooth sync E: quantised pose batch entries (codec.hpp BatchPose).
inline std::int16_t quantAngle(float degrees) {
    const float a = std::isfinite(degrees) ? std::remainder(degrees, 360.f) : 0.f;
    return static_cast<std::int16_t>(std::clamp(std::lround(a * (32768.f / 180.f)), -32768l, 32767l));
}
inline float unquantAngle(std::int16_t q) { return float(q) * (180.f / 32768.f); }
inline std::int16_t quantSpeed(float mps) {  // cm/s
    return static_cast<std::int16_t>(std::clamp(std::lround(std::isfinite(mps) ? mps * 100.f : 0.f), -32767l, 32767l));
}
inline std::int16_t quantYawRate(float dps) {  // 1/40 degree per second
    return static_cast<std::int16_t>(std::clamp(std::lround(std::isfinite(dps) ? dps * 40.f : 0.f), -32767l, 32767l));
}
template <class Archive> void batchPoses(Message &m, Archive &ar) {
    if constexpr (std::is_same_v<Archive, Writer>) {
        if (m.batch.empty() || m.batch.size() > maxBatchPoses || m.tick > 0xFFFFFFFFull) throw ProtocolError("invalid pose batch");
    }
    auto tick = static_cast<std::uint32_t>(m.tick);
    auto count = static_cast<std::uint16_t>(m.batch.size());
    ar(tick); ar(count);
    if constexpr (!std::is_same_v<Archive, Writer>) {
        if (!count || count > maxBatchPoses) throw ProtocolError("invalid pose batch");
        m.tick = tick;
        m.batch.assign(count, {});
    }
    for (auto &b : m.batch) {
        std::uint32_t entity = static_cast<std::uint32_t>(b.entity);
        std::int16_t heading = quantAngle(b.pose.heading), vx = quantSpeed(b.velocity.x), vy = quantSpeed(b.velocity.y),
                     vz = quantSpeed(b.velocity.z), pitch = quantAngle(b.pitch), roll = quantAngle(b.roll), yaw = quantYawRate(b.yawRate);
        if constexpr (std::is_same_v<Archive, Writer>) {
            if (!b.entity || b.entity > 0xFFFFFFFFull || b.flags > (batchTeleport | batchVehicle) || !std::isfinite(b.pose.x) ||
                !std::isfinite(b.pose.y) || !std::isfinite(b.pose.z) || std::abs(b.pose.x) >= 1e7f || std::abs(b.pose.y) >= 1e7f ||
                std::abs(b.pose.z) >= 1e7f)
                throw ProtocolError("invalid pose batch entry");
        }
        ar(entity); ar(b.generation); ar(b.flags);
        ar(b.pose.x); ar(b.pose.y); ar(b.pose.z);
        ar(heading); ar(vx); ar(vy); ar(vz);
        if (b.flags & batchVehicle) { ar(pitch); ar(roll); ar(yaw); }
        if constexpr (!std::is_same_v<Archive, Writer>) {
            if (!entity || b.flags > (batchTeleport | batchVehicle) || !std::isfinite(b.pose.x) || !std::isfinite(b.pose.y) ||
                !std::isfinite(b.pose.z) || std::abs(b.pose.x) >= 1e7f || std::abs(b.pose.y) >= 1e7f || std::abs(b.pose.z) >= 1e7f)
                throw ProtocolError("invalid pose batch entry");
            b.entity = entity;
            b.pose.heading = unquantAngle(heading);
            b.velocity = {vx / 100.f, vy / 100.f, vz / 100.f};
            if (b.flags & batchVehicle) {
                b.pitch = unquantAngle(pitch);
                b.roll = unquantAngle(roll);
                b.yawRate = yaw / 40.f;
            }
        }
    }
}
template <class Archive> void fields(Message &m, Archive &ar) {
    auto tuple = [&](auto &...v) { (ar(v), ...); };
    switch (m.kind) {
    case Kind::hello:
        tuple(m.major, m.minMinor, m.minor, m.caps, m.inventory);
        break;
    case Kind::welcome:
        tuple(m.major, m.minor, m.world, m.session, m.player, m.entity, m.grant, m.hz, m.caps,
              m.inventory);
        break;
    case Kind::accept:
    case Kind::ready:
    case Kind::bye:
        tuple(m.session);
        break;
    case Kind::baselineEnd:
    case Kind::ack:
        tuple(m.session, m.tick);
        break;
    case Kind::enter:
    case Kind::pose:
        tuple(m.session, m.entity, m.generation, m.tick, m.position.x, m.position.y, m.position.heading,
              m.teleport);
        break;
    case Kind::intent:
        tuple(m.session, m.entity, m.grant, m.sequence, m.stamp, m.motion.dx, m.motion.dy,
              m.motion.heading);
        break;
    case Kind::leaveScope:
    case Kind::destroy:
    case Kind::own:
        tuple(m.session, m.entity, m.generation);
        break;
    case Kind::ownedSamples:
        tuple(m.session);
        ownedSamples(m, ar);
        break;
    case Kind::claim:
        tuple(m.session, m.entity, m.generation, m.reason);
        break;
    case Kind::spotReport:
        tuple(m.session);
        spotReports(m, ar);
        break;
    case Kind::carUpdate:
        tuple(m.session, m.entity, m.generation, m.status, m.text);
        break;
    case Kind::reject:
        tuple(m.reason);
        break;
    case Kind::login:
    case Kind::notice:
        tuple(m.session, m.text);
        break;
    case Kind::command:
        tuple(m.session, m.request, m.text);
        break;
    case Kind::result:
        tuple(m.session, m.request, m.status, m.text);
        break;
    case Kind::info:
        tuple(m.request);
        break;
    case Kind::status:
        tuple(m.request, m.players, m.capacity, m.text);
        break;
    case Kind::voice:
    case Kind::voiceRelay: {
        auto sequence = static_cast<uint32_t>(m.sequence);
        tuple(m.session);
        if (m.kind == Kind::voiceRelay) tuple(m.player, m.entity);
        tuple(sequence, m.voiceFlags);
        m.sequence = sequence;
        if (m.kind == Kind::voiceRelay) tuple(m.voiceDistance, m.voicePan, m.voiceRange);
        voiceFrames(m, ar);
        break;
    }
    case Kind::voiceState:
        tuple(m.session, m.player, m.entity, m.voiceFlags, m.voiceRange);
        break;
    case Kind::fetch:
        tuple(m.session, m.request, m.offset, m.text);
        if (!validContentHash(m.text)) throw ProtocolError("invalid content hash");
        break;
    case Kind::blob:
        tuple(m.session, m.request, m.status, m.total, m.offset);
        blobBytes(m, ar);
        break;
    case Kind::poseBatch:
        tuple(m.session);
        batchPoses(m, ar);
        break;
    default:
        throw ProtocolError("unknown message type");
    }
}
} // namespace
Bytes encode(Message m) {
    Writer writer;
    writer.bytes.push_back(static_cast<unsigned char>(m.kind));
    fields(m, writer);
    if (m.frameId) {
        uint8_t tag = 1;
        uint16_t length = m.kind == Kind::welcome ? 16 : 20;
        writer(tag);
        writer(length);
        writer(m.frameId);
        writer(m.frameEpoch);
        if (m.kind == Kind::intent) writer(m.motion.dz);
        else if (m.kind == Kind::enter || m.kind == Kind::pose) writer(m.position.z);
        else if (m.kind != Kind::welcome) throw ProtocolError("unexpected spatial extension");
    }
    if (!m.compat.empty()) {
        if ((m.kind != Kind::hello && m.kind != Kind::reject) || !validCompat(m.compat))
            throw ProtocolError("invalid compatibility extension");
        uint8_t tag = 8;
        uint16_t length = static_cast<uint16_t>(m.compat.size());
        writer(tag);
        writer(length);
        writer.bytes.insert(writer.bytes.end(), m.compat.begin(), m.compat.end());
    }
    if (!m.release.empty()) {
        if (m.kind != Kind::hello || !validReleaseText(m.release))
            throw ProtocolError("invalid release extension");
        uint8_t tag = 10;
        uint16_t length = static_cast<uint16_t>(m.release.size());
        writer(tag);
        writer(length);
        writer.bytes.insert(writer.bytes.end(), m.release.begin(), m.release.end());
    }
    if (m.player && (m.kind == Kind::pose || m.kind == Kind::enter)) {
        uint8_t tag = 3;
        uint16_t length = sizeof(Id);
        writer(tag); writer(length); writer(m.player);
    }
    if (!m.playerName.empty()) {
        if ((m.kind != Kind::enter && m.kind != Kind::pose) || !usablePlayerName(m.playerName))
            throw ProtocolError("invalid player tag");
        uint8_t tag = 2;
        writer(tag);
        writer(m.playerName);
    }
    if (m.hasVehicle) {
        if (m.kind != Kind::intent && m.kind != Kind::enter && m.kind != Kind::pose)
            throw ProtocolError("unexpected vehicle extension");
        if (!valid(m.vehicle))
            throw ProtocolError("invalid vehicle transform");
        uint8_t tag = 5;
        uint16_t length = m.kind == Kind::intent ? 40 : 24;
        writer(tag);
        writer(length);
        if (m.kind == Kind::intent) {
            writer(m.vehicle.pose.x); writer(m.vehicle.pose.y); writer(m.vehicle.pose.z); writer(m.vehicle.pose.heading);
        }
        writer(m.vehicle.motion.pitch); writer(m.vehicle.motion.roll); writer(m.vehicle.motion.vx);
        writer(m.vehicle.motion.vy); writer(m.vehicle.motion.vz); writer(m.vehicle.motion.yawRate);
    }
    if (m.vehicleSpawn || m.vehicleModel) {
        if (m.kind != Kind::enter || !m.hasVehicle || !m.vehicleSpawn)
            throw ProtocolError("invalid vehicle identity");
        uint8_t tag = 6;
        uint16_t length = 16;
        writer(tag); writer(length); writer(m.vehicleModel); writer(m.vehicleSpawn);
    }
    if (m.vehicleControl) {
        if ((m.kind != Kind::enter && m.kind != Kind::pose) || !m.hasVehicle)
            throw ProtocolError("invalid vehicle control");
        uint8_t tag = 7;
        uint16_t length = sizeof(Id);
        writer(tag); writer(length); writer(m.vehicleControl);
    }
    if (m.flightSpeed) {
        if (!m.vehicleControl || m.flightSpeed < 15 || m.flightSpeed > 75)
            throw ProtocolError("invalid flight grant");
        uint8_t tag = 20;
        uint16_t length = 1;
        writer(tag); writer(length); writer(m.flightSpeed);
    }
    if (m.hasFlightState) {
        if (!m.hasVehicle || m.vehicleControl || (m.kind != Kind::intent && m.kind != Kind::enter && m.kind != Kind::pose))
            throw ProtocolError("invalid flight state");
        uint8_t tag = 21, active = m.vehicle.flying ? 1 : 0;
        uint16_t length = 1;
        writer(tag); writer(length); writer(active);
        // Keep tag 21 strictly boolean for old clients. They skip tag 22 as
        // an unknown extension, while still seeing the correct hover state.
        if (m.vehicle.boosting) {
            if (!m.vehicle.flying) throw ProtocolError("boost without flight");
            uint8_t boostTag = 22;
            uint16_t empty = 0;
            writer(boostTag); writer(empty);
        }
        if (m.vehicle.hasHover) {
            if (!m.vehicle.flying || !hover::State::valid(m.vehicle.hover)) throw ProtocolError("invalid hover state");
            uint8_t hoverTag = 25;
            writer(hoverTag); writer(length); writer(m.vehicle.hover);
        }
    }
    if (m.hoverGrant) {
        if (!m.flightSpeed || (m.hoverGrant & ~hover::Grant::known) || !(m.hoverGrant & hover::Grant::hover))
            throw ProtocolError("invalid hover grant");
        uint8_t tag = 26;
        uint16_t length = 1;
        writer(tag); writer(length); writer(m.hoverGrant);
    }
    if (m.kind == Kind::intent && m.teleport) {
        // 0.2.41: a driver's vehicle sample that relocates the car (its game moved it at once, or the client resyncs
        // after a run of refusals). An empty extension: older servers skip it and treat the sample as usual.
        if (!m.hasVehicle || m.teleport != 1)
            throw ProtocolError("invalid vehicle relocation");
        uint8_t tag = 9;
        uint16_t length = 0;
        writer(tag); writer(length);
    }
    if (m.hasIdentity) {
        if (m.kind != Kind::enter && m.kind != Kind::own) throw ProtocolError("unexpected entity identity");
        uint8_t tag = 13;
        uint16_t length = 17;
        writer(tag); writer(length);
        writer(m.identity.kind); writer(m.identity.model); writer(m.identity.look); writer(m.identity.generation);
    }
    if (m.hasOwnership) {
        if ((m.kind != Kind::enter && m.kind != Kind::own) || !m.ownership.grant || m.ownership.role > 1)
            throw ProtocolError("invalid ownership");
        const bool drive = m.ownership.intent == intentDriveWander;
        if (drive && !(std::isfinite(m.ownership.cruise) && m.ownership.cruise >= 0 && m.ownership.cruise <= 80))
            throw ProtocolError("invalid drive intent");
        uint8_t tag = 14;
        uint16_t length = drive ? 18 : 10;
        writer(tag); writer(length);
        writer(m.ownership.grant); writer(m.ownership.role); writer(m.ownership.intent);
        if (drive) { writer(m.ownership.cruise); writer(m.ownership.style); }
    }
    if (m.hasDress) {
        if ((m.kind != Kind::enter && m.kind != Kind::own) || m.dress.look.size() > maxDressLook)
            throw ProtocolError("invalid entity dress");
        uint8_t tag = 15;
        uint16_t length = static_cast<uint16_t>(12 + m.dress.look.size());
        writer(tag); writer(length);
        writer(m.dress.driverModel); writer(m.dress.driverOutfit);
        writer.bytes.append(m.dress.look.begin(), m.dress.look.end());
    }
    if (m.hasDriveOrder) {
        if ((m.kind != Kind::enter && m.kind != Kind::own) || !validDriveOrder(m.driveOrder)) throw ProtocolError("invalid drive order");
        uint8_t tag = driveOrderTag;
        uint16_t length = driveOrderBytes;
        writer(tag); writer(length);
        writer(m.driveOrder.order); writer(m.driveOrder.style); writer(m.driveOrder.speed);
        writer(m.driveOrder.x); writer(m.driveOrder.y); writer(m.driveOrder.z);
    }
    if (m.hasEntering) {
        if ((m.kind != Kind::intent && m.kind != Kind::enter && m.kind != Kind::pose) || m.entering.flags > 15 ||
            m.entering.seat < -2 || m.entering.seat > 15)
            throw ProtocolError("invalid entering state");
        uint8_t tag = 17;
        uint16_t length = 10;
        writer(tag); writer(length);
        writer(m.entering.car);
        auto seat = static_cast<uint8_t>(m.entering.seat);
        writer(seat); writer(m.entering.flags);
    }
    if (m.ownedAttitude) {
        if (m.kind != Kind::ownedSamples) throw ProtocolError("unexpected sample attitude");
        uint8_t tag = 16;
        uint16_t length = static_cast<uint16_t>(8 * m.owned.size());
        writer(tag); writer(length);
        for (const auto &s : m.owned) {
            if (!std::isfinite(s.pitch) || !std::isfinite(s.roll) || std::abs(s.pitch) > 180 || std::abs(s.roll) > 180)
                throw ProtocolError("invalid sample attitude");
            float pitch = s.pitch, roll = s.roll;
            writer(pitch); writer(roll);
        }
    }
    if (m.kind == Kind::own && !m.hasOwnership) throw ProtocolError("own without ownership");
    if (m.hasHandover) {
        Handover h = m.handover;  // a copy: the writer takes non-const values
        if (m.kind != Kind::own || m.ownership.role != 1) throw ProtocolError("unexpected handover");
        for (float v : {h.x, h.y, h.z, h.heading, h.vx, h.vy, h.vz})
            if (!std::isfinite(v)) throw ProtocolError("invalid handover");
        uint8_t tag = handoverTag;
        uint16_t length = handoverBytes;
        writer(tag); writer(length);
        writer(h.x); writer(h.y); writer(h.z); writer(h.heading); writer(h.vx); writer(h.vy); writer(h.vz);
    }
    if (m.hasBehaviour) {
        if ((m.kind != Kind::enter && m.kind != Kind::pose && m.kind != Kind::own) || m.behaviour.behaviour > 15 || m.behaviour.state > 15)
            throw ProtocolError("invalid npc behaviour");
        uint8_t tag = npcBehaviourTag;
        uint16_t length = npcBehaviourBytes;
        writer(tag); writer(length);
        writer(m.behaviour.behaviour); writer(m.behaviour.state); writer(m.behaviour.arg); writer(m.behaviour.link);
        writer(m.behaviour.target);
    }
    if (m.hasWeapon) {
        if ((m.kind != Kind::intent && m.kind != Kind::enter && m.kind != Kind::pose) || !m.weapon.valid())
            throw ProtocolError("invalid weapon extension");
        uint8_t tag = weaponTag;
        uint16_t length = static_cast<uint16_t>(weaponTlvBytes);
        writer(tag); writer(length);
        writer(m.weapon.weapon); writer(m.weapon.flags); writer(m.weapon.shots); writer(m.weapon.reloads);
        writer(m.weapon.aimYaw); writer(m.weapon.aimPitch); writer(m.weapon.aimDistDm);
    }
    if (m.hasPlayerSample) {
        // Tag 11 (playerSampleCapability): intent 28 bytes (position, heading, velocity), enter/pose 12 (velocity).
        const bool intent = m.kind == Kind::intent;
        if ((!intent && m.kind != Kind::enter && m.kind != Kind::pose) || !m.frameId ||
            !(intent ? valid(m.playerSample) : valid(m.playerSample.velocity)))
            throw ProtocolError("invalid player sample");
        uint8_t tag = playerSampleTag;
        uint16_t length = intent ? 28 : 12;
        writer(tag); writer(length);
        if (intent) {
            writer(m.playerSample.pose.x); writer(m.playerSample.pose.y); writer(m.playerSample.pose.z);
            writer(m.playerSample.pose.heading);
        }
        writer(m.playerSample.velocity.x); writer(m.playerSample.velocity.y); writer(m.playerSample.velocity.z);
    }
    if (m.hasPlayerState) {
        // Tag 19 (playerStateCapability): the player's posture, scenario and carry link, 34 bytes.
        if ((m.kind != Kind::intent && m.kind != Kind::enter && m.kind != Kind::pose) || !m.playerState.valid())
            throw ProtocolError("invalid player state");
        uint8_t tag = playerStateTag;
        uint16_t length = static_cast<uint16_t>(playerStateBytes);
        auto &st = m.playerState;
        writer(tag); writer(length);
        writer(st.posture); writer(st.flags); writer(st.serial); writer(st.arg); writer(st.elapsedMs); writer(st.link);
        writer(st.linkRole); writer(st.linkKind);
        for (auto v : st.offset) writer(v);
        for (auto v : st.rotation) writer(v);
    }
    if (m.hasPowerState) {
        // Tag 23 (powersCapability): what the player's powers do now, 8 bytes.
        if ((m.kind != Kind::intent && m.kind != Kind::enter && m.kind != Kind::pose) || !m.powerState.valid())
            throw ProtocolError("invalid power state");
        uint8_t tag = powerStateTag;
        uint16_t length = static_cast<uint16_t>(powerStateBytes);
        auto &st = m.powerState;
        writer(tag); writer(length);
        writer(st.active); writer(st.look); writer(st.serial); writer(st.elapsedMs);
    }
    if (m.hasPowerAim) {
        // Tag 24 (powersCapability): where the player's heat vision goes, 6 bytes.
        if ((m.kind != Kind::intent && m.kind != Kind::enter && m.kind != Kind::pose) || !m.powerAim.valid())
            throw ProtocolError("invalid power aim");
        uint8_t tag = powerAimTag;
        uint16_t length = static_cast<uint16_t>(powerAimBytes);
        writer(tag); writer(length);
        writer(m.powerAim.yaw); writer(m.powerAim.pitch); writer(m.powerAim.reachCm);
    }
    if (m.jump) {
        if (!((m.kind == Kind::intent && m.jump == 1) || (m.kind == Kind::pose && m.jump <= m.tick)))
            throw ProtocolError("invalid jump extension");
        uint8_t tag = 4;
        uint16_t length = sizeof(Id);
        writer(tag); writer(length); writer(m.jump);
    }
    return writer.bytes;
}
Message decode(const Bytes &bytes) {
    if (bytes.empty() || bytes.size() > 65536)
        throw ProtocolError("invalid record size");
    Message m{static_cast<Kind>(bytes[0])};
    Reader reader{bytes, 1};
    fields(m, reader);
    // Optional extensions use a one-byte tag and two-byte little-endian byte count.
    while (reader.pos < bytes.size()) {
        if (bytes.size() - reader.pos < 3)
            throw ProtocolError("truncated extension");
        auto tag = bytes[reader.pos++];
        uint16_t n{};
        reader(n);
        if (n > bytes.size() - reader.pos)
            throw ProtocolError("invalid extension size");
        if (tag == 5) {
            const bool intent = m.kind == Kind::intent;
            if (m.hasVehicle || (!intent && m.kind != Kind::enter && m.kind != Kind::pose) || n != (intent ? 40 : 24))
                throw ProtocolError("invalid vehicle extension");
            if (intent) {
                reader(m.vehicle.pose.x); reader(m.vehicle.pose.y); reader(m.vehicle.pose.z); reader(m.vehicle.pose.heading);
            }
            reader(m.vehicle.motion.pitch); reader(m.vehicle.motion.roll); reader(m.vehicle.motion.vx);
            reader(m.vehicle.motion.vy); reader(m.vehicle.motion.vz); reader(m.vehicle.motion.yawRate);
            if (!valid(m.vehicle.motion) || (intent && !valid(m.vehicle)))
                throw ProtocolError("invalid vehicle transform");
            m.hasVehicle = true;
            continue;
        }
        if (tag == 6) {
            if (m.kind != Kind::enter || m.vehicleSpawn || n != 16)
                throw ProtocolError("invalid vehicle identity");
            reader(m.vehicleModel);
            reader(m.vehicleSpawn);
            if (!m.vehicleSpawn) throw ProtocolError("zero vehicle spawn generation");
            continue;
        }
        if (tag == 20 && (m.kind == Kind::enter || m.kind == Kind::pose)) {
            if (n != 1 || m.flightSpeed) throw ProtocolError("invalid flight extension");
            reader(m.flightSpeed);
            if (m.flightSpeed < 15 || m.flightSpeed > 75) throw ProtocolError("invalid flight speed");
            continue;
        }
        if (tag == 21) {
            if (n != 1 || m.hasFlightState || (m.kind != Kind::intent && m.kind != Kind::enter && m.kind != Kind::pose))
                throw ProtocolError("invalid flight state");
            uint8_t active{};
            reader(active);
            if (active > 1) throw ProtocolError("invalid flight value");
            m.hasFlightState = true;
            m.vehicle.flying = active != 0;
            continue;
        }
        if (tag == 22) {
            if (n != 0 || m.vehicle.boosting) throw ProtocolError("invalid boost state");
            m.vehicle.boosting = true;
            continue;
        }
        if (tag == 25 && (m.kind == Kind::intent || m.kind == Kind::enter || m.kind == Kind::pose)) {
            if (n != 1 || m.vehicle.hasHover) throw ProtocolError("invalid hover state");
            reader(m.vehicle.hover);
            if (!hover::State::valid(m.vehicle.hover)) throw ProtocolError("invalid hover state");
            m.vehicle.hasHover = true;
            continue;
        }
        if (tag == 26 && (m.kind == Kind::enter || m.kind == Kind::pose)) {
            if (n != 1 || m.hoverGrant) throw ProtocolError("invalid hover grant");
            reader(m.hoverGrant);
            m.hoverGrant &= hover::Grant::known;  // a later server may allow more than this client knows
            if (!(m.hoverGrant & hover::Grant::hover)) throw ProtocolError("invalid hover grant");
            continue;
        }
        if (tag == 7) {
            if ((m.kind != Kind::enter && m.kind != Kind::pose) || m.vehicleControl || n != sizeof(Id))
                throw ProtocolError("invalid vehicle control");
            reader(m.vehicleControl);
            if (!m.vehicleControl) throw ProtocolError("zero vehicle control");
            continue;
        }
        if (tag == 4) {
            if (m.jump || n != sizeof(Id)) throw ProtocolError("invalid jump size or duplicate");
            reader(m.jump);
            if (!m.jump || !((m.kind == Kind::intent && m.jump == 1) || (m.kind == Kind::pose && m.jump <= m.tick)))
                throw ProtocolError("invalid jump event");
            continue;
        }
        if (tag == 13 && (m.kind == Kind::enter || m.kind == Kind::own)) {  // elsewhere an unknown tag (skipped)
            if (m.hasIdentity || n != 17) throw ProtocolError("invalid entity identity");
            reader(m.identity.kind); reader(m.identity.model); reader(m.identity.look); reader(m.identity.generation);
            m.hasIdentity = true;
            continue;
        }
        if (tag == 14 && (m.kind == Kind::enter || m.kind == Kind::own)) {
            if (m.hasOwnership || (n != 10 && n != 18)) throw ProtocolError("invalid ownership");
            reader(m.ownership.grant); reader(m.ownership.role); reader(m.ownership.intent);
            if (!m.ownership.grant || m.ownership.role > 1) throw ProtocolError("invalid ownership");
            if ((n == 18) != (m.ownership.intent == intentDriveWander)) throw ProtocolError("invalid ownership");
            if (n == 18) {
                reader(m.ownership.cruise); reader(m.ownership.style);
                if (!(std::isfinite(m.ownership.cruise) && m.ownership.cruise >= 0 && m.ownership.cruise <= 80))
                    throw ProtocolError("invalid drive intent");
            }
            m.hasOwnership = true;
            continue;
        }
        if (tag == handoverTag && m.kind == Kind::own) {  // elsewhere an unknown tag (skipped)
            if (m.hasHandover || n != handoverBytes) throw ProtocolError("invalid handover");
            auto &h = m.handover;
            reader(h.x); reader(h.y); reader(h.z); reader(h.heading); reader(h.vx); reader(h.vy); reader(h.vz);
            for (float v : {h.x, h.y, h.z, h.heading, h.vx, h.vy, h.vz})
                if (!std::isfinite(v)) throw ProtocolError("invalid handover");
            m.hasHandover = true;
            continue;
        }
        if (tag == npcBehaviourTag && (m.kind == Kind::enter || m.kind == Kind::pose || m.kind == Kind::own)) {
            if (m.hasBehaviour || n != npcBehaviourBytes) throw ProtocolError("invalid npc behaviour");
            reader(m.behaviour.behaviour); reader(m.behaviour.state); reader(m.behaviour.arg); reader(m.behaviour.link);
            reader(m.behaviour.target);
            if (m.behaviour.behaviour > 15 || m.behaviour.state > 15) throw ProtocolError("invalid npc behaviour");
            m.hasBehaviour = true;
            continue;
        }
        if (tag == 15 && (m.kind == Kind::enter || m.kind == Kind::own)) {
            if (m.hasDress || n < 12 || n > 12 + maxDressLook) throw ProtocolError("invalid entity dress");
            reader(m.dress.driverModel); reader(m.dress.driverOutfit);
            m.dress.look.assign(bytes.begin() + reader.pos, bytes.begin() + reader.pos + (n - 12));
            reader.pos += n - 12;
            for (const char c : m.dress.look)
                if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || c == ';' || c == ':' || c == ','))
                    throw ProtocolError("invalid entity dress");
            m.hasDress = true;
            continue;
        }
        if (tag == driveOrderTag && (m.kind == Kind::enter || m.kind == Kind::own)) {
            if (m.hasDriveOrder || n != driveOrderBytes) throw ProtocolError("invalid drive order");
            auto &o = m.driveOrder;
            reader(o.order); reader(o.style); reader(o.speed); reader(o.x); reader(o.y); reader(o.z);
            if (!validDriveOrder(o)) throw ProtocolError("invalid drive order");
            m.hasDriveOrder = true;
            continue;
        }
        if (tag == 17 && (m.kind == Kind::intent || m.kind == Kind::enter || m.kind == Kind::pose)) {
            if (m.hasEntering || n != 10) throw ProtocolError("invalid entering state");
            uint8_t seat{};
            reader(m.entering.car); reader(seat); reader(m.entering.flags);
            m.entering.seat = static_cast<std::int8_t>(seat);
            if (m.entering.flags > 15 || m.entering.seat < -2 || m.entering.seat > 15) throw ProtocolError("invalid entering state");
            m.hasEntering = true;
            continue;
        }
        if (tag == 16 && m.kind == Kind::ownedSamples) {
            if (m.ownedAttitude || n != 8 * m.owned.size()) throw ProtocolError("invalid sample attitude");
            for (auto &s : m.owned) {
                reader(s.pitch); reader(s.roll);
                if (!std::isfinite(s.pitch) || !std::isfinite(s.roll) || std::abs(s.pitch) > 180 || std::abs(s.roll) > 180)
                    throw ProtocolError("invalid sample attitude");
            }
            m.ownedAttitude = true;
            continue;
        }
        if (tag == playerSampleTag && (m.kind == Kind::intent || m.kind == Kind::enter || m.kind == Kind::pose)) {
            const bool intent = m.kind == Kind::intent;
            if (m.hasPlayerSample || n != (intent ? 28 : 12)) throw ProtocolError("invalid player sample");
            if (intent) {
                reader(m.playerSample.pose.x); reader(m.playerSample.pose.y); reader(m.playerSample.pose.z);
                reader(m.playerSample.pose.heading);
            }
            reader(m.playerSample.velocity.x); reader(m.playerSample.velocity.y); reader(m.playerSample.velocity.z);
            if (!(intent ? valid(m.playerSample) : valid(m.playerSample.velocity))) throw ProtocolError("invalid player sample");
            m.hasPlayerSample = true;
            continue;
        }
        if (tag == playerStateTag && (m.kind == Kind::intent || m.kind == Kind::enter || m.kind == Kind::pose)) {
            if (m.hasPlayerState || n != playerStateBytes) throw ProtocolError("invalid player state");
            auto &st = m.playerState;
            reader(st.posture); reader(st.flags); reader(st.serial); reader(st.arg); reader(st.elapsedMs); reader(st.link);
            reader(st.linkRole); reader(st.linkKind);
            for (auto &v : st.offset) reader(v);
            for (auto &v : st.rotation) reader(v);
            if (!st.valid()) throw ProtocolError("invalid player state");
            m.hasPlayerState = true;
            continue;
        }
        if (tag == powerStateTag && (m.kind == Kind::intent || m.kind == Kind::enter || m.kind == Kind::pose)) {
            if (m.hasPowerState || n != powerStateBytes) throw ProtocolError("invalid power state");
            auto &st = m.powerState;
            reader(st.active); reader(st.look); reader(st.serial); reader(st.elapsedMs);
            if (!st.valid()) throw ProtocolError("invalid power state");
            m.hasPowerState = true;
            continue;
        }
        if (tag == powerAimTag && (m.kind == Kind::intent || m.kind == Kind::enter || m.kind == Kind::pose)) {
            if (m.hasPowerAim || n != powerAimBytes) throw ProtocolError("invalid power aim");
            reader(m.powerAim.yaw); reader(m.powerAim.pitch); reader(m.powerAim.reachCm);
            if (!m.powerAim.valid()) throw ProtocolError("invalid power aim");
            m.hasPowerAim = true;
            continue;
        }
        if (tag == weaponTag) {
            if ((m.kind != Kind::intent && m.kind != Kind::enter && m.kind != Kind::pose) || m.hasWeapon || n != weaponTlvBytes)
                throw ProtocolError("invalid weapon extension");
            reader(m.weapon.weapon); reader(m.weapon.flags); reader(m.weapon.shots); reader(m.weapon.reloads);
            reader(m.weapon.aimYaw); reader(m.weapon.aimPitch); reader(m.weapon.aimDistDm);
            if (!m.weapon.valid()) throw ProtocolError("invalid weapon state");
            m.hasWeapon = true;
            continue;
        }
        if (tag == 9 && m.kind == Kind::intent) {  // on any other record it stays an unknown tag (skipped)
            if (m.teleport || n != 0)
                throw ProtocolError("invalid vehicle relocation");
            m.teleport = 1;
            continue;
        }
        if (tag == 3) {
            if ((m.kind != Kind::pose && m.kind != Kind::enter) || m.player || n != sizeof(Id))
                throw ProtocolError("invalid tag player ID");
            reader(m.player);
            if (!m.player) throw ProtocolError("zero tag player ID");
            continue;
        }
        if (tag == 8) {
            if ((m.kind != Kind::hello && m.kind != Kind::reject) || !m.compat.empty() || n == 0 || n > 256)
                throw ProtocolError("invalid compatibility extension");
            m.compat.assign(bytes.begin() + reader.pos, bytes.begin() + reader.pos + n);
            if (!validCompat(m.compat)) throw ProtocolError("invalid compatibility text");
            reader.pos += n;
            continue;
        }
        if (tag == 10 && m.kind == Kind::hello) {  // on any other record it stays an unknown tag (skipped)
            if (!m.release.empty() || n == 0 || n > 32)
                throw ProtocolError("invalid release extension");
            m.release.assign(bytes.begin() + reader.pos, bytes.begin() + reader.pos + n);
            if (!validReleaseText(m.release)) throw ProtocolError("invalid release text");
            reader.pos += n;
            continue;
        }
        if (tag == 2) {
            if ((m.kind != Kind::enter && m.kind != Kind::pose) || !m.playerName.empty() || n > maxTagBytes)
                throw ProtocolError("invalid player tag extension");
            m.playerName.assign(bytes.begin() + reader.pos, bytes.begin() + reader.pos + n);
            if (!usablePlayerName(m.playerName)) throw ProtocolError("invalid player tag");
            reader.pos += n;
            continue;
        }
        if (tag != 1) {
            reader.pos += n;
            continue;
        }
        bool position = m.kind == Kind::enter || m.kind == Kind::pose;
        if (m.frameId || (!position && m.kind != Kind::welcome && m.kind != Kind::intent) ||
            n != (m.kind == Kind::welcome ? 16 : 20))
            throw ProtocolError("invalid spatial extension");
        reader(m.frameId);
        reader(m.frameEpoch);
        if (!m.frameId || !m.frameEpoch) throw ProtocolError("invalid world identity");
        if (position) reader(m.position.z);
        if (m.kind == Kind::intent) reader(m.motion.dz);
        if (!std::isfinite(m.position.z) || !std::isfinite(m.motion.dz))
            throw ProtocolError("invalid elevation");
    }
    if (m.flightSpeed && !m.vehicleControl) throw ProtocolError("flight requires control");
    if (m.hasFlightState && (!m.hasVehicle || m.vehicleControl)) throw ProtocolError("invalid flight state");
    if (m.vehicle.boosting && (!m.hasFlightState || !m.vehicle.flying)) throw ProtocolError("boost without flight");
    if (m.vehicle.hasHover && (!m.hasFlightState || !m.vehicle.flying)) throw ProtocolError("hover without flight");
    if (m.hoverGrant && !m.flightSpeed) throw ProtocolError("hover grant without flight");
    if ((m.vehicleSpawn || m.vehicleControl) && !m.hasVehicle)
        throw ProtocolError("vehicle identity without a vehicle transform");
    if (m.kind == Kind::own && !m.hasOwnership) throw ProtocolError("own without ownership");
    if (m.hasHandover && m.ownership.role != 1) throw ProtocolError("unexpected handover");
    if (m.kind == Kind::claim &&(!m.entity || (m.reason != claimEntered && m.reason != claimHit)))
        throw ProtocolError("invalid claim");
    if (m.kind == Kind::carUpdate) {
        if (!m.entity || m.status > (carJacked | carWrecked) || m.text.size() > maxDressLook) throw ProtocolError("invalid car update");
        for (const char c : m.text)
            if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || c == ';' || c == ':' || c == ','))
                throw ProtocolError("invalid car update");
    }
    if (m.kind == Kind::intent && m.teleport && !m.hasVehicle)
        throw ProtocolError("vehicle relocation without a vehicle transform");
    if (m.hasPlayerSample && !m.frameId) throw ProtocolError("player sample without the spatial frame");
    if ((m.kind == Kind::pose || m.kind == Kind::enter) &&
        !(std::isfinite(m.position.x) && std::isfinite(m.position.y) &&
          std::isfinite(m.position.heading)))
        throw ProtocolError("invalid pose");
    return m;
}
bool validRelease(const std::string &release) { return validReleaseText(release); }
Reason incompatibility(const Message &m) {
    if (m.major != majorVersion || m.minMinor > m.minor || m.minMinor > minorVersion)
        return Reason::version;
    if (!(m.caps & markerCapability))
        return Reason::capability;
    if (m.inventory != emptyInventory)
        return Reason::inventory;
    return {};
}
} // namespace sixm
