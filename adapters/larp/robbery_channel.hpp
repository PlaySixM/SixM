#pragma once
// SixM Online shared robberies (0.2.43, server/examples/online.robberies).
//
// GTA VI's robberies are the engine's "robbery sites": every robbable place loaded near the player (a store, a gas
// station, a liquor or jewellery store, a bank branch) has a hash that is the same in every game. Two channels:
//   * RobberyObservation (game module -> client): the robbery site nearest the player and the player's robbery-site flag
//     bits there (_GET_NEAREST_ROBBERY_SITE, _HAS_PED_ROBBERY_SITE_FLAG). The client reports a change as the player
//     command "rob-site <site hex> <flags hex>"; the server decides whether a robbery starts (online.robberies).
//   * RobberyDirectiveV1 (client -> game module): whether the server has robberies on (online.robbery.config) and the
//     robberies the server says run near this player (online.robbery.state {site, phase}). The game module sounds a
//     site's alarm when another player robs it, and calms and resets it when the server says it ended.
// Both are new channels: an older game module or client simply never opens them (nothing changes for it). The game
// module calls the robbery natives only while the server has robberies on (off by default).
#include <msix/runtime/sdk/json.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <type_traits>

namespace sixm::larp {

struct RobberyObservation {
    static constexpr auto channelName = L"RobberyObservation";
    static constexpr std::uint32_t currentVersion = 2;  ///< 2 (0.2.43 robbery earnings): `interior`
    std::uint32_t version{}, pid{}, interval{}, polls{};  ///< polls: robbery-site reads made (evidence)
    std::uint64_t epoch{}, stamp{};                       ///< the observation epoch and the time of the last write
    std::uint32_t site{};                                 ///< the nearest robbery site's hash (0: none within reach)
    std::uint32_t flags{};                                ///< the player's flag bits at that site (bit n: flag n true)
    /// The name hash of the interior the player stands in while a site is near (GET_INTERIOR_LOCATION_AND_NAMEHASH: low
    /// 32 bits of murmur64 of the MLO name; 0 outside or unread). The server finds the place's kind by it
    /// (online.robberies places_table.lua: bnk bank, jwl jewellery, cnv store, gas, lqr liquor).
    std::uint32_t interior{};
    std::uint32_t reserved{};
};
static_assert(std::is_trivially_copyable_v<RobberyObservation> && sizeof(RobberyObservation) == 48,
              "the channel's layout must not change within a release (version 2 since 0.2.43's robbery earnings)");

struct RobberyDirectiveV1 {
    static constexpr auto channelName = L"RobberyDirectiveV1";
    enum Phase : std::uint8_t { none = 0, active = 1, escape = 2, ended = 3 };
    struct Site {
        std::uint32_t site{};    ///< the game's robbery-site hash
        std::uint32_t serial{};  ///< bumped on every change of this entry
        std::uint8_t phase{};    ///< Phase
        /// 1: this player is in the robbery's crew (0.2.43 r4, the notice's "member"): their own robbery, which their
        /// game already runs; never alarmed here as another player's. 0 from an older server: as before.
        std::uint8_t mine{};
        std::uint8_t pad[6]{};
    };
    std::uint32_t layout{sizeof(RobberyDirectiveV1)}, enabled{};  ///< enabled: the server has robberies on
    std::uint64_t stamp{};                                         ///< GetTickCount64 of the write
    std::uint32_t count{}, reserved{};
    std::array<Site, 8> sites{};
    bool valid(std::uint64_t now) const {
        return layout == sizeof(RobberyDirectiveV1) && count <= sites.size() && stamp && stamp <= now && now - stamp <= 10000;
    }
};
static_assert(std::is_trivially_copyable_v<RobberyDirectiveV1> && sizeof(RobberyDirectiveV1) == 24 + 8 * 16);

/// The robbery-site flag bits the game module reads (gamemodes.story000 tests these at a site; bit 3 is "robbing"
/// there, GUESSED: IN-GAME CHECK 2 in ROBBERIES.md). Bits 0..31 of RobberyObservation::flags.
inline constexpr std::array<int, 6> kRobberyFlagBits{1, 2, 3, 9, 19, 28};

/// Client side (pure logic, tests/combat_tests.cpp "robbery-reports"): server notices -> the directive, the game
/// module's record -> "rob-site" commands.
class RobberyReports {
  public:
    /// A server notice (the wire JSON). True when the directive changed.
    bool notice(std::string_view wire, std::uint64_t now) {
        if (wire.find("online.robbery.") == std::string_view::npos) return false;
        namespace json = msix::rt::json;
        json::Value msg;
        json::ParseError error;
        if (wire.size() > 8192 || !json::parse(wire, msg, error)) return false;
        const auto *name = msg.find("name");
        const auto *data = msg.find("data");
        if (!name || !name->is_string() || !data || !data->is_object()) return false;
        if (name->string() == "online.robbery.config") {
            const auto *on = data->find("enabled");
            if (!on || !on->is_bool()) return false;
            const std::uint32_t enabled = on->boolean() ? 1u : 0u;
            if (enabled == d_.enabled) return false;
            d_.enabled = enabled;
            if (!enabled) d_.count = 0;
            touched(now);
            return true;
        }
        if (name->string() != "online.robbery.state") return false;
        const auto *site = data->find("site");
        const auto *phase = data->find("phase");
        if (!site || !site->is_number() || !phase || !phase->is_string()) return false;
        const double s = site->number();
        if (!std::isfinite(s) || s < 1 || s > 4294967295.0) return false;  // 0: a place with no known game site
        const auto p = phase->string();
        const std::uint8_t ph = p == "active" ? RobberyDirectiveV1::active : p == "escape" ? RobberyDirectiveV1::escape
                                : p == "ended" ? RobberyDirectiveV1::ended : RobberyDirectiveV1::none;
        if (ph == RobberyDirectiveV1::none) return false;
        const auto *member = data->find("member");
        const std::uint8_t mine = member && member->is_bool() && member->boolean() ? 1 : 0;
        const auto hash = std::uint32_t(s);
        RobberyDirectiveV1::Site *slot = nullptr;
        for (std::uint32_t k = 0; k < d_.count; ++k)
            if (d_.sites[k].site == hash) slot = &d_.sites[k];
        if (slot && slot->phase == ph && (slot->mine || !mine)) return false;
        if (!slot) {
            if (d_.count < d_.sites.size()) slot = &d_.sites[d_.count++];
            else {  // full: the oldest ended entry goes, else the first
                std::uint32_t k = 0;
                for (std::uint32_t j = 0; j < d_.count; ++j)
                    if (d_.sites[j].phase == RobberyDirectiveV1::ended) { k = j; break; }
                slot = &d_.sites[k];
            }
            *slot = {};
            slot->site = hash;
        }
        // Once a member, a member for the rest of this robbery at the site (a bystander's notice of the same phase,
        // the broadcast and the crew's HUD arriving in either order, never takes it back); a new robbery starts clean.
        if (slot->phase == RobberyDirectiveV1::ended && ph != RobberyDirectiveV1::ended) slot->mine = 0;
        slot->mine = slot->mine || mine;
        slot->phase = ph;
        slot->serial = ++serial_;
        touched(now);
        return true;
    }
    /// The directive to write (stamped again every few seconds so the game module knows the client is alive).
    const RobberyDirectiveV1 &directive(std::uint64_t now) {
        if (!d_.stamp || now - d_.stamp >= 2000) d_.stamp = now ? now : 1;
        return d_;
    }
    bool enabled() const { return d_.enabled != 0; }

