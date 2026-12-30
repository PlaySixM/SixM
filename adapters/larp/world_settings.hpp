#pragma once
#include "../../shared/types.hpp"
#include "snow.hpp"
#include <algorithm>
#include <cmath>
#include <string_view>
#include <type_traits>
#include <msix/runtime/sdk/json.hpp>

namespace sixm::larp {
// 0.2.43 weather cycle: the weathers the server may name (its [world.capabilities] weathers) and the game's weather type
// each sets ("am_" + the name). Every one is in the game's own data: the 32 AM_ base types of weather.xml's
// <WeatherTypes>, all loaded at run time (the type table dump
// of 7 Dec 2026; src/weather_types.inc). Hashed like the game's names (lower case).
inline constexpr std::string_view weatherNames[] = {
    "highpressure", "highpressure_cool", "clear", "clear_cool", "sunny", "scattered_clouds", "clouds", "mixed",
    "mixed_heavy", "overcast_light", "overcast_bright", "overcast", "haze", "haze_cool", "veryhaze", "misty",
    "patchymist", "fog", "veryfoggy", "seafog", "drizzle", "shower", "heavyshowera", "heavyshowerb",
    "rain", "heavyrain", "convection", "thunder", "thunder_lightning", "thunder_storm", "tropical_storm", "hurricane"};

// A failed native request can be retried without a new server revision. Only
// release persistent weather after this presenter has successfully requested it.
// 0.2.43: a change of weather while one is shown blends over the server's transition_s; the first weather a game gets
// (a joiner, a new presentation interval) and a retry are set at once.
class WeatherPresentation {
    uint32_t target_{};
    Id interval_{}, retryAt_{};
    float seconds_{};
    bool pending_{}, ownsSetting_{};

