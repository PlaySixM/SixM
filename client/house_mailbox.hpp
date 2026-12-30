#pragma once
// SixM Builder (server resource online.builder), the network client's part (adapters/larp/house_records.hpp):
//   * HouseMailbox: the server's online.builder.* events become the HouseIndex for the game module: the houses near the player (each put
//     together from its parts, then read and written again in canonical form: a text the game could not build is never passed on),
//     their doors, and the lot being built on. The game asks for the texts it does not have (HouseRequest), one at a time (HouseText).
//     An E at a door goes to the server once per serial, on this client's own connection.
//   * HouseEditorLink: the builder page's calls (online.builder.pointer, answered here, never sent to the server) become HouseControl; the
//     game's HouseView and the call's own cursor make the answer.
// Everything from the server and the page is untrusted: numbers are range-checked, lists and texts have a longest length.
#include "adapters/larp/house_records.hpp"
#include "adapters/larp/observation_channel.hpp"
#include "client/furniture_mailbox.hpp"
#include "protocol/codec.hpp"
#include <map>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::client {

namespace housedetail {
using Json = msix::rt::json::Value;
using furnituredetail::num;
using furnituredetail::str;
inline bool yes(const Json &v, const char *key) {
    const auto *b = v.find(key);
    return b && b->is_bool() && b->boolean();
}
/// Entry i of a list as a whole number.
inline bool at(const Json &list, std::size_t i, int lo, int hi, int &out) {
    if (!list.is_array() || i >= list.array().size()) return false;
    return house::detail::whole(&list.array()[i], lo, hi, out);
}
/// [level, x, y, "h"|"v"] (or [x, y, d] with `from` 0 and no level).
inline bool door(const Json &e, bool level, larp::HouseDoorAt &out) {
    int n = 0, x{}, y{};
    const std::size_t from = level ? 1 : 0;
    if ((level && !at(e, 0, 0, 1, n)) || !at(e, from, -house::kFar, house::kFar, x) || !at(e, from + 1, -house::kFar, house::kFar, y)) return false;
    if (e.array().size() <= from + 2 || !e.array()[from + 2].is_string()) return false;
    const auto &d = e.array()[from + 2].string();
    if (d != "h" && d != "v") return false;
    out = {std::int8_t(n), std::int8_t(x), std::int8_t(y), std::int8_t(d == "v")};
    return true;
}
/// lot, base, w, h, cell, floor of a message into `out`. False when one is missing or makes no sense (`floor` may be, when it is optional).
inline bool lot(const Json &d, larp::HouseLot &out, bool floorOptional) {
    const auto id = str(d, "lot");
    const auto *base = d.find("base");
    double x, y, z, h, cell, f = NAN, w, l;
    if (!larp::houseLotId(id) || !base || !base->is_object() || !num(*base, "x", -1e5, 1e5, x) || !num(*base, "y", -1e5, 1e5, y) ||
        !num(*base, "z", -1e4, 1e4, z) || !num(*base, "h", -720, 720, h) || !num(d, "w", 1, house::kLotMax, w) || !num(d, "h", 1, house::kLotMax, l) ||
        !num(d, "cell", 1, 6, cell) || (!num(d, "floor", z - 60, z + 60, f) && !floorOptional))
        return false;
    furnituredetail::text(out.lot, sizeof out.lot, id);
    out.x = float(x), out.y = float(y), out.z = float(z), out.h = float(h);
    out.w = int(w), out.d = int(l), out.cell = float(cell), out.floor = float(f);
    return true;
}
} // namespace housedetail

