#pragma once
// SixM Online name tags and emotes, the network client's part (adapters/larp/social_records.hpp has the design).
//
// SocialState turns the server's events into the SocialRecord the game module reads:
//   online.nametags   {enabled, distance}                         the server's name tag setting
//   online.emote      {entity, self, serial, emote, scenario, duration_ms, max_ms?, enter, puff?, drunk?, prop?}
//   online.emote.stop {entity, self, serial}
// The other way, the game module's SocialStatus: when it ends or refuses the local player's play on its own (a key
// press, a vehicle), cancelCommand gives the online.social.stop for that play, so it ends for everyone (audit 0.2.40
// S10, S12).
// Every field is checked and bounded; an event that does not fit is dropped whole. The server is the authority on who
// emotes: this only carries its decision to the game. SocialLink owns the record's mapping for one admission and
// republishes it every 500 ms (the game module drops a record older than 5 s, so a client that went away leaves no
// emote behind).
#include "adapters/larp/observation_channel.hpp"
#include "adapters/larp/social_records.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace sixm::client {

class SocialState {
  public:
    using Record = larp::SocialRecord;
    using Emote = larp::SocialEmote;

    const Record &record() const { return r_; }
    /// Leaving a server: no emotes, name tags back to the client's own setting.
    void clear() {
        r_ = Record{};
        reported_ = 0;
    }

    /// One server notice (the client's raw text). True when the record changed.
    bool apply(std::string_view wire, std::uint64_t now) {
        if (wire.size() > 8192 || wire.find("\"online.") == std::string_view::npos) return false;
        namespace json = msix::rt::json;
        json::Value msg;
        json::ParseError error;
        if (!json::parse(wire, msg, error) || !msg.is_object()) return false;
        const auto *t = msg.find("t"), *name = msg.find("name"), *script = msg.find("script"), *data = msg.find("data");
        if (!t || !t->is_string() || t->string() != "event" || !name || !name->is_string() || !script || !script->is_bool() ||
            !script->boolean() || !data || !data->is_object())
            return false;
        const auto &n = name->string();
        if (n == "online.nametags") return nametags(*data);
        if (n == "online.emote") return emote(*data, now);
        if (n == "online.emote.stop") return stop(*data);
        return false;
    }

    /// The game module ended or refused the local player's play on its own (`status`, read from the game): the command
    /// that stops it on the server for everyone, once per play, and only for the play this record still has for the
    /// player (a play the server already stopped or replaced is left alone). False: nothing to send.
    bool cancelCommand(const larp::SocialStatus &status, std::uint64_t now, char *out, std::size_t size) {
        if (status.version != 1 || !larp::socialFresh(status.stamp, now, 2000) || !status.serial || status.serial == reported_)
            return false;
        if (status.state != larp::SocialStatus::refused && status.state != larp::SocialStatus::cancelled) return false;
        const Emote *mine = slot(true, 0);
        if (!mine || mine->serial != status.serial) return false;
        const int n = std::snprintf(out, size, R"(ui {"id":3,"method":"online.social.stop","params":{"serial":%llu}})",
                                    static_cast<unsigned long long>(status.serial));
        if (n <= 0 || std::size_t(n) >= size) return false;
        reported_ = status.serial;
        return true;
    }

    /// Drops emotes that have run their time. True when the record changed.
    bool expire(std::uint64_t now) {
        std::uint32_t kept = 0;
        for (std::uint32_t i = 0; i < r_.count && i < r_.emotes.size(); ++i)
            if (larp::socialPlaying(r_.emotes[i], now)) r_.emotes[kept++] = r_.emotes[i];
        const bool changed = kept != r_.count;
        for (std::uint32_t i = kept; i < r_.count && i < r_.emotes.size(); ++i) r_.emotes[i] = Emote{};
        r_.count = kept;
        return changed;
    }

  private:
    Record r_{};
    std::uint64_t reported_{};  ///< the last play cancelCommand reported
    using Value = msix::rt::json::Value;

