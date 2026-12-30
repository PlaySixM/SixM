#pragma once
// Voice channels and calls for a server's scripts (docs/developers/VOICE_CHANNELS.md): msix.voice.*, permission sixm.voice.
//
// A channel belongs to the resource that made it, by name; another resource's channel of the same name is another
// channel. A member hears it wherever they are. The player's radio key speaks into one of their channels, the one talkTo()
// names, and the voice key stays what it was (people nearby). In a call the voice key also reaches the other player.
// The server alone knows who is in what: a client only says "this is the radio key" (voiceRadio, protocol/codec.hpp) and is
// told whether the key does anything. Without a script nobody is in anything and the relay does what it always did.
//
// Pure like VoiceRelay, which owns it: no sockets, no script runtime, `now` in milliseconds with every call.
#include "shared/types.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace sixm {

struct VoiceChannelLimits {
    size_t perPlayer{8};             ///< channels one player is in, all resources together
    size_t members{64};              ///< players in one channel
    size_t perResource{256};         ///< channels of one resource
    size_t talkers{4};               ///< who may speak in one channel at the same time; a further voice waits for a gap
    double relaysPerSecond{10000};   ///< channel records the server sends on, all channels together (about 10 Mbit/s)
    double burst{5000};
    Id talkTimeoutMs{400};           ///< no voice for this long ends "talking"
};

class VoiceChannels {
  public:
    struct Event {
        enum class Kind : std::uint8_t { talkStart, talkStop, callEnded } kind{};
        std::string resource, channel;
        Id session{}, other{};       ///< callEnded: the two players
        bool hungUp{};               ///< callEnded: a script ended it; else a player left
    };
    enum class Joined : std::uint8_t { yes, noClient, tooMany, full, tooManyChannels };

    explicit VoiceChannels(VoiceChannelLimits limits = {}) : limits_(limits), tokens_(limits.burst) {}
    const VoiceChannelLimits &limits() const { return limits_; }

    /// The session's client can do this (voiceChannelCapability). Only such a player can be in a channel or a call.
    void setClient(Id session) { players_.try_emplace(session); }
    bool client(Id session) const { return players_.contains(session); }

    /// `starts`: how often the resource was started, so a restarted one begins with nothing.
    /// `instance`: the player leaves the channel by themselves when they are in another one.
    Joined join(const std::string &resource, std::uint32_t starts, const std::string &name, Id session, std::optional<std::string> instance = {}) {
        const auto p = players_.find(session);
        if (p == players_.end()) return Joined::noClient;
        const Key key{resource, name};
        if (const auto old = channels_.find(key); old != channels_.end() && old->second.starts != starts) close(key);
        const auto it = channels_.find(key);
        if (it == channels_.end() || !it->second.members.contains(session)) {
            if (p->second.in.size() >= limits_.perPlayer) return Joined::tooMany;
            if (it != channels_.end() && it->second.members.size() >= limits_.members) return Joined::full;
            if (it == channels_.end() && size_t(std::count_if(channels_.begin(), channels_.end(), [&](const auto &c) { return c.first.first == resource; })) >= limits_.perResource)
                return Joined::tooManyChannels;
            auto &c = channels_[key];
            c.starts = starts;
            c.members.insert(session);
        }
        p->second.in[key] = std::move(instance);
        if (!p->second.target) p->second.target = key;
        return Joined::yes;
    }
    bool leave(const std::string &resource, const std::string &name, Id session) { return drop({resource, name}, session); }
    /// What the radio key speaks into; an empty name: nothing of this resource's. False: the player is not in that channel.
    bool talkTo(const std::string &resource, const std::string &name, Id session) {
        const auto p = players_.find(session);
        if (p == players_.end() || (!name.empty() && !p->second.in.contains({resource, name}))) return false;
        if (name.empty() && p->second.target && p->second.target->first != resource) return true;  // another resource's stays
        const std::optional<Key> next = name.empty() ? std::nullopt : std::optional<Key>{Key{resource, name}};
        if (next != p->second.target) silent(session, p->second);
        p->second.target = next;
        return true;
    }
    /// False: one of the two has no client for it, is in a call, or it is one player.
    bool call(const std::string &resource, std::uint32_t starts, Id a, Id b) {
        const auto pa = players_.find(a), pb = players_.find(b);
        if (a == b || pa == players_.end() || pb == players_.end() || pa->second.partner || pb->second.partner) return false;
        pa->second.partner = b, pb->second.partner = a;
        for (auto *p : {&pa->second, &pb->second}) p->callOf = resource, p->callStarts = starts;
        return true;
    }
    bool hangUp(const std::string &resource, Id session) {
        const auto p = players_.find(session);
        if (p == players_.end() || !p->second.partner || p->second.callOf != resource) return false;
        endCall(session, p->second, true);
        return true;
    }
    /// The character stopped playing: out of everything.
    void leaveAll(Id session) {
        const auto p = players_.find(session);
        if (p == players_.end()) return;
        if (p->second.partner) endCall(session, p->second, false);
        while (!p->second.in.empty()) drop(Key(p->second.in.begin()->first), session);
    }
    /// The connection is gone.
    void forget(Id session) {
        leaveAll(session);
        players_.erase(session);
    }
    /// Where the player is now: out of the channels they joined for another instance.
    void at(Id session, const std::string &instance) {
        const auto p = players_.find(session);
        if (p == players_.end() || p->second.in.empty()) return;
        std::vector<Key> gone;
        for (const auto &[key, only] : p->second.in)
            if (only && *only != instance) gone.push_back(key);
        for (const auto &key : gone) drop(key, session);
    }
    /// Channels and calls of resources that no longer run. `running(resource)`: how often it was started, 0: not running.
    template <class Running> void sweep(Running &&running) {
        std::vector<Key> gone;
        for (const auto &[key, c] : channels_)
            if (running(key.first) != c.starts) gone.push_back(key);
        for (const auto &key : gone) close(key);
        for (auto &[session, p] : players_)
            if (p.partner && running(p.callOf) != p.callStarts) endCall(session, p, true);
    }

