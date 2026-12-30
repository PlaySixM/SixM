#pragma once
#include "adapters/larp/native_phone_wire.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <chrono>
#include <cmath>
#include <future>
#include <string_view>

namespace sixm::client {
using Market = larp::PhoneMarket;

// Only numbers cross the game boundary. Never relay HTML, author text, credentials or URLs.
inline Market marketSnapshot(std::string_view body, double nowMs) {
    namespace json = msix::rt::json;
    Market unavailable{Market::State::unavailable};
    json::Value board;
    json::ParseError error;
    if (!json::parse(body, board, error) || !board.is_object()) return unavailable;
    auto read = [](const json::Value* obj, const char* key) {
        const auto* v = obj ? obj->find(key) : nullptr;
        return v && v->is_number() && std::isfinite(v->number()) ? v->number() : -1.;
    };
    const auto updated = read(&board, "updated");
    if (updated <= 0 || updated > nowMs + 30000 || nowMs - updated > 120000) return unavailable;
    const auto* token = board.find("sixm");
    if (!token || !token->is_object()) return unavailable;
    auto cents = [](double dollars) -> std::int32_t {
        if (!(dollars >= 0 && dollars <= INT32_MAX / 100.)) return -1;
        return static_cast<std::int32_t>(std::round(dollars * 100));
    };
    Market data{Market::State::ready, cents(read(token, "price") * 1e6), cents(read(token, "cap")),
                cents(read(&board, "sol"))};
    if (data.price <= 0 || data.cap <= 0 || data.sol <= 0) return unavailable;
    constexpr const char* ranges[] = {"m5", "h1", "h6", "h24"};
    for (std::size_t i = 0; i < data.volume.size(); ++i)
        data.volume[i] = cents(read(token->find("vol"), ranges[i]));
    return data;
}

Market fetchPhoneMarket();

// Owned by the application, not the admission. A rejoin cannot stall waiting on the network.
class MarketFeed {
    using Fetch = Market (*)();
    Fetch fetch_;
    std::future<Market> pending_;
    std::uint64_t next_{}, expires_{};
    Market current_{Market::State::idle};
public:
    explicit MarketFeed(Fetch fetch) : fetch_(fetch) {}
    void refresh(std::uint64_t now) {
        if (now < next_ || pending_.valid()) return;
        next_ = now + 8000;
        try {
            pending_ = std::async(std::launch::async, fetch_);
            if (current_.state != Market::State::ready) current_ = {Market::State::loading};
        } catch (...) { current_ = {Market::State::unavailable}; }
    }
    Market poll(std::uint64_t now) {
        if (pending_.valid() && pending_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try { current_ = pending_.get(); } catch (...) { current_ = {Market::State::unavailable}; }
            expires_ = now + 45000;
        }
        if (now >= expires_ && current_.state == Market::State::ready) current_ = {Market::State::unavailable};
        return current_;
    }
};
} // namespace sixm::client
