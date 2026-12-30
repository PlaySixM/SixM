#pragma once
// Character names in the world's alphabets ([gameplay] character_names, docs/developers/ROLEPLAY.md). MSix takes any letters
// beyond ASCII as they come, emoji, invisible and right-to-left control characters too, and calls two names different when
// one byte is. These rules are SixM's, for new characters only: letters of one alphabet a name, nothing that cannot be
// seen, and no name that looks like one in use ("\u0410nna" in Cyrillic, "Ian" and "lan", "Jos\u00e9" and "Jose").
// Pure, no locale: tests/character_names_tests.cpp.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::names {

inline constexpr std::size_t maxCharacters = 24, maxBytes = 48;  ///< 24 letters of most alphabets, 16 Chinese or Japanese ones

/// The code points of valid UTF-8; nullopt for anything else.
inline std::optional<std::vector<std::uint32_t>> decode(std::string_view s) {
    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < s.size();) {
        const auto b = static_cast<unsigned char>(s[i]);
        const int n = b < 0x80 ? 1 : b >= 0xC2 && b < 0xE0 ? 2 : b >= 0xE0 && b < 0xF0 ? 3 : b >= 0xF0 && b < 0xF5 ? 4 : 0;
        if (!n || i + std::size_t(n) > s.size()) return std::nullopt;
        std::uint32_t c = n == 1 ? b : b & (0xFFu >> (n + 1));
        for (int k = 1; k < n; ++k) {
            const auto t = static_cast<unsigned char>(s[i + std::size_t(k)]);
            if ((t & 0xC0) != 0x80) return std::nullopt;
            c = c << 6 | (t & 0x3F);
        }
        if ((n == 3 && c < 0x800) || (n == 4 && (c < 0x10000 || c > 0x10FFFF)) || (c >= 0xD800 && c < 0xE000)) return std::nullopt;
        out.push_back(c);
        i += std::size_t(n);
    }
    return out;
}

enum class Script : std::uint8_t { none, latin, greek, cyrillic, armenian, hebrew, arabic, devanagari, thai, georgian, hangul, cjk };
struct Range {
    std::uint32_t first, last;
    Script script;
    bool mark;  ///< sits on the letter before it (an accent, a vowel sign)
};
inline constexpr Range ranges[] = {
    {'A', 'Z', Script::latin, false},          {'a', 'z', Script::latin, false},          {0xC0, 0xD6, Script::latin, false},
    {0xD8, 0xF6, Script::latin, false},        {0xF8, 0x1BF, Script::latin, false},       {0x1C4, 0x24F, Script::latin, false},
    {0x300, 0x33F, Script::latin, true},       {0x386, 0x386, Script::greek, false},      {0x388, 0x3FF, Script::greek, false},
    {0x400, 0x481, Script::cyrillic, false},   {0x48A, 0x52F, Script::cyrillic, false},   {0x531, 0x556, Script::armenian, false},
    {0x561, 0x587, Script::armenian, false},   {0x5D0, 0x5EA, Script::hebrew, false},     {0x620, 0x63F, Script::arabic, false},
    {0x641, 0x64A, Script::arabic, false},     {0x64B, 0x655, Script::arabic, true},      {0x66E, 0x66F, Script::arabic, false},
    {0x670, 0x670, Script::arabic, true},      {0x671, 0x6D3, Script::arabic, false},     {0x6D5, 0x6D5, Script::arabic, false},
    {0x750, 0x77F, Script::arabic, false},     {0x900, 0x903, Script::devanagari, true},  {0x904, 0x939, Script::devanagari, false},
    {0x93A, 0x94F, Script::devanagari, true},  {0x958, 0x961, Script::devanagari, false}, {0xE01, 0xE30, Script::thai, false},
    {0xE31, 0xE31, Script::thai, true},        {0xE32, 0xE33, Script::thai, false},       {0xE34, 0xE3A, Script::thai, true},
    {0xE40, 0xE46, Script::thai, false},       {0xE47, 0xE4E, Script::thai, true},        {0x10A0, 0x10FA, Script::georgian, false},
    {0x10FC, 0x10FF, Script::georgian, false}, {0x1C90, 0x1CBF, Script::georgian, false}, {0x1E00, 0x1EFF, Script::latin, false},
    {0x1F00, 0x1FBC, Script::greek, false},    {0x3005, 0x3005, Script::cjk, false},      {0x3041, 0x3096, Script::cjk, false},
    {0x30A1, 0x30FA, Script::cjk, false},      {0x30FC, 0x30FC, Script::cjk, false},      {0x3400, 0x4DBF, Script::cjk, false},
    {0x4E00, 0x9FFF, Script::cjk, false},      {0xAC00, 0xD7A3, Script::hangul, false},
};
inline const Range *find(std::uint32_t c) {
    for (const auto &r : ranges)
        if (c >= r.first && c <= r.last) return &r;
    return nullptr;
}

