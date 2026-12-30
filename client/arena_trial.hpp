#pragma once
// SixM Arcade without a game (--arena-trial 1, tests/arena-e2e.py): a headless player who stands on the stage the server
// describes, falls where nothing is under it, and is thrown by a push. What it does otherwise a resource tells it in the
// HUD's goal, {title = "bot", text = order}:
//   walk <x> <y> [m/s] | stop | key | shove <entity> | armed | shoot <entity> <weapon hex> | hurt <permille> | ram <entity> <m/s> |
//   mute | cannot | jump <x> <y> <z> | watch <entity>
// "mute": its game hangs, nothing is answered any more. Prints arena_bot lines.
//
// With --arena-bot <game | quick | tour | follow | wait> it plays by itself instead (client/arena_brain.hpp), also on a
// server that takes real games, which see it as a person: it stands where the server's spawn offer puts it. "follow" goes
// into whatever open room there is, "wait" only where the server's console sends it.
#include "adapters/mock/marker.hpp"
#include "client/arena_brain.hpp"
#include "shared/arena_stage.hpp"
#include "shared/relocation.hpp"
#include <iostream>
#include <regex>
#include <sstream>

namespace sixm::client {

class ArenaTrial {
    using V3 = arena::V3;
    static constexpr float bodyM = 1.03f;  ///< a body's origin over its feet, as server/arena.hpp has it

  public:
    /// `plays`: what --arena-bot says, "" for one that is told; `model`: whom others see.
    explicit ArenaTrial(MarkerAdapter &adapter, std::string plays = {}, std::string model = {}) : adapter_(adapter), plays_(std::move(plays)), model_(std::move(model)) {
        if (!plays_.empty()) brain_.emplace(std::random_device{}());
        adapter.body = [this](Pose from) { return body(from); };
        adapter.drives = [this](Id entity, const VehicleSample &last) { return drive(entity, last); };
    }
    /// The rest of a game's join, for --arena-bot: takes the server's spawn offer. The movement grant when there is a new one.
    std::optional<Id> join(std::string_view text) {
        if (!brain_) return std::nullopt;
        const auto field = [&](const char *key) {
            std::match_results<std::string_view::const_iterator> m;
            return std::regex_search(text.begin(), text.end(), m, std::regex("\"" + std::string(key) + "\":\"?([-0-9.]+)")) ? m[1].str() : std::string("0");
        };
        if (text.find("\"session.spawn_target\"") != text.npos && text.find("\"selection\"") != text.npos) {
            offer_ = "runtime-ready " + field("selection") + " " + model_ + " " + field("frame") + " " + field("epoch") + " " + field("x") + " " + field("y") + " " + field("z") + " " + field("heading");
            offerAt_ = 0;
        } else if (text.find("\"session.spawned\"") != text.npos) {
            offer_.clear(), spawned_ = true;
            if (const auto grant = std::strtoull(field("movement_grant").c_str(), nullptr, 10)) return grant;
        } else if (text.find("\"arcade.core.") != text.npos || text.find("\"open\"") != text.npos) rooms(text);
        return std::nullopt;
    }
    /// What the server answered to a line of this player.
    void result(std::string_view text) {
        if (brain_ && text.find("\"open\"") != text.npos) rooms(text);
    }
    /// True: the notice was the arena's.
    bool notice(std::string_view text, Id now) {
        namespace w = arena::wire;
        if (!w::isNotice(text)) return false;
        const auto list = w::fromNotice(text);
        if (!list) return say("bad notice", text.substr(0, 60)), true;
        bytes_ += text.size();
        for (const auto &m : *list) std::visit([&](const auto &v) { heard(v, now); }, m);
        return true;
    }
    template <class Send> void tick(Id now, Id frame, Id epoch, Send &&send) {
        namespace w = arena::wire;
        now_ = now;
        if (muted_) return;
        if (brain_) play(now, send);
        if (arena_ && now >= clockAt_) {
            w::Ask a{w::Ask::What::clock, arena_};
            a.serial = sync_.ask(std::int64_t(now));
            asks_.push_back(a);
            clockAt_ = now + (clocks_++ < 4 ? 150 : 5000);
        }
        for (const auto &a : std::exchange(asks_, {})) send(w::askCommand(a));
        for (const auto &l : std::exchange(lines_, {})) send(l);
        if (home_ && now >= homeAt_) {  // as the real client does when its game is far from the server's place
            send(relocation::command(frame, epoch, *home_));
            home_.reset();
        }
        if (arena_ && now >= traceAt_) {
            traceAt_ = now + 500;
            const V3 f = frame_.toStage(at_);
            std::cout << "{\"event\":\"arena_bot\",\"what\":\"at\",\"x\":" << f.x << ",\"y\":" << f.y << ",\"z\":" << f.z - bodyM << ",\"held\":" << (held() ? "true" : "false")
                      << ",\"pieces\":" << stage_.pieces().size() << ",\"bytes\":" << bytes_ << ",\"seen\":[";
            for (const char *comma = ""; const auto &[handle, entity] : adapter_.replicaEntities) std::cout << std::exchange(comma, ",") << entity;
            std::cout << "]}\n";
        }
    }

