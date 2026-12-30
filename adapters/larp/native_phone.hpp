#pragma once
// SixM app on the game's own phone: what the module writes into ScriptDatastoreRoot.sixmPhone for the authored app
// screen, and what each press of the screen does. Kept free of natives so it is tested on its own
// (tests/native_phone.cpp). docs/NATIVE_PHONE_APP.md has the whole design.
//
// - Two authored screens (tools/freeroam/New-PhoneScreen.js), each written over an expendable stock screen of the same
//   length: the SixM app (the Fitness tile; site directory, Sentinel Military Sales list and vehicle) and SixM Realty
//   (the Real Estate app's main screen, also reached from the directory through the SixM app's flow). Their "pages" are
//   panels shown by the bools below. Names, areas and pictures are literal per slot (native_phone_wire.hpp tables);
//   prices, cash, ownership and results are the ints and bools below. Money is in cents (the stock currency format).
// - Every button posts its own SixM channel (lowercase joaat, like the pause menu's SIXM_PM_*); the module pops each
//   channel every frame it runs. Back inside a page posts SIXM_PHONE_BACK; on a screen's first page the stock Back
//   (CELLPHONE EXIT) is left to the phone's script (it leaves the app, or returns from SixM Realty to the directory).
#include "native_pause_page.hpp"   // joaat, dataName, channel
#include "native_phone_wire.hpp"
#include "../ui/overlay_input.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::larp::phone {
using pause_page::channel;
using pause_page::dataName;

inline constexpr std::string_view containerName = "sixmPhone";

// Field list: the screen generator binds exactly these names (tests/phone-screen.ps1 checks both sides).
struct FieldName { std::string name; bool isBool; };
inline std::vector<FieldName> makeFieldNames() {
    std::vector<FieldName> f;
    for (const char* b : {"offline", "atDirectory", "range0", "range1", "range2", "range3", "noVolume", "hasVolume",
                          "marketEnabled", "onMarket", "marketWait", "marketError", "marketReady", "onDealer", "onDealerItem", "inDealer", "realtyList", "onPropertyItem",
                          "loading", "dealerClosed", "propertyClosed", "selAir", "deliverNow", "deliverGarage",
                          "garageAllowed", "noGarageHome", "canBuy", "shortCash", "shortHomeCash", "selOwned", "selForSale", "selNotForSale",
                          "canBuyHome", "canSellHome", "rWorking", "rDone", "rFunds", "rFull", "rNoGarage", "rFailed"})
        f.push_back({b, true});
    for (int i = 0; i < phoneDealerSlots; ++i) {
        f.push_back({"dListed" + std::to_string(i), true});
        f.push_back({"dSel" + std::to_string(i), true});
    }
    for (int i = 0; i < phoneColours; ++i) f.push_back({"col" + std::to_string(i), true});
    for (int i = 0; i < phonePropertySlots; ++i) {
        f.push_back({"pListed" + std::to_string(i), true});
        f.push_back({"pOwned" + std::to_string(i), true});
        f.push_back({"pSel" + std::to_string(i), true});
        f.push_back({"gHome" + std::to_string(i), true});
    }
    // Money in cents (CurrencyValueConversion VALUE_IN_CENTS), clamped to what an int holds ($21,474,836.47).
    for (const char* n : {"marketCap", "marketPrice", "marketVolume", "marketSol", "cash", "bank", "selPrice", "homePrice", "homeSale", "homeGarage"}) f.push_back({n, false});
    for (int i = 0; i < phoneDealerSlots; ++i) f.push_back({"dPrice" + std::to_string(i), false});
    for (int i = 0; i < phonePropertySlots; ++i) f.push_back({"pPrice" + std::to_string(i), false});
#ifdef SIXM_HANDSET_LAB
    f.push_back({"surfaceReady",true});
#endif
    return f;
}
inline const std::vector<FieldName>& fieldNames() {
    static const std::vector<FieldName> names = makeFieldNames();
    return names;
}

