#pragma once
// SixM text wrapping (0.2.41).
// One helper for every box SixM draws text into itself: the game-drawn notification feed and objective
// (adapters/larp/presenter_text.hpp), the session card (adapters/larp/native_hud.hpp) and the SixM Menu's notifications
// (adapters/menu/menu_notices.hpp). The CEF chat page wraps in the browser (same rules, in CSS).
//
// Rules: lines break at spaces, by measured width (the caller's measure, so the drawing font decides, not a character
// count); a word wider than a line is cut between characters; continuation lines can be indented; at most maxLines
// lines, the last ending in "..." when text was left out. ~x~ colour codes (shared/text_markup.hpp) take no width, are
// never cut, and a continuation line starts with the colour in effect, so a coloured word keeps its colour on the next
// line. A line break in the text starts a new line.
//
// measure(std::string_view plain) returns the width of text without colour codes, in the caller's units. Plain C++17
// (the SixM Menu builds with it), no Windows; unit-tested in chat-tests (suite wrap) with a stand-in measure.
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::wrap {

struct Options {
    float maxWidth = 0;           ///< the first line's width; <= 0: no limit
    float indent = 0;             ///< continuation lines are this much narrower (the caller draws them indented)
    std::size_t maxLines = 0;     ///< 0: no limit
    std::string_view ellipsis = "...";
};

namespace detail {
inline bool isCode(std::string_view s, std::size_t i) { return i + 2 < s.size() && s[i] == '~' && s[i + 2] == '~'; }
/// Bytes of the unit at i: a colour code (3) or one UTF-8 character (1-4; a broken byte is 1).
inline std::size_t unitLen(std::string_view s, std::size_t i) {
    if (isCode(s, i)) return 3;
    const unsigned char c = static_cast<unsigned char>(s[i]);
    std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
    if (i + n > s.size()) n = 1;
    for (std::size_t k = 1; k < n; ++k)
        if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return 1;
    return n;
}
inline std::string plain(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        if (isCode(s, i)) {
            i += 3;
            continue;
        }
        out += s[i++];
    }
    return out;
}
/// The colour in effect after s, starting from `colour` ('s' normal, 'y', 'b', 'r', 'g'), as shared/text_markup.hpp reads it.
inline char colourAfter(std::string_view s, char colour) {
    for (std::size_t i = 0; i < s.size();)
        if (isCode(s, i)) {
            const char c = s[i + 1];
            colour = (c == 'y' || c == 'b' || c == 'r' || c == 'g') ? c : 's';
            i += 3;
        } else {
            ++i;
        }
    return colour;
}
}  // namespace detail

/// `text` as lines no wider than the options allow (see the rules above). Empty text: no lines.
template <class Measure> std::vector<std::string> lines(std::string_view text, const Options &o, Measure &&measure) {
    using namespace detail;
    std::vector<std::string> out;
    const auto width = [&](std::string_view s) { return measure(std::string_view(plain(s))); };
    const auto room = [&](std::size_t lineNo) { return o.maxWidth <= 0 ? 0.f : (lineNo ? o.maxWidth - o.indent : o.maxWidth); };
    const auto fits = [&](std::string_view s, std::size_t lineNo) { return o.maxWidth <= 0 || width(s) <= room(lineNo); };
    char colour = 's';  // in effect at the start of the line being built
    std::string line;   // without the colour prefix
    bool lineHasWord = false;
    bool truncated = false;
    const auto prefix = [&](char c) { return c == 's' ? std::string() : std::string("~") + c + "~"; };
    const auto push = [&]() {
        out.push_back(prefix(colour) + line);
        colour = colourAfter(line, colour);
        line.clear();
        lineHasWord = false;
    };
    const auto lastLine = [&] { return o.maxLines && out.size() + 1 >= o.maxLines; };  // building the last allowed line

    std::size_t i = 0;
    while (i < text.size() && !truncated) {
        if (text[i] == '\n') {  // a line break in the text
            if (lastLine()) truncated = true;
            else push();
            ++i;
            continue;
        }
        if (text[i] == ' ' || text[i] == '\r' || text[i] == '\t') {
            ++i;
            continue;
        }
        std::size_t end = i;  // the next word
        while (end < text.size() && text[end] != ' ' && text[end] != '\n' && text[end] != '\r' && text[end] != '\t') end += unitLen(text, end);
        std::string_view word = text.substr(i, end - i);
        i = end;
        // After the words on this line, or on a new one.
        if (lineHasWord) {
            std::string joined = line + " " + std::string(word);
            if (fits(prefix(colour) + joined, out.size())) {
                line = std::move(joined);
                continue;
            }
            if (lastLine()) {
                truncated = true;
                break;
            }
            push();
        }
        // The word starts a line: cut between characters while it is wider than a line.
        while (!word.empty()) {
            if (fits(prefix(colour) + std::string(word), out.size())) {
                line = std::string(word);
                lineHasWord = true;
                break;
            }
            std::size_t take = 0;  // the longest head that fits, at least one character
            for (std::size_t k = 0; k < word.size();) {
                const std::size_t n = unitLen(word, k);
                if (take && !fits(prefix(colour) + std::string(word.substr(0, k + n)), out.size())) break;
                k += n;
                take = k;
            }
            line = std::string(word.substr(0, take));
            lineHasWord = true;
            word.remove_prefix(take);
            if (word.empty()) break;
            if (lastLine()) {
                truncated = true;
                break;
            }
            push();
        }
    }
    if (lineHasWord || !line.empty()) push();
    // Anything left after the last allowed line: the last line ends in the ellipsis, cut to make room.
    if (truncated && !out.empty()) {
        std::string &last = out.back();
        const std::size_t lineNo = out.size() - 1;
        const std::string ell(o.ellipsis);
        while (!last.empty() && o.maxWidth > 0 && !fits(last + ell, lineNo)) {
            std::size_t k = 0, prev = 0;  // drop the last unit (a whole colour code or character)
            while (k < last.size()) {
                prev = k;
                k += unitLen(last, k);
            }
            last.resize(prev);
            while (!last.empty() && last.back() == ' ') last.pop_back();
        }
        last += ell;
    }
    return out;
}

}  // namespace sixm::wrap
