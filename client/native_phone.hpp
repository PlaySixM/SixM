#pragma once
// SixM app on the game's own phone (docs/NATIVE_PHONE_APP.md): the network client's side. Runs on the SixM network loop.
// The module writes PhoneRequest (one per press); this sends the matching UI method once per serial, only for this
// client's live connection and a fresh stamp, and publishes the answers in PhoneView, which the module shows.
// The server stays the authority on prices, money, ownership and delivery (online.dealer, online.property).
#include "client/phone_market.hpp"
#include "adapters/larp/observation_channel.hpp"
#include "protocol/codec.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <string_view>

namespace sixm::client {

namespace phonedetail {
using Value = msix::rt::json::Value;
inline bool flag(const Value& o, const char* key) {
    const auto* v = o.find(key);
    return v && v->is_bool() && v->boolean();
}
inline std::int64_t whole(const Value& o, const char* key, std::int64_t lo, std::int64_t hi) {
    const auto* v = o.find(key);
    if (!v || !v->is_number() || !std::isfinite(v->number())) return 0;
    const double n = std::floor(v->number());
    return n < double(lo) ? lo : n > double(hi) ? hi : static_cast<std::int64_t>(n);
}
inline std::string_view text(const Value& o, const char* key) {
    const auto* v = o.find(key);
    return v && v->is_string() ? std::string_view(v->string()) : std::string_view();
}
}  // namespace phonedetail

// Activation can deliver wallet.changed before the phone binds. Keep it on
// this client connection so a delayed shop reply cannot undo a later payment.
struct PhoneWallet {
    std::int64_t cash{-1}, bank{-1};
    bool notice(std::string_view text) {
        if (text.find("\"wallet.changed\"") == std::string_view::npos) return false;
        namespace json = msix::rt::json;
        json::Value msg;
        json::ParseError err;
        if (!json::parse(text, msg, err) || !msg.is_object() || phonedetail::text(msg, "t") != "event" ||
            phonedetail::text(msg, "name") != "wallet.changed") return false;
        const auto* script = msg.find("script");
        const auto* data = msg.find("data");
        if (!script || !script->is_bool() || script->boolean() || !data || !data->is_object()) return false;
        const auto dollars = [](const json::Value* n) -> std::int64_t {
            if (!n || !n->is_number()) return -1;
            const auto x = n->number();
            if (!std::isfinite(x) || x < 0 || x > 1e15 || std::floor(x) != x) return -1;
            return static_cast<std::int64_t>(x);
        };
        const auto pocket = dollars(data->find("cash")), savings = dollars(data->find("bank"));
        if (pocket < 0 || savings < 0) return false;
        cash = pocket;
        bank = savings;
        return true;
    }
};

// online.dealer.state's result into the view (untrusted: unknown slots and models are ignored).
inline void phoneDealerFromResult(const msix::rt::json::Value& r, larp::PhoneView& v) {
    using namespace phonedetail;
    v.dealerKnown = 1;
    v.dealerOpen = flag(r, "enabled") ? 1 : 0;
    v.cash = whole(r, "cash", 0, 1'000'000'000'000);
    v.bank = whole(r, "bank", 0, 1'000'000'000'000);
    v.items = {};
    if (const auto* items = r.find("items"); items && items->is_array()) {
        for (const auto& it : items->array()) {
            if (!it.is_object()) continue;
            const int slot = static_cast<int>(whole(it, "slot", -1, larp::phoneDealerSlots));
            if (slot < 0 || slot >= larp::phoneDealerSlots || larp::phoneDealerSlot(text(it, "model")) != slot) continue;
            auto& i = v.items[slot];
            i.listed = 1;
            i.cashOnly = flag(r, "cash_only");
            i.price = static_cast<std::int32_t>(whole(it, "price", 0, INT32_MAX));
            i.air = flag(it, "air") ? 1 : 0;
            i.garage = flag(it, "garage") ? 1 : 0;
        }
    }
    // The homes a car can be delivered to: the player's own priced homes with a garage or parking point.
    for (auto& h : v.homes) h.hasGarage = 0;
    if (const auto* homes = r.find("homes"); homes && homes->is_array()) {
        for (const auto& h : homes->array()) {
            if (!h.is_object()) continue;
            const int slot = larp::phoneHomeSlot(text(h, "id"));
            if (slot < 0) continue;
            v.homes[slot].hasGarage = flag(h, "garage") ? 1 : 0;  // owned, priced, with a garage or parking point
        }
    }
}

// online.property.phone's result into the view.
inline void phonePropertyFromResult(const msix::rt::json::Value& r, larp::PhoneView& v) {
    using namespace phonedetail;
    v.propertyKnown = 1;
    // A server can offer free doors or let a player manage an owned
    // property even when it has no paid listings.
    const bool selling = flag(r, "enabled");
    const bool legacy = !r.find("browse");
    v.propertyOpen = 0;
    v.cash = whole(r, "cash", 0, 1'000'000'000'000);
    v.bank = whole(r, "bank", 0, 1'000'000'000'000);
    for (auto& h : v.homes) { const auto g = h.hasGarage; h = {}; h.hasGarage = g; }
    if (const auto* homes = r.find("homes"); homes && homes->is_array()) {
        for (const auto& it : homes->array()) {
            if (!it.is_object()) continue;
            const int slot = larp::phoneHomeSlot(text(it, "id"));
            if (slot < 0) continue;
            auto& h = v.homes[slot];
            const auto* price = it.find("price");
            if (!price || !price->is_number() || !std::isfinite(price->number()) || price->number() < 0 ||
                price->number() > INT32_MAX || price->number() != std::floor(price->number())) continue;
            const bool sale = selling && flag(it, "for_sale") && price->number() > 0;
            const bool owned = flag(it, "owned");
            if (!legacy && !flag(r, "browse")) continue;
            if (it.find("available") && !flag(it, "available")) continue;
            if (!sale && !owned && price->number() != 0) continue;
            v.propertyOpen = h.listed = 1;
            h.cashOnly = flag(r, "cash_only");
            h.price = static_cast<std::int32_t>(price->number());
            h.salePrice = static_cast<std::int32_t>(whole(it, "sale_price", 0, INT32_MAX));
            h.garageSlots = static_cast<std::int32_t>(whole(it, "garage_slots", 0, 64));
            h.owned = flag(it, "owned") ? 1 : 0;
            h.current = flag(it, "current") ? 1 : 0;
            h.forSale = sale ? 1 : 0;
        }
    }
}

// A refusal's code (msix.ui.error) as the phone's result.
inline larp::PhoneResult phoneResultFromCode(std::string_view code) {
    using R = larp::PhoneResult;
    if (code == "insufficient_funds") return R::funds;
    if (code == "too_many") return R::full;
    if (code == "no_garage") return R::noGarage;
    if (code == "too_fast") return R::tooFast;
    if (code == "already") return R::owned;
    if (code == "unavailable" || code == "no_character" || code == "no_session") return R::unavailable;
    return R::failed;
}

// The UI command for a request: params built from the request's numbers only (never text from the game).
inline bool phoneCommand(const larp::PhoneRequest& q, std::uint64_t key, char* out, std::size_t size) {
    const char* method = larp::phoneActionMethod(q.action);
    if (!method) return false;
    int n = -1;
    const auto homeId = [&](int slot) -> const char* {
        return slot >= 0 && slot < larp::phonePropertySlots ? larp::phoneHomeIds[slot].data() : nullptr;
    };
    switch (q.action) {
    case larp::PhoneAction::refreshDealer:
    case larp::PhoneAction::refreshProperty:
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{}})", method);
        break;
    case larp::PhoneAction::buyVehicle: {
        if (q.slot < 0 || q.slot >= larp::phoneDealerSlots || larp::phoneDealerModels[q.slot].empty() ||
            q.colour < 0 || q.colour >= larp::phoneColours) return false;
        if (q.garage) {
            const char* home = homeId(q.home);
            if (!home) return false;
            n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"slot":%d,"colour":%d,"delivery":"garage","home":"%s","key":"phone-%llu"}})",
                              method, q.slot, q.colour, home, static_cast<unsigned long long>(key));
        } else {
            n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"slot":%d,"colour":%d,"delivery":"now","key":"phone-%llu"}})",
                              method, q.slot, q.colour, static_cast<unsigned long long>(key));
        }
        break;
    }
    case larp::PhoneAction::buyHome:
    case larp::PhoneAction::sellHome: {
        const char* home = homeId(q.slot);
        if (!home) return false;
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"id":"%s","key":"phone-%llu"}})", method, home,
                          static_cast<unsigned long long>(key));
        break;
    }
    case larp::PhoneAction::routeHome: {
        const char* home = homeId(q.slot);
        if (!home) return false;
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"id":"%s"}})", method, home);
        break;
    }
    default: return false;
    }
    return n > 0 && static_cast<std::size_t>(n) < size;
}

