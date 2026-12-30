#pragma once
// Server sounds (docs/developers/STREAM_CONTENT.md "Sounds"): a resource plays one of its own stream sounds for players.
//
//   local id = msix.sound.play{name = "sounds/horn", to = session | {sessions} | "all" | "near",
//                              at = {x = .., y = .., z = ..}, range = 30, volume = 0.8, loop = false}
//   msix.sound.move{id = id, at = {...}}       msix.sound.stop{id = id}
//
// Without `at` the sound plays as is (an interface sound); with it, it fades with distance up to `range` metres and pans
// with the listener's heading. "near" picks the players within range + 25 m of `at`. Permission sixm.sound. At most 10
// starts per 5 s per resource; each player's client plays at most 8 at once. The client plays only files the server
// sent it and the player kept (server sounds can be turned off by the player); the game never sees them.
#include "server/stream_content.hpp"
#include "shared/json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sixm::stream {

struct SoundPlay {
    std::uint64_t id = 0;
    std::string resource, name, hash;
    bool positional = false;
    float x = 0, y = 0, z = 0;
    float range = 30, volume = 1;
    bool loop = false;
};

/// The stream.sound notice for a play, move or stop (sent only to clients that negotiated streamSoundCapability).
inline std::string soundPlayText(const SoundPlay &p) {
    auto num = [](float v) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.3f", static_cast<double>(v));
        return std::string(buf);
    };
    std::string data = "{\"op\":\"play\",\"id\":" + std::to_string(p.id) + ",\"resource\":\"" + jsonEscape(p.resource) + "\",\"name\":\"" +
                       jsonEscape(p.name) + "\",\"hash\":\"" + p.hash + "\",\"range\":" + num(p.range) + ",\"volume\":" + num(p.volume) +
                       ",\"loop\":" + (p.loop ? "true" : "false");
    if (p.positional) data += ",\"at\":[" + num(p.x) + "," + num(p.y) + "," + num(p.z) + "]";
    return "{\"t\":\"event\",\"name\":\"stream.sound\",\"script\":false,\"data\":" + data + "}}";
}
inline std::string soundMoveText(std::uint64_t id, float x, float y, float z) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "{\"t\":\"event\",\"name\":\"stream.sound\",\"script\":false,\"data\":{\"op\":\"move\",\"id\":%llu,\"at\":[%.3f,%.3f,%.3f]}}",
                  static_cast<unsigned long long>(id), static_cast<double>(x), static_cast<double>(y), static_cast<double>(z));
    return buf;
}
inline std::string soundStopText(std::uint64_t id) {
    return "{\"t\":\"event\",\"name\":\"stream.sound\",\"script\":false,\"data\":{\"op\":\"stop\",\"id\":" + std::to_string(id) + "}}";
}

/// Starts per resource: at most `burst` in any `windowMs` (10 in 5 s).
class SoundBudget {
  public:
    bool take(const std::string &resource, std::int64_t nowMs) {
        auto &q = starts_[resource];
        while (!q.empty() && nowMs - q.front() >= windowMs) q.pop_front();
        if (q.size() >= burst) return false;
        q.push_back(nowMs);
        return true;
    }
    static constexpr std::size_t burst = 10;
    static constexpr std::int64_t windowMs = 5000;

  private:
    std::map<std::string, std::deque<std::int64_t>> starts_;
};

/// Which sessions heard a sound (to send its move and stop to the same players).
class SoundsPlaying {
  public:
    void started(std::uint64_t id, std::string resource, std::vector<std::string> sessions, bool loop) {
        if (playing_.size() >= 4096) playing_.erase(playing_.begin());  // the oldest: a resource that never stops its sounds
        playing_[id] = {std::move(resource), std::move(sessions), loop};
    }
    const std::vector<std::string> *sessions(std::uint64_t id, const std::string &resource) const {
        const auto it = playing_.find(id);
        return it == playing_.end() || it->second.resource != resource ? nullptr : &it->second.sessions;
    }
    void stopped(std::uint64_t id) { playing_.erase(id); }
    /// A resource stopped: its sounds stop for everyone (ids and their sessions).
    std::vector<std::pair<std::uint64_t, std::vector<std::string>>> stopResource(const std::string &resource) {
        std::vector<std::pair<std::uint64_t, std::vector<std::string>>> out;
        for (auto it = playing_.begin(); it != playing_.end();)
            if (it->second.resource == resource) {
                out.emplace_back(it->first, std::move(it->second.sessions));
                it = playing_.erase(it);
            } else
                ++it;
        return out;
    }

    std::vector<std::string> resources() const {
        std::vector<std::string> out;
        for (const auto &[id, p] : playing_)
            if (std::find(out.begin(), out.end(), p.resource) == out.end()) out.push_back(p.resource);
        return out;
    }

  private:
    struct Playing {
        std::string resource;
        std::vector<std::string> sessions;
        bool loop = false;
    };
    std::map<std::uint64_t, Playing> playing_;
};

} // namespace sixm::stream
