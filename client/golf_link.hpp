#pragma once
// Runs on the SixM network loop: SixM Online minigolf for the game module (adapters/larp/golf_records.hpp). Folds the
// server's online.minigolf.* events into GolfView, and sends the game module's putt (GolfShotReport) to the server as
// online.minigolf.shot on this client's own connection, once per serial. The server decides everything; every field it
// sends is untrusted here: numbers are range-checked, text is cut and cleaned.
#include "adapters/larp/golf_records.hpp"
#include "adapters/larp/menu_mailbox.hpp"
#include "adapters/larp/observation_channel.hpp"
#include "protocol/codec.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <algorithm>
#include <random>
#include <string>
#include <string_view>

namespace sixm::client {

namespace golfdetail {
namespace json = msix::rt::json;
inline bool num(const json::Value &v, const char *key, double lo, double hi, double &out) {
    const auto *p = v.find(key);
    if (!p || !p->is_number() || !std::isfinite(p->number()) || p->number() < lo || p->number() > hi) return false;
    out = p->number();
    return true;
}
inline bool flag(const json::Value &v, const char *key) {
    const auto *p = v.find(key);
    return p && p->is_bool() && p->boolean();
}
inline void text(const json::Value &v, const char *key, char *dst, std::size_t size) {
    const auto *p = v.find(key);
    std::string t = p && p->is_string() ? p->string() : std::string();
    for (char &c : t)
        if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    larp::menuCopyText(dst, size, t.c_str());
}
inline bool point(const json::Value *v, larp::GolfPoint &out) {
    double x, y, z;
    if (!v || !v->is_object() || !num(*v, "x", -1e6, 1e6, x) || !num(*v, "y", -1e6, 1e6, y) || !num(*v, "z", -1e4, 1e4, z)) return false;
    out = {float(x), float(y), float(z)};
    return true;
}
/// [x, y, z] (the shot path's form) or {x, y, z}.
inline bool triple(const json::Value &v, larp::GolfPoint &out) {
    if (v.is_object()) return point(&v, out);
    if (!v.is_array() || v.array().size() != 3) return false;
    double c[3];
    for (int i = 0; i < 3; ++i) {
        const auto &e = v.array()[std::size_t(i)];
        if (!e.is_number() || !std::isfinite(e.number()) || std::fabs(e.number()) > 1e6) return false;
        c[i] = e.number();
    }
    out = {float(c[0]), float(c[1]), float(c[2])};
    return true;
}
}  // namespace golfdetail

/// One server notice into the view. Returns whether it was a minigolf event (and the view changed). `now`: client uptime.
inline bool golfApply(larp::GolfView &v, std::string_view wire, std::uint64_t now) {
    using namespace golfdetail;
    if (wire.size() > 8192 || wire.find("online.minigolf.") == std::string_view::npos) return false;
    json::Value msg;
    json::ParseError error;
    if (!json::parse(wire, msg, error) || !msg.is_object()) return false;
    const auto *t = msg.find("t"), *script = msg.find("script"), *name = msg.find("name"), *data = msg.find("data");
    if (!t || !t->is_string() || t->string() != "event" || !script || !script->is_bool() || !script->boolean() || !name ||
        !name->is_string() || !data || !data->is_object())
        return false;
    const std::string &n = name->string();
    const auto &d = *data;
    double x = 0;
    if (n == "online.minigolf.lobby") {
        const bool fresh = !v.lobby && !v.active;
        if (fresh || v.endedAt) {  // a new lobby: nothing of the last game stays
            const auto keep = v;
            v = {};
            v.version = keep.version; v.pid = keep.pid; v.connection = keep.connection; v.stamp = keep.stamp;
            v.shotSerial = keep.shotSerial;  // serials only grow
        }
        v.lobby = 1;
        text(d, "name", v.course, sizeof(v.course));
        v.lobbyPlayers = num(d, "players", 0, 64, x) ? int(x) : 0;
        v.lobbyMax = num(d, "max_players", 0, 64, x) ? int(x) : 0;
        v.lobbyEndsAt = num(d, "starts_in_ms", 1, 3'600'000, x) ? now + std::uint64_t(x) : 0;
        return true;
    }
    if (n == "online.minigolf.hole") {
        double hole, holes, par;
        larp::GolfPoint tee, cup;
        if (!num(d, "hole", 1, 18, hole) || !num(d, "holes", 1, 18, holes) || !num(d, "par", 1, 20, par) || !point(d.find("tee"), tee) ||
            !point(d.find("cup"), cup))
            return false;
        if (v.endedAt) {
            const auto keep = v;
            v = {};
            v.version = keep.version; v.pid = keep.pid; v.connection = keep.connection; v.stamp = keep.stamp;
            v.shotSerial = keep.shotSerial;
        }
        v.lobby = 0;
        v.active = 1;
        text(d, "name", v.course, sizeof(v.course));
        v.hole = int(hole); v.holes = int(holes); v.par = int(par);
        v.tee = tee; v.cup = cup;
        const auto *th = d.find("tee");
        v.teeHeading = num(*th, "heading", -720, 720, x) ? float(x) : 0.f;
        v.turn = 0; v.myTurn = 0; v.ballCount = 0; v.balls = {}; v.shooter[0] = 0;
        return true;
    }
    if (n == "online.minigolf.turn") {
        double turn, stroke, deadline = 0;
        larp::GolfPoint ball;
        if (!num(d, "turn", 1, 9e15, turn) || !num(d, "stroke", 1, 100, stroke) || !point(d.find("ball"), ball)) return false;
        v.active = 1; v.lobby = 0;
        v.turn = std::uint64_t(turn);
        v.myTurn = flag(d, "you") ? 1 : 0;
        v.stroke = int(stroke);
        v.ball = ball;
        v.deadlineAt = num(d, "deadline_ms", 0, 3'600'000, deadline) ? now + std::uint64_t(deadline) : 0;
        text(d, "shooter", v.shooter, sizeof(v.shooter));
        v.ballCount = 0;
        v.balls = {};
        if (const auto *list = d.find("balls"); list && list->is_array())
            for (const auto &b : list->array()) {
                if (v.ballCount >= v.balls.size()) break;
                auto &out = v.balls[v.ballCount];
                if (!b.is_object() || !point(&b, out.at)) continue;
                out.you = flag(b, "you") ? 1 : 0;
                text(b, "name", out.name, sizeof(out.name));
                ++v.ballCount;
            }
        return true;
    }
    if (n == "online.minigolf.shot") {
        double turn, strokes = 0, penalty = 0;
        larp::GolfPoint rest;
        if (!num(d, "turn", 1, 9e15, turn) || !point(d.find("rest"), rest)) return false;
        ++v.shotSerial;
        v.shotAt = now ? now : 1;
        v.shotTurn = std::uint64_t(turn);
        v.shotYou = flag(d, "you") ? 1 : 0;
        v.shotHoled = flag(d, "holed") ? 1 : 0;
        v.shotStrokes = num(d, "strokes", 0, 100, strokes) ? int(strokes) : 0;
        v.shotPenalty = num(d, "penalty", 0, 10, penalty) ? int(penalty) : 0;
        text(d, "shooter", v.shotBy, sizeof(v.shotBy));
        text(d, "reason", v.shotReason, sizeof(v.shotReason));
        v.shotRest = rest;
        v.shotPathCount = 0;
        v.shotPath = {};
        if (const auto *list = d.find("path"); list && list->is_array())
            for (const auto &p : list->array()) {
                if (v.shotPathCount >= v.shotPath.size()) break;
                if (triple(p, v.shotPath[v.shotPathCount])) ++v.shotPathCount;
            }
        if (v.myTurn && v.turn == v.shotTurn) v.myTurn = 0;  // the turn is over; the next one comes as its own event
        v.turn = 0;
        return true;
    }
    if (n == "online.minigolf.scorecard") {
        v.cardAt = now ? now : 1;
        v.cardFinal = flag(d, "final") ? 1 : 0;
        v.par_ = {};
        if (const auto *par = d.find("par"); par && par->is_array())
            for (std::size_t i = 0; i < par->array().size() && i < v.par_.size(); ++i) {
                const auto &e = par->array()[i];
                v.par_[i] = e.is_number() && e.number() >= 0 && e.number() <= 20 ? std::int8_t(e.number()) : 0;
            }
        v.rowCount = 0;
        v.rows = {};
        if (const auto *rows = d.find("rows"); rows && rows->is_array())
            for (const auto &r : rows->array()) {
                if (v.rowCount >= v.rows.size()) break;
                if (!r.is_object()) continue;
                auto &out = v.rows[v.rowCount++];
                text(r, "name", out.name, sizeof(out.name));
                if (const auto *s = r.find("strokes"); s && s->is_array())
                    for (std::size_t i = 0; i < s->array().size() && i < out.strokes.size(); ++i) {
                        const auto &e = s->array()[i];
                        out.strokes[i] = e.is_number() && e.number() >= 0 && e.number() <= 100 ? std::int8_t(e.number()) : 0;
                    }
                out.total = num(r, "total", 0, 2000, x) ? std::int16_t(x) : 0;
                out.position = num(r, "position", 1, 64, x) ? std::int16_t(x) : 0;
                out.cash = num(r, "cash", 0, 1e9, x) ? std::int32_t(x) : -1;
                out.rp = num(r, "rp", 0, 1e9, x) ? std::int32_t(x) : -1;
                out.you = flag(r, "you") ? 1 : 0;
            }
        return true;
    }
    if (n == "online.minigolf.ended") {
        v.endedAt = now ? now : 1;
        text(d, "reason", v.endReason, sizeof(v.endReason));
        v.lobby = v.active = 0;
        v.turn = 0;
        v.myTurn = 0;
        v.ballCount = 0;
        return true;
    }
    return false;
}

class GolfLink {
    larp::RecordChannel<larp::GolfView> view_;
    larp::RecordChannel<larp::GolfShotReport> shots_;
    larp::GolfView v_{};
    Id lastSerial_{}, pending_{}, sentAt_{}, nextRead_{}, nextWrite_{};

