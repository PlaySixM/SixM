#pragma once
#include <cmath>
#include "shared/types.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <algorithm>
#include <charconv>
#include <map>

namespace sixm {
struct VehicleTrack {
    Id generation{}, start{}, duration{};
    std::string world;
    Pose from{}, to{};
    Pose at(Id now) const {
        if (!duration || now >= start + duration) return to;
        return interpolatePose(from, to, now > start ? float(now-start)/float(duration) : 0.f);
    }
};

// Reliable server notices are ordered within one session. Never carry tracks between sessions.
class VehicleTracks {
    std::map<std::string, VehicleTrack> tracks_;
public:
    const auto &visible() const { return tracks_; }
    void apply(std::string_view wire, Id now) {
        namespace json = msix::rt::json;
        json::Value msg;
        json::ParseError error;
        if (!json::parse(wire, msg, error)) return;
        auto str=[](const json::Value &v, const char* key) -> std::string {
            auto p=v.find(key); return p && p->is_string() ? p->string() : std::string{};
        };
        auto script=msg.find("script"), data=msg.find("data");
        if (str(msg,"t")!="event" || !script || !script->is_bool() || script->boolean() || !data || !data->is_object()) return;
        const auto name=str(msg,"name");
        if (name!="vehicle.state" && name!="vehicle.removed") return;
        const auto id=str(*data,"vehicle_id");
        if(id.empty() || id.size()>128) return;
        if(name=="vehicle.removed"){tracks_.erase(id); return;}
        const auto encoded=str(*data,"generation");
        Id gen{};
        auto parsed=std::from_chars(encoded.data(),encoded.data()+encoded.size(),gen);
        if (!gen || parsed.ec!=std::errc{} || parsed.ptr!=encoded.data()+encoded.size()) return;
        Pose pose;
        const auto number=[&](const char* key,float limit,float &out){
            auto v=data->find(key);
            if(!v || !v->is_number() || !(std::abs(v->number())<=limit)) return false;
            out=static_cast<float>(v->number()); return true;
        };
        float interval{};
        // Any finite heading, as (-180, 180] (final review: a heading past 360 dropped the whole update, silently).
        if (!number("x",1e9f,pose.x) || !number("y",1e9f,pose.y) || !number("z",1e9f,pose.z) ||
            !number("heading",1e9f,pose.heading) || !number("stream_interval_ms",1000,interval) || interval<1) return;
        pose.heading=static_cast<float>(std::remainder(double(pose.heading),360.0));
        if (pose.heading<=-180.f) pose.heading+=360.f;
        auto world=str(*data,"world");
        if(!tracks_.contains(id) && tracks_.size()>=4096) return;
        auto &track=tracks_[id];
        if(gen<track.generation) return;
        const bool same=gen==track.generation && world==track.world;
        if (same && track.to.x==pose.x && track.to.y==pose.y && track.to.z==pose.z && track.to.heading==pose.heading) return;
        const auto start=same ? track.at(now) : pose;
        track={gen,now,same ? Id(interval) : 0,std::move(world),start,pose};
    }
};
}