    static bool number(const Value &v, const char *key, double lo, double hi, double &out) {
        const auto *p = v.find(key);
        if (!p || !p->is_number() || !std::isfinite(p->number()) || p->number() < lo || p->number() > hi) return false;
        out = p->number();
        return true;
    }
    static bool flag(const Value &v, const char *key) {
        const auto *p = v.find(key);
        return p && p->is_bool() && p->boolean();
    }
    /// A decimal id (string, as the server writes ids, or a whole number).
    static bool id(const Value &v, const char *key, std::uint64_t &out) {
        out = 0;
        const auto *p = v.find(key);
        if (!p) return false;
        if (p->is_string()) {
            const auto &s = p->string();
            if (s.empty() || s.size() > 20) return false;
            const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
            return r.ec == std::errc{} && r.ptr == s.data() + s.size() && out != 0;
        }
        if (p->is_integer() && p->number() >= 1 && p->number() <= 9007199254740991.) {
            out = static_cast<std::uint64_t>(p->number());
            return true;
        }
        return false;
    }
    template <class T> static bool hex(std::string_view s, std::size_t digits, T &out) {
        out = 0;
        if (s.size() != digits) return false;
        for (const char c : s) {
            const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (v < 0) return false;
            out = T((out << 4) | T(v));
        }
        return true;
    }
    /// A name the game hashes (an effect, an asset, a camera shake): 1..63 of a-z, A-Z, 0-9, '_', '@', '.' and '-'.
    static bool hashed(const Value &v, const char *key, std::uint32_t &out) {
        out = 0;
        const auto *p = v.find(key);
        if (!p || !p->is_string()) return false;
        const auto &s = p->string();
        if (s.empty() || s.size() > 63) return false;
        for (const char c : s)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '@' || c == '.' || c == '-'))
                return false;
        out = larp::socialJoaat(s.c_str());
        return out != 0;
    }
    static bool vec3(const Value &v, const char *key, float (&out)[3], double limit) {
        out[0] = out[1] = out[2] = 0;
        const auto *p = v.find(key);
        if (!p) return true;  // optional
        if (!p->is_array() || p->array().size() != 3) return false;
        for (int i = 0; i < 3; ++i) {
            const auto &e = p->array()[std::size_t(i)];
            if (!e.is_number() || !std::isfinite(e.number()) || std::abs(e.number()) > limit) return false;
            out[i] = float(e.number());
        }
        return true;
    }

    bool nametags(const Value &d) {
        const auto *on = d.find("enabled");
        if (!on || !on->is_bool()) return false;
        double distance = 0;
        if (d.find("distance") && !number(d, "distance", 0, 100, distance)) return false;
        const auto enabled = std::uint32_t(on->boolean() ? 1 : 0), reach = std::uint32_t(std::lround(distance));
        const bool joined = !r_.online;
        r_.online = 1;  // sent on every character entry: the client is in a server with emotes
        if (enabled == r_.tagsEnabled && reach == r_.tagDistance) return joined;
        r_.tagsEnabled = enabled;
        r_.tagDistance = reach;
        return true;
    }

    /// The slot of this player's emote (the local player's: self), or null.
    Emote *slot(bool self, std::uint64_t entity) {
        for (std::uint32_t i = 0; i < r_.count && i < r_.emotes.size(); ++i) {
            auto &e = r_.emotes[i];
            if (self ? e.self != 0 : (!e.self && e.entity == entity)) return &e;
        }
        return nullptr;
    }
    const Emote *slot(bool self, std::uint64_t entity) const { return const_cast<SocialState *>(this)->slot(self, entity); }

    bool emote(const Value &d, std::uint64_t now) {
        Emote e{};
        const bool self = flag(d, "self");
        if (!id(d, "entity", e.entity) && !self) return false;
        e.self = self ? 1 : 0;
        double serial = 0, duration = 0, limit = 0;
        if (!number(d, "serial", 1, 9007199254740991., serial) || !number(d, "duration_ms", 0, 3600000, duration)) return false;
        if (d.find("max_ms") && !number(d, "max_ms", 0, 3600000, limit)) return false;
        e.serial = static_cast<std::uint64_t>(serial);
        e.durationMs = std::uint32_t(duration);
        e.limitMs = std::uint32_t(limit);
        e.receivedAt = now;
        const auto *name = d.find("emote");
        if (!name || !name->is_string() || name->string().size() >= sizeof(e.emote)) return false;
        std::memcpy(e.emote, name->string().data(), name->string().size());
        if (!larp::socialEmoteIdValid(e.emote)) return false;
        const auto *scenario = d.find("scenario");
        if (!scenario || !scenario->is_string() || !hex(scenario->string(), 8, e.scenario) || !e.scenario) return false;
        if (flag(d, "enter")) e.effects |= larp::socialEnter;
        if (const auto *puff = d.find("puff")) {
            double scale = 0, every = 0, length = 0;
            if (!puff->is_object() || !hashed(*puff, "asset", e.fxAsset) || !hashed(*puff, "fx", e.fxName) ||
                !number(*puff, "scale", 0.01, 5, scale) || !number(*puff, "every_ms", 500, 60000, every) ||
                !number(*puff, "length_ms", 50, 5000, length) || !vec3(*puff, "offset", e.fxOffset, 3))
                return false;
            e.fxScale = float(scale);
            e.fxEveryMs = std::uint32_t(every);
            e.fxLengthMs = std::uint32_t(length);
            e.effects |= larp::socialPuff;
        }
        if (const auto *drunk = d.find("drunk")) {
            double level = 0, ms = 0, amplitude = 0;
            if (!drunk->is_object() || !number(*drunk, "level", 0, 1, level) || !number(*drunk, "ms", 1000, 600000, ms)) return false;
            if (drunk->find("shake") && (!hashed(*drunk, "shake", e.shake) || !number(*drunk, "shake_amplitude", 0, 5, amplitude)))
                return false;
            e.drunkLevel = float(level);
            e.drunkMs = std::uint32_t(ms);
            e.shakeAmplitude = float(amplitude);
            if (self) e.effects |= larp::socialDrunk;  // only the player who drinks gets drunk
        }
        if (const auto *prop = d.find("prop")) {
            double bone = -1;
            const auto *key = prop->is_object() ? prop->find("model_key") : nullptr;
            if (!key || !key->is_string() || !hex(key->string(), 16, e.propModel) || !e.propModel ||
                (prop->find("bone") && !number(*prop, "bone", -1, 65535, bone)) || !vec3(*prop, "offset", e.propOffset, 2) ||
                !vec3(*prop, "rotation", e.propRotation, 360))
                return false;
            e.propBone = std::int32_t(bone);
            e.effects |= larp::socialProp;
        }
        if (Emote *existing = slot(self, e.entity)) {
            if (existing->serial == e.serial && existing->scenario == e.scenario) return false;  // a repeat of the same play
            *existing = e;
            return true;
        }
        if (r_.count >= r_.emotes.size()) return false;
        r_.emotes[r_.count++] = e;
        return true;
    }

    bool stop(const Value &d) {
        std::uint64_t entity = 0;
        const bool self = flag(d, "self");
        if (!id(d, "entity", entity) && !self) return false;
        double serial = 0;
        (void)number(d, "serial", 1, 9007199254740991., serial);
        for (std::uint32_t i = 0; i < r_.count && i < r_.emotes.size(); ++i) {
            const auto &e = r_.emotes[i];
            if (!(self ? e.self != 0 : (!e.self && e.entity == entity))) continue;
            if (serial && e.serial != static_cast<std::uint64_t>(serial)) return false;  // a newer emote already replaced it
            for (std::uint32_t j = i + 1; j < r_.count && j < r_.emotes.size(); ++j) r_.emotes[j - 1] = r_.emotes[j];
            r_.emotes[--r_.count] = Emote{};
            return true;
        }
        return false;
    }
};