  private:
    void say(std::string_view what, std::string_view more = {}) {
        std::cout << "{\"event\":\"arena_bot\",\"what\":\"" << what << "\",\"arena\":" << arena_ << ",\"more\":\"" << more << "\"}\n";
    }
    bool held() const {
        const auto ms = sync_.now(std::int64_t(now_));
        return place_ || until_ < 0 || (until_ > 0 && ms < until_);
    }
    void heard(const arena::wire::Stage &s, Id) {
        arena_ = s.arena, frame_ = s.frame, stage_.clear(), clocks_ = 0, clockAt_ = 0, rules_ = s.rules, armed_ = 0, watching_ = leaping_ = false, members_.clear();
        say("stage");
    }
    void heard(const arena::wire::Pieces &p, Id) { stage_.add(p); }
    void heard(const arena::wire::Built &b, Id) {
        if (!stage_.built(b)) return say("pieces missing");
        if (b.replace && inside_) until_ = arena::wire::untilTold;
        ask(arena::wire::Ask::What::ready, b.build);
    }
    void heard(const arena::wire::Change &c, Id) { stage_.change(c); }
    void heard(const arena::wire::Move &m, Id) { stage_.move(m); }
    void heard(const arena::wire::Place &p, Id) { place_ = p, inside_ = true, until_ = p.frozenUntil, walk_.reset(), say(p.enter ? "enter" : "place");
        if (brain_) brain_->placed(), leaping_ = false;
    }
    void heard(const arena::wire::RulesNow &r, Id) { rules_ = r.rules; }
    void heard(const arena::wire::Freeze &f, Id) { until_ = f.on ? arena::wire::untilTold : 0, say(f.on ? "freeze" : "go"); }
    void heard(const arena::wire::Leave &l, Id now) {
        say("leave", arena::wire::whyNames[std::size_t(l.why)]);
        const Pose back{l.back.x, l.back.y, l.heading, l.back.z + bodyM};
        arena_ = 0, inside_ = false, until_ = 0, place_.reset(), walk_.reset(), car_ = 0, speed_ = {};
        at_ = {back.x, back.y, back.z}, heading_ = back.heading, jumped_ = true;
        home_ = back, homeAt_ = now + 300;
    }
    void heard(const arena::wire::Loadout &l, Id) {
        armed_ = l.weapons.empty() ? 0 : l.weapons.front().hash;
        say("loadout", std::to_string(l.weapons.size()));
    }
    void heard(const arena::wire::Car &c, Id) { car_ = c.entity, say("car", std::to_string(c.entity)); }
    void heard(const arena::wire::Push &p, Id) {
        if (p.entity == self_) speed_ = speed_ + p.speed, say("pushed");
    }
    void heard(const arena::wire::Spectate &s, Id) { watching_ = s.on, say(s.on ? "watching" : "playing"); }
    void heard(const arena::wire::Clock &c, Id now) { sync_.heard(c, std::int64_t(now)); }
    void heard(const arena::wire::Members &m, Id) {
        for (const auto &one : m.members) members_[one.entity] = one;
        for (const auto &one : m.members)
            if (one.entity == self_ && (one.flags & arena::wire::Member::dead)) say("dead");
    }
    void heard(const arena::wire::Hud &h, Id) {
        if (!brain_) {
            if (h.goal && h.goal.value.title == "bot") order(h.goal.value.text);
            return;
        }
        const auto ms = sync_.now(std::int64_t(now_));
        const auto tell = [&](std::string_view what, std::string text) {  // what the match says, for whoever reads the log
            std::erase_if(text, [](char c) { return c == '"' || c == '\\' || std::uint8_t(c) < 32; });
            if (!text.empty()) say(what, text);
        };
        if (h.banner) tell("banner", h.banner.value.title + (h.banner.value.text.empty() ? "" : ": " + h.banner.value.text));
        if (h.toast) tell("toast", h.toast.value.text);
        if (h.banner && h.banner.value.colour != arena::Colour::base && h.banner.value.tone == arena::wire::Tone::good) brain_->called(h.banner.value.colour, ms);
        if (h.board) {  // a board of answers names a colour on each line and nobody on it is me
            const auto &board = h.board.value;
            std::vector<arena::Colour> answers;
            for (const auto &r : board.rows)
                if (r.colour != arena::Colour::base && !r.me && !r.out && !r.place) answers.push_back(r.colour);
            const bool open = answers.size() == board.rows.size() && answers.size() > 1 && answers.size() <= 4;
            if (open && board.title != question_) question_ = board.title, brain_->asked(answers, ms), tell("asked", question_);
        }
    }
    void heard(const auto &, Id) {}