// The screen's channels. PICKn picks row n of the list on screen (dealer or property).
enum class Press : uint8_t {
    none, dealer, property, back, pick, home, colourNext, deliverNow, deliverGarage, garageNext, buy, homeBuy, homeSell, homeRoute, market, refresh, period
};
struct Channel { std::string name; Press press; int index; };
inline std::vector<Channel> channels() {
    std::vector<Channel> c = {
        {"SIXM_PHONE_PERIOD", Press::period, 0},
        {"SIXM_PHONE_MARKET", Press::market, 0}, {"SIXM_PHONE_REFRESH", Press::refresh, 0},
        {"SIXM_PHONE_DEALER", Press::dealer, 0}, {"SIXM_PHONE_PROPERTY", Press::property, 0},
        {"SIXM_PHONE_BACK", Press::back, 0}, {"SIXM_PHONE_COLOUR", Press::colourNext, 0},
        {"SIXM_PHONE_NOW", Press::deliverNow, 0}, {"SIXM_PHONE_GARAGE", Press::deliverGarage, 0},
        {"SIXM_PHONE_GARAGE_NEXT", Press::garageNext, 0}, {"SIXM_PHONE_BUY", Press::buy, 0},
        {"SIXM_PHONE_HOME_BUY", Press::homeBuy, 0}, {"SIXM_PHONE_HOME_SELL", Press::homeSell, 0},
        {"SIXM_PHONE_HOME_ROUTE", Press::homeRoute, 0},
    };
    for (int i = 0; i < phoneDealerSlots; ++i) c.push_back({"SIXM_PHONE_PICK" + std::to_string(i), Press::pick, i});
    for (int i = 0; i < phonePropertySlots; ++i) c.push_back({"SIXM_PHONE_HOME" + std::to_string(i), Press::home, i});
    return c;
}

enum class Page : uint8_t { directory, dealer, dealerItem, property, propertyItem, market };

// All panels share a native Select. Some game builds also post the first
// focused control of every hidden panel. Drain the entire batch but dispatch
// only one unambiguous action from the page visible before the press.
struct PressFrame {
    Page page;
    Press selected{Press::none};
    int index{};
    bool ambiguous{};

    void offer(Press action, int row) {
        if (action == Press::back) { selected = action; ambiguous = false; return; }
        if (selected == Press::back || action == Press::none) return;
        bool visible = false;
        switch (page) {
        case Page::directory:
        case Page::property:
            // Realty also has its own tile. Its stock exit doesn't post Back.
            visible = action == Press::market || action == Press::dealer || action == Press::property || action == Press::home;
            break;
        case Page::market: visible = action == Press::refresh || action == Press::period; break;
        case Page::dealer: visible = action == Press::pick; break;
        case Page::dealerItem:
            visible = action == Press::colourNext || action == Press::deliverNow || action == Press::deliverGarage ||
                      action == Press::garageNext || action == Press::buy;
            break;
        case Page::propertyItem:
            visible = action == Press::homeBuy || action == Press::homeSell || action == Press::homeRoute;
            break;
        }
        if (!visible) return;
        if (selected != Press::none && (selected != action || row != index)) ambiguous = true;
        selected = action;
        index = row;
    }
    Press resolved() const { return ambiguous ? Press::none : selected; }
};

// The market page is a website the player types in, so the game's own Back key (a letter on a keyboard) goes into the
// text field. Escape always leaves it. One press leaves once; a key held since before the page opened doesn't count.
class LeaveKey {
    bool armed{};
public:
    bool update(bool open, bool held) {
        if (!open) { armed = false; return false; }
        if (!held) { armed = true; return false; }
        const bool pressed = armed;
        armed = false;
        return pressed;
    }
};