class HouseMailbox {
    /// A house the server sent: whole (text) or still in parts.
    struct Held {
        larp::HouseLot lot{};
        std::string text;                 ///< canonical; "" until a revision was whole
        std::uint64_t rev{}, order{};     ///< of the text; when it was last sent (the oldest goes when there is no room)
        std::uint64_t partRev{};
        std::vector<std::string> parts;
        std::uint32_t got{};
        larp::HouseLot next{};
    };
    larp::RecordChannel<larp::HouseIndex> index_;
    larp::RecordChannel<larp::HouseText> texts_;
    larp::RecordChannel<larp::HouseRequest> requests_;
    larp::HouseIndex value_{};
    std::map<std::string, Held> houses_;
    std::uint64_t order_{};
    std::string sentLot_;
    std::uint64_t sentRev_{};
    Id lastSerial_{}, pending_{}, pendingSerial_{}, sentAt_{}, nextRead_{}, nextWrite_{}, nextText_{};
    bool bound_{};

    void ack(Id serial, std::uint32_t state, std::string_view text) {
        value_.ackSerial = serial;
        value_.ackState = state;
        furnituredetail::text(value_.ackText, sizeof value_.ackText, text);
        nextWrite_ = 0;
    }
    void refresh() {
        value_.count = 0;
        value_.lots = {};
        for (const auto &[id, h] : houses_)
            if (!h.text.empty() && value_.count < value_.lots.size()) value_.lots[value_.count++] = h.lot;
        nextWrite_ = 0;
    }
    bool houses(const housedetail::Json &d) {
        using namespace housedetail;
        larp::HouseLot l{};
        double rev, parts, part;
        const auto *doc = d.find("doc");
        if (!lot(d, l, false) || !num(d, "rev", 1, 1e15, rev) || !num(d, "parts", 1, 16, parts) || !num(d, "part", 1, parts, part) || !doc || !doc->is_string())
            return false;
        const std::string id = l.lot;
        if (!houses_.contains(id) && houses_.size() >= larp::HouseIndex::maxLots) { // the server sends the nearest first: the oldest is the farthest
            const auto old = std::min_element(houses_.begin(), houses_.end(), [](const auto &a, const auto &b) { return a.second.order < b.second.order; });
            houses_.erase(old);
        }
        Held &h = houses_[id];
        if (h.partRev != std::uint64_t(rev) || h.parts.size() != std::size_t(parts)) {
            h.partRev = std::uint64_t(rev);
            h.parts.assign(std::size_t(parts), {});
            h.got = 0;
        }
        h.order = ++order_;
        const auto n = std::uint32_t(part) - 1;
        h.parts[n] = doc->string();
        h.got |= 1u << n;
        if (n == 0) {
            l.rev = std::uint64_t(rev);
            const auto lock = str(d, "lock");
            l.locked = lock != "open";
            l.may = yes(d, "may");
            if (const auto *open = d.find("open"); open && open->is_array())
                for (const auto &e : open->array())
                    if (larp::HouseDoorAt at; l.openCount < l.open.size() && door(e, true, at)) l.open[l.openCount++] = at;
            h.next = l;
        }
        if (h.got != (1u << h.parts.size()) - 1) return true;
        std::string whole;
        for (const auto &p : h.parts) whole += p;
        h.parts.clear();
        h.got = 0;
        h.partRev = 0;
        const auto plan = house::parse(whole);
        if (!plan) return true; // not a house: what stood there stays until the server takes it away
        h.text = house::text(*plan);
        h.rev = h.next.rev;
        h.lot = h.next;
        if (h.text.size() > larp::houseTextMax) h.text.clear();
        refresh();
        return true;
    }

  public:
    static constexpr Id replyTimeoutMs = 5000;

    /// Tried until it works; what the server said before that is kept.
    bool bind(DWORD pid) {
        if (bound_) return true;
        if (!index_.open(pid, true) || !texts_.open(pid, true) || !requests_.open(pid, true)) {
            index_.close(), texts_.close(), requests_.close();
            return false;
        }
        try {
            std::random_device nonce;
            value_.connection = (Id(nonce()) << 32) | Id(nonce());
        } catch (const std::exception &) {
            return false;
        }
        value_.pid = pid;
        bound_ = value_.connection != 0;
        return bound_;
    }
    ~HouseMailbox() {
        if (!bound_) return;
        larp::HouseIndex offline{}; // the game removes the houses once this client stops relaying
        index_.transfer(offline, true);
    }
    const larp::HouseIndex &index() const { return value_; }
    std::string text(const std::string &lot) const {
        const auto it = houses_.find(lot);
        return it == houses_.end() ? std::string{} : it->second.text;
    }

