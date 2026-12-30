#pragma once
// The donor models SixM builds server models on (docs/developers/STREAM_CONTENT.md): where each one's drawable and
// archetype file are in the player's own game (archive file, then nested archive and entry name keys, as
// `sixm-compile donor --path` takes them). Keys only: no game bytes. A server naming a donor not listed here is refused
// on the client with a clear reason; the list grows as donors are tested in game (probes M1/N1).
#include <string_view>

namespace sixm::client {

struct StreamDonor {
    std::string_view model;     ///< the stock model name a server names as donor
    std::string_view drawable;  ///< <archive>/<nested key>/.../<entry key>
    std::string_view types;     ///< the archetype file that holds the model's archetype
};

// GTA VI 1.0.2.1. VISE's default prop donor (a small action camera, am_electronics), tested in game by VISE.
inline constexpr StreamDonor streamDonors[] = {
    // levels.rpf / levels/americas/props/electronics/am_electronics.rpf / prop_am_camera_action_01a.zdr (row words
    // 0x5DAB, 0x11D71: VISE's measured donor); its archetype in am_electronics.ztyp (row words 0xB0000, 0x3).
    {"prop_am_camera_action_01a", "levels.rpf/6f5d38752f6ac28f/450f449e3d93f610", "levels.rpf/bd496102968ac38e/dcdc332dbdb1bf13"},
};

/// A stock texture dictionary a server may replace textures of ([stream] replace): its body in the player's game.
struct StockDictionary {
    std::string_view name;  ///< the dictionary's name (its file stem)
    std::string_view body;  ///< <archive>/<nested key>/.../<entry key>
};

// GTA VI 1.0.2.1, found with `sixm-compile find`. Not SixM's own interface (hud, phone_..., which the server refuses).
inline constexpr StockDictionary stockDictionaries[] = {
    {"", ""},  // filled as dictionaries are found and probed
};

inline const StockDictionary *findStockDictionary(std::string_view name) {
    for (const auto &d : stockDictionaries)
        if (!d.name.empty() && d.name == name) return &d;
    return nullptr;
}

inline const StreamDonor *findDonor(std::string_view model) {
    for (const auto &d : streamDonors)
        if (d.model == model && !d.drawable.empty()) return &d;
    return nullptr;
}

} // namespace sixm::client