class NativePhone {
    larp::RecordChannel<larp::PhoneRequest> requests_;
    larp::RecordChannel<larp::PhoneView> views_;
    larp::PhoneView value_{};
    MarketFeed* market_{};
    Id lastSerial_{}, pending_{}, sentAt_{}, nextRead_{}, nextWrite_{};
    larp::PhoneRequest pendingReq_{};
    std::uint64_t keyBase_{};
    static constexpr Id replyTimeoutMs = 8000;

    // The result of a press that changes something (a refresh is not shown as a result).
    void answer(larp::PhoneResult r) {
        if (pendingReq_.action == larp::PhoneAction::refreshDealer || pendingReq_.action == larp::PhoneAction::refreshProperty) {
            if (r != larp::PhoneResult::none && pendingReq_.action == larp::PhoneAction::refreshDealer) { value_.dealerKnown = 1; value_.dealerOpen = 0; }
            if (r != larp::PhoneResult::none && pendingReq_.action == larp::PhoneAction::refreshProperty) { value_.propertyKnown = 1; value_.propertyOpen = 0; }
            nextWrite_ = 0;
            return;
        }
        value_.answered = pendingReq_.serial;
        value_.result = r;
        nextWrite_ = 0;
    }

    template<class SendQuery>
    void sendRequest(const larp::PhoneRequest& req, Id now, SendQuery& sendQuery) {
        pendingReq_ = req;
        char command[320];
        // The server's request key: unique per press for this client (a repeated serial is never sent twice).
        if (!larp::phoneFresh(req.stamp, now)) {
            // A slow state query can outlast the next press's freshness window.
            // Resolve that press without ever sending a stale purchase.
            answer(larp::PhoneResult::unavailable);
        } else if (!phoneCommand(req, keyBase_ + req.serial, command, sizeof(command))) {
            answer(larp::PhoneResult::failed);
        } else if (const Id id = sendQuery(command)) {
            pending_ = id;
            sentAt_ = now;
        } else {
            answer(larp::PhoneResult::unavailable);
        }
    }

public:
    bool bind(DWORD pid, MarketFeed* market = nullptr) {
        market_ = market;
        if (!requests_.open(pid, true) || !views_.open(pid, true)) return false;
        try {
            std::random_device nonce;
            value_.connection = (Id(nonce()) << 32) | Id(nonce());
            keyBase_ = (std::uint64_t(nonce()) << 20) ^ GetTickCount64();
        } catch (const std::exception&) {
            return false;
        }
        value_.pid = pid;
        return value_.connection != 0;
    }
    ~NativePhone() {
        larp::PhoneView offline{};
        views_.transfer(offline, true);
    }