    /// A server notice: online.builder.*. Returns whether it was one.
    bool notice(std::string_view wire) {
        using namespace housedetail;
        if (wire.size() > 8192 || wire.find("\"online.builder.") == std::string_view::npos) return false;
        Json msg;
        msix::rt::json::ParseError err;
        if (!msix::rt::json::parse(wire, msg, err) || !msg.is_object()) return false;
        const auto *script = msg.find("script"), *data = msg.find("data");
        const std::string name(str(msg, "name"));
        if (str(msg, "t") != "event" || !script || !script->is_bool() || !script->boolean() || !data || (!data->is_object() && !data->is_array())) return false;
        const Json &d = *data;
        if (name == "online.builder.houses") return houses(d);
        if (name == "online.builder.edit") {
            larp::HouseLot l{};
            value_.building = d.is_object() && lot(d, l, true); // {} (or, from Lua, []): over
            double rev;
            l.rev = value_.building && num(d, "rev", 0, 1e15, rev) ? std::uint64_t(rev) : 0;
            value_.edit = l;
            furnituredetail::text(value_.editLabel, sizeof value_.editLabel, value_.building ? str(d, "label") : std::string_view{});
            nextWrite_ = 0;
            return true;
        }
        const std::string id(str(d, "lot"));
        if (name == "online.builder.gone") {
            if (id == "*") {
                houses_.clear();
                value_.building = 0;
            } else houses_.erase(id);
            refresh();
            return true;
        }
        const auto it = houses_.find(id);
        if (name == "online.builder.lock") {
            if (it == houses_.end()) return true;
            for (auto *l : {&it->second.lot, &it->second.next}) l->locked = str(d, "lock") != "open", l->may = yes(d, "may");
            refresh();
            return true;
        }
        if (name == "online.builder.door") {
            double level, x, y;
            const auto edge = str(d, "d");
            if (!num(d, "level", 0, 1, level) || !num(d, "x", -house::kFar, house::kFar, x) || !num(d, "y", -house::kFar, house::kFar, y) || (edge != "h" && edge != "v")) return true;
            if (it == houses_.end()) return true;
            const larp::HouseDoorAt at{std::int8_t(level), std::int8_t(x), std::int8_t(y), std::int8_t(edge == "v")};
            for (auto *l : {&it->second.lot, &it->second.next}) { // also the parts still on their way were cut before this
                std::uint32_t i = 0;
                while (i < l->openCount && !(l->open[i] == at)) ++i;
                if (yes(d, "open")) {
                    if (i == l->openCount && i < l->open.size()) l->open[l->openCount++] = at;
                } else if (i < l->openCount) l->open[i] = l->open[--l->openCount];
            }
            refresh();
            return true;
        }
        return false;
    }

