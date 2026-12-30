#pragma once
// SixM app on the game's own phone (docs/NATIVE_PHONE_APP.md): the records between the SixM module (game side) and the
// network client, and the release's fixed slot tables.
//
// The phone's screens are authored per release (tools/freeroam/New-PhoneScreen.ps1): every name, area and picture is
// literal text in the screen, one per slot, because a plugin cannot publish free text to the game. The server says which
// slots exist, their prices and what the player owns; the client maps the server's ids onto these slots. Changing a slot
// means changing the screen of the same release.
//
// The mappings are owned by the network client for one admission (like NativeFrontendAction): the module writes one
// PhoneRequest per press, the client sends the matching UI method once per serial, only for its own live connection and
// a fresh stamp, and publishes what the server answered in PhoneView.
#include <array>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace sixm::larp {

inline constexpr int phoneDealerSlots = 6;
inline constexpr int phonePropertySlots = 8;
inline constexpr int phoneColours = 6;

// online.dealer config.toml [[items]] slot n, in the same order.
inline constexpr std::array<std::string_view, phoneDealerSlots> phoneDealerModels{"apc", "rhino", "ridgway", "lazer", "valkyrie", ""};
// online.homes config.toml [[homes]], in catalogue order.
inline constexpr std::array<std::string_view, phonePropertySlots> phoneHomeIds{
    "rico-huxley", "banner-hotel", "vc-heights", "starlet-motel", "key-lento-house", "bam1-condos", "montana-verde",
    "pegassi-residences"};
inline int phoneHomeSlot(std::string_view id) noexcept {
    for (int i = 0; i < phonePropertySlots; ++i) if (phoneHomeIds[i] == id) return i;
    return -1;
}
inline int phoneDealerSlot(std::string_view model) noexcept {
    for (int i = 0; i < phoneDealerSlots; ++i) if (!phoneDealerModels[i].empty() && phoneDealerModels[i] == model) return i;
    return -1;
}

enum class PhoneAction : std::uint32_t {
    none = 0,
    refreshDealer = 1,     ///< online.dealer.state
    buyVehicle = 2,        ///< online.dealer.buy {slot, colour, delivery, home?, key}
    refreshProperty = 3,   ///< online.property.phone
    buyHome = 4,           ///< online.property.buy {id, key}
    sellHome = 5,          ///< online.property.sell {id, key}
    routeHome = 6,         ///< online.property.route {id}: the GPS route (waypoint)
    refreshMarket = 7,     ///< client-local read only, never a server command
};
inline const char* phoneActionMethod(PhoneAction a) noexcept {
    switch (a) {
    case PhoneAction::refreshDealer: return "online.dealer.state";
    case PhoneAction::buyVehicle: return "online.dealer.buy";
    case PhoneAction::refreshProperty: return "online.property.phone";
    case PhoneAction::buyHome: return "online.property.buy";
    case PhoneAction::sellHome: return "online.property.sell";
    case PhoneAction::routeHome: return "online.property.route";
    default: return nullptr;
    }
}

struct PhoneRequest {
    static constexpr auto channelName = L"NativePhoneRequest";
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{}, serial{}, stamp{};
    PhoneAction action{PhoneAction::none};
    std::int32_t slot{-1};       ///< dealer item slot or property slot
    std::int32_t colour{-1};     ///< dealer colour slot
    std::int32_t garage{0};      ///< 1: deliver to a home's garage, 0: deliver now
    std::int32_t home{-1};       ///< the garage's property slot when garage
    std::uint32_t reserved{};
};

// The outcome of the newest answered request, shown on the phone until the next press.
enum class PhoneResult : std::uint32_t {
    none = 0, working = 1, bought = 2, sold = 3, routed = 4,
    funds = 5, full = 6, noGarage = 7, unavailable = 8, failed = 9, tooFast = 10, owned = 11,
};

struct PhoneMarket {
    enum class State : std::uint32_t { disabled, idle, loading, ready, unavailable };
    State state{State::disabled};
    std::int32_t price{}, cap{}, sol{}; // USD cents, price per million SIXM
    std::array<std::int32_t, 4> volume{-1, -1, -1, -1}; // 5m, 1h, 6h, 24h. Negative means unavailable.
};

struct PhoneView {
    static constexpr auto channelName = L"NativePhoneView2";
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{}, stamp{};
    std::uint64_t answered{};          ///< the serial of the request the result belongs to
    PhoneResult result{PhoneResult::none};
    std::uint32_t dealerOpen{}, propertyOpen{};   ///< the server's switches (online.dealer enabled, homes for sale)
    std::uint32_t dealerKnown{}, propertyKnown{};  ///< a state reply arrived since the client bound
    std::int64_t cash{}, bank{};       ///< whole dollars
    struct Item { std::int32_t price{}; std::uint8_t listed{}, air{}, garage{}, cashOnly{}; };
    std::array<Item, phoneDealerSlots> items{};
    struct Home {
        std::int32_t price{}, salePrice{}, garageSlots{};
        std::uint8_t listed{}, owned{}, current{}, forSale{};
        std::uint8_t hasGarage{}, cashOnly{}, pad[2]{};
    };
    std::array<Home, phonePropertySlots> homes{};
    PhoneMarket market{};
};

static_assert(std::is_trivially_copyable_v<PhoneRequest> && sizeof(PhoneRequest) == 56);
static_assert(std::is_trivially_copyable_v<PhoneView>);

// Optional v1 mapping. Its absence leaves the native directory and the two existing records unchanged.
// The client opens once per serial for its own PhoneView connection. Heartbeats never reopen a dismissed panel.
struct PhonePanelEvent {
    static constexpr auto channelName = L"PhonePanelEvent";
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{}, serial{}, stamp{};
    std::uint32_t visible{};
};
static_assert(std::is_trivially_copyable_v<PhonePanelEvent> && sizeof(PhonePanelEvent) == 40);

// HostInputLink flags, in addition to the existing keyboard and pad navigation bits.
inline constexpr std::uint32_t phonePanelPadAll = 8u;
inline constexpr std::uint32_t phonePanelActivate = 16u;  // request foreground without taking controls

namespace phone {
// Focus can return to the first row many times in one visit. Only leaving the app or lowering
// the phone arms the next entry. A failed nonblocking write retries with the same serial.
struct PanelVisit {
    PhonePanelEvent event{};
    bool inside{}, dirty{};

    bool due(std::uint64_t now) const { return dirty || (event.visible && now - event.stamp >= 100); }

    bool sample(std::uint64_t now, std::uint32_t pid, std::uint64_t connection, bool enter, bool leave, bool safe) {
        const bool start = enter && !inside && !leave;
        inside = !leave && (inside || enter);
        if (connection != event.connection) {
            event.visible = 0;
            dirty = false;  // never forward a previous admission's events
        }
        if (start && connection && safe) {
            event.pid = pid;
            event.connection = connection;
            ++event.serial;
            event.visible = 1;
            dirty = true;
        } else if (event.visible && (leave || !safe)) {
            event.visible = 0;
            dirty = true;
        }
        if (!due(now)) return false;
        event.stamp = now;
        dirty = true;
        return true;
    }
};
}  // namespace phone

// Same clock and freshness rule as the pause menu actions (native_frontend_wire.hpp frontendFresh).
inline bool phoneFresh(std::uint64_t stamp, std::uint64_t now) noexcept {
    return stamp != 0 && stamp <= now && now - stamp <= 5000;
}
}  // namespace sixm::larp