    template<class SendQuery>
    void tick(Id now, SendQuery sendQuery, const PhoneWallet& wallet = {}) {
        if (now >= nextRead_) {
            nextRead_ = now + 32;
            larp::PhoneRequest req{};
            if (!pending_ && requests_.transfer(req, false) && req.version == 1 && req.pid == value_.pid &&
                req.connection == value_.connection && req.serial > lastSerial_ && req.stamp <= now) {
                lastSerial_ = req.serial;
                if (req.action == larp::PhoneAction::refreshMarket) {
                    if (market_ && larp::phoneFresh(req.stamp, now)) market_->refresh(now);
                    nextWrite_ = 0;
                } else {
                    sendRequest(req, now, sendQuery);
                }
            }
        }
        if (pending_ && now - sentAt_ >= replyTimeoutMs) {
            pending_ = 0;
            answer(larp::PhoneResult::unavailable);
        }
        // Use the same account balances as the HUD, even with the dealer or
        // realty resource stopped. Older servers still have shop balances.
        if (wallet.cash >= 0 && wallet.bank >= 0 && (wallet.cash != value_.cash || wallet.bank != value_.bank)) {
            value_.cash = wallet.cash;
            value_.bank = wallet.bank;
            nextWrite_ = 0;
        }
        if (now >= nextWrite_) {
            if (market_) value_.market = market_->poll(now);
            value_.stamp = now;
            if (views_.transfer(value_, true)) nextWrite_ = now + 250;
        }
    }