    /// Reads what the game wants, answers it, and keeps the index fresh.
    template <class SendCommand> void tick(Id now, SendCommand sendCommand) {
        if (now >= nextRead_) {
            nextRead_ = now + 32;
            larp::HouseRequest req{};
            if (requests_.transfer(req, false) && req.version == 1 && req.pid == value_.pid && req.connection == value_.connection) {
                want(std::string(req.wantLot, strnlen(req.wantLot, sizeof req.wantLot)), req.wantRev, now);
                if (req.serial && req.serial != lastSerial_ && req.stamp && req.stamp <= now && now - req.stamp <= 5000) {
                    lastSerial_ = req.serial;
                    char command[256];
                    if (pending_ && now - sentAt_ < replyTimeoutMs) ack(req.serial, larp::HouseIndex::refused, "Wait a moment");
                    else if (!larp::houseDoorCommand(req, command, sizeof command)) ack(req.serial, larp::HouseIndex::refused, "That request is not valid");
                    else if (const Id id = sendCommand(command)) {
                        pending_ = id;
                        pendingSerial_ = req.serial;
                        sentAt_ = now;
                        ack(req.serial, larp::HouseIndex::sent, "");
                    } else ack(req.serial, larp::HouseIndex::failed, "Not connected to a SixM server");
                }
            }
        }
        if (pending_ && now - sentAt_ >= replyTimeoutMs) {
            pending_ = 0;
            ack(pendingSerial_, larp::HouseIndex::failed, "The server did not answer");
        }
        if (now >= nextWrite_) {
            value_.stamp = now;
            if (index_.transfer(value_, true)) nextWrite_ = now + 250;
        }
    }
    /// Puts the wanted text in the mailbox, again every second while it is still wanted (a write the game missed).
    void want(const std::string &lot, std::uint64_t rev, Id now) {
        if (lot.empty() || (lot == sentLot_ && rev == sentRev_ && now < nextText_)) return;
        const auto it = houses_.find(lot);
        if (it == houses_.end() || it->second.text.empty() || it->second.rev != rev) return;
        const auto t = std::make_unique<larp::HouseText>();
        t->pid = value_.pid;
        t->connection = value_.connection;
        furnituredetail::text(t->lot, sizeof t->lot, lot);
        t->rev = rev;
        t->bytes = std::uint32_t(it->second.text.size());
        std::memcpy(t->text, it->second.text.data(), it->second.text.size());
        if (!texts_.transfer(*t, true)) return;
        sentLot_ = lot, sentRev_ = rev, nextText_ = now + 1000;
    }

    /// The reply to a background command: ours only when it answers the pending request. The door itself moves with the server's event.
    bool reply(const Message &m) {
        if (!pending_ || m.request != pending_) return false;
        pending_ = 0;
        housedetail::Json msg;
        msix::rt::json::ParseError err;
        std::string text = "That did not work";
        bool ok = false;
        if (m.status == 0 && msix::rt::json::parse(m.text, msg, err) && msg.is_object()) {
            ok = housedetail::yes(msg, "ok");
            if (const auto said = housedetail::str(msg, "message"); !said.empty()) text = said;
        } else if (!m.text.empty() && m.text.front() != '{') text = m.text;
        if (!ok && text == "this door is locked") text = "Locked";
        ack(pendingSerial_, ok ? larp::HouseIndex::done : larp::HouseIndex::refused, ok ? std::string_view{} : std::string_view(text));
        return true;
    }
};

// ---- the builder page's input ---------------------------------------------------------------------------------------------------------------