    void order(const std::string &text) {
        std::istringstream in(text);
        std::string what;
        in >> what;
        say("order", text);
        using W = arena::wire::Ask::What;
        if (what == "walk") {
            V3 to{};
            float mps = 5;
            in >> to.x >> to.y;
            if (!(in >> mps)) mps = 5;
            walk_ = {to, mps};
        } else if (what == "jump") {
            V3 to{};
            in >> to.x >> to.y >> to.z;
            at_ = frame_.toWorld(to), at_.z += bodyM;
        } else if (what == "stop") walk_.reset();
        else if (what == "key") ask(W::key, 0);
        else if (what == "mute") muted_ = true;
        else if (what == "shove") {
            arena::wire::Ask a{W::shove, arena_};
            in >> a.entity, a.heading = heading_;
            asks_.push_back(a);
        } else if (what == "watch") {
            arena::wire::Ask a{W::watch, arena_};
            in >> a.entity;
            asks_.push_back(a);
        } else if (what == "ram") {
            arena::wire::Ask a{W::hit, arena_};
            in >> a.entity >> a.speed;
            asks_.push_back(a);
        } else if (what == "hurt") {
            std::string permille;
            in >> permille;
            lines_.push_back("vitals-observed " + permille);
        } else if (what == "cannot") ask(W::cannot, stage_.build());
        else if (what == "armed") lines_.push_back("combat-client 1");  // its game shows the server's health
        else if (what == "shoot") {
            Id other{};
            std::string weapon;
            in >> other >> weapon;
            lines_.push_back("combat-hit " + std::to_string(other) + " " + std::to_string(adapter_.replicaGenerations[other]) + " " + weapon + " 4 f");
        }
    }
    /// The rooms there are, in the arcade's answer: the first one people are in.
    void rooms(std::string_view text) {
        in_ = text.find("\"room\":{") != text.npos;
        const auto open = text.find("\"open\":[");
        std::match_results<std::string_view::const_iterator> m;
        room_ = open != text.npos && std::regex_search(text.begin() + std::ptrdiff_t(open), text.end(), m, std::regex("\"room\":([0-9]+)")) ? m[1].str() : std::string();
    }
    template <class Send> void play(Id now, Send &&send) {
        namespace w = arena::wire;
        if (!offer_.empty() && now >= offerAt_) send(offer_), offerAt_ = now + 500;
        if (!spawned_) return;
        if (!arena_ && plays_ != "wait" && now >= lookAt_) {
            if (lookAt_ && !in_ && plays_ != "follow") send("arcade " + plays_);
            if (lookAt_ && !in_ && plays_ == "follow" && !room_.empty()) send("ui {\"id\":901,\"method\":\"arcade.core.join\",\"params\":{\"room\":" + room_ + "}}"), room_.clear();
            send("ui {\"id\":900,\"method\":\"arcade.core.state\",\"params\":{}}");
            lookAt_ = now + 3000;
        }
        if (arena_ && watching_ && now >= watchAt_) {  // out of it: looks at one player after the other
            watchAt_ = now + 4000;
            const auto next = std::find_if(members_.upper_bound(watches_), members_.end(), [&](const auto &m) { return m.first != self_ && !m.second.flags; });
            watches_ = next == members_.end() ? 0 : next->first;
            w::Ask a{w::Ask::What::watch, arena_};
            if ((a.entity = watches_)) asks_.push_back(a), say("watches", std::to_string(watches_));
        }
        if (!arena_ || !inside_ || held() || watching_ || !sync_.known() || now < thinkAt_) return;
        if (const auto me = members_.find(self_); me == members_.end() || me->second.flags & (w::Member::dead | w::Member::watching)) return;
        thinkAt_ = now + 100;
        if (armed_ && !fights_) fights_ = true, send("combat-client 1");
        ArenaBrain::View v;
        v.ms = sync_.now(std::int64_t(now)), v.feet = feet(), v.car = driving(), v.shove = rules_.shove, v.armed = armed_ && rules_.damage != w::Damage::none;
        const auto mine = members_[self_].team;
        for (const auto &[handle, entity] : adapter_.replicaEntities) {
            const auto one = members_.find(entity);
            const auto at = adapter_.bindings().find(handle);
            if (one == members_.end() || at == adapter_.bindings().end() || one->second.flags) continue;
            V3 f = frame_.toStage({at->second.x, at->second.y, at->second.z});
            f.z -= bodyM;
            v.others.push_back({entity, f, !(mine && one->second.team == mine)});
        }
        stage_.advance(v.ms);
        const auto does = brain_->think(stage_, v);
        const auto turnTo = [&](Id entity) {
            for (const auto &o : v.others)
                if (o.entity == entity) heading_ = w::worldHeading(frame_, float(std::atan2(o.feet.x - v.feet.x, o.feet.y - v.feet.y) * 180. / 3.14159265358979));
        };
        if (does.face) turnTo(does.face), facesTill_ = now + 400;
        if (does.shove) {
            turnTo(does.shove);
            w::Ask a{w::Ask::What::shove, arena_};
            a.entity = does.shove, a.heading = heading_, asks_.push_back(a), say("shoves");
        }
        if (does.ram) {
            w::Ask a{w::Ask::What::hit, arena_};
            a.entity = does.ram, a.speed = mps_, asks_.push_back(a), say("rams");
        }
        if (does.shoot) {
            char weapon[16];
            std::snprintf(weapon, sizeof weapon, "%08X", armed_);
            send("combat-hit " + std::to_string(does.shoot) + " " + std::to_string(adapter_.replicaGenerations[does.shoot]) + " " + weapon + " 1 f");
        }
        if (does.go && !leaping_) {
            walk_ = {*does.go, does.mps};
            if (does.leap) {
                const V3 d = *does.go - v.feet;
                const float t = std::max(.42f, std::hypot(d.x, d.y) / 5.5f);
                speed_ = {d.x / t, d.y / t, d.z / t + 4.9f * t}, walk_.reset(), leaping_ = true;
            }
        }
    }
    bool driving() const { return car_ && adapter_.controlsCar(car_); }
    V3 feet() const {
        V3 f = frame_.toStage(at_);
        f.z -= bodyM;
        return f;
    }
    void ask(arena::wire::Ask::What what, std::uint32_t serial) {
        arena::wire::Ask a{what, arena_};
        a.serial = serial;
        asks_.push_back(a);
    }
    /// Where the body is now (server frame), about 30 times a second.
    std::optional<Adapter::LocalSample> body(Pose from) {
        const Id now = millis();
        const float dt = std::min(float(now - std::min(now, last_)) / 1000.f, .1f);
        last_ = now;
        if (!inside_) {
            if (std::exchange(jumped_, false)) from = {at_.x, at_.y, heading_, at_.z};
            at_ = {from.x, from.y, from.z}, heading_ = from.heading;
            return Adapter::LocalSample{from, {}};
        }
        const auto ms = sync_.now(std::int64_t(now));
        stage_.advance(ms);
        if (place_ && stage_.build()) {
            at_ = frame_.toWorld(place_->at), at_.z += bodyM, speed_ = {};
            heading_ = arena::wire::worldHeading(frame_, place_->heading);
            ask(arena::wire::Ask::What::at, place_->serial);
            place_.reset();
        }
        V3 feet = frame_.toStage(at_);
        feet.z -= bodyM;
        V3 go{};
        if (!held() && !(brain_ && watching_)) {
            const bool stands = std::any_of(stage_.pieces().begin(), stage_.pieces().end(), [&](const auto &e) { return arena::standsOn(e.second.piece, feet, ms, .3f, .1f); });
            if (walk_ && stands) {
                const V3 d = walk_->to - feet;
                const float gap = std::hypot(d.x, d.y);
                if (gap > .1f) go = {d.x / gap * walk_->mps, d.y / gap * walk_->mps, 0};
            }
            if (leaping_ && stands && speed_.z <= 0) leaping_ = false, speed_ = {};
            if (stands && speed_.z <= 0) speed_ = {speed_.x * .8f, speed_.y * .8f, 0};
            else speed_.z -= 9.8f * dt;
            go = go + speed_;
            const float slow = walk_ ? std::min(1.f, std::hypot(walk_->to.x - feet.x, walk_->to.y - feet.y) / std::max(.01f, std::hypot(go.x, go.y) * dt)) : 1.f;
            V3 by{go.x * dt * slow, go.y * dt * slow, go.z * dt};
            if (brain_ && !car_) {  // along a wall, not through it
                if (arenaWall(stage_, feet + V3{by.x, 0, 0}, ms)) by.x = go.x = 0;
                if (arenaWall(stage_, feet + V3{0, by.y, 0}, ms)) by.y = go.y = 0;
            }
            feet = feet + by;
        }
        at_ = frame_.toWorld(feet), at_.z += bodyM;
        const V3 way = arena::wire::worldWay(frame_, go);
        mps_ = std::hypot(go.x, go.y);
        if (std::hypot(go.x, go.y) > .5f && now >= facesTill_) heading_ = float(std::atan2(way.x, way.y) * 180. / 3.14159265358979);
        return Adapter::LocalSample{{at_.x, at_.y, heading_, at_.z}, {way.x, way.y, way.z}};
    }
    /// The arena's car goes where it is told to walk, on the stage's height.
    std::optional<VehicleSample> drive(Id entity, VehicleSample s) {
        if (entity != car_ || !inside_) return std::nullopt;
        const auto b = body(s.pose);
        if (!b) return std::nullopt;
        s.pose = b->pose, s.motion = {};
        s.motion.vx = b->velocity.x, s.motion.vy = b->velocity.y, s.motion.vz = b->velocity.z;
        return s;
    }

