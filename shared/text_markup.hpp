#pragma once
// SixM Online player text with colour-coded words, in the style players know from GTA mission text:
//   ~y~ places and objectives   ~b~ friendly, yours, RP and rank   ~r~ danger and warnings
//   ~g~ money and pickups       ~w~ / ~s~ back to the normal colour
//   ~o~ orange  ~p~ pink  ~v~ purple  ~c~ cyan  ~m~ grey: a server's own chat colours (chatColour)
// Any other ~x~ is dropped. Plain text needs no markup. The game-side presenter colours the spans; the
// CEF HUD and logs strip the codes (stripMarkup). No dependencies, unit-tested in core-tests.
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace sixm {

struct TextSpan {
    std::string text;
    char colour = 's';  ///< 's' normal or one of markupColours
};

inline constexpr std::string_view markupColours = "ybrgopvcm";

/// A server's word for a colour ("yellow") as its markup letter; 0: none, or a word this game does not know.
inline char chatColour(std::string_view word) {
    constexpr struct { std::string_view word; char letter; } known[] = {
        {"white", 's'}, {"yellow", 'y'}, {"blue", 'b'}, {"red", 'r'}, {"green", 'g'}, {"orange", 'o'},
        {"pink", 'p'}, {"purple", 'v'}, {"cyan", 'c'}, {"grey", 'm'}, {"gray", 'm'}};
    for (const auto &k : known)
        if (k.word == word) return k.letter;
    return 0;
}

inline std::vector<TextSpan> parseMarkup(std::string_view in) {
    std::vector<TextSpan> out;
    char colour = 's';
    std::string run;
    auto flush = [&] {
        if (!run.empty()) out.push_back({run, colour});
        run.clear();
    };
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '~' && i + 2 < in.size() && in[i + 2] == '~') {
            const char c = in[i + 1];
            flush();
            colour = markupColours.find(c) != std::string_view::npos ? c : 's';
            i += 2;
            continue;
        }
        run += in[i];
    }
    flush();
    return out;
}

inline std::string stripMarkup(std::string_view in) {
    std::string out;
    for (const auto &s : parseMarkup(in)) out += s.text;
    return out;
}

/// A status line's parts, which scripts set apart with two or more spaces ("Collect 2/4  7:12"), with a dot between them:
/// wrapping keeps one space only, and the numbers ran into each other.
inline std::string partedText(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto end = std::min(text.find_first_not_of(' ', i), text.size());
        if (end - i >= 2 && i && end < text.size()) out += " \xC2\xB7 ";
        else out.append(text.substr(i, end - i));
        i = end;
        while (i < text.size() && text[i] != ' ') out += text[i++];
    }
    return out;
}

}  // namespace sixm
