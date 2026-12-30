#pragma once
// Super strength for a client without a game (tests/powers-e2e.py): what power_moves_host.inl does in the game, on the
// bodies this client runs, and a scripted list of moves. Not used with a game.
//   --move-trial "8000:person,12000:punch,14000:car,18000:lift,21000:hurl"   (ms after the start)
// beam: heat vision for beamForMs at the person or car it went to; after "home", at the place where it came into the world.
// person / car: walk to the nearest one and stay by it (owncar: a player's car nobody sits in); punch and lift take that one. slam, drop: where it stands.
#include "client/npc_entities.hpp"
#include "client/power_moves_link.hpp"
#include "adapters/mock/marker.hpp"
#include "shared/hover_rocket.hpp"
#include "shared/power_beam.hpp"
#include <functional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace sixm::client {

class HeadlessMoves {
  public:
    using Send = std::function<void(const std::string &)>;
    void script(const std::string &spec) {
        std::istringstream in(spec);
        for (std::string part; std::getline(in, part, ',');) {
            const auto colon = part.find(':');
            static const std::map<std::string, power::Move> names{{"punch", power::Move::punch}, {"slam", power::Move::slam}, {"lift", power::Move::lift}, {"hurl", power::Move::hurl}, {"drop", power::Move::drop}, {"person", power::Move::none}, {"car", power::Move::none}, {"owncar", power::Move::none}, {"home", power::Move::none}, {"beam", power::Move::beam}, {"pose", power::Move::pose}};
            const auto name = colon == std::string::npos ? names.end() : names.find(part.substr(colon + 1));
            if (name == names.end() || part.find_first_not_of("0123456789") != colon) throw std::runtime_error("--move-trial is \"<ms>:<person|car|punch|slam|lift|hurl|drop|pose|beam|home>,...\"");
            steps_.push_back({Id(std::stoul(part)), name->second, name->first == "car", name->first == "home", name->first == "owncar"});
        }
    }
    /// Is this player shown with something over its head now (its own PowerState::holding)?
    bool holding() const { return held_ != 0; }