/// While the market page has the keyboard the game gets no key at all, Escape included, and after it closes none until the
/// key or mouse button that closed it is up: the same Escape opened the pause menu on top (2026-12-24). The keys come from
/// ViceHook's keyboard handler, which still hears them while they are kept from the game.
class MarketKeys {
    ui::CloseGuard guard_;
    bool escape_{}, left_{}, right_{}, tapped_{};
public:
    void key(std::uint32_t vk, bool down) {
        if (vk == 0x1B) {
            escape_ = down;
            if (down) tapped_ = true;  // seen once, also when it was let go within the frame
        }
        if (vk == 0x01) left_ = down;
        if (vk == 0x02) right_ = down;
    }
    bool escape() const { return escape_ || tapped_; }
    /// `open`: the market page is up; `owns`: it takes the typing now (else its Back key is still the game's).
    bool keep(std::uint64_t now, bool open, bool owns) {
        const bool holds = open && (owns || escape_);
        tapped_ = false;
        return guard_.update(now, holds, escape_ || left_ || right_) || holds;
    }
};

/// The phone's Contacts look for the story character and close the game when the player is on another body (Kerosene issue
/// #41; two reports of the same crash address in SixM). phone_contacts.hpp fixes that; where it does not hold (another
/// game build, switched off), the player is told the first time the phone comes up on a SixM body, once in a game run.
class ContactsNotice {
    std::uint64_t next_{};
    bool shown_{};

  public:
    static constexpr std::uint64_t pollMs = 250;
    /// Time to ask the game whether the phone is up.
    bool poll(bool inSession, std::uint64_t now) {
        if (shown_ || !inSession || now < next_) return false;
        next_ = now + pollMs;
        return true;
    }
    /// What the game answered: true to show the warning now.
    bool show(bool ownBody, bool phoneUp) {
        if (shown_ || !ownBody || !phoneUp) return false;
        return shown_ = true;
    }
};

// One request for the client (PhoneRequest without the transport fields).
struct Ask {
    PhoneAction action{PhoneAction::none};
    int slot{-1}, colour{-1}, garage{0}, home{-1};
    explicit operator bool() const { return action != PhoneAction::none; }
};

// The app's state between presses: the page, the picks and the newest request.
class Model {
public:
    Page page{Page::directory};
    int item{-1}, colour{0}, home{-1}, garageHome{-1};
    bool garage{};
    unsigned marketRange{3};
    uint64_t waiting{};   // serial of the newest request that changes something, 0 when none

    // A press of the screen. Returns what to ask the server (may be empty). `view` is the newest client view
    // (nullptr when the client has published none).
    Ask press(Press p, int index, const PhoneView* view) {
        // One mailbox per session. Back can navigate, but cannot overwrite an order.
        if (busy(view) && p != Press::back) return {};
        switch (p) {
        case Press::market:
            if ((page != Page::directory && page != Page::property) || !view ||
                view->market.state == PhoneMarket::State::disabled) return {};
            page = Page::market;
            clearResult();
            return {PhoneAction::refreshMarket};
        case Press::period:
            if (page == Page::market && view && view->market.state == PhoneMarket::State::ready)
                marketRange = (marketRange + 1) % 4;
            return {};
        case Press::refresh:
            if (page == Page::market && view && view->market.state != PhoneMarket::State::disabled)
                return {PhoneAction::refreshMarket};
            return {};
        case Press::dealer: page = Page::dealer; clearResult(); return {PhoneAction::refreshDealer};
        case Press::property: page = Page::property; clearResult(); return {PhoneAction::refreshProperty};
        case Press::back:
            clearResult();
            if (page == Page::dealerItem) { page = Page::dealer; return {PhoneAction::refreshDealer}; }
            if (page == Page::propertyItem) { page = Page::property; return {PhoneAction::refreshProperty}; }
            page = Page::directory;
            return {};
        case Press::pick:  // a row of the dealer's list
            if (page == Page::dealer && index >= 0 && index < phoneDealerSlots && view && view->dealerOpen && view->items[index].listed) {
                page = Page::dealerItem; item = index; colour = 0; garage = false; garageHome = -1; clearResult();
            }
            return {};
        case Press::home:  // a row of SixM Realty's list (that screen may be open from the Real Estate tile)
            if ((page == Page::directory || page == Page::property) && index >= 0 && index < phonePropertySlots &&
                view && view->propertyOpen && view->homes[index].listed) {
                page = Page::propertyItem; home = index; clearResult();
            }
            return {};
        case Press::colourNext:
            if (page == Page::dealerItem) colour = (colour + 1) % phoneColours;
            return {};
        case Press::deliverNow:
            if (page == Page::dealerItem) { garage = false; garageHome = -1; }
            return {};
        case Press::deliverGarage:
            if (page == Page::dealerItem && garageAllowed(view)) { garage = true; garageHome = nextGarageHome(view, -1); }
            return {};
        case Press::garageNext:
            if (page == Page::dealerItem && garage) garageHome = nextGarageHome(view, garageHome);
            return {};
        case Press::buy:
            if (page != Page::dealerItem || !canBuy(view)) return {};
            return {PhoneAction::buyVehicle, item, colour, garage ? 1 : 0, garage ? garageHome : -1};
        case Press::homeBuy:
            if (page != Page::propertyItem || !canBuyHome(view)) return {};
            return {PhoneAction::buyHome, home};
        case Press::homeSell:
            if (page != Page::propertyItem || !canSellHome(view)) return {};
            return {PhoneAction::sellHome, home};
        case Press::homeRoute:
            if (page != Page::propertyItem || !view || !view->propertyOpen || !view->homes[home].listed) return {};
            return {PhoneAction::routeHome, home};
        default: return {};
        }
    }
    // The phone was put away: the next visit starts at the site directory.
    void reset() { const auto order = waiting; *this = Model{}; waiting = order; }
    void clearResult() { shownSerial = 0; }
    // The request just sent changes something: its result is shown when the client answers it.
    void sent(uint64_t serial) { waiting = serial; shownSerial = serial; }

