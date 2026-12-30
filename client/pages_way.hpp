#pragma once
// Pages that take the keyboard and the mouse but stay invisible (some AMD cards): F8 > Server Pages, which the game draws
// itself, ends with a row that shows pages the runtime's second way (ui_bridge/overlay_present.hpp) and back. The choice is
// kept in %LOCALAPPDATA%\SixM\pages.cfg.
#include "shared/service.hpp"
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace sixm::client {

struct PagesWay {
    static constexpr const char *row = "pages-second-way";  ///< travels like a page id (menuModelValid)
    static const char *title(bool second) {
        return second ? "Show pages the normal way again" : "Pages stay invisible? Show them another way";
    }
    static std::filesystem::path defaultFile() {
        if (const char *local = std::getenv("LOCALAPPDATA"); local && *local) return std::filesystem::path(local) / SIXM_SERVICE_FOLDER / "pages.cfg";
        return {};
    }
    static bool second(const std::filesystem::path &file) {
        std::ifstream in(file, std::ios::binary);
        std::string line;
        while (std::getline(in, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (line == "second_way = true") return true;
        }
        return false;
    }
    static bool keep(const std::filesystem::path &file, bool second) {
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(), ec);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << "# F8 > Server Pages, last row: show pages without the graphics card\nsecond_way = " << (second ? "true" : "false") << '\n';
        return bool(out.flush());
    }
};

/// One line per closed page for the log: pictures that came from it, frames given to Windows, input. Pictures and frames
/// without the player seeing anything mean the picture was lost behind Windows' own composition.
class PageReport {
  public:
    static constexpr int most = 20;
    struct Now { std::uint64_t ms{}, pictures{}, frames{}, input{}; };
    /// The line when the pages have just closed, "" otherwise.
    std::string update(bool open, const Now &n) {
        if (open && !open_) from_ = n;
        const bool closed = open_ && !open;
        open_ = open;
        if (!closed || said_ >= most) return {};
        ++said_;
        const auto since = [](std::uint64_t a, std::uint64_t b) { return std::to_string(a > b ? a - b : 0); };
        const auto tenths = n.ms > from_.ms ? (n.ms - from_.ms) / 100 : 0;
        return "page closed after " + std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " s: " +
               since(n.pictures, from_.pictures) + " pictures from it, " + since(n.frames, from_.frames) + " frames shown, " +
               since(n.input, from_.input) + " inputs";
    }

  private:
    Now from_{};
    bool open_{};
    int said_{};
};

} // namespace sixm::client