inline void houseGhostFromParams(const housedetail::Json &g, larp::HouseControl &c) {
    using namespace housedetail;
    using Ghost = larp::HouseGhost;
    Ghost o{};
    c.ghostBytes = 0;
    static constexpr const char *kinds[] = {"", "room", "wall", "erase", "porch", "stairs", "opening", "closet", "cells", "plan", "item"};
    const auto kind = str(g, "kind");
    for (std::uint32_t i = 1; i < std::size(kinds); ++i)
        if (kind == kinds[i]) o.kind = i;
    o.ok = yes(g, "ok");
    const auto whole = [&](const char *key, int lo, int hi, std::int32_t &out) {
        int v{};
        if (!house::detail::whole(g.find(key), lo, hi, v)) return false;
        out = v;
        return true;
    };
    const auto edge = [&] {
        std::int32_t x{}, y{};
        const auto d = str(g, "d");
        if (!whole("x", -house::kFar, house::kFar, x) || !whole("y", -house::kFar, house::kFar, y) || (d != "h" && d != "v")) return false;
        o.edge = {std::int8_t(c.level), std::int8_t(x), std::int8_t(y), std::int8_t(d == "v")};
        return true;
    };
    const auto marks = [&] {
        if (const auto *l = g.find("cells"); l && l->is_array())
            for (const auto &e : l->array())
                if (int x{}, y{}; o.cellCount < Ghost::maxMarks && at(e, 0, -house::kFar, house::kFar, x) && at(e, 1, -house::kFar, house::kFar, y))
                    o.marks[o.cellCount++] = {std::int8_t(x), std::int8_t(y)};
        if (const auto *l = g.find("edges"); l && l->is_array())
            for (const auto &e : l->array())
                if (larp::HouseDoorAt d; o.edgeCount < Ghost::maxMarks && door(e, false, d)) d.level = std::int8_t(c.level), o.edges[o.edgeCount++] = d;
    };
    const auto items = [&] {
        const auto *l = g.find("items");
        if (!l || !l->is_array()) return;
        for (const auto &e : l->array()) {
            const int k = e.is_object() ? house::nameIn(house::kItems, str(e, "k")) : -1;
            double x = 0, y = 0, rz = 0;
            if (o.itemCount == Ghost::maxItems || k < 0 || !num(e, "x", -house::kFar, house::kFar, x) || !num(e, "y", -house::kFar, house::kFar, y)) continue;
            if (!num(e, "rz", -3600, 3600, rz)) rz = 0;
            o.items[o.itemCount++] = {std::uint32_t(k), float(x), float(y), float(rz)};
        }
    };
    constexpr int F = house::kFar;
    bool good = false;
    switch (o.kind) {
    case Ghost::room: case Ghost::wall:
        good = whole("x1", -F, F, o.x1) && whole("y1", -F, F, o.y1) && whole("x2", -F, F, o.x2) && whole("y2", -F, F, o.y2);
        break;
    case Ghost::erase:
        good = whole("x1", -F, F, o.x1) && whole("y1", -F, F, o.y1) && whole("x2", -F, F, o.x2) && whole("y2", -F, F, o.y2);
        if (!good) o.x1 = o.y1 = o.x2 = o.y2 = 0;
        marks(), items();
        good = good || o.cellCount || o.edgeCount || o.itemCount;
        break;
    case Ghost::cells: marks(); good = o.cellCount != 0; break;
    case Ghost::porch: good = whole("x", -F, F, o.x1) && whole("y", -F, F, o.y1) && whole("w", 1, F, o.x2) && whole("h", 1, F, o.y2); break;
    case Ghost::stairs: good = whole("x", -F, F, o.x1) && whole("y", -F, F, o.y1) && whole("dir", 0, 3, o.x2) && whole("len", 1, 4, o.y2); break;
    case Ghost::opening: {
        const int k = house::nameIn(house::kOpenings, str(g, "k"));
        good = k >= 0 && edge();
        o.what = std::uint32_t(std::max(k, 0));
        if (!whole("flip", 0, 1, o.side)) o.side = 0;
        o.gone = yes(g, "gone");
        if (const auto *l = g.find("row"); good && l && l->is_array()) {
            for (const auto &e : l->array())
                if (larp::HouseDoorAt d; o.edgeCount < Ghost::maxMarks && door(e, false, d)) d.level = std::int8_t(c.level), o.edges[o.edgeCount++] = d;
        }
        if (good && !o.edgeCount) o.edges[o.edgeCount++] = o.edge;
        break;
    }
    case Ghost::closet: good = edge() && whole("side", 0, 1, o.side); break;
    case Ghost::item: items(); good = o.itemCount != 0; break;
    case Ghost::plan: {
        const auto doc = str(g, "doc");
        const auto plan = house::parse(doc);
        const auto text = plan ? house::text(*plan) : std::string{};
        good = !text.empty() && text.size() <= larp::houseTextMax;
        if (good) {
            std::memcpy(c.ghostText, text.data(), text.size());
            c.ghostBytes = std::uint32_t(text.size());
        }
        break;
    }
    default: break;
    }
    c.ghost = good ? o : Ghost{};
}

