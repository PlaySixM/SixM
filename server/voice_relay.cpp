#include "server/voice_relay.hpp"

#include <algorithm>
#include <cmath>

namespace sixm {

VoiceRelay::Speaker &VoiceRelay::speaker(Id session, Id now) {
    auto [it, fresh] = speakers_.try_emplace(session);
    if (fresh) {
        it->second.frameTokens = config_.burstFrames;
        it->second.byteTokens = config_.burstBytes;
        it->second.refill = now;
    }
    return it->second;
}

void VoiceRelay::geometry(const Pose &listener, const Pose &speaker, float &distance, float &pan) {
    const float dx = speaker.x - listener.x, dy = speaker.y - listener.y, dz = speaker.z - listener.z;
    distance = std::hypot(dx, dy, dz);
    const float flat = std::hypot(dx, dy);
    if (flat < 0.25f) {
        pan = 0;
        return;
    }
    constexpr float rad = 3.14159265f / 180.f;
    const float h = listener.heading * rad;
    // forward = (sin h, cos h), right = (cos h, -sin h)
    pan = std::clamp((dx * std::cos(h) - dy * std::sin(h)) / flat, -1.f, 1.f);
}

std::vector<VoiceOut> VoiceRelay::relay(Id now, const VoicePeer &from, const Message &record, const std::vector<VoicePeer> &peers) {
    std::vector<VoiceOut> out;
    ++counters_.records;
    auto &s = speaker(from.session, now);
    // Token buckets: refill, then charge the whole record (frames and bytes) or drop it.
    const double elapsed = static_cast<double>(now - s.refill) / 1000.0;
    s.refill = now;
    s.frameTokens = std::min(config_.burstFrames, s.frameTokens + elapsed * config_.framesPerSecond);
    s.byteTokens = std::min(config_.burstBytes, s.byteTokens + elapsed * config_.bytesPerSecond);
    size_t bytes = 0;
    for (const auto &f : record.voiceFrames) bytes += f.size();
    const double frames = static_cast<double>(record.voiceFrames.size());
    counters_.frames += record.voiceFrames.size();
    if (frames > s.frameTokens || static_cast<double>(bytes) > s.byteTokens) {
        ++counters_.droppedRate;
        return out;
    }
    s.frameTokens -= frames;
    s.byteTokens -= static_cast<double>(bytes);
    // Frames come in order on one connection; a repeated or older sequence is dropped. A new
    // talk spurt (after an end) may restart the numbering.
    const auto sequence = static_cast<std::uint32_t>(record.sequence);
    if (s.sequenced && !s.ended && static_cast<std::int32_t>(sequence - s.lastSequence) <= 0) {
        ++counters_.droppedOrder;
        return out;
    }
    s.sequenced = true;
    s.lastSequence = sequence + static_cast<std::uint32_t>(record.voiceFrames.empty() ? 0 : record.voiceFrames.size() - 1);
    const bool end = (record.voiceFlags & voiceEnd) != 0;
    s.ended = end;
    if (!record.voiceFrames.empty()) s.lastFrame = now;
    if (s.muted) {
        ++counters_.droppedMuted;
        return out;
    }
    if (!from.inWorld) {
        ++counters_.droppedNoWorld;
        return out;
    }
    const float rangeM = s.rangeM > 0 ? s.rangeM : config_.rangeM;
    // The radio key speaks to the channel alone, never also to people nearby. A client without channels has no such key.
    const std::set<Id> *members = nullptr;
    const bool radio = (record.voiceFlags & voiceRadio) && channels_.client(from.session);
    if (radio && !(members = channels_.radio(now, from.session, !record.voiceFrames.empty()))) {
        ++counters_.droppedRadio;
        return out;
    }
    const Id partner = channels_.partner(from.session);
    for (const auto &l : peers) {
        if (l.session == from.session || !l.voice || !l.inWorld) continue;
        const bool anywhere = radio ? members->contains(l.session) : l.session == partner;
        float distance{}, pan{};
        if (!anywhere) {
            if (radio || !l.visible || l.instance != from.instance || !l.visible->contains(from.entity)) continue;
            geometry(l.pose, from.pose, distance, pan);
            if (!(distance <= rangeM)) continue;
        }
        if (l.queuedRecords > config_.listenerMaxRecords || l.queuedBytes > config_.listenerMaxBytes) {
            ++counters_.droppedBacklog;
            continue;
        }
        Message m{Kind::voiceRelay};
        m.session = l.session;
        m.player = from.player;
        m.entity = from.entity;
        m.sequence = sequence;
        m.voiceFlags = static_cast<std::uint8_t>((record.voiceFlags & voiceEnd) | (anywhere ? voiceRadio : 0));
        m.voiceDistance = static_cast<std::uint16_t>(std::min(65535.f, std::round(distance * 10)));
        m.voicePan = static_cast<std::int8_t>(std::lround(pan * 100));
        m.voiceRange = static_cast<std::uint16_t>(std::min(65535.f, std::round(rangeM * 10)));
        m.voiceFrames = record.voiceFrames;
        out.push_back({l.session, std::move(m)});
        ++counters_.relayed;
        counters_.radioRelayed += anywhere;
    }
    return out;
}

void VoiceRelay::selfState(Id session, std::uint8_t flags) {
    auto it = speakers_.find(session);
    if (it == speakers_.end()) it = speakers_.try_emplace(session).first;
    it->second.self = flags & (voice::selfMuted | voice::microphone);
}

bool VoiceRelay::talking(Id session, Id now) const {
    const auto it = speakers_.find(session);
    return it != speakers_.end() && !it->second.muted && !it->second.ended && it->second.lastFrame &&
           now - it->second.lastFrame < config_.talkTimeoutMs;
}

std::uint8_t VoiceRelay::flags(Id session, Id now) const {
    const auto it = speakers_.find(session);
    if (it == speakers_.end()) return 0;
    std::uint8_t f = it->second.self;
    if (it->second.muted) f |= voice::operatorMuted;
    if (talking(session, now)) f |= voice::talking;
    return f;
}

std::vector<VoiceOut> VoiceRelay::tick(Id now, const std::vector<VoicePeer> &peers) {
    std::vector<VoiceOut> out;
    channels_.tick(now);
    for (const auto &p : peers)
        if (p.inWorld) channels_.at(p.session, p.instance);
    for (const auto &l : peers) {
        if (!l.voice) continue;
        auto &listener = listeners_[l.session];
        for (const auto &p : peers) {
            if (!p.voice) continue;
            auto f = flags(p.session, now);
            if (p.session == l.session && channels_.hasRadio(p.session)) f |= voice::radio;  // nobody else's business
            auto shown = listener.shown.find(p.session);
            if (shown != listener.shown.end() && shown->second.flags == f) continue;
            listener.shown[p.session] = {p.player, f};
            Message m{Kind::voiceState};
            m.session = l.session;
            m.player = p.player;
            m.entity = p.inWorld ? p.entity : 0;
            m.voiceFlags = f;
            m.voiceRange = static_cast<std::uint16_t>(std::round(range(p.session) * 10));
            out.push_back({l.session, std::move(m)});
        }
        // A speaker that left: one last record with no flags and no entity, then it is forgotten.
        for (auto it = listener.shown.begin(); it != listener.shown.end();) {
            const bool present = std::any_of(peers.begin(), peers.end(), [&](const VoicePeer &p) { return p.voice && p.session == it->first; });
            if (present) {
                ++it;
                continue;
            }
            Message m{Kind::voiceState};
            m.session = l.session;
            m.player = it->second.player;
            out.push_back({l.session, std::move(m)});
            it = listener.shown.erase(it);
        }
    }
    return out;
}

void VoiceRelay::remove(Id session) {
    speakers_.erase(session);
    channels_.forget(session);
    listeners_.erase(session);  // other listeners hear of it on the next tick
}

bool VoiceRelay::mute(Id session, bool muted) {
    auto &s = speakers_[session];
    const bool changed = s.muted != muted;
    s.muted = muted;
    return changed;
}

bool VoiceRelay::muted(Id session) const {
    const auto it = speakers_.find(session);
    return it != speakers_.end() && it->second.muted;
}

bool VoiceRelay::setRange(Id session, float metres) {
    if (!(metres == 0 || (metres >= 1 && metres <= config_.maxRangeM))) return false;
    speakers_[session].rangeM = metres;
    return true;
}

bool VoiceRelay::setDefaultRange(float metres) {
    if (!(metres >= 1 && metres <= config_.maxRangeM)) return false;
    config_.rangeM = metres;
    return true;
}

float VoiceRelay::range(Id session) const {
    const auto it = speakers_.find(session);
    return it != speakers_.end() && it->second.rangeM > 0 ? it->second.rangeM : config_.rangeM;
}

}  // namespace sixm
