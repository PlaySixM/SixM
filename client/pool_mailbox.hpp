#pragma once
// SixM Online pool, the network client's part (adapters/larp/pool_records.hpp): the server's online.pool.match and
// online.pool.near events become PoolState for the game module and the F8 menu, and the game module's requests (join,
// strike, result, witness, leave, decline) go to the server as online.pool.* UI methods on this client's own
// connection, once per serial, only for the live admission and a fresh stamp. Everything from the server is untrusted: numbers are range-checked, text is cut and
// cleaned.
#include "adapters/larp/observation_channel.hpp"
#include "adapters/larp/pool_records.hpp"
#include "protocol/codec.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <cmath>
#include <cstring>
#include <random>
#include <string>
#include <string_view>

namespace sixm::client {

namespace pooldetail {
inline void text(char *dst, std::size_t size, std::string_view src) {
    std::string t(src.substr(0, size * 4));
    for (char &c : t)
        if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    std::size_t n = t.size();
    if (n >= size) {
        n = size - 1;
        while (n > 0 && (static_cast<unsigned char>(t[n]) & 0xC0) == 0x80) --n;  // never half a character
    }
    std::memcpy(dst, t.data(), n);
    std::memset(dst + n, 0, size - n);
}
}  // namespace pooldetail

/// An online.pool.match notice into `s` (the match fields only; the connection and ack fields are left alone).
/// False when the wire is not that event or not usable; `s` is then unchanged.
inline bool poolStateFromEvent(std::string_view wire, larp::PoolState &s, std::uint64_t now) {
    namespace json = msix::rt::json;
    json::Value msg;
    json::ParseError err;
    if (wire.size() > 8192 || !json::parse(wire, msg, err) || !msg.is_object()) return false;
    const auto *t = msg.find("t"), *name = msg.find("name"), *script = msg.find("script"), *data = msg.find("data");
    if (!t || !t->is_string() || t->string() != "event" || !name || !name->is_string() || name->string() != "online.pool.match" ||
        !script || !script->is_bool() || !script->boolean() || !data || !data->is_object())
        return false;
    const auto &d = *data;
    auto num = [&](const json::Value &v, const char *key, double lo, double hi, double &out) {
        const auto *p = v.find(key);
        if (!p || !p->is_number() || !std::isfinite(p->number()) || p->number() < lo || p->number() > hi) return false;
        out = p->number();
        return true;
    };
    auto str = [&](const json::Value &v, const char *key) -> std::string_view {
        const auto *p = v.find(key);
        return p && p->is_string() ? std::string_view(p->string()) : std::string_view{};
    };
    larp::PoolState out = s;
    const auto state = str(d, "state");
    const auto id = str(d, "match");
    if (state == "none" || state.empty() || id.empty() || id.size() >= sizeof(out.matchId)) {
        // No match for this player (cleared, or the match they watched is over).
        const auto keepConnection = out.connection;
        const auto ackSerial = out.ackSerial;
        const auto ackState = out.ackState;
        char ackText[sizeof(out.ackText)];
        std::memcpy(ackText, out.ackText, sizeof(ackText));
        const larp::PoolNear nearby = out.nearby;
        out = larp::PoolState{};
        out.version = s.version; out.pid = s.pid; out.stamp = s.stamp;
        out.connection = keepConnection; out.ackSerial = ackSerial; out.ackState = ackState;
        std::memcpy(out.ackText, ackText, sizeof(ackText));
        out.nearby = nearby;
        s = out;
        return true;
    }
    double v;
    const auto phase = str(d, "phase");
    out.phase = state == "waiting" ? larp::PoolState::waiting
              : state == "ended" ? larp::PoolState::ended
              : state != "playing" ? larp::PoolState::none
              : phase == "rolling" ? larp::PoolState::rolling : larp::PoolState::aiming;
    if (out.phase == larp::PoolState::none) return false;
    pooldetail::text(out.matchId, sizeof(out.matchId), id);
    out.match = larp::poolMatchHash(out.matchId);
    out.revision = num(d, "revision", 0, 1e15, v) ? std::uint64_t(v) : 0;
    out.you = num(d, "you", 0, 2, v) ? std::uint32_t(v) : 0;
    out.shooter = num(d, "shooter", 1, 2, v) ? std::uint32_t(v) : 1;
    out.serial = num(d, "serial", 0, 1e6, v) ? std::uint32_t(v) : 0;
    const auto *rack = d.find("rack");
    out.rack = rack && rack->is_bool() && rack->boolean() ? 1 : 0;
    out.on = num(d, "on", 0, 65535, v) ? std::uint32_t(v) : 0;
    out.pos = {};
    if (const auto *pos = d.find("pos"); pos && pos->is_array() && pos->array().size() == 2 * larp::poolBalls) {
        for (int b = 0; b < larp::poolBalls; ++b) {
            const auto &px = pos->array()[2 * b], &py = pos->array()[2 * b + 1];
            if (!px.is_number() || !py.is_number() || !std::isfinite(px.number()) || !std::isfinite(py.number()) ||
                std::fabs(px.number()) > 5 || std::fabs(py.number()) > 5)
                return false;
            out.pos[b] = {float(px.number()), float(py.number())};
        }
    } else if (!out.rack) {
        return false;  // positions are the point of a snapshot after the break
    }
    const auto *table = d.find("table");
    if (!table || !table->is_object()) return false;
    double tx, ty, tz, th = 0;
    if (!num(*table, "x", -1e6, 1e6, tx) || !num(*table, "y", -1e6, 1e6, ty) || !num(*table, "z", -1e4, 1e4, tz)) return false;
    (void)num(*table, "heading", -720, 720, th);
    out.tableX = float(tx); out.tableY = float(ty); out.tableZ = float(tz); out.tableHeading = float(th);
    out.tableModel = 0;
    const auto key = str(*table, "key");
    if (key.size() == 16) {
        std::uint64_t k = 0;
        bool ok = true;
        for (const char c : key) {
            const int h = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (h < 0) { ok = false; break; }
            k = (k << 4) | std::uint64_t(h);
        }
        if (ok && larp::poolTableModelId(k)) out.tableModel = k;
    }
    if (!out.tableModel) return false;  // only the game's own pool tables
    pooldetail::text(out.tableId, sizeof(out.tableId), str(*table, "id"));
    out.strikeSerial = 0;
    out.angle = out.power = out.spin = out.ox = out.oy = 0;
    if (const auto *st = d.find("strike"); st && st->is_object() && out.phase == larp::PoolState::rolling) {
        double serial, angle, power, spin = 0, ox = 0, oy = 0;
        if (num(*st, "serial", 1, 1e6, serial) && num(*st, "angle", -720, 720, angle) && num(*st, "power", 0, 10, power)) {
            (void)num(*st, "spin", -1, 1, spin);
            (void)num(*st, "ox", -1, 1, ox);
            (void)num(*st, "oy", -1, 1, oy);
            out.strikeSerial = std::uint32_t(serial);
            out.angle = float(angle); out.power = float(power); out.spin = float(spin); out.ox = float(ox); out.oy = float(oy);
        }
    }
    std::memset(out.names, 0, sizeof(out.names));
    out.groups[0] = out.groups[1] = 0;
    out.left[0] = out.left[1] = 7;
    if (const auto *players = d.find("players"); players && players->is_array()) {
        for (std::size_t i = 0; i < 2 && i < players->array().size(); ++i) {
            const auto &p = players->array()[i];
            if (!p.is_object()) continue;
            pooldetail::text(out.names[i], sizeof(out.names[i]), str(p, "name"));
            const auto g = str(p, "group");
            out.groups[i] = g == "solids" ? 1 : g == "stripes" ? 2 : 0;
            out.left[i] = num(p, "left", 0, 7, v) ? std::uint32_t(v) : 7;
        }
    }
    out.turnEndsAt = out.phase == larp::PoolState::aiming && num(d, "turn_ms", 1, 3'600'000, v) ? now + std::uint64_t(v) : 0;
    out.winner = num(d, "winner", 0, 2, v) ? std::uint32_t(v) : 0;
    pooldetail::text(out.reason, sizeof(out.reason), str(d, "reason"));
    pooldetail::text(out.text, sizeof(out.text), str(d, "text"));
    s = out;
    return true;
}

/// An online.pool.near notice into `n`: the known table the player stands near and any auto-start countdown; empty data
/// (or no usable table) is no table near. False when the wire is not that event; `n` is then unchanged.
inline bool poolNearFromEvent(std::string_view wire, larp::PoolNear &n, std::uint64_t now) {
    namespace json = msix::rt::json;
    json::Value msg;
    json::ParseError err;
    if (wire.size() > 4096 || !json::parse(wire, msg, err) || !msg.is_object()) return false;
    const auto *t = msg.find("t"), *name = msg.find("name"), *script = msg.find("script"), *data = msg.find("data");
    if (!t || !t->is_string() || t->string() != "event" || !name || !name->is_string() || name->string() != "online.pool.near" ||
        !script || !script->is_bool() || !script->boolean() || !data || !data->is_object())
        return false;
    const auto &d = *data;
    auto num = [&](const json::Value &v, const char *key, double lo, double hi, double &out) {
        const auto *p = v.find(key);
        if (!p || !p->is_number() || !std::isfinite(p->number()) || p->number() < lo || p->number() > hi) return false;
        out = p->number();
        return true;
    };
    auto str = [&](const json::Value &v, const char *key) -> std::string_view {
        const auto *p = v.find(key);
        return p && p->is_string() ? std::string_view(p->string()) : std::string_view{};
    };
    larp::PoolNear out{};
    out.revision = n.revision + 1;
    const auto *table = d.find("table");
    double x, y, z, h = 0;
    if (table && table->is_object() && num(*table, "x", -1e6, 1e6, x) && num(*table, "y", -1e6, 1e6, y) &&
        num(*table, "z", -1e4, 1e4, z)) {
        (void)num(*table, "heading", -720, 720, h);
        std::uint64_t k = 0;
        const auto key = str(*table, "key");
        bool ok = key.size() == 16;
        for (const char c : key) {
            const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (v < 0) { ok = false; break; }
            k = (k << 4) | std::uint64_t(v);
        }
        const auto state = str(d, "state");
        const std::uint32_t st = state == "free" ? larp::PoolNear::free : state == "waiting" ? larp::PoolNear::waiting
                               : state == "playing" ? larp::PoolNear::playing : state == "yours" ? larp::PoolNear::yours : 0;
        if (ok && larp::poolTableModelId(k) && st) {  // only the game's own pool tables
            out.state = st;
            out.x = float(x); out.y = float(y); out.z = float(z); out.heading = float(h);
            out.model = k;
            pooldetail::text(out.id, sizeof(out.id), str(*table, "id"));
            pooldetail::text(out.name, sizeof(out.name), str(d, "name"));
            pooldetail::text(out.waiter, sizeof(out.waiter), str(d, "waiting"));
        }
    }
    double in = 0;
    if (const auto *a = d.find("auto"); a && a->is_object() && num(*a, "in_ms", 0, 600'000, in)) {
        out.autoAt = now + std::uint64_t(in) + (in < 1 ? 1 : 0);
        pooldetail::text(out.autoWith, sizeof(out.autoWith), str(*a, "with"));
    }
    n = out;
    return true;
}

class PoolMailbox {
    larp::RecordChannel<larp::PoolState> state_;
    larp::RecordChannel<larp::PoolRequest> requests_;
    larp::PoolState value_{};
    Id lastSerial_{}, pending_{}, pendingSerial_{}, sentAt_{}, nextRead_{}, nextWrite_{};

    void ack(Id serial, std::uint32_t st, std::string_view text) {
        value_.ackSerial = serial;
        value_.ackState = st;
        pooldetail::text(value_.ackText, sizeof(value_.ackText), text);
        nextWrite_ = 0;
    }

  public:
    static constexpr Id replyTimeoutMs = 5000;

    /// Owns both mappings for this admission (like MenuMailbox). The connection nonce tells the game which one is live.
    bool bind(DWORD pid) {
        if (!state_.open(pid, true) || !requests_.open(pid, true)) return false;
        try {
            std::random_device nonce;
            value_.connection = (Id(nonce()) << 32) | Id(nonce());
        } catch (const std::exception &) {
            return false;
        }
        value_.pid = pid;
        return value_.connection != 0;
    }
    ~PoolMailbox() {
        larp::PoolState offline{};  // the game sees no live admission once this client stops relaying
        state_.transfer(offline, true);
    }
    const larp::PoolState &state() const { return value_; }

    /// A server notice: online.pool.match updates the match, online.pool.near the table near. Returns whether it was one.
    bool notice(std::string_view text, Id now) {
        if (text.find("online.pool.near") != std::string_view::npos && poolNearFromEvent(text, value_.nearby, now)) {
            nextWrite_ = 0;
            return true;
        }
        if (text.find("online.pool.match") == std::string_view::npos) return false;
        if (!poolStateFromEvent(text, value_, now)) return false;
        nextWrite_ = 0;
        return true;
    }

    /// Reads the game's newest request (once per serial, this connection, fresh) and sends it; keeps PoolState fresh.
    template <class SendCommand>
    void tick(Id now, SendCommand sendCommand) {
        if (now >= nextRead_) {
            nextRead_ = now + 32;
            larp::PoolRequest req{};
            if (requests_.transfer(req, false) && req.version == 1 && req.pid == value_.pid && req.connection == value_.connection &&
                req.serial && req.serial != lastSerial_ && req.stamp && req.stamp <= now && now - req.stamp <= 5000) {
                lastSerial_ = req.serial;
                char command[1600];
                if (pending_ && now - sentAt_ < replyTimeoutMs) {
                    ack(req.serial, larp::PoolState::refused, "Wait for the last pool request to finish");
                } else if (!larp::poolCommand(req, command, sizeof(command))) {
                    ack(req.serial, larp::PoolState::refused, "That pool request is not valid");
                } else if (const Id id = sendCommand(command)) {
                    pending_ = id;
                    pendingSerial_ = req.serial;
                    sentAt_ = now;
                    ack(req.serial, larp::PoolState::sent, "Asking the server...");
                } else {
                    ack(req.serial, larp::PoolState::failed, "Not connected to a SixM server");
                }
            }
        }
        if (pending_ && now - sentAt_ >= replyTimeoutMs) {
            pending_ = 0;
            ack(pendingSerial_, larp::PoolState::failed, "The server did not answer");
        }
        if (now >= nextWrite_) {
            value_.stamp = now;
            if (state_.transfer(value_, true)) nextWrite_ = now + 250;
        }
    }

    /// The reply to a background command: ours only when it answers the pending request.
    bool reply(const Message &m, Id now) {
        if (!pending_ || m.request != pending_) return false;
        pending_ = 0;
        namespace json = msix::rt::json;
        json::Value msg;
        json::ParseError err;
        std::string text = "The server's answer could not be read";
        bool ok = false;
        if (m.status == 0 && json::parse(m.text, msg, err) && msg.is_object()) {
            const auto *o = msg.find("ok");
            ok = o && o->is_bool() && o->boolean();
            const auto *message = msg.find("message");
            text = ok ? "Done" : message && message->is_string() && !message->string().empty() ? message->string() : "Refused";
        } else if (m.status != 0) {
            text = m.text.empty() ? "Refused" : m.text;
        }
        ack(pendingSerial_, ok ? larp::PoolState::done : larp::PoolState::refused, text);
        (void)now;
        return true;
    }
};

}  // namespace sixm::client