    /// Where this player walks to now (Adapter trialGoal); nothing: it stands.
    std::optional<Pose> goal(const NpcEntities &npcs) const {
        return goal_ ? where(goal_, npcs) : std::nullopt;
    }
    void cars(MarkerAdapter *a) { cars_ = a; }
    /// --hover-trial street: the street car the game's own lock would take from there; 0: none.
    static Id carAhead(const hover::Vec &from, float heading, const NpcEntities &npcs) {
        std::vector<hover::Lockable> cars;
        for (const auto &[id, n] : npcs.all())
            if (n.vehicle) cars.push_back({id, {n.pose.x, n.pose.y, n.pose.z}, true});
        return hover::pickLock(from, hover::facing(heading, 0), cars, 0, hover::RocketRule::lockRangeM);
    }
    std::optional<Pose> where(Id id, const NpcEntities &npcs) const {
        if (const auto it = npcs.all().find(id); it != npcs.all().end()) return it->second.pose;
        if (cars_)
            if (const auto all = cars_->carsShown(); all.contains(id)) return all.at(id).pose;
        return std::nullopt;
    }
    static constexpr Id beamForMs = 5000;
    /// Where its heat vision goes now; nothing: it is off.
    std::optional<PowerAim> aim(const Pose &self, const NpcEntities &npcs, Id now) {
        if (!home_) home_ = self;
        if (now >= beamUntil_) return std::nullopt;
        Pose to = *home_;
        if (const auto p = goal(npcs)) to = *p;
        const float dx = to.x - self.x, dy = to.y - self.y, dz = to.z - self.z - power::eyesM;
        return PowerAim::of(std::atan2(dx, dy) * 57.29578f, std::atan2(dz, std::hypot(dx, dy)) * 57.29578f, power::beamRangeM);
    }
    void heard(const MoveNotice &n, Id self, Id now) {
        if (const auto *r = std::get_if<power::MoveRefused>(&n)) {
            std::cout << "{\"event\":\"move_refused\",\"serial\":" << r->serial << ",\"why\":\"" << r->why << "\",\"t\":" << now << "}\n";
        } else if (const auto *s = std::get_if<power::MoveStart>(&n)) {
            std::cout << "{\"event\":\"move_begun\",\"id\":" << s->id << ",\"move\":" << unsigned(s->move) << ",\"by\":" << s->actor << ",\"target\":" << s->target
                      << ",\"in_ms\":" << s->inMs << ",\"mine\":" << (s->actor == self ? "true" : "false") << ",\"t\":" << now << "}\n";
            if (s->target) watched_.insert(s->target);
            if (s->actor == self && s->move == power::Move::drop) down_ = std::exchange(held_, 0);
            if (s->actor == self) held_ = s->move == power::Move::lift ? s->target : s->move == power::Move::drop ? 0 : held_;
        } else if (const auto *i = std::get_if<power::MoveImpact>(&n)) {
            if (i->actor == self && i->move == power::Move::hurl) held_ = 0;
            for (const auto &h : i->hits) {
                watched_.insert(h.entity);
                std::cout << "{\"event\":\"move_hit\",\"id\":" << i->id << ",\"move\":" << unsigned(i->move) << ",\"by\":" << i->actor << ",\"entity\":" << h.entity
                          << ",\"kind\":" << unsigned(h.kind) << ",\"pusher\":" << h.by << ",\"mine\":" << (h.by == self ? "true" : "false") << ",\"vx\":" << h.vx << ",\"vy\":" << h.vy
                          << ",\"vz\":" << h.vz << ",\"ms\":" << h.ms << ",\"damage\":" << h.damage << ",\"t\":" << now << "}\n";
                if (h.by == self && h.kind != power::BodyKind::player && i->move != power::Move::beam) waiting_.push_back({h, now});
            }
        }
    }
    void tick(Id sinceStart, Id now, const Pose &self, NpcEntities &npcs, const Send &send) {
        for (std::size_t k = 0; k < waiting_.size();) {  // this client may be told of its role a moment later
            const auto &[h, told] = waiting_[k];
            if (npcs.launch(h.entity, h.vx, h.vy, h.vz) || (cars_ && cars_->launchCar(h.entity, h.vx, h.vy, h.vz)) || now - told > 2000) waiting_.erase(waiting_.begin() + std::ptrdiff_t(k));
            else ++k;
        }
        if (down_) {  // ahead of its own feet, and it falls from there
            const auto way = power::along(self.heading, 0);
            const float far_ = power::putDistance(1.f, 2.4f, 0);
            const Pose ahead{self.x + way.x * far_, self.y + way.y * far_, self.heading, self.z + 2.1f};
            npcs.carry(down_, ahead);
            (void)npcs.launch(down_, 0, 0, 0);
            if (cars_ && cars_->carryCar(down_, ahead)) (void)cars_->launchCar(down_, 0, 0, 0);
            down_ = 0;
        }
        if (held_) {
            const Pose over{self.x, self.y, self.heading, self.z + 2.1f};
            npcs.carry(held_, over);
            if (cars_) (void)cars_->carryCar(held_, over);
        }
        while (next_ < steps_.size() && sinceStart >= steps_[next_].at) {
            const auto [at, move, car, home, own] = steps_[next_++];
            if (home) { goal_ = 0; continue; }
            if (move == power::Move::beam) {
                beamUntil_ = now + beamForMs;
                std::cout << "{\"event\":\"beam_begun\",\"entity\":" << goal_ << ",\"t\":" << now << "}\n";
                continue;
            }
            if (move == power::Move::none) {
                float best = 1e9f;
                goal_ = 0;
                if (own && cars_) {
                    for (const auto &[id, c] : cars_->carsShown())
                        if (const float d = std::hypot(c.pose.x - self.x, c.pose.y - self.y); d < best) best = d, goal_ = id;
                } else for (const auto &[id, n] : npcs.all())
                    if (const float d = std::hypot(n.pose.x - self.x, n.pose.y - self.y); d < best && n.vehicle == car && n.kind != entityAdoptedPed && n.state != npcb::dead) best = d, goal_ = id;
                std::cout << "{\"event\":\"move_target\",\"entity\":" << goal_ << ",\"distance\":" << best << ",\"car\":" << (car ? "true" : "false") << "}\n";
                continue;
            }
            power::MoveUse u;
            u.move = move;
            u.serial = std::uint32_t(next_);
            u.x = self.x, u.y = self.y, u.z = self.z, u.yaw = self.heading;
            if (move == power::Move::punch || move == power::Move::lift) {
                u.entity = goal_;
                if (const auto p = goal(npcs)) u.yaw = std::atan2(p->x - self.x, p->y - self.y) * 57.29578f;
                goal_ = 0;
            }
            send(power::moveCommand(u));
        }
        if (now < nextTrace_) return;
        nextTrace_ = now + 50;
        for (const Id id : watched_)
            if (const auto it = npcs.all().find(id); it != npcs.all().end())
                std::cout << "{\"event\":\"body_track\",\"entity\":" << id << ",\"t\":" << now << ",\"x\":" << it->second.pose.x << ",\"y\":" << it->second.pose.y << ",\"z\":"
                          << it->second.pose.z << ",\"owner\":" << (it->second.owner ? "true" : "false") << "}\n";
            else if (const auto p = where(id, npcs))
                std::cout << "{\"event\":\"body_track\",\"entity\":" << id << ",\"t\":" << now << ",\"x\":" << p->x << ",\"y\":" << p->y << ",\"z\":" << p->z
                          << ",\"owner\":" << (cars_->controlsCar(id) ? "true" : "false") << "}\n";
    }

  private:
    struct Step { Id at{}; power::Move move{}; bool car{}, home{}, own{}; };
    MarkerAdapter *cars_{};
    std::vector<Step> steps_;
    std::size_t next_{};
    Id held_{}, down_{}, nextTrace_{}, goal_{}, beamUntil_{};
    std::optional<Pose> home_;
    std::set<Id> watched_;
    std::vector<std::pair<power::MoveHit, Id>> waiting_;
};

}  // namespace sixm::client
