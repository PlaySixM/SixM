#pragma once
// SixM Online furniture, the network client's part (adapters/larp/furniture_records.hpp):
//   * FurnitureMailbox: the server's online.furniture events (a layout in parts of up to 30 pieces, one 4 KB record each)
//     become one FurnitureLayout for the game module once every part of a revision arrived; the game's H key
//     (FurnitureRequest open) goes to the server as online.furniture.begin on this client's own connection, once per
//     serial, only for the live admission and a fresh stamp.
//   * FurnitureEditorLink: the editor page's input (the local method online.furniture.pointer, answered by this client,
//     never sent to the server) becomes FurnitureControl for the game, and the game's FurnitureStatus is the answer.
// Everything from the server and the page is untrusted: numbers are range-checked, text is cut and cleaned.
#include "adapters/larp/furniture_records.hpp"
#include "adapters/larp/observation_channel.hpp"
#include "protocol/codec.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <cmath>
#include <cstring>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::client {

namespace furnituredetail {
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
inline bool hex64(std::string_view s, std::uint64_t &out) {
    if (s.size() != 16) return false;
    std::uint64_t k = 0;
    for (const char c : s) {
        const int h = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (h < 0) return false;
        k = (k << 4) | std::uint64_t(h);
    }
    out = k;
    return k != 0;
}
inline bool num(const msix::rt::json::Value &v, const char *key, double lo, double hi, double &out) {
    const auto *p = v.find(key);
    if (!p || !p->is_number() || !std::isfinite(p->number()) || p->number() < lo || p->number() > hi) return false;
    out = p->number();
    return true;
}
inline std::string_view str(const msix::rt::json::Value &v, const char *key) {
    const auto *p = v.find(key);
    return p && p->is_string() ? std::string_view(p->string()) : std::string_view{};
}
}  // namespace furnituredetail

/// One online.furniture event: a part of a layout (or, home "", the player left: nothing to show).
struct FurniturePart {
    std::string home, owner;
    std::uint64_t revision{};
    std::uint32_t part{1}, parts{1};
    bool edit{}, active{};
    float baseX{}, baseY{}, baseZ{}, radius{}, below{}, above{};
    std::vector<larp::FurniturePiece> pieces;
};

/// Parses an online.furniture notice. False when the wire is not that event or not usable.
inline bool furniturePartFromEvent(std::string_view wire, FurniturePart &out) {
    namespace json = msix::rt::json;
    using furnituredetail::num;
    using furnituredetail::str;
    json::Value msg;
    json::ParseError err;
    if (wire.size() > 8192 || !json::parse(wire, msg, err) || !msg.is_object()) return false;
    const auto *t = msg.find("t"), *name = msg.find("name"), *script = msg.find("script"), *data = msg.find("data");
    if (!t || !t->is_string() || t->string() != "event" || !name || !name->is_string() || name->string() != "online.furniture" ||
        !script || !script->is_bool() || !script->boolean() || !data || !data->is_object())
        return false;
    const auto &d = *data;
    FurniturePart p;
    double v;
    p.home = std::string(str(d, "home").substr(0, 47));
    p.owner = std::string(str(d, "owner").substr(0, 47));
    p.revision = num(d, "rev", 0, 1e15, v) ? std::uint64_t(v) : 0;
    p.parts = num(d, "parts", 1, 16, v) ? std::uint32_t(v) : 1;
    p.part = num(d, "part", 1, p.parts, v) ? std::uint32_t(v) : 0;
    if (!p.part) return false;
    const auto *edit = d.find("edit");
    p.edit = edit && edit->is_bool() && edit->boolean();
    if (!p.home.empty()) {
        const auto *base = d.find("base"), *zone = d.find("zone");
        double x, y, z, r = 30, b = 4, a = 16;
        if (!base || !base->is_object() || !num(*base, "x", -1e5, 1e5, x) || !num(*base, "y", -1e5, 1e5, y) || !num(*base, "z", -1e4, 1e4, z))
            return false;
        if (zone && zone->is_object()) {
            (void)num(*zone, "radius", 1, 200, r);
            (void)num(*zone, "below", 0, 100, b);
            (void)num(*zone, "above", 0, 200, a);
        }
        p.active = true;
        p.baseX = float(x); p.baseY = float(y); p.baseZ = float(z);
        p.radius = float(r); p.below = float(b); p.above = float(a);
    } else {
        p.edit = false;
    }
    // pieces: [[id, "KEY", x, y, z, rz, bottom], ...] (an empty list may come as {}).
    if (const auto *list = d.find("pieces"); list && list->is_array()) {
        for (const auto &e : list->array()) {
            if (!e.is_array() || e.array().size() < 6 || p.pieces.size() >= larp::FurnitureLayout::maxPieces) continue;
            const auto &a = e.array();
            larp::FurniturePiece q;
            auto f = [&](std::size_t i, double lo, double hi, float &dst) {
                if (i >= a.size() || !a[i].is_number() || !std::isfinite(a[i].number()) || a[i].number() < lo || a[i].number() > hi) return false;
                dst = float(a[i].number());
                return true;
            };
            if (!a[0].is_number() || a[0].number() < 1 || a[0].number() > 1e9 || !a[1].is_string() ||
                !furnituredetail::hex64(a[1].string(), q.key))
                continue;
            q.id = std::uint32_t(a[0].number());
            if (!f(2, -200, 200, q.x) || !f(3, -200, 200, q.y) || !f(4, -200, 200, q.z) || !f(5, -720, 720, q.rz)) continue;
            if (!f(6, -5, 5, q.bottom)) q.bottom = 0;
            p.pieces.push_back(q);
        }
    }
    out = std::move(p);
    return true;
}