    /// A record of the radio key: who gets it, or nullptr (no channel, too many talkers, or the server's budget is used up).
    /// Whoever asks has checked the speaker (rate, mute, in the world).
    const std::set<Id> *radio(Id now, Id session, bool audio) {
        const auto p = players_.find(session);
        if (p == players_.end() || !p->second.target) return nullptr;
        if (!audio && !p->second.talking) return nullptr;  // the end of a voice nobody was sent
        const Key &key = *p->second.target;
        const auto &members = channels_.at(key).members;
        if (audio) {
            if (!speaks(p->second, key, now)) silent(session, p->second);  // a voice from before a pause has no place kept
            if (!p->second.talking) {
                size_t others = 0;
                for (const Id m : members) others += m != session && speaks(players_.at(m), key, now);
                if (others >= limits_.talkers) return nullptr;
                p->second.talking = true;
                events_.push_back({Event::Kind::talkStart, key.first, key.second, session});
            }
            p->second.lastVoice = now;
        }
        tokens_ = std::min(limits_.burst, tokens_ + double(now - refill_) / 1000.0 * limits_.relaysPerSecond);
        refill_ = now;
        const double cost = double(members.size() - 1);
        if (cost > tokens_) return nullptr;
        tokens_ -= cost;
        return &members;
    }
    /// The other player of the call, 0 without one.
    Id partner(Id session) const {
        const auto p = players_.find(session);
        return p == players_.end() ? 0 : p->second.partner;
    }
    /// Whether the player's radio key speaks into a channel now.
    bool hasRadio(Id session) const {
        const auto p = players_.find(session);
        return p != players_.end() && p->second.target;
    }
    /// Ends the talking of who went silent.
    void tick(Id now) {
        for (auto &[session, p] : players_)
            if (p.talking && now - p.lastVoice >= limits_.talkTimeoutMs) silent(session, p);
    }
    /// What happened since the last call, for the scripts.
    std::vector<Event> take() { return std::exchange(events_, {}); }

    /// The channels of this resource the player is in, and the one the radio key speaks into ("": none of this resource's).
    std::pair<std::vector<std::string>, std::string> of(const std::string &resource, Id session) const {
        std::pair<std::vector<std::string>, std::string> out;
        const auto p = players_.find(session);
        if (p == players_.end()) return out;
        for (const auto &[key, only] : p->second.in)
            if (key.first == resource) out.first.push_back(key.second);
        if (p->second.target && p->second.target->first == resource) out.second = p->second.target->second;
        return out;
    }
    size_t channelCount() const { return channels_.size(); }

  private:
    using Key = std::pair<std::string, std::string>;  ///< resource, name
    struct Channel {
        std::uint32_t starts{};
        std::set<Id> members;
    };
    struct Player {
        std::map<Key, std::optional<std::string>> in;  ///< with the instance they joined it for, when it counts only there
        std::optional<Key> target;                     ///< always one of `in`
        bool talking{};                                ///< in `target`
        Id lastVoice{};
        Id partner{};
        std::string callOf;
        std::uint32_t callStarts{};
    };
    bool speaks(const Player &p, const Key &key, Id now) const {
        return p.talking && p.target == key && now - p.lastVoice < limits_.talkTimeoutMs;
    }
    void silent(Id session, Player &p) {
        if (!std::exchange(p.talking, false)) return;
        events_.push_back({Event::Kind::talkStop, p.target->first, p.target->second, session});
    }
    bool drop(const Key &key, Id session) {
        const auto p = players_.find(session);
        if (p == players_.end() || !p->second.in.contains(key)) return false;
        if (p->second.target == key) {
            silent(session, p->second);
            p->second.target.reset();  // never into another channel by itself: the script says where
        }
        p->second.in.erase(key);
        const auto c = channels_.find(key);
        c->second.members.erase(session);
        if (c->second.members.empty()) channels_.erase(c);
        return true;
    }
    void close(const Key &key) {
        const auto c = channels_.find(key);
        if (c == channels_.end()) return;
        for (const Id session : std::set<Id>(c->second.members)) drop(key, session);
    }
    void endCall(Id session, Player &p, bool hungUp) {
        events_.push_back({Event::Kind::callEnded, p.callOf, {}, session, p.partner, hungUp});
        players_.at(p.partner).partner = 0;
        p.partner = 0;
    }

    VoiceChannelLimits limits_;
    std::map<Key, Channel> channels_;  ///< none is empty
    std::map<Id, Player> players_;     ///< every session whose client can do it
    std::vector<Event> events_;
    double tokens_{};
    Id refill_{};
};

}  // namespace sixm