  public:
    template<class Write>
    void update(uint32_t target, Id interval, Id now, Write write, float transitionS = 0) {
        if (target != target_ || (target && interval != interval_)) {
            // Blend only from a weather this presenter shows, in the same interval, to another weather.
            seconds_ = ownsSetting_ && target_ && target && target != target_ && interval == interval_ ? transitionS : 0.f;
            target_ = target;
            interval_ = interval;
            retryAt_ = 0;
            pending_ = target != 0 || ownsSetting_;
        }
        if (!pending_ || now < retryAt_) return;
        if (write(target_, seconds_)) {
            ownsSetting_ = target_ != 0;
            pending_ = false;
        } else {
            seconds_ = 0;
            retryAt_ = now + 2000;
        }
    }
    /// SixM set the game's weather (or a write of it, or of its release, is still due): the leave routine waits for false.
    bool holding() const { return ownsSetting_ || pending_; }
};

struct WorldSettings {
    Id revision{}, received{};
    unsigned secondOfDay{};
    float rate{}, pedestrians{-1}, traffic{-1};
    uint32_t weatherHash{};  ///< the game's weather type (weatherNames), 0: the server names none
    // 0.2.43: the seconds a change of weather blends over (the snapshot's transition_s, at most maxTransitionS). In the
    // record's former tail padding: the layout of RemotePlacementV7/V8 is unchanged (static_assert below).
    // snow: a winter weather on top of weatherHash (snow.hpp, index + 1), 0 for none; the former `reserved`, always 0.
    uint16_t transitionS{}, snow{};
    static constexpr unsigned maxTransitionS = 600;
    static constexpr uint32_t hashName(std::string_view name) {
        uint32_t h=0;
        for(char c:name){h+=static_cast<unsigned char>(c);h+=h<<10;h^=h>>6;}
        h+=h<<3;h^=h>>11;return h+(h<<15);
    }
    /// The game's weather type the server's weather name sets ("rain" -> am_rain), 0 for a name the game has none of.
    static constexpr uint32_t weatherHashOf(std::string_view name) {
        for (auto n : weatherNames)
            if (n == name) {
                uint32_t h = 0;
                for (char c : std::string_view("am_")) { h += static_cast<unsigned char>(c); h += h << 10; h ^= h >> 6; }
                for (char c : n) { h += static_cast<unsigned char>(c); h += h << 10; h ^= h >> 6; }
                h += h << 3; h ^= h >> 11; return h + (h << 15);
            }
        return 0;
    }
    /// The server's name of a weather type hash ("" when none).
    static constexpr std::string_view weatherNameOf(uint32_t hash) {
        for (auto n : weatherNames)
            if (hash && weatherHashOf(n) == hash) return n;
        return {};
    }
    unsigned clockPollMs(int msPerGameMinute) const {
        if(msPerGameMinute<=0) return 250;
        const double difference=std::abs(60000./msPerGameMinute-rate);
        return unsigned(std::clamp(2000./std::max(1.,difference),100.,2000.));
    }
    /// 0.2.43: the game's clock is set to the server's only when it is off by more than half a real second of game
    /// time (3 game seconds at least): at time_scale 12 a 60 ms delivery delay alone is ~1 game second, and setting the
    /// clock on such noise made the sky step.
    bool clockOff(int observed, unsigned expected) const {
        const double tolerance = std::max(3.0, double(rate) * 0.5);
        return std::abs(std::remainder(double(observed) - double(expected), 86400.0)) > tolerance;
    }
    bool valid() const {
        auto density=[](float v){return v == -1 || (v >= 0 && v <= 1);};
        return revision && received && secondOfDay < 86400 && rate >= 0 && rate <= 120 &&
               density(pedestrians) && density(traffic) && transitionS <= maxTransitionS &&
               (!weatherHash || !weatherNameOf(weatherHash).empty()) &&
               (!snow || (weatherHash && snow <= snow::lookCount));
    }
    unsigned timeAt(Id now) const {
        return (secondOfDay + Id(double(now-received)*rate/1000.0)) % 86400;
    }
};
static_assert(sizeof(WorldSettings) == 40 && std::is_trivially_copyable_v<WorldSettings>,
              "WorldSettings is part of RemotePlacementV7/V8: keep its layout");
inline bool acceptWorldSettings(std::string_view text, Id now, WorldSettings &out) {
    namespace json=msix::rt::json;
    json::Value msg;
    json::ParseError error;
    if (!json::parse(text,msg,error)) return false;
    auto eq=[&](const char* key,const char* expected){
        auto* v=msg.find(key); return v && v->is_string() && v->string()==expected;
    };
    auto* script=msg.find("script");
    if (!eq("t","event") || !eq("name","world.state") || !script || !script->is_bool() || script->boolean()) return false;
    auto* data=msg.find("data");
    if (!data) return false;
    auto* rev=data->find("revision"); auto* clock=data->find("clock"); auto* densities=data->find("density");
    if (!rev || !rev->is_integer() || rev->number()<1 || rev->number()>9007199254740991.0 ||
        Id(rev->number()) <= out.revision || !clock || !densities || !densities->is_object()) return false;
    auto integer=[&](const char* k,int max){
        auto v=clock->find(k);
        return v && v->is_integer() && v->number()>=0 && v->number()<=max ? int(v->number()) : -1;
    };
    const int h=integer("hour",23), m=integer("minute",59), s=integer("second",59);
    auto* scale=clock->find("time_scale"); auto* frozen=clock->find("frozen");
    if (h<0 || m<0 || s<0 || !scale || !scale->is_number() || !frozen || !frozen->is_bool()) return false;
    auto multiplier=[&](const char* k){
        auto v=densities->find(k);
        if (!v) return -1.f;
        return v->is_number() && v->number()>=0 && v->number()<=1 ? float(v->number()) : -2.f;
    };
    WorldSettings next{Id(rev->number()),now,unsigned(h*3600+m*60+s),
        frozen->boolean() ? 0.f : float(scale->number()),multiplier("pedestrians"),multiplier("traffic")};
    // 0.2.43: any weather the game has (weatherNames), with the blend the server chose (it was 0 only: a cycle's 60 s
    // blend made every game drop the weather). A name the game has none of leaves the game's own weather.
    auto* weather=data->find("weather");
    auto* transition=data->find("transition_s");
    if (weather && weather->is_string() && transition && transition->is_integer() && transition->number()>=0) {
        next.snow=uint16_t(snow::find(weather->string()));
        const auto* winter=snow::look(next.snow);
        next.weatherHash=WorldSettings::weatherHashOf(winter ? winter->base : std::string_view(weather->string()));
        next.transitionS=uint16_t(std::min<double>(transition->number(),WorldSettings::maxTransitionS));
    }
    if (!next.valid()) return false;
    out=next;
    return true;
}
}
