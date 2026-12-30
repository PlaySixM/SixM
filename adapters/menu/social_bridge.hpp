#pragma once
// The F8 menu's side of SixM Online's name tags and emotes (adapters/larp/social_records.hpp), in the game process
// (SixMMenu.asi). Emote requests go through RequestPoster (online.social.emote / online.social.stop); this carries the
// player's Show Name Tags toggle to the game module and reads what the game module plays. No game calls. C++17.
#include <windows.h>
#include "../larp/observation_channel.hpp"
#include "../larp/social_records.hpp"
#include <cstdint>

namespace sixm::menu {

/// The emotes F8 > Online > Emotes & Name Tags offers: the ids of server/examples/online.social/config.toml. A server
/// that lacks one refuses it with its own reason, so the menu never needs a list from the server first.
struct SocialEmoteRow {
    const char *id, *label, *desc;
};
inline constexpr SocialEmoteRow kSocialEmotes[] = {
    {"dance", "Dance", "Hip-hop dancing where you stand. Everyone near you sees it."},
    {"dance_techno", "Dance (Techno)", "Techno dancing where you stand."},
    {"dance_rock", "Dance (Rock)", "Rock dancing where you stand."},
    {"dance_latin", "Dance (Latin)", "Latin dancing where you stand."},
    {"smoke", "Smoke", "Light up and smoke, with the cigarette and the smoke. Everyone near you sees it."},
    {"drink", "Drink", "Have a drink, with the bottle. Drink too much and the world starts to sway (only for you)."},
    {"cheer", "Cheer", "Cheer and clap."},
    {"arms_crossed", "Arms Crossed", "Stand with your arms crossed."},
};

class SocialLink {
    DWORD pid_;
    std::uint64_t nextWrite_{};
    bool lastShown_{true}, written_{};

  public:
    explicit SocialLink(DWORD pid) : pid_(pid) {}

    /// The player's Show Name Tags toggle for the game module: on change at once, else every second. False while the game
    /// module is not there (it owns the record).
    bool showTags(bool show, std::uint64_t now) {
        if (written_ && show == lastShown_ && now < nextWrite_) return true;
        larp::SocialPrefs p{};
        p.pid = pid_;
        p.stamp = now ? now : 1;
        p.showTags = show ? 1 : 0;
        larp::RecordChannel<larp::SocialPrefs> channel;  // the game module owns it; opened for this write only
        if (!channel.open(pid_, false) || !channel.transfer(p, true)) return false;
        lastShown_ = show;
        written_ = true;
        nextWrite_ = now + 1000;
        return true;
    }
    /// What the local player plays now (fresh for 2 s), or false.
    bool status(std::uint64_t now, larp::SocialStatus &out) const {
        larp::RecordChannel<larp::SocialStatus> channel;  // the game module owns it; opened for this read only
        return channel.open(pid_, false) && channel.transfer(out, false) && out.version == 1 && out.pid == pid_ &&
               larp::socialFresh(out.stamp, now, 2000);
    }
};

}  // namespace sixm::menu
