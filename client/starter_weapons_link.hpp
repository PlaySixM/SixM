#pragma once
// Starter weapons, the client's part (0.2.43; the design is in adapters/larp/starter_weapons.hpp): the server's notice
// player.starter_weapons {serial, reason, weapons: [{hash, ammo, weapon, components}]} becomes the StarterWeaponsV1 record, which the
// SixM Menu plugin reads to give the weapons in game. The client owns the record while it is admitted into the world on
// a server that granted starterWeaponsCapability; it writes it on a change and every second (a fresh stamp), and when
// that ends (left, kicked, the connection lost) it writes live = 0 and closes it, so the game takes back what SixM gave
// before the story saves again. A client that stops altogether closes it too (the process ends).
#include "adapters/larp/observation_channel.hpp"
#include "adapters/larp/starter_weapons.hpp"
#include "protocol/codec.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <cmath>
#include <cstdint>
#include <random>
#include <string_view>

namespace sixm::client {

/// The notice, checked: a server event (not a script's) named player.starter_weapons with a serial from 1, a reason and
/// at most StarterWeaponsV1::maxWeapons weapons, each a hash from 1 to 2^32-1 and ammo from 0 to maxAmmo. Anything
/// malformed refuses the whole notice (the record keeps the last good one). Fills serial, reason, count and weapons.
inline bool starterWeaponsFromEvent(std::string_view wire, larp::StarterWeaponsV1 &out) {
    if (wire.size() > 4096 || wire.find("\"player.starter_weapons\"") == std::string_view::npos) return false;
    namespace json = msix::rt::json;
    json::Value msg;
    json::ParseError err;
    if (!json::parse(wire, msg, err) || !msg.is_object()) return false;
    const auto *t = msg.find("t"), *name = msg.find("name"), *script = msg.find("script"), *data = msg.find("data");
    if (!t || !t->is_string() || t->string() != "event" || !name || !name->is_string() || name->string() != "player.starter_weapons" ||
        (script && (!script->is_bool() || script->boolean())) || !data || !data->is_object())
        return false;
    auto whole = [](const json::Value *v, double lo, double hi, double &n) {
        if (!v || !v->is_number()) return false;
        n = v->number();
        return std::isfinite(n) && n == std::floor(n) && n >= lo && n <= hi;
    };
    double serial = 0;
    if (!whole(data->find("serial"), 1, 4294967295.0, serial)) return false;
    const auto *reason = data->find("reason");
    const auto *list = data->find("weapons");
    if (!reason || !reason->is_string() || !list || !list->is_array() || list->array().size() > larp::StarterWeaponsV1::maxWeapons)
        return false;
    larp::StarterWeaponsV1 next = out;
    next.weapons = {};
    next.count = 0;
    for (const auto &w : list->array()) {
        if (!w.is_object()) return false;
        double hash = 0, ammo = 0;
        if (!whole(w.find("hash"), 1, 4294967295.0, hash) || !whole(w.find("ammo"), 0, larp::StarterWeaponsV1::maxAmmo, ammo)) return false;
        auto &slot = next.weapons[next.count++];
        slot = {std::uint32_t(hash), std::int32_t(ammo), {}};
        if (const auto *parts = w.find("components")) {  // optional (a server of the first 0.2.43 build sends none)
            if (!parts->is_array() || parts->array().size() > larp::StarterWeaponsV1::maxComponents) return false;
            std::uint32_t n = 0;
            for (const auto &c : parts->array()) {
                double k = 0;
                if (!whole(&c, 1, 4294967295.0, k)) return false;
                slot.components[n++] = std::uint32_t(k);
            }
        }
    }
    const auto &r = reason->string();
    next.reason = r == "join" ? larp::StarterWeaponsV1::join : r == "respawn" ? larp::StarterWeaponsV1::respawn
                  : r == "arrest" ? larp::StarterWeaponsV1::arrest : larp::StarterWeaponsV1::other;
    next.serial = std::uint32_t(serial);
    out = next;
    return true;
}

class StarterWeaponsLink {
  public:
    StarterWeaponsLink() = default;
    StarterWeaponsLink(const StarterWeaponsLink &) = delete;
    StarterWeaponsLink &operator=(const StarterWeaponsLink &) = delete;
    ~StarterWeaponsLink() { close(); }

    /// A server notice (any: only player.starter_weapons is taken). True when it was one, well formed.
    bool notice(std::string_view wire) {
        if (!starterWeaponsFromEvent(wire, rec_)) return false;
        heard_ = true;
        nextWrite_ = 0;  // at once
        return true;
    }
    /// Every pass of the client's loop. `live`: admitted into the world on a server that granted starterWeaponsCapability.
    /// `sameSession`: not live for a moment only (the character is replaced, the world loads). The server sends its list
    /// once, so it is kept for when the session goes on; otherwise the next admission waits for its own server's list.
    void tick(DWORD pid, bool live, std::uint64_t now, bool sameSession = false) {
        if (!live || !pid) {
            close(sameSession && pid);
            return;
        }
        if (!open_) {
            if (now < nextOpen_) return;
            nextOpen_ = now + 1000;
            if (!connection_) {
                try {
                    std::random_device nonce;
                    connection_ = (Id(nonce()) << 32) | Id(nonce());
                } catch (const std::exception &) {
                    return;
                }
                if (!connection_) return;
            }
            channel_.close();
            if (!channel_.open(pid, true)) {  // a mapping of a previous run still held by the game: next second
                channel_.close();
                return;
            }
            open_ = true;
            rec_.pid = pid;
            rec_.connection = connection_;
            nextWrite_ = 0;
        }
        if (now < nextWrite_) return;
        rec_.layout = sizeof(larp::StarterWeaponsV1);
        rec_.stamp = now ? now : 1;
        rec_.live = heard_ ? 1u : 0u;  // nothing heard yet: the game waits (no list is not an empty list)
        if (channel_.transfer(rec_, true)) nextWrite_ = now + 1000;
    }
    bool open() const { return open_; }
    bool heard() const { return heard_; }
    const larp::StarterWeaponsV1 &record() const { return rec_; }

  private:
    void close(bool keepList = false) {
        if (open_) {
            rec_.live = 0;  // the game takes back what SixM gave, unless it goes on within its grace (it also sees the mapping go)
            rec_.stamp = GetTickCount64();
            channel_.transfer(rec_, true);
        }
        if (!keepList && (open_ || kept_)) {
            heard_ = false;  // the next admission waits for its own server's list (sent on activation)
            rec_.count = 0;
            rec_.weapons = {};
        }
        kept_ = keepList && (open_ || kept_);
        channel_.close();
        open_ = false;
        nextOpen_ = 0;
    }

    larp::RecordChannel<larp::StarterWeaponsV1> channel_;
    larp::StarterWeaponsV1 rec_{};
    bool open_{}, heard_{}, kept_{};  // kept_: closed for a moment of the same session, its list still held
    std::uint64_t nextWrite_{}, nextOpen_{}, connection_{};  // connection_: one per client run (see the menu's resume)
};

}  // namespace sixm::client
