#pragma once
// Whether a game got through a start with SixM's own models (client/own_models.hpp). Each list the launcher built has its
// file beside them, "<key> <n>", which counts the start as one that ended early. This takes it away once the game has run for
// a minute, puts it back while something of that list is used for the first time, and takes it away again. The hoverbike's
// and the arena's count for themselves. No game calls here: the time comes from outside.
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::larp::stream {

class OwnFate {
  public:
    static constexpr std::uint64_t fineMs = 60000;
    static constexpr std::string_view hoverbike = "models", arena = "arena";

    /// `session`: the folder this game took over; `own`: where the built files are.
    void claim(const std::filesystem::path &session, const std::filesystem::path &own) {
        std::vector<std::string> names;
        std::ifstream in(session / "lists.txt");
        for (std::string n; in >> n && names.size() < 8;)
            if (n.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == std::string::npos) names.push_back(n);
        if (names.empty()) names.emplace_back(hoverbike);
        for (const auto &n : names) {
            List l{n, own / (n == hoverbike ? "tries.txt" : "tries-" + n + ".txt")};
            std::ifstream file(l.file);
            std::getline(file, l.text);
            if (!l.text.empty()) lists_.push_back(std::move(l));
        }
    }
    bool any() const { return !lists_.empty(); }
    void tick(std::uint64_t now) {
        for (auto &l : lists_) {
            if (!l.noted) continue;
            if (!l.until) l.until = now + fineMs;
            if (now < l.until) continue;
            std::error_code ec;
            std::filesystem::remove(l.file, ec);
            l.noted = false;
        }
    }
    void watch(std::uint64_t now, unsigned ms, std::string_view list) {
        for (auto &l : lists_) {
            if (l.name != list) continue;
            if (!l.noted) {
                std::ofstream(l.file, std::ios::trunc) << l.text << "\n";
                l.noted = true;
            }
            l.until = std::max(l.until ? l.until : now + fineMs, now + ms);
        }
    }

  private:
    struct List {
        std::string name;
        std::filesystem::path file;
        std::string text{};
        std::uint64_t until{};
        bool noted{true};
    };
    std::vector<List> lists_;
};

} // namespace sixm::larp::stream