  public:
    static constexpr Id replyTimeoutMs = 5000;
    /// Owns both mappings for this admission.
    bool bind(DWORD pid) {
        if (!view_.open(pid, true) || !shots_.open(pid, true)) return false;
        try {
            std::random_device nonce;
            v_.connection = (Id(nonce()) << 32) | Id(nonce());
        } catch (const std::exception &) {
            return false;
        }
        v_.pid = pid;
        return v_.connection != 0;
    }
    ~GolfLink() {
        larp::GolfView none{};  // the game module cleans up once this client stops relaying
        view_.transfer(none, true);
    }
    const larp::GolfView &view() const { return v_; }
    bool notice(std::string_view wire, Id now) {
        if (!golfApply(v_, wire, now)) return false;
        nextWrite_ = 0;
        return true;
    }
    /// Writes the view and sends a new shot report (once per serial, for this connection, while fresh).
    template <class SendCommand> void tick(Id now, SendCommand sendCommand) {
        if (now >= nextRead_) {
            nextRead_ = now + 32;
            larp::GolfShotReport r{};
            if (shots_.transfer(r, false) && r.version == 1 && r.pid == v_.pid && r.connection == v_.connection && r.serial &&
                r.serial != lastSerial_ && larp::menuFresh(r.stamp, now)) {
                lastSerial_ = r.serial;
                char command[1400];
                if (r.count > larp::GolfView::maxPath) r.count = 0;
                if (!pending_ && larp::golfShotCommand(r, command, sizeof(command))) {
                    if (const Id id = sendCommand(command)) {
                        pending_ = id;
                        sentAt_ = now;
                    }
                }
            }
        }
        if (pending_ && now - sentAt_ >= replyTimeoutMs) pending_ = 0;
        if (now >= nextWrite_) {
            v_.stamp = now;
            if (view_.transfer(v_, true)) nextWrite_ = now + 250;
        }
    }
    /// The reply to the shot command: ours only when it answers it. The outcome reaches the game as the shot event.
    bool reply(const Message &m, Id) {
        if (!pending_ || m.request != pending_) return false;
        pending_ = 0;
        return true;
    }
};

}  // namespace sixm::client
