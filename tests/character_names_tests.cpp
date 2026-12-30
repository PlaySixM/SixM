// Character names (server/character_names.hpp): which alphabets, what is refused, and which names look alike.
#include "server/character_names.hpp"

#include <iostream>

namespace n = sixm::names;
static int failures = 0;
static void check(bool ok, const std::string &what) {
    std::cout << (ok ? "  [ ok ] " : "  [FAIL] ") << what << '\n';
    failures += !ok;
}
static bool same(std::string_view a, std::string_view b) { return n::look(a) == n::look(b); }

int main() {
    for (const char *good : {"Ada Lovelace", "O'Neil-Smith Jr.", "Jos\u00e9 N\u00fa\u00f1ez", "Nguy\u1ec5n V\u0103n An", "\u0410\u043d\u043d\u0430 \u041f\u0435\u0442\u0440\u043e\u0432\u0430",
                             "\u0645\u062d\u0645\u062f \u0639\u0644\u064a", "\u0645\u064f\u062d\u064e\u0645\u0651\u064e\u062f", "\u03a3\u03c9\u03ba\u03c1\u03ac\u03c4\u03b7\u03c2", "\u05d3\u05d5\u05d3",
                             "\u5c71\u7530 \u305f\u308d\u3046", "\uae40\ubbfc\uc900", "\u0e2a\u0e21\u0e0a\u0e32\u0e22", "\u10d2\u10d8\u10dd\u10e0\u10d2\u10d8", "\u0930\u093e\u0939\u0941\u0932",
                             "\u0415\u043a\u0430\u0442\u0435\u0440\u0438\u043d\u0430 \u0418\u0432\u0430\u043d\u043e\u0432\u0430\u044f"})
        check(n::problem(good, false).empty(), std::string("a name: ") + good);
    const std::pair<const char *, const char *> bad[] = {
        {"\u0410nna", "Cyrillic and Latin in one name"}, {"Ada \U0001F600", "an emoji"}, {"Ada\u200bBo", "an invisible space"}, {"\u202eAda", "a direction override"},
        {"Ada\u00a0Bo", "a no-break space"}, {"Ada12", "digits"}, {"A", "one letter"}, {"-- --", "no letter"}, {"\u0301Ada", "an accent on nothing"},
        {"A\u0301\u0301\u0301\u0301da", "a tower of accents"}, {"\u0645\u0640\u0640\u062d\u0645\u062f", "a stretched Arabic word"}, {"\xC0\xAF" "da", "overlong UTF-8"}, {"Ad\xE2\x82", "cut UTF-8"},
        {"Abcdefghijklmnopqrstuvwxy", "25 letters"}, {"\u01c3\u01c3Ada", "a letter that looks like a sign"}};
    for (const auto &[name, what] : bad) check(!n::problem(name, false).empty(), std::string("refused: ") + what);
    check(n::problem("Jos\u00e9", true).empty() && !n::problem("\u0410\u043d\u043d\u0430", true).empty(), "character_names = \"latin\" keeps accents and refuses other alphabets");

    check(same("\u0421\u043e\u0441", "Coc") && same("\u0410\u0442\u043e\u043c", "atom"), "Cyrillic letters drawn like Latin ones");
    check(same("Jos\u00e9", "jose") && same("Jose\u0301", "Jos\u00e9"), "accents, written either way");
    check(same("\u041e\u041b\u0415\u0413", "\u043e\u043b\u0435\u0433"), "capitals of another alphabet (the database compares them byte by byte)");
    check(same("\u0623\u062d\u0645\u062f", "\u0627\u062d\u0645\u062f") && same("\u0639\u0644\u0649", "\u0639\u0644\u064a") && same("\u0645\u064f\u062d\u064e\u0645\u0651\u064e\u062f", "\u0645\u062d\u0645\u062f"),
          "Arabic with and without hamza, final ya, vowel signs");
    check(same("Ian", "lan") && !same("Ian", "Lan"), "a capital i is a small L, not a capital one");
    check(same("Ann-Marie", "AnnMarie") && same("Ann Marie", "AnnMarie"), "spaces and hyphens do not make another name");
    check(!same("Ada", "Ida") && !same("\u0410\u043d\u043d\u0430", "\u0410\u043b\u043b\u0430") && !same("\u5c71\u7530", "\u7530\u5c71"), "different names stay different");
    std::cout << (failures ? "CHARACTER NAMES FAILED\n" : "CHARACTER NAMES PASSED\n");
    return failures != 0;
}
