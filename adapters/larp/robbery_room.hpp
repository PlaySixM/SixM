#pragma once
// 0.2.43 robbery earnings: room in the game's pocket for a robbery's grabs when SixM's raised pocket limit does not hold.
//
// GTA VI's pocket holds at most $20,000 of cash (wallet_mirror.hpp kPocketCap). With SixM's raise (pocket_limit.hpp) the
// mirror can fill it with the whole SixM cash and a till still fits. Where the raise does not hold (another game build, a
// refused or faulted raise), a character with $20,000 or more of SixM cash has a full pocket: the game refuses a till,
// a vault stack or a jewellery case ("You can't carry any more cash"), the wallet never rises and the take stays $0.
//
// So, only while a robbery the server runs is where the player is (RobberyHost::robbingHere) and only while the pocket is
// the game's own $20,000: once the wallet has kLowerAt or more, the mirror writes it down to kFloat (SixM's own write:
// WalletMirror::wrote takes it out of what is reported, so the server sees no fall and no spend, as with the loot float,
// wallet_float.hpp). Each grab then rises from there and is reported as usual. When the robbery is over, the mirror's
// usual write puts the pocket back to the SixM cash (with the escape's cut, when paid). With the raise holding this never
// writes: the grabs stay on screen on top of the SixM cash (WalletMirror::due holdDown).
// Pure rule (tests/combat_tests.cpp "rise-routing"); wallet_host.inl calls it on the script fiber.
#include <cstdint>

namespace sixm::larp {

struct RobberyRoom {
    static constexpr std::int64_t kStock = 20000;    ///< the game's own pocket limit
    /// Written down from here, once the wallet has settled (WalletMirror's 1.5 s, so no grab is being booked): room for
    /// $15,000 of grabs in one burst without a pause.
    static constexpr std::int64_t kLowerAt = 5000;
    static constexpr std::int64_t kFloat = 100;      ///< what is left in the pocket (never $0: the game deletes an empty cash item)

    /// While this holds the mirror writes nothing else (not even up to the SixM cash, which would fill the pocket again):
    /// a robbery here and the game's own $20,000 pocket.
    [[nodiscard]] static bool holdsMirror(std::int64_t pocket, bool robbing) { return robbing && pocket <= kStock; }
    /// The wallet to write now, or -1: none. `pocket`: the pocket limit in force (PocketLimit::effective()).
    [[nodiscard]] static std::int64_t lowerTo(std::int64_t wallet, std::int64_t pocket, bool robbing) {
        if (!robbing || pocket > kStock || wallet < kLowerAt) return -1;
        return kFloat;
    }
};

}  // namespace sixm::larp