  public:
    void self(Id entity) { self_ = entity; }

  private:
    struct Walk { V3 to{}; float mps{}; };
    MarkerAdapter &adapter_;
    arena::StageModel stage_;
    arena::wire::ClockSync sync_;
    arena::Frame frame_{};
    std::uint32_t arena_{};
    std::optional<arena::wire::Place> place_;
    std::optional<Walk> walk_;
    std::optional<Pose> home_;
    std::vector<arena::wire::Ask> asks_;
    std::vector<std::string> lines_;
    V3 at_{}, speed_{};
    float heading_{};
    std::int64_t until_{};
    Id now_{}, last_{}, clockAt_{}, homeAt_{}, traceAt_{}, self_{}, car_{};
    std::size_t bytes_{};
    unsigned clocks_{};
    bool inside_{}, muted_{}, jumped_{};
    // --arena-bot
    std::string plays_, model_, offer_, room_;
    std::optional<ArenaBrain> brain_;
    std::map<Id, arena::wire::Member> members_;
    std::string question_;
    arena::wire::Rules rules_{};
    std::uint32_t armed_{};
    float mps_{};
    Id watchAt_{}, watches_{}, offerAt_{}, lookAt_{}, thinkAt_{}, facesTill_{};
    bool spawned_{}, in_{}, watching_{}, fights_{}, leaping_{};
};

}  // namespace sixm::client
