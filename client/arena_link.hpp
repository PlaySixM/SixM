#pragma once
// SixM Arcade (shared/arena_wire.hpp), the network client's part: the server's notices sixm.arena go to the game module in
// order (adapters/larp/arena_records.hpp), what the module asks goes to the server, and the arena clock is measured here.
// Only with a server that granted arenaCapability. A frame that does not hold is dropped whole.
#include "adapters/larp/arena_records.hpp"
#include "adapters/larp/observation_channel.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace sixm::client {

/// The rules without Windows (tests/arena_game_tests.cpp).
class ArenaRelay {
    using ArenaOutV1 = larp::ArenaOutV1;
    using ArenaInV1 = larp::ArenaInV1;

  public:
    /// A place of the server's world in the game's: x, y, z and a clockwise heading in degrees. nullopt: not known yet.
    using ToGame = std::function<std::optional<arena::Frame>(const arena::V3 &at, float clockwise)>;

    explicit ArenaRelay(std::uint64_t epoch) : epoch_(epoch), sender_(epoch) {}

    /// True: the notice was one of these (and nobody else needs it). localMs: presentationMicros() / 1000.
    bool notice(std::string_view text, std::int64_t localMs, const ToGame &toGame) {
        namespace w = arena::wire;
        if (!w::isNotice(text)) return false;
        auto list = w::fromNotice(text);
        if (!list) return ++dropped_, true;
        std::vector<w::Message> pass;
        bool turn = false;
        for (auto &m : *list) {
            if (const auto *c = std::get_if<w::Clock>(&m)) {
                sync_.heard(*c, localMs);
                if (asks_) askAt_ = localMs + 50;  // one at a time: ClockSync takes only the answer to the last one
                continue;
            }
            if (auto *s = std::get_if<w::Stage>(&m)) {
                pass.clear(), turn = true;
                inside_ = s->arena, asks_ = 4, askAt_ = localMs;
                if (const auto f = toGame(s->frame.origin, -s->frame.heading)) s->frame = *f;
            }
            if (auto *l = std::get_if<w::Leave>(&m)) {
                turn = true, inside_ = 0;
                if (const auto f = toGame(l->back, l->heading)) l->back = f->origin, l->heading = arena::turned(-f->heading);
            }
            pass.push_back(std::move(m));
        }
        bool first = true;
        for (auto &f : w::frames(pass)) {
            if (!sender_.add(std::move(f), first && turn)) again();
            first = false;
        }
        sender_.inside(inside_ != 0);
        return true;
    }
    /// The commands to send now.
    template <class Send> void tick(std::int64_t localMs, const ArenaOutV1 *out, Send &&send) {
        namespace w = arena::wire;
        if (const auto lost = std::exchange(lost_, 0)) send(w::askCommand({w::Ask::What::lost, lost}));
        if (inside_ && localMs >= askAt_) {
            w::Ask a{w::Ask::What::clock, inside_};
            a.serial = sync_.ask(localMs);
            send(w::askCommand(a));
            if (asks_) --asks_;
            askAt_ = localMs + (asks_ || !sync_.known() ? 2500 : 10000);
        }
        if (out)
            for (const auto &a : sender_.asks(*out)) send(w::askCommand(a));
        sender_.clock(sync_.known(), sync_.known() ? sync_.now(0) : 0);
    }
    /// The record for the module; true when it has something new.
    bool fill(const ArenaOutV1 *out) { return sender_.fill(out); }
    ArenaInV1 &record() { return sender_.record(); }
    std::uint32_t inside() const { return inside_; }
    unsigned dropped() const { return dropped_; }

  private:
    /// The module read nothing for thousands of frames (the game hangs): it must not go on with holes in the list. The
    /// server takes the player out, or every later Place would be meant for a stage this game does not have.
    void again() {
        if (inside_) lost_ = inside_;
        sender_ = larp::ArenaSender(++epoch_);
        inside_ = 0;
    }
    std::uint64_t epoch_;
    larp::ArenaSender sender_;
    arena::wire::ClockSync sync_;
    std::uint32_t inside_{}, lost_{};
    std::int64_t askAt_{};
    unsigned asks_{}, dropped_{};
};

#ifdef _WIN32
class ArenaLink {
    ArenaRelay relay_;
    larp::RecordChannel<larp::ArenaInV1> in_;
    larp::RecordChannel<larp::ArenaOutV1> out_;
    std::unique_ptr<larp::ArenaOutV1> said_ = std::make_unique<larp::ArenaOutV1>();
    bool open_{};
    std::uint64_t written_{}, tryAt_{};

  public:
    ArenaLink() : relay_(GetTickCount64() * 1000 + GetCurrentProcessId() % 1000) {}
    bool notice(std::string_view text, std::int64_t localMs, const ArenaRelay::ToGame &toGame) { return relay_.notice(text, localMs, toGame); }
    /// Every pass of the client's loop. The channels are made with the first arena: a server without arenas costs nothing.
    template <class Send> void tick(DWORD pid, std::int64_t localMs, std::uint64_t self, Send &&send) {
        const auto now = GetTickCount64();
        if (!open_ && relay_.inside() && now >= tryAt_) {
            tryAt_ = now + 100;  // the game may still hold the last session's for a moment
            open_ = in_.open(pid, true) && out_.open(pid, true);
            if (!open_) in_.close(), out_.close();
        }
        const bool heard = open_ && out_.transfer(*said_, false);
        relay_.tick(localMs, heard ? said_.get() : nullptr, send);
        if (!open_ || (!relay_.fill(heard ? said_.get() : nullptr) && !dirty_ && now - written_ < 200)) return;
        relay_.record().stamp = now, relay_.record().self = self;
        dirty_ = !in_.transfer(relay_.record(), true);  // the module reads this moment: again on the next pass
        if (!dirty_) written_ = now;
    }
    unsigned dropped() const { return relay_.dropped(); }
    bool open() const { return open_; }

  private:
    bool dirty_{};
};
#endif

}  // namespace sixm::client
