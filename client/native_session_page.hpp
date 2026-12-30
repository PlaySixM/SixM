#pragma once
// Runs on the SixM network loop. The title frontend owns focus, input and rendering.
#include "adapters/larp/native_frontend_wire.hpp"
#include "adapters/larp/observation_channel.hpp"
#include "protocol/codec.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <algorithm>
#include <cmath>
#include <random>
#include <cstdio>

namespace sixm::client {
class NativeSessionPage {
    using Snapshot = larp::FrontendPageSnapshot;
    using State = larp::FrontendState;
    larp::RecordChannel<larp::FrontendPageRequest> requests_;
    larp::RecordChannel<Snapshot> snapshots_;
    larp::RecordChannel<larp::FrontendActionRequest> actions_;
    Id lastAction_{};
    bool leaveRequested_{};
    Snapshot value_{};
    Id pending_{}, pendingPage_{}, sentAt_{}, nextQuery_{}, nextWrite_{}, nextRead_{}, leaseStamp_{};

    void clearFields(State state, Id now) {
        value_.state = state;
        value_.stamp = now;
        value_.serverPlayers = value_.capacity = value_.roomPlayers = 0;
        std::fill_n(value_.server, sizeof(value_.server), '\0');
        std::fill_n(value_.roomMode, sizeof(value_.roomMode), '\0');
        nextWrite_ = 0;
    }
    static bool count(const msix::rt::json::Value &obj, const char *key, std::uint32_t &out) {
        const auto *v = obj.find(key);
        if (!v || !v->is_number()) return false;
        const double n = v->number();
        if (!std::isfinite(n) || n < 0 || n > UINT32_MAX || std::trunc(n) != n) return false;
        out = static_cast<std::uint32_t>(n);
        return true;
    }

public:
    // Leave Online chosen in the native pause menu: the network loop ends the session as for the Online menu's Leave.
    bool leaveRequested() const { return leaveRequested_; }
    // An open mapping is local preparation only. A page visit must arrive from a frontend provider.
    bool bind(DWORD pid) {
        if (!requests_.open(pid, true) || !snapshots_.open(pid, true) || !actions_.open(pid, true)) return false;
        try {
            std::random_device nonce;
            value_.connection = (Id(nonce()) << 32) | Id(nonce());
        } catch (const std::exception &) {
            return false;
        }
        value_.pid = pid;
        value_.state = State::waiting;
        return value_.connection != 0;
    }
    ~NativeSessionPage() {
        Snapshot offline{};
        snapshots_.transfer(offline, true);
    }

    template<class SendQuery>
    void tick(Id now, SendQuery sendQuery) {
        Id page = value_.page;
        if (now >= nextRead_) {
            nextRead_ = now + 32;
            larp::FrontendPageRequest req{};
            if (requests_.transfer(req, false)) {
                leaseStamp_ = req.version == 1 && req.pid == value_.pid && req.connection == value_.connection
                              ? req.stamp : 0;
                page = req.page;
            }
            // A native Online menu action: once per serial, for this connection only, while fresh.
            larp::FrontendActionRequest act{};
            if (actions_.transfer(act, false) && act.version == 1 && act.pid == value_.pid &&
                act.connection == value_.connection && act.serial && act.serial != lastAction_ &&
                larp::frontendFresh(act.stamp, now)) {
                lastAction_ = act.serial;
                if (act.action == larp::FrontendAction::leaveOnline) leaveRequested_ = true;
                else if (const char *method = larp::frontendActionMethod(act.action)) {
                    char command[96];
                    std::snprintf(command, sizeof(command), R"(ui {"id":2,"method":"%s"})", method);
                    sendQuery(command);
                    nextQuery_ = 0;  // an open Current Session page shows the result at once
                }
            }
        }
        if (!larp::frontendFresh(leaseStamp_, now)) page = 0;
        if (page != value_.page) {
            value_.page = page;
            clearFields(State::waiting, now);
        }
        if (pending_ && now - sentAt_ >= 3000) {
            if (pendingPage_ == value_.page) clearFields(State::unavailable, now);
            pending_ = 0;
        }
        if (value_.page && !pending_ && now >= nextQuery_) {
            pending_ = sendQuery(R"(ui {"id":1,"method":"online.sessions.current"})");
            pendingPage_ = value_.page;
            sentAt_ = now;
            nextQuery_ = now + 1000;
        }
        if (now >= nextWrite_) {
            if (value_.state != State::ready) value_.stamp = now;
            if (snapshots_.transfer(value_, true)) nextWrite_ = now + 250;
        }
    }

    // Never hand a late reply to the page that replaced its requesting page.
    void reply(const Message &m, Id now) {
        if (!pending_ || m.request != pending_) return;
        pending_ = 0;
        if (!value_.page || value_.page != pendingPage_) return;
        clearFields(State::unavailable, now);
        namespace json = msix::rt::json;
        json::Value msg;
        json::ParseError err;
        if (now - sentAt_ >= 3000 || m.status || !json::parse(m.text, msg, err) || !msg.is_object()) return;
        const auto *type = msg.find("t"), *id = msg.find("id"), *ok = msg.find("ok"), *result = msg.find("result");
        if (!type || !type->is_string() || type->string() != "reply" ||
            !id || !id->is_number() || id->number() != 1 || !ok || !ok->is_bool() || !ok->boolean() ||
            !result || !result->is_object()) return;
        const auto *name = result->find("server"), *room = result->find("room");
        if (!name || !name->is_string() || name->string().empty() || name->string().size() >= sizeof(value_.server) ||
            !room || !room->is_object()) return;
        for (unsigned char c : name->string()) if (c < 32 || c == 127) return;
        const auto *mode = room->find("mode");
        if (!mode || !mode->is_string() || (mode->string() != "public" && mode->string() != "solo" &&
                                           mode->string() != "invite_only")) return;
        Snapshot accepted = value_;
        if (!count(*result, "players", accepted.serverPlayers) || !count(*result, "capacity", accepted.capacity) ||
            !count(*room, "players", accepted.roomPlayers) || !accepted.roomPlayers ||
            accepted.roomPlayers > accepted.serverPlayers || accepted.serverPlayers > accepted.capacity) return;
        std::copy(name->string().begin(), name->string().end(), accepted.server);
        std::copy(mode->string().begin(), mode->string().end(), accepted.roomMode);
        accepted.state = State::ready;
        value_ = accepted;
    }
};
} // namespace sixm::client