/// The parts of one revision, put together: a layout is shown only whole (never half a room).
class FurnitureAssembler {
    std::string home_, owner_;
    std::uint64_t revision_{};
    std::uint32_t parts_{}, got_{};
    std::vector<std::vector<larp::FurniturePiece>> pieces_;
    FurniturePart first_;

  public:
    /// Adds a part. True when it completed a layout: `into` then holds it (the connection and ack fields untouched).
    bool add(const FurniturePart &p, larp::FurnitureLayout &into) {
        if (p.home != home_ || p.owner != owner_ || p.revision != revision_ || p.parts != parts_) {
            home_ = p.home; owner_ = p.owner; revision_ = p.revision; parts_ = p.parts; got_ = 0;
            pieces_.assign(p.parts, {});
            first_ = FurniturePart{};
            first_.part = 0;
        }
        auto &slot = pieces_[p.part - 1];
        if (slot.empty() && !p.pieces.empty()) slot = p.pieces;
        const std::uint32_t mask = 1u << (p.part - 1);
        if (!(got_ & mask)) {
            got_ |= mask;
            if (p.part == 1 || !first_.part) { first_ = p; first_.pieces.clear(); }
        }
        if (got_ != (parts_ >= 32 ? 0xFFFFFFFFu : (1u << parts_) - 1)) return false;
        into.revision = revision_;
        into.active = first_.active ? 1 : 0;
        into.edit = first_.edit ? 1 : 0;
        furnituredetail::text(into.home, sizeof into.home, home_);
        furnituredetail::text(into.owner, sizeof into.owner, owner_);
        into.baseX = first_.baseX; into.baseY = first_.baseY; into.baseZ = first_.baseZ;
        into.radius = first_.radius; into.below = first_.below; into.above = first_.above;
        into.count = 0;
        into.pieces = {};
        for (const auto &part : pieces_)
            for (const auto &q : part)
                if (into.count < into.pieces.size()) into.pieces[into.count++] = q;
        ++into.serial;
        got_ = 0;  // the next event starts again (a repeat of the same revision is applied once more, harmlessly)
        return true;
    }
};

class FurnitureMailbox {
    larp::RecordChannel<larp::FurnitureLayout> layout_;
    larp::RecordChannel<larp::FurnitureRequest> requests_;
    larp::FurnitureLayout value_{};
    FurnitureAssembler assembler_;
    Id lastSerial_{}, pending_{}, pendingSerial_{}, sentAt_{}, nextRead_{}, nextWrite_{};

    void ack(Id serial, std::uint32_t st, std::string_view text) {
        value_.ackSerial = serial;
        value_.ackState = st;
        furnituredetail::text(value_.ackText, sizeof(value_.ackText), text);
        nextWrite_ = 0;
    }

  public:
    static constexpr Id replyTimeoutMs = 5000;