    // The reply to the pending request only.
    bool reply(const Message& m) {
        if (!pending_ || m.request != pending_) return false;
        pending_ = 0;
        namespace json = msix::rt::json;
        json::Value msg;
        json::ParseError err;
        if (m.status != 0 || !json::parse(m.text, msg, err) || !msg.is_object()) {
            answer(larp::PhoneResult::failed);
            return true;
        }
        const auto* ok = msg.find("ok");
        const auto* result = msg.find("result");
        if (!ok || !ok->is_bool() || !ok->boolean() || !result || !result->is_object()) {
            const auto* code = msg.find("code");
            // A refused state request shows its site as closed (answer()).
            answer(phoneResultFromCode(code && code->is_string() ? std::string_view(code->string()) : std::string_view()));
            return true;
        }
        using A = larp::PhoneAction;
        switch (pendingReq_.action) {
        case A::refreshDealer: phoneDealerFromResult(*result, value_); answer(larp::PhoneResult::none); break;
        case A::refreshProperty: phonePropertyFromResult(*result, value_); answer(larp::PhoneResult::none); break;
        case A::buyVehicle:
            value_.cash = phonedetail::whole(*result, "cash", 0, 1'000'000'000'000);
            value_.bank = phonedetail::whole(*result, "bank", 0, 1'000'000'000'000);
            answer(larp::PhoneResult::bought);
            break;
        case A::buyHome:
        case A::sellHome:
            if (pendingReq_.slot >= 0 && pendingReq_.slot < larp::phonePropertySlots) {
                auto& h = value_.homes[pendingReq_.slot];
                h.owned = pendingReq_.action == A::buyHome ? 1 : 0;
                if (!h.owned) h.current = h.hasGarage = 0;
            }
            if (result->find("cash")) value_.cash = phonedetail::whole(*result, "cash", 0, 1'000'000'000'000);
            if (result->find("bank")) value_.bank = phonedetail::whole(*result, "bank", 0, 1'000'000'000'000);
            answer(pendingReq_.action == A::buyHome ? larp::PhoneResult::bought : larp::PhoneResult::sold);
            break;
        case A::routeHome: answer(larp::PhoneResult::routed); break;
        default: answer(larp::PhoneResult::failed); break;
        }
        return true;
    }
    const larp::PhoneView& view() const { return value_; }
};

}  // namespace sixm::client
