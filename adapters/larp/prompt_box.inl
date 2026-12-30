// SixM's one key prompt, drawn the same for doors, pool, minigolf, furniture and msix.interact (interact_host.inl): a dark
// row with the key cap and the words, bottom right. Included by vicehook_callback.cpp next to the context key.
// The cap shows what the player holds: the letter after a keyboard key, the button after a pad's (uiKey notes which).
struct PromptBoard {
    /// The row: its right edge, its height, and (as on a 16:9 screen) its least and greatest width.
    static constexpr float right = 0.980f, h = 0.034f, w = 0.205f, most = 0.400f;
    static constexpr float text = 0.0187f, title = 0.0161f;             ///< text sizes
    static constexpr float side = 0.0062f, cap = 0.017f, inset = 0.0055f;  ///< the box's edge to the cap or the words; the cap; the cap's edge to the row's
    bool pad{};                    ///< the last key came from a pad
    bool dark{};                   ///< the screen is black or fading out, set with `hidden`
    bool hidden{};                 ///< promptsHidden (context_key.hpp), set once a frame before any prompt
    std::uint64_t drawnAt{};       ///< tick of the last prompt of the game module's own (a door, pool, furniture)
    /// The last own prompt is on screen now: msix.interact's waits (one prompt at a time, one E).
    bool taken(std::uint64_t now) const { return drawnAt && now - drawnAt < 120; }
    void device(DWORD key, bool up) {
        if (up || key <= VK_XBUTTON2) return;
        pad = key >= VK_GAMEPAD_A && key <= VK_GAMEPAD_RIGHT_THUMBSTICK_LEFT;
    }
};
PromptBoard promptBoard;