#ifdef _WIN32
/// The record's owner in the network client: one per admission (bind), published on change and every 500 ms.
class SocialLink {
    larp::RecordChannel<larp::SocialRecord> channel_;
    SocialState state_;
    DWORD pid_{};
    bool bound_{};
    std::uint64_t nextWrite_{}, nextStatusRead_{};

  public:
    bool bound() const { return bound_; }
    const SocialState &state() const { return state_; }
    bool bind(DWORD pid) {
        if (bound_) return true;
        if (!channel_.open(pid, true)) return false;
        pid_ = pid;
        bound_ = true;
        nextWrite_ = 0;
        return true;
    }
    void notice(std::string_view text, std::uint64_t now) {
        if (state_.apply(text, now)) nextWrite_ = 0;
    }
    void tick(std::uint64_t now) {
        if (!bound_) return;
        if (state_.expire(now)) nextWrite_ = 0;
        if (now < nextWrite_) return;
        larp::SocialRecord out = state_.record();
        out.version = 1;
        out.pid = pid_;
        out.stamp = now ? now : 1;
        if (channel_.transfer(out, true)) nextWrite_ = now + 500;
    }
    /// The game module ended or refused the local player's play on its own: the server is told (SocialState::cancelCommand).
    /// Called while the client holds a live admission; `send` returns the command's request id (0: not sent).
    template <class Send> void reportCancel(std::uint64_t now, Send send) {
        if (!bound_ || now < nextStatusRead_) return;
        nextStatusRead_ = now + 100;
        larp::SocialStatus status{};
        larp::RecordChannel<larp::SocialStatus> channel;  // the game module owns it; opened for this read only
        if (!channel.open(pid_, false) || !channel.transfer(status, false) || status.pid != pid_) return;
        char command[160];
        if (state_.cancelCommand(status, now, command, sizeof command)) (void)send(command);
    }
    /// Leaving a server: the game module sees no emote and the client's own name tag setting at once.
    void clear(std::uint64_t now) {
        state_.clear();
        nextWrite_ = 0;
        tick(now);
    }
};
#endif

}  // namespace sixm::client