    /// Reads the game module's record. `epoch`/`interval`: the observation the client tracks; `pid`: the game process.
    void take(const RobberyObservation &r, std::uint32_t pid, std::uint64_t epoch, std::uint32_t interval, std::uint64_t now) {
        if (r.version != RobberyObservation::currentVersion || r.pid != pid || !epoch || r.epoch != epoch || !interval ||
            r.interval != interval || !r.stamp || r.stamp > now || now - r.stamp > 2000)
            return;
        site_ = r.site;
        flags_ = r.flags;
        interior_ = r.interior;
        seen_ = true;
    }
    /// The next command ("" none): "rob-site <site hex> <flags hex>" when the site or its flags changed, at most once a
    /// second, and again every 5 s while the player has a flag at a site or stands in an interior there (0.2.43 r4: the
    /// server takes either as proof of a robbery for 15 s only).
    std::string next(std::uint64_t now) {
        if (!d_.enabled || !seen_) return {};
        const bool changed = site_ != sentSite_ || flags_ != sentFlags_ || (site_ && interior_ != sentInterior_);
        const bool repeat = site_ && (flags_ || interior_) && now - sentAt_ >= 5000;
        if (!(changed || repeat) || (sentAt_ && now - sentAt_ < 1000)) return {};
        if (!site_ && !sentSite_) return {};
        sentSite_ = site_;
        sentFlags_ = flags_;
        sentInterior_ = interior_;
        sentAt_ = now ? now : 1;
        if (!site_) return {};  // walked away from every site: nothing to report
        char line[64];
        // The interior (0.2.43 robbery earnings) only when the game named one: an older server reads three words.
        if (interior_) std::snprintf(line, sizeof line, "rob-site %08x %08x %08x", unsigned(site_), unsigned(flags_), unsigned(interior_));
        else std::snprintf(line, sizeof line, "rob-site %08x %08x", unsigned(site_), unsigned(flags_));
        return line;
    }
    /// Leaving the world: nothing pending; the directive keeps the server's word (it is per session, reset on disconnect).
    void reset() { seen_ = false; sentSite_ = sentFlags_ = sentInterior_ = 0; sentAt_ = 0; }
    void disconnect() { reset(); d_ = {}; }

  private:
    void touched(std::uint64_t now) { d_.stamp = now ? now : 1; }
    RobberyDirectiveV1 d_{};
    std::uint32_t serial_{}, site_{}, flags_{}, interior_{}, sentSite_{}, sentFlags_{}, sentInterior_{};
    std::uint64_t sentAt_{};
    bool seen_{};
};

}  // namespace sixm::larp
