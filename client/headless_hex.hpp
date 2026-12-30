#pragma once
// The hexlord's powers for a client without a game (tests/powers-e2e.py): a scripted list of requests, and one line for
// everything the server tells. Not used with a game.
//   --hex-trial "9000:bolt@person,12000:ward,15000:cage@person,20000:gate@60,26000:storm@person"   (ms after the start)
// @person, @car: the nearest one this client is shown; @player: the nearest other player; @ward: the one who has a ward up; @<metres>: the ground that far north of it.
// "flood" sends 200 requests and 20 malformed ones at once.
#include "client/hex_link.hpp"
#include "client/npc_entities.hpp"
#include "adapters/mock/marker.hpp"
#include <algorithm>
#include <functional>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace sixm::client {

class HeadlessHex {
  public:
    using Send = std::function<void(const std::string &)>;
    void script(const std::string &spec) {
        std::istringstream in(spec);
        for (std::string part; std::getline(in, part, ',');) {
            const auto colon = part.find(':'), at = part.find('@');
            const std::string name = colon == std::string::npos ? "" : part.substr(colon + 1, at == std::string::npos ? at : at - colon - 1);
            const auto known = std::find(hex::spellNames.begin() + 1, hex::spellNames.end(), name);
            if (part.find_first_not_of("0123456789") != colon || (known == hex::spellNames.end() && name != "flood"))
                throw std::runtime_error("--hex-trial is \"<ms>:<bolt|ward|cage|gate|storm|banish|struck|flood>[@person|car|player|ward|<metres>],...\"");
            steps_.push_back({Id(std::stoul(part)), name == "flood" ? hex::Spell::none : hex::Spell(known - hex::spellNames.begin()), at == std::string::npos ? "" : part.substr(at + 1)});
        }
    }
    void heard(const HexNotice &n, Id self, Id now) {
        const auto open = [&](const char *event, std::uint64_t actor) -> std::ostream & {
            return std::cout << "{\"event\":\"" << event << "\",\"t\":" << now << ",\"by\":" << actor << ",\"mine\":" << (actor == self ? "true" : "false");
        };
        if (const auto *b = std::get_if<hex::Bolt>(&n)) {
            open("hex_bolt", b->actor) << ",\"id\":" << b->id << ",\"storm\":" << b->storm << ",\"serial\":" << b->serial << ",\"glow\":" << b->glow << ",\"x\":" << b->x << ",\"y\":" << b->y
                                       << ",\"z\":" << b->z << ",\"hits\":[";
            for (const auto &h : b->hits)
                std::cout << (&h == b->hits.data() ? "" : ",") << "{\"entity\":" << h.entity << ",\"kind\":" << unsigned(h.kind) << ",\"mine\":" << (h.by == self ? "true" : "false")
                          << ",\"pusher\":" << h.by << ",\"damage\":" << h.damage << ",\"ms\":" << h.ms << "}";
            std::cout << "]}\n";
        } else if (const auto *s = std::get_if<hex::Shown>(&n)) {
            open("hex_show", s->actor) << ",\"id\":" << s->id << ",\"kind\":" << unsigned(s->kind) << ",\"glow\":" << s->glow << ",\"since_ms\":" << s->sinceMs << ",\"left_ms\":" << s->leftMs
                                       << ",\"x\":" << s->x << ",\"y\":" << s->y << ",\"tx\":" << s->tx << ",\"ty\":" << s->ty << ",\"share\":" << s->share << ",\"members\":[";
            for (const auto &m : s->members) std::cout << (&m == s->members.data() ? "" : ",") << m;
            std::cout << "]}\n";
            if (s->kind == hex::Shown::ward && s->actor != self) warded_ = s->actor;
            if (s->kind == hex::Shown::gate && s->actor == self && !stepAt_) stepAt_ = now + hex::gateStepMs, stepTo_ = Pose{s->tx, s->ty, s->yaw, s->tz};
        } else if (const auto *e = std::get_if<hex::Ended>(&n)) {
            open("hex_end", e->actor) << ",\"id\":" << e->id << ",\"kind\":" << unsigned(e->kind) << ",\"how\":" << unsigned(e->how) << "}\n";
        } else if (const auto *k = std::get_if<hex::Struck>(&n)) {
            open("hex_struck", k->actor) << ",\"id\":" << k->id << ",\"share\":" << k->share << "}\n";
        } else if (const auto *r = std::get_if<hex::Refused>(&n)) {
            open("hex_refused", self) << ",\"serial\":" << r->serial << ",\"why\":\"" << r->why << "\",\"left_ms\":" << r->leftMs << "}\n";
        } else if (const auto *o = std::get_if<hex::Own>(&n)) {
            open("hex_own", self) << ",\"energy\":" << o->energy << "}\n";
        }
    }
    void tick(Id sinceStart, Id now, const Pose &self, Id selfEntity, const NpcEntities *npcs, MarkerAdapter &body, const Send &send) {
        if (stepAt_ && now >= stepAt_) {
            stepAt_ = 0;
            body.trialStep(stepTo_);
            std::cout << "{\"event\":\"hex_stepped\",\"t\":" << now << ",\"x\":" << stepTo_.x << ",\"y\":" << stepTo_.y << "}\n";
        }
        while (next_ < steps_.size() && sinceStart >= steps_[next_].at) {
            const auto &s = steps_[next_++];
            hex::Ask a;
            a.spell = s.spell, a.serial = std::uint32_t(next_);
            a.x = self.x, a.y = self.y, a.z = self.z;
            a.tx = self.x, a.ty = self.y, a.tz = self.z;
            std::uint64_t entity = 0;
            if (s.where == "person" || s.where == "car") {
                float best = 1e9f;
                if (npcs)
                    for (const auto &[id, n] : npcs->all())
                        if (const float d = std::hypot(n.pose.x - self.x, n.pose.y - self.y); d < best && n.vehicle == (s.where == "car") && n.kind != entityAdoptedPed && n.state != npcb::dead)
                            best = d, entity = id, a.tx = n.pose.x, a.ty = n.pose.y, a.tz = n.pose.z;
            } else if (s.where == "player" || s.where == "ward") {
                float best = 1e9f;
                for (const auto &[id, p] : body.playersShown())
                    if (const float d = std::hypot(p.x - self.x, p.y - self.y); id != selfEntity && d < best && (s.where == "player" || id == warded_)) best = d, a.tx = p.x, a.ty = p.y, a.tz = p.z;
            } else if (!s.where.empty()) a.ty += std::stof(s.where);
            const float dx = a.tx - a.x, dy = a.ty - a.y;
            a.yaw = std::atan2(dx, dy) * 57.29578f, a.pitch = std::atan2(a.tz - a.z, std::hypot(dx, dy)) * 57.29578f;
            if (s.spell == hex::Spell::struck) a.amount = 60;
            if (s.spell == hex::Spell::none) {
                a.spell = hex::Spell::bolt;
                for (int i = 0; i < 200; ++i) send(hex::askCommand(a));
                for (int i = 0; i < 20; ++i) send(i % 2 ? "hex-use 1 1 nan 0 0 0 0 0 0 0 0" : "hex-use 99 -1 x");
                continue;
            }
            std::cout << "{\"event\":\"hex_ask\",\"t\":" << now << ",\"spell\":\"" << hex::spellNames[std::size_t(s.spell)] << "\",\"serial\":" << a.serial << ",\"entity\":" << entity
                      << ",\"distance\":" << std::hypot(dx, dy) << "}\n";
            send(hex::askCommand(a));
        }
    }

  private:
    struct Step { Id at{}; hex::Spell spell{}; std::string where; };
    std::vector<Step> steps_;
    std::size_t next_{};
    Id stepAt_{}, warded_{};
    Pose stepTo_{};
};

}  // namespace sixm::client