/// online.builder.pointer's params into `c` (the page's own call, untrusted). Look and wheel add up. Returns whether the drawing changed.
inline bool houseControlFromParams(const housedetail::Json &p, larp::HouseControl &c, std::optional<house::Plan> &plan) {
    using namespace housedetail;
    if (!p.is_object()) return false;
    double v;
    c.over = yes(p, "over");
    if (num(p, "x", 0, 1, v)) c.x = float(v);
    if (num(p, "y", 0, 1, v)) c.y = float(v);
    if (const auto *look = p.find("look"); look && look->is_object()) {
        if (num(*look, "dx", -5000, 5000, v)) c.lookX += v;
        if (num(*look, "dy", -5000, 5000, v)) c.lookY += v;
    }
    if (num(p, "wheel", -10000, 10000, v)) c.wheel += v;
    c.move = 0;
    for (const char k : str(p, "move").substr(0, 8)) {
        using Control = larp::FurnitureControl;
        c.move |= k == 'w' ? Control::forward : k == 'a' ? Control::left : k == 's' ? Control::back : k == 'd' ? Control::right : k == 'q' ? Control::down : k == 'e' ? Control::up : 0u;
    }
    c.fast = yes(p, "fast");
    c.level = num(p, "level", 0, 1, v) && v >= 1 ? 1 : 0;
    c.plan = str(p, "view") == "plan";
    c.roof = yes(p, "roof");
    c.litCount = 0;
    if (const auto *l = p.find("lit"); l && l->is_array())
        for (const auto &e : l->array())
            if (int n{}, x{}, y{}; c.litCount < c.lit.size() && at(e, 0, 0, 1, n) && at(e, 1, -house::kFar, house::kFar, x) && at(e, 2, -house::kFar, house::kFar, y))
                c.lit[c.litCount++] = {std::int8_t(n), std::int8_t(x), std::int8_t(y)};
    if (const auto *g = p.find("ghost"); g && g->is_object()) houseGhostFromParams(*g, c);
    else c.ghost = {}, c.ghostBytes = 0;
    const auto *doc = p.find("doc");
    if (!doc || !doc->is_string()) return false;
    auto next = house::parse(doc->string());
    const auto text = next ? house::text(*next) : std::string{};
    if (text.empty() || text.size() > sizeof c.text) return false;
    if (c.textRev && text == std::string_view(c.text, c.bytes)) return false;
    std::memcpy(c.text, text.data(), text.size());
    c.bytes = std::uint32_t(text.size());
    ++c.textRev;
    plan = std::move(next);
    return true;
}