/// What is wrong with a new character's name, as the player reads it; "" when nothing is. `latinOnly`: character_names = "latin".
inline std::string problem(std::string_view name, bool latinOnly) {
    const auto text = decode(name);
    if (!text) return "the name is not readable text";
    if (text->size() > maxCharacters || name.size() > maxBytes) return "the name is too long";
    Script script = Script::none;
    std::size_t letters = 0, marks = 0;
    for (const auto c : *text) {
        if (c == ' ' || c == '-' || c == '\'' || c == '.') {
            marks = 3;  // no accent on a space
            continue;
        }
        const Range *r = find(c);
        if (!r) return "a name has letters, spaces, - ' and . only";
        if (latinOnly && r->script != Script::latin) return "this server takes names in the Latin alphabet";
        if (script != Script::none && r->script != script) return "a name uses one alphabet";
        if (r->mark) {
            if (!letters || ++marks > 3) return "a name has letters, spaces, - ' and . only";
            continue;
        }
        script = r->script, marks = 0, ++letters;
    }
    return letters < 2 ? "a name needs at least two letters" : "";
}

/// Two names with the same look have the same key. Case, accents and vowel signs do not count, and letters of different
/// alphabets that are drawn alike are one.
inline std::string look(std::string_view name) {
    // The letter under the accents: U+00C0-U+017F and U+1E00-U+1EFF ('.': none, kept as it is).
    static constexpr std::string_view latin1 =
        "aaaaaaaceeeeiiiidnooooo.ouuuuypbaaaaaaaceeeeiiiidnooooo.ouuuuypyaaaaaaccccccccddddeeeeeeeeeegggg"
        "gggghhhhiiiiiiiiiiiijjkkkllllllllllnnnnnn.nnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
    static constexpr std::string_view latin2 =
        "aabbbbbbccddddddddddeeeeeeeeeeffgghhhhhhhhhhiiiikkkkkkllllllllmmmmmmnnnnnnnnoooooooopppprrrrrrrr"
        "ssssssssssttttttttuuuuuuuuuuvvvvwwwwwwwwwwxxxxyyzzzzzzhtwyas..b.aaaaaaaaaaaaaaaaaaaaaaaaeeeeeeee"
        "eeeeeeeeiiiioooooooooooooooooooooooouuuuuuuuuuuuuuyyyyyyyy......";
    static constexpr struct { std::uint32_t c; char as; } alike[] = {
        {0x430, 'a'}, {0x432, 'b'}, {0x435, 'e'}, {0x450, 'e'}, {0x451, 'e'}, {0x456, 'i'}, {0x457, 'i'}, {0x458, 'j'}, {0x43A, 'k'},
        {0x43C, 'm'}, {0x43D, 'h'}, {0x43E, 'o'}, {0x440, 'p'}, {0x441, 'c'}, {0x455, 's'}, {0x442, 't'}, {0x443, 'y'}, {0x445, 'x'},
        {0x3B1, 'a'}, {0x3AC, 'a'}, {0x3B2, 'b'}, {0x3B5, 'e'}, {0x3AD, 'e'}, {0x3B6, 'z'}, {0x3B7, 'h'}, {0x3AE, 'h'}, {0x3B9, 'i'},
        {0x3AF, 'i'}, {0x3BA, 'k'}, {0x3BC, 'm'}, {0x3BD, 'n'}, {0x3BF, 'o'}, {0x3CC, 'o'}, {0x3C1, 'p'}, {0x3C4, 't'}, {0x3C5, 'y'},
        {0x3CD, 'y'}, {0x3C7, 'x'}};
    std::string out;
    const auto text = decode(name);
    if (!text) return std::string(name);
    for (auto c : *text) {
        if (const Range *r = find(c); r && r->mark && r->script != Script::devanagari && r->script != Script::thai) continue;
        if (c == ' ' || c == '-' || c == '\'' || c == '.') continue;
        if (c == 'I') c = 'l';  // a capital i and a small L are one stroke
        else if (c >= 'A' && c <= 'Z' && c != 'L') c += 32;  // "Lan" does not look like "Ian"
        else if (c >= 0xC0 && c <= 0x17F && latin1[c - 0xC0] != '.') c = std::uint32_t(latin1[c - 0xC0]);
        else if (c >= 0x1E00 && c <= 0x1EFF && latin2[c - 0x1E00] != '.') c = std::uint32_t(latin2[c - 0x1E00]);
        else if (c >= 0x400 && c <= 0x40F) c += 0x50;                                      // Cyrillic capitals
        else if (c >= 0x410 && c <= 0x42F) c += 0x20;
        else if (c == 0x386) c = 0x3AC;                                                    // Greek capitals
        else if (c >= 0x388 && c <= 0x38A) c += 0x25;
        else if (c == 0x38C) c = 0x3CC;
        else if (c >= 0x391 && c <= 0x3A9) c += 0x20;
        else if (c == 0x622 || c == 0x623 || c == 0x625 || c == 0x671) c = 0x627;          // alef and its hamzas
        else if (c == 0x649 || c == 0x6CC || c == 0x626) c = 0x64A;                        // ya
        else if (c == 0x629 || c == 0x6C1 || c == 0x6BE) c = 0x647;                        // ta marbuta, ha
        else if (c == 0x6A9) c = 0x643;                                                    // kaf
        else if (c == 0x624) c = 0x648;                                                    // waw
        for (const auto &a : alike)
            if (a.c == c) {
                c = std::uint32_t(a.as);
                break;
            }
        out += std::to_string(c) + ' ';
    }
    return out;
}

}  // namespace sixm::names