    bool bind(DWORD pid) {
        if (!layout_.open(pid, true) || !requests_.open(pid, true)) return false;
        try {
            std::random_device nonce;
            value_.connection = (Id(nonce()) << 32) | Id(nonce());
        } catch (const std::exception &) {
            return false;
        }
        value_.pid = pid;
        return value_.connection != 0;
    }
    ~FurnitureMailbox() {
        larp::FurnitureLayout offline{};  // the game removes the pieces once this client stops relaying
        layout_.transfer(offline, true);
    }
    const larp::FurnitureLayout &layout() const { return value_; }

    /// A server notice: online.furniture parts. Returns whether it was one.
    bool notice(std::string_view text) {
        if (text.find("\"online.furniture\"") == std::string_view::npos) return false;
        FurniturePart p;
        if (!furniturePartFromEvent(text, p)) return false;
        if (assembler_.add(p, value_)) nextWrite_ = 0;
        return true;
    }

    /// Reads the game's newest request (once per serial, this connection, fresh) and sends it; keeps the layout fresh.
    template <class SendCommand>
    void tick(Id now, SendCommand sendCommand) {
        if (now >= nextRead_) {
            nextRead_ = now + 32;
            larp::FurnitureRequest req{};
            if (requests_.transfer(req, false) && req.version == 1 && req.pid == value_.pid && req.connection == value_.connection &&
                req.serial && req.serial != lastSerial_ && req.stamp && req.stamp <= now && now - req.stamp <= 5000) {
                lastSerial_ = req.serial;
                char command[256];
                if (pending_ && now - sentAt_ < replyTimeoutMs) {
                    ack(req.serial, larp::FurnitureLayout::refused, "Wait a moment");
                } else if (!larp::furnitureCommand(req, command, sizeof(command))) {
                    ack(req.serial, larp::FurnitureLayout::refused, "That request is not valid");
                } else if (const Id id = sendCommand(command)) {
                    pending_ = id;
                    pendingSerial_ = req.serial;
                    sentAt_ = now;
                    ack(req.serial, larp::FurnitureLayout::sent, "Opening the editor...");
                } else {
                    ack(req.serial, larp::FurnitureLayout::failed, "Not connected to a SixM server");
                }
            }
        }
        if (pending_ && now - sentAt_ >= replyTimeoutMs) {
            pending_ = 0;
            ack(pendingSerial_, larp::FurnitureLayout::failed, "The server did not answer");
        }
        if (now >= nextWrite_) {
            value_.stamp = now;
            if (layout_.transfer(value_, true)) nextWrite_ = now + 250;
        }
    }

    /// The reply to a background command: ours only when it answers the pending request.
    bool reply(const Message &m) {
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
        ack(pendingSerial_, ok ? larp::FurnitureLayout::done : larp::FurnitureLayout::refused, text);
        return true;
    }
};

// ---- the editor page's input ---------------------------------------------------------------------------------------------

/// online.furniture.pointer's params into `c` (the page's own call, untrusted). The look deltas add up in lookX / lookY.
inline bool furnitureControlFromParams(const msix::rt::json::Value &p, larp::FurnitureControl &c) {
    using furnituredetail::num;
    using furnituredetail::str;
    if (!p.is_object()) return false;
    double v;
    auto flag = [&](const char *key) {
        const auto *b = p.find(key);
        return b && b->is_bool() && b->boolean();
    };
    c.over = flag("over") ? 1 : 0;
    if (num(p, "x", 0, 1, v)) c.x = float(v);
    if (num(p, "y", 0, 1, v)) c.y = float(v);
    if (const auto *look = p.find("look"); look && look->is_object()) {
        if (num(*look, "dx", -5000, 5000, v)) c.lookX += v;
        if (num(*look, "dy", -5000, 5000, v)) c.lookY += v;
    }
    c.move = 0;
    for (const char k : str(p, "move").substr(0, 8)) {
        switch (k) {
        case 'w': c.move |= larp::FurnitureControl::forward; break;
        case 'a': c.move |= larp::FurnitureControl::left; break;
        case 's': c.move |= larp::FurnitureControl::back; break;
        case 'd': c.move |= larp::FurnitureControl::right; break;
        case 'q': c.move |= larp::FurnitureControl::down; break;
        case 'e': c.move |= larp::FurnitureControl::up; break;
        default: break;
        }
    }
    c.fast = flag("fast") ? 1 : 0;
    const auto mode = str(p, "mode");
    c.mode = mode == "place" ? larp::FurnitureControl::placing : mode == "drag" ? larp::FurnitureControl::dragging : larp::FurnitureControl::browse;
    c.model = 0;
    if (c.mode == larp::FurnitureControl::placing && !furnituredetail::hex64(str(p, "model"), c.model)) c.mode = larp::FurnitureControl::browse;
    c.rz = num(p, "rz", -3600, 3600, v) ? larp::wrap180(float(v)) : 0.f;
    c.bottom = num(p, "bottom", -5, 5, v) ? float(v) : 0.f;
    c.selected = num(p, "selected", 0, 1e9, v) ? std::uint32_t(v) : 0;
    c.drag = num(p, "drag", 0, 1e9, v) ? std::uint32_t(v) : 0;
    if (c.mode == larp::FurnitureControl::dragging && !c.drag) c.mode = larp::FurnitureControl::browse;
    c.lift = num(p, "lift", -5, 5, v) ? float(v) : 0.f;
    return true;
}