    bool garageAllowed(const PhoneView* v) const {
        if (!v || item < 0 || !v->items[item].garage) return false;
        return nextGarageHome(v, -1) >= 0;
    }
    template<class Listing>
    static bool affordable(const PhoneView& v, const Listing& row) {
        return v.cash >= row.price || (!row.cashOnly && v.cash >= 0 && v.bank >= row.price - v.cash);
    }
    bool canBuy(const PhoneView* v) const {
        return v && v->dealerOpen && item >= 0 && item < phoneDealerSlots && v->items[item].listed && affordable(*v, v->items[item]) &&
               (!garage || (v->items[item].garage && garageHome >= 0 && garageHome < phonePropertySlots &&
                            v->homes[garageHome].hasGarage)) && !busy(v);
    }
    bool canBuyHome(const PhoneView* v) const {
        return v && v->propertyOpen && home >= 0 && home < phonePropertySlots && v->homes[home].listed && affordable(*v, v->homes[home]) && v->homes[home].forSale && !v->homes[home].owned && !busy(v);
    }
    bool canSellHome(const PhoneView* v) const {
        return v && v->propertyOpen && home >= 0 && v->homes[home].listed && v->homes[home].owned && v->homes[home].price > 0 && !busy(v);
    }
    bool busy(const PhoneView* v) const { return waiting && (!v || v->answered != waiting); }