/// The answer to a pointer call: where its cursor is, seen from the game's camera.
inline std::string houseViewJson(const larp::HouseView &v, const larp::HouseControl &c, const std::vector<house::Level> &levels, std::uint32_t blockedRev) {
    const larp::HouseEye eye{{v.cx, v.cy, v.cz}, v.yaw, v.pitch, v.fov, v.aspect};
    const larp::HousePlace place(v.x, v.y, v.h, v.floor);
    char line[160];
    std::string out = "{\"live\":true,\"camera\":";
    out += v.camera ? "true" : "false";
    float x{}, y{};
    if (c.over && larp::houseCursor(eye, place, v.cell, int(c.level), c.x, c.y, x, y)) {
        std::snprintf(line, sizeof line, ",\"x\":%.3f,\"y\":%.3f", double(x), double(y));
        out += line;
    }
    const auto wall = c.over && c.level < levels.size() ? larp::houseWall(eye, place, v.cell, int(c.level), levels[c.level], c.x, c.y, c.plan != 0) : std::nullopt;
    if (wall) {
        std::snprintf(line, sizeof line, ",\"wall\":{\"x\":%d,\"y\":%d,\"d\":\"%s\",\"side\":%d}", wall->at.x, wall->at.y, wall->at.v ? "v" : "h", wall->side);
        out += line;
    } else out += ",\"wall\":null";
    if (v.ready && std::isfinite(v.floor)) {
        std::snprintf(line, sizeof line, ",\"floor\":%.3f", double(v.floor));
        out += line;
    }
    std::snprintf(line, sizeof line, ",\"ready\":%s,\"pieces\":%u,\"standing\":%u,\"blockedrev\":%u", v.ready ? "true" : "false", v.pieces, v.standing, v.blockedRev);
    out += line;
    if (v.ready && v.blockedRev != blockedRev) {
        out += ",\"blocked\":[";
        bool first = true;
        for (int bit = 0; bit < 256; ++bit) {
            if (!(v.blocked[bit / 64] >> (bit % 64) & 1)) continue;
            std::snprintf(line, sizeof line, "%s[%d,%d]", first ? "" : ",", bit % 16, bit / 16);
            out += line;
            first = false;
        }
        out += ']';
    }
    return out + '}';
}

/// The overlay's side: the page's pointer calls into HouseControl, the answer from the game's HouseView. The game keeps the build camera
/// only while the page is open and has called within the last second.
class HouseEditorLink {
    larp::RecordChannel<larp::HouseControl> control_;
    larp::RecordChannel<larp::HouseView> view_;
    std::unique_ptr<larp::HouseControl> value_ = std::make_unique<larp::HouseControl>();
    std::vector<house::Level> levels_;
    std::uint32_t blockedSent_{};
    Id lastCall_{}, nextWrite_{};
    bool bound_{}, wasOpen_{};

  public:
    static constexpr Id pageQuietMs = 1000;
    bool bind(DWORD pid) {
        bound_ = control_.open(pid, true) && view_.open(pid, true);
        value_->pid = pid;
        return bound_;
    }
    ~HouseEditorLink() {
        if (!bound_) return;
        *value_ = {};
        control_.transfer(*value_, true);
    }
    const larp::HouseControl &control() const { return *value_; }

    /// online.builder.pointer: the page's input; answers with where its cursor is.
    std::string pointer(const msix::rt::json::Value &params, Id now) {
        std::optional<house::Plan> plan;
        if (houseControlFromParams(params, *value_, plan) && plan) levels_ = house::analyse(*plan);
        ++value_->serial;
        lastCall_ = now;
        nextWrite_ = 0;
        tick(now, true);
        larp::HouseView v{};
        if (!bound_ || !view_.transfer(v, false) || v.version != 1 || v.pid != value_->pid || !larp::furnitureFresh(v.stamp, now, 1000) || !v.camera) {
            blockedSent_ = 0;
            return R"({"live":false})";
        }
        auto out = houseViewJson(v, *value_, levels_, blockedSent_);
        if (v.ready) blockedSent_ = v.blockedRev;
        return out;
    }

    /// Every client loop: open while the page is open and talking; every 250 ms at least.
    void tick(Id now, bool pageOpen) {
        const bool open = pageOpen && lastCall_ && now - lastCall_ <= pageQuietMs;
        if (!open && wasOpen_) { // the page closed: the next one starts with nothing drawn
            const auto pid = value_->pid;
            const auto rev = value_->textRev, serial = value_->serial;
            *value_ = {};
            value_->pid = pid, value_->textRev = rev, value_->serial = serial;
            levels_.clear();
            blockedSent_ = 0;
            nextWrite_ = 0;
        }
        wasOpen_ = open;
        value_->open = open;
        if (!bound_ || now < nextWrite_) return;
        value_->stamp = now;
        if (control_.transfer(*value_, true)) nextWrite_ = now + 250;
    }
};

} // namespace sixm::client