/// The game's status as the pointer call's answer.
inline std::string furnitureStatusJson(const larp::FurnitureStatus &s, bool live) {
    static const char *previews[] = {"none", "loading", "ready", "failed"};
    std::string why;
    for (const char *c = s.why; *c && c < s.why + sizeof(s.why); ++c)
        if (*c == '"' || *c == '\\') why += '\''; else if (static_cast<unsigned char>(*c) >= 32) why += *c;
    char out[512];
    std::snprintf(out, sizeof out,
                  R"({"live":%s,"camera":%s,"preview":"%s","hit":%s,"x":%.3f,"y":%.3f,"z":%.3f,"valid":%s,"why":"%s","hover":%u,"count":%u})",
                  live ? "true" : "false", live && s.camera ? "true" : "false", live ? previews[s.preview & 3] : "none",
                  live && s.hit ? "true" : "false", double(std::isfinite(s.x) ? s.x : 0), double(std::isfinite(s.y) ? s.y : 0),
                  double(std::isfinite(s.z) ? s.z : 0), live && s.valid ? "true" : "false", why.c_str(), live ? s.hover : 0u,
                  live ? s.count : 0u);
    return out;
}

/// The overlay's side: the page's pointer calls into FurnitureControl, the game's FurnitureStatus back. The game keeps
/// the editor camera only while the page is open and has called within the last second.
class FurnitureEditorLink {
    larp::RecordChannel<larp::FurnitureControl> control_;
    larp::RecordChannel<larp::FurnitureStatus> status_;
    larp::FurnitureControl value_{};
    Id lastCall_{}, nextWrite_{};
    bool bound_{}, wasOpen_{};

  public:
    static constexpr Id pageQuietMs = 1000;
    bool bind(DWORD pid) {
        bound_ = control_.open(pid, true) && status_.open(pid, true);
        value_.pid = pid;
        return bound_;
    }
    ~FurnitureEditorLink() {
        if (!bound_) return;
        larp::FurnitureControl off{};
        control_.transfer(off, true);
    }
    const larp::FurnitureControl &control() const { return value_; }

    /// online.furniture.pointer: the page's input; answers with the game's latest status.
    std::string pointer(const msix::rt::json::Value &params, Id now) {
        if (!furnitureControlFromParams(params, value_)) return R"({"live":false})";
        ++value_.serial;
        lastCall_ = now;
        nextWrite_ = 0;
        tick(now, true);
        larp::FurnitureStatus s{};
        const bool live = bound_ && status_.transfer(s, false) && s.version == 1 && s.pid == value_.pid && furnitureFresh(s.stamp, now, 1000);
        return furnitureStatusJson(s, live);
    }

    /// Every client loop: open while the page is open and talking; every 250 ms at least.
    void tick(Id now, bool pageOpen) {
        const bool open = pageOpen && lastCall_ && now - lastCall_ <= pageQuietMs;
        if (!open && wasOpen_) {  // the page closed: the look sums start again with the next page
            value_.lookX = value_.lookY = 0;
            value_.mode = larp::FurnitureControl::browse;
            nextWrite_ = 0;
        }
        wasOpen_ = open;
        value_.open = open ? 1 : 0;
        if (!bound_ || now < nextWrite_) return;
        value_.stamp = now;
        if (control_.transfer(value_, true)) nextWrite_ = now + 250;
    }

    static bool furnitureFresh(std::uint64_t stamp, std::uint64_t now, std::uint64_t lease) { return larp::furnitureFresh(stamp, now, lease); }
};

}  // namespace sixm::client
