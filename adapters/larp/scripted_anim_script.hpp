#pragma once
// The lines of the in-game animation test file (scripted_anim_host.inl): "play", "stop", "exists", "wait", "ragdoll", "fly".
// Pure, tested in tests/scripted_anim.cpp.
#include "scripted_anim.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <string>
#include <vector>

namespace sixm::larp::anim {

/// "fly": up, the time asked for in the air, down on the same spot. The body is placed and turned every frame.
struct FlyTest {
    float pitch{-80}, roll{}, up{3}, mps{};  ///< degrees (below zero: forward onto the belly), metres, metres a second
    bool sky{}, gravity{}, degrees{};        ///< TASK_SKY_DIVE as well; leave gravity on; the rotation native in degrees
    std::uint32_t ms{5000};                  ///< in the air, without the way up and down
    static constexpr std::uint32_t edgeMs = 800;
    std::uint32_t total() const { return ms + 2 * edgeMs; }
    struct At { float x{}, y{}, z{}, turn{}, share{}; };  ///< from the start: metres, radians to the left; share of pitch and roll
    /// `heading`: the start's, radians counter-clockwise from +Y. With a speed it flies one circle and is back where it began.
    At at(std::uint32_t t, float heading) const {
        const auto ease = [](float v) { v = std::clamp(v, 0.f, 1.f); return v * v * (3 - 2 * v); };
        At a;
        a.share = t < edgeMs ? ease(float(t) / edgeMs) : ease(float(total() - std::min(t, total())) / edgeMs);
        a.z = up * a.share;
        if (mps > 0 && ms) {
            const float whole = 2 * std::numbers::pi_v<float>, seconds = float(ms) / 1000.f, radius = mps * seconds / whole;
            a.turn = whole * std::clamp((float(t) - float(edgeMs)) / float(ms), 0.f, 1.f);
            a.x = radius * (std::cos(heading + a.turn) - std::cos(heading));
            a.y = radius * (std::sin(heading + a.turn) - std::sin(heading));
        }
        return a;
    }
};

struct TestCommand {
    enum class Kind : std::uint8_t { play, stop, exists, wait, ragdoll, fly } kind{Kind::wait};
    FlyTest fly{};
    Clip clip{};
    RagdollParams ragdoll{};
    std::uint32_t ms{};  ///< wait: how long; play: stopped after this long at the latest
    std::string text;    ///< the line, for the log
};

/// A name, or its hash as 0x........; 0: neither.
inline std::uint32_t hashOf(const std::string &word) {
    if (word.size() > 2 && word[0] == '0' && (word[1] == 'x' || word[1] == 'X')) {
        char *end{};
        const auto v = std::strtoull(word.c_str() + 2, &end, 16);
        return *end || v > 0xFFFFFFFFull ? 0u : std::uint32_t(v);
    }
    return word.empty() ? 0u : joaat(word);
}

/// An empty file plays the clip that was seen playing on this build. A bad line: `error` names it and nothing runs.
inline std::vector<TestCommand> parseTest(const std::string &file, std::string &error) {
    constexpr std::size_t most = 64;
    std::vector<TestCommand> out;
    error.clear();
    for (std::size_t at = 0; at < file.size();) {
        const std::size_t eol = std::min(file.find('\n', at), file.size());
        std::string line = file.substr(at, eol - at);
        at = eol + 1;
        if (const auto hash = line.find('#'); hash != std::string::npos) line.resize(hash);
        std::vector<std::string> w;
        for (std::size_t i = 0; i < line.size();) {
            const auto from = line.find_first_not_of(" \t\r", i);
            if (from == std::string::npos) break;
            const auto to = std::min(line.find_first_of(" \t\r", from), line.size());
            w.push_back(line.substr(from, to - from));
            i = to;
        }
        if (w.empty()) continue;
        TestCommand c;
        for (const auto &x : w) c.text += (c.text.empty() ? "" : " ") + x;
        const auto number = [](const std::string &s, double lo, double hi, double &v) {
            char *end{};
            v = std::strtod(s.c_str(), &end);
            return !s.empty() && !*end && std::isfinite(v) && v >= lo && v <= hi;
        };
        double v{}, v2{};
        bool good = true;
        if (w[0] == "stop" && w.size() == 1) {
            c.kind = TestCommand::Kind::stop;
        } else if (w[0] == "wait" && w.size() == 2 && number(w[1], 0, 60000, v)) {
            c.kind = TestCommand::Kind::wait;
            c.ms = std::uint32_t(v);
        } else if (w[0] == "exists" && w.size() == 2 && (c.clip.dict = hashOf(w[1])) != 0) {
            c.kind = TestCommand::Kind::exists;
        } else if (w[0] == "ragdoll" && w.size() == 4 && (c.ragdoll.kind = hashOf(w[1])) != 0 && number(w[2], 0, 5000, v) && number(w[3], v, 10000, v2)) {
            c.kind = TestCommand::Kind::ragdoll;
            c.ragdoll.minMs = std::int32_t(v);
            c.ragdoll.maxMs = std::int32_t(v2);
        } else if (w[0] == "fly") {
            c.kind = TestCommand::Kind::fly;
            for (std::size_t i = 1; good && i < w.size(); ++i) {
                const auto eq = w[i].find('=');
                const std::string key = w[i].substr(0, eq), value = eq == std::string::npos ? "" : w[i].substr(eq + 1);
                const bool bit = value == "0" || value == "1", on = value == "1";
                if (key == "rot" && number(value, -180, 180, v)) c.fly.pitch = float(v);
                else if (key == "roll" && number(value, -180, 180, v)) c.fly.roll = float(v);
                else if (key == "up" && number(value, 0, 30, v)) c.fly.up = float(v);
                else if (key == "mps" && number(value, 0, 40, v)) c.fly.mps = float(v);
                else if (key == "for" && number(value, 500, 30000, v)) c.fly.ms = std::uint32_t(v);
                else if (key == "sky" && bit) c.fly.sky = on;
                else if (key == "gravity" && bit) c.fly.gravity = on;
                else if (key == "deg" && bit) c.fly.degrees = on;
                else good = false;
            }
        } else if (w[0] == "play" && w.size() >= 3 && (c.clip.dict = hashOf(w[1])) != 0 && (c.clip.clip = hashOf(w[2])) != 0) {
            c.kind = TestCommand::Kind::play;
            c.ms = 10000;
            for (std::size_t i = 3; good && i < w.size(); ++i) {
                const auto eq = w[i].find('=');
                const std::string key = w[i].substr(0, eq), value = eq == std::string::npos ? "" : w[i].substr(eq + 1);
                const auto bit = [&](std::uint64_t f) {
                    if (value != "0" && value != "1") return false;
                    c.clip.flags = value == "1" ? c.clip.flags | f : c.clip.flags & ~f;
                    return true;
                };
                const auto raw = [&](std::uint64_t &field) {
                    char *end{};
                    field = std::strtoull(value.c_str(), &end, 0);
                    return !value.empty() && !*end;
                };
                if (key == "loop") good = bit(flag::loop);
                else if (key == "hold") good = bit(flag::holdLastFrame);
                else if (key == "upper") good = bit(flag::upperBody);
                else if (key == "move") good = bit(flag::secondary);
                else if (key == "flags") good = raw(c.clip.flags);
                else if (key == "flags2") good = raw(c.clip.flags2);
                else if (key == "ik") good = raw(c.clip.ikFlags);
                else if (key == "clear") good = value == "0" || value == "1", c.clip.clearTasks = value == "1";
                else if (key == "rate" && number(value, .1, 4, v)) c.clip.rate = float(v);
                else if (key == "phase" && number(value, 0, 1, v)) c.clip.startPhase = float(v);
                else if (key == "in" && number(value, 0, 2, v)) c.clip.blendIn = float(v);
                else if (key == "out" && number(value, 0, 2, v)) c.clip.blendOut = float(v);
                else if (key == "ms" && number(value, 1, 60000, v)) c.clip.durationMs = std::int32_t(v);
                else if (key == "for" && number(value, 1, 60000, v)) c.ms = std::uint32_t(v);
                else good = false;
            }
        } else {
            good = false;
        }
        if (!good || out.size() >= most) {
            error = good ? "more than 64 lines" : "not understood: " + c.text;
            return {};
        }
        out.push_back(std::move(c));
    }
    if (out.empty()) return parseTest("play gameplay@ai_getup@player@enter@to_skydive from_back_01\n", error);
    return out;
}

}  // namespace sixm::larp::anim