/// The parts of a prompt on this screen, in whole pixels: every row of every prompt is laid out with these.
struct PromptLayout {
    sixm::larp::HudText &hud = sixm::larp::overlayText();
    float h = hud.snapY(PromptBoard::h), pad = hud.wide(PromptBoard::side), cap = hud.wide(PromptBoard::cap);
    float inset = hud.snapY(PromptBoard::inset), right = hud.snapX(PromptBoard::right);
    float words(bool key) const { return key ? 2 * pad + cap : pad; }  ///< the box's left edge to the words
    float room(bool key) const { return hud.wide(PromptBoard::most) - words(key) - pad; }
    /// The box's width around words `text` wide.
    float width(float text, bool key) const { return std::max(hud.wide(PromptBoard::w), hud.snapX(words(key) + text + pad)); }
};
/// Words of a prompt as drawn: single spaces (servers put two before a price) and no wider than there is room for.
std::string promptWords(sixm::larp::HudText &hud, const char *text, float size, float room) {
    std::string out;
    for (const char *c = text; *c; ++c)
        if (*c != ' ' || (!out.empty() && out.back() != ' ')) out += *c;
    return hud.fit(out, size, room);
}
/// The key of a row whose top is `y`: a cap with a letter, or the D-pad with one arm lit (`arrow`).
void promptCap(const PromptLayout &l, const char *letter, sixm::larp::PadArrow arrow, float x, float y) {
    using sixm::larp::PadArrow;
    const float ch = l.h - 2 * l.inset, cy = y + l.inset;
    if (arrow == PadArrow::none) {
        sixm::larp::keyCap(l.hud, letter, x, cy, l.cap, ch, PromptBoard::text);
        return;
    }
    // Five squares in the middle of the cap's place.
    const float px = std::floor(ch / l.hud.pixelH() / 3 + .01f), aw = px * l.hud.pixelW(), ah = px * l.hud.pixelH();
    const float ax = l.hud.snapX(x + (l.cap - 3 * aw) / 2), ay = l.hud.snapY(y + (l.h - 3 * ah) / 2);
    const auto arm = [&](int col, int row, bool lit) {
        sixm::larp::fillBox(l.hud, ax + aw * float(col), ay + ah * float(row), aw, ah, lit ? 0xF2F2F2FFu : 0x8A8A8AB0u);
    };
    arm(1, 1, false);
    arm(2, 1, arrow == PadArrow::right);
    arm(0, 1, arrow == PadArrow::left);
    arm(1, 0, arrow == PadArrow::up);
    arm(1, 2, arrow == PadArrow::down);
}
/// One row. `key` null: words only. `padKey`: the cap while a pad is in use (null: `key`). Long words widen the row to
/// the left, its right edge stays; longer ones still go on in up to three lines.
void promptRow(const char *key, const char *padKey, const char *words, float top, std::uint32_t colour = 0xF2F2F2u) {
    const PromptLayout l;
    const float size = PromptBoard::text, y = l.hud.snapY(top), pitch = l.hud.snapY(size * 1.32f);
    sixm::wrap::Options wrap;
    wrap.maxWidth = l.room(key);
    wrap.maxLines = 3;
    const auto lines = sixm::wrap::lines(words, wrap, [&](std::string_view s) { return l.hud.width(s, size); });
    float widest = 0;
    for (const auto &line : lines) widest = std::max(widest, l.hud.width(line, size));
    const float w = l.width(widest, key), x = l.right - w;
    sixm::larp::fillBox(l.hud, x, y, w, l.h + pitch * float(lines.empty() ? 0 : lines.size() - 1), 0x0B0B0DC8u);
    if (key) promptCap(l, promptBoard.pad && padKey ? padKey : key, sixm::larp::PadArrow::none, x + l.pad, y);
    for (std::size_t i = 0; i < lines.size(); ++i)
        sixm::larp::shadowed(l.hud, lines[i].c_str(), x + l.words(key), l.hud.capsIn(y + pitch * float(i), l.h, size), size, colour);
    promptBoard.drawnAt = GetTickCount64();
}
/// msix.interact's prompt: the title and one row per option, bottom right above where the single prompts end. `lit`: the
/// option just pressed (-1: none).
void promptOptions(const sixm::larp::InteractPrompt &p, int lit) {
    using namespace sixm::larp;
    const PromptLayout l;
    const float size = PromptBoard::text, titleH = l.hud.snapY(PromptBoard::h * .82f);
    const std::string title = promptWords(l.hud, p.title, PromptBoard::title, l.room(false));
    std::string words[InteractPrompt::maxOptions];
    float w = l.width(l.hud.width(title, PromptBoard::title), false);
    for (std::uint32_t i = 0; i < p.options; ++i) {
        words[i] = promptWords(l.hud, p.option[i].label, size, l.room(true));
        w = std::max(w, l.width(l.hud.width(words[i], size), true));
    }
    const float x = l.right - w;
    float y = l.hud.snapY(0.874f) - l.h * float(p.options);
    if (!title.empty()) {
        fillBox(l.hud, x, y - titleH, w, titleH, 0x0B0B0DE6u);
        shadowed(l.hud, title.c_str(), x + l.pad, l.hud.capsIn(y - titleH, titleH, PromptBoard::title), PromptBoard::title, 0xC4C4C4);
    }
    for (std::uint32_t i = 0; i < p.options; ++i, y += l.h) {
        fillBox(l.hud, x, y, w, l.h, 0x0B0B0DC8u);
        if (i || !title.empty()) fillBox(l.hud, x, y, w, l.hud.thin() * l.hud.pixelH(), 0xF2F2F21Cu);  // a hairline between rows
        if (lit == int(i)) fillBox(l.hud, x, y, w, l.h, 0xF2F2F238u);  // the press is seen at once
        const unsigned slot = p.option[i].slot;
        const char letter[2] = {char(interactKeys[slot]), 0};
        promptCap(l, letter, promptBoard.pad ? interactArrows[slot] : PadArrow::none, x + l.pad, y);
        shadowed(l.hud, words[i].c_str(), x + l.words(true), l.hud.capsIn(y, l.h, size), size, 0xF2F2F2);
    }
}