    // Everything the screen binds, from the model and the newest view.
    std::vector<int32_t> values(const PhoneView* v, bool connected) const {
        const auto& names = fieldNames();
        std::vector<int32_t> out(names.size());
        auto set = [&](std::string_view n, int32_t x) {
            for (size_t i = 0; i < names.size(); ++i) if (names[i].name == n) { out[i] = x; return; }
        };
        const bool live = connected && v;
        const bool dealerSide = page == Page::dealer || page == Page::dealerItem;
        set("offline", !live);
        using State = PhoneMarket::State;
        const bool market = page == Page::market;
        const auto state = live ? v->market.state : State::disabled;
        set("atDirectory", !dealerSide && !market);
        set("marketEnabled", state != State::disabled);
        set("onMarket", market);
        set("marketWait", market && (state == State::idle || state == State::loading));
        set("marketError", market && (state == State::unavailable || state == State::disabled));
        if (market && state == State::ready) {
            set("marketReady", true);
            set("marketPrice", v->market.price);
            set("marketCap", v->market.cap);
            const auto period = marketRange % 4;
            const auto volume = v->market.volume[period];
            set("range" + std::to_string(period), true);
            set("hasVolume", volume >= 0);
            set("noVolume", volume < 0);
            set("marketVolume", volume >= 0 ? volume : 0);
            set("marketSol", v->market.sol);
        }
        set("onDealer", page == Page::dealer);
        set("onDealerItem", page == Page::dealerItem);
        set("inDealer", dealerSide || market);
        set("realtyList", page != Page::propertyItem);
        set("onPropertyItem", page == Page::propertyItem);
        if (!live) return out;
        const bool propertySide = !dealerSide;
        set("loading", (dealerSide && !v->dealerKnown) || (propertySide && !v->propertyKnown));
        set("dealerClosed", v->dealerKnown && !v->dealerOpen);
        set("propertyClosed", v->propertyKnown && !v->propertyOpen);
        set("cash", cents(v->cash));
        set("bank", cents(v->bank));
        for (int i = 0; i < phoneDealerSlots; ++i) {
            set("dListed" + std::to_string(i), v->dealerOpen && v->items[i].listed);
            set("dPrice" + std::to_string(i), cents(v->items[i].price));
            set("dSel" + std::to_string(i), i == item);
        }
        if (item >= 0) {
            set("selPrice", cents(v->items[item].price));
            set("selAir", v->items[item].air);
        }
        for (int i = 0; i < phoneColours; ++i) set("col" + std::to_string(i), i == colour);
        set("deliverNow", !garage);
        set("deliverGarage", garage);
        set("garageAllowed", garageAllowed(v));
        set("noGarageHome", item >= 0 && v->items[item].garage && !garageAllowed(v));
        set("canBuy", canBuy(v));
        set("shortCash", item >= 0 && v->items[item].listed && !affordable(*v, v->items[item]));
        for (int i = 0; i < phonePropertySlots; ++i) {
            const auto& h = v->homes[i];
            set("pListed" + std::to_string(i), v->propertyOpen && h.listed);
            set("pOwned" + std::to_string(i), h.owned);
            set("pPrice" + std::to_string(i), cents(h.price));
            set("pSel" + std::to_string(i), i == home);
            set("gHome" + std::to_string(i), garage && i == garageHome);
        }
        if (home >= 0) {
            const auto& h = v->homes[home];
            set("homePrice", cents(h.price));
            set("homeSale", cents(h.salePrice));
            set("homeGarage", h.garageSlots);
            set("selOwned", h.owned);
            set("selForSale", h.forSale && !h.owned);
            set("selNotForSale", !h.forSale && !h.owned);
            set("canBuyHome", canBuyHome(v));
            set("shortHomeCash", h.forSale && !h.owned && !affordable(*v, h));
            set("canSellHome", canSellHome(v));
        }
        // The result of this page's newest request: "working" until the client answers it.
        if (shownSerial) {
            if (v->answered != shownSerial) set("rWorking", 1);
            else switch (v->result) {
                case PhoneResult::bought: case PhoneResult::sold: case PhoneResult::routed: set("rDone", 1); break;
                case PhoneResult::funds: set("rFunds", 1); break;
                case PhoneResult::full: set("rFull", 1); break;
                case PhoneResult::noGarage: set("rNoGarage", 1); break;
                case PhoneResult::none: break;
                default: set("rFailed", 1); break;
            }
        }
        return out;
    }

private:
    uint64_t shownSerial{};
    static int32_t cents(int64_t dollars) {
        if (dollars <= 0) return 0;
        return dollars >= INT32_MAX / 100 ? INT32_MAX : static_cast<int32_t>(dollars * 100);
    }
    static int nextGarageHome(const PhoneView* v, int after) {
        if (!v) return -1;
        for (int k = 1; k <= phonePropertySlots; ++k) {
            const int i = ((after < 0 ? -1 : after) + k + phonePropertySlots) % phonePropertySlots;
            if (v->homes[i].hasGarage) return i;  // online.dealer.state lists only homes the player owns
        }
        return -1;
    }
};

}  // namespace sixm::larp::phone
