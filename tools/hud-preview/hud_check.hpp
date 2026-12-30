#pragma once
// The boxes' pixel test (hud-preview --check, 0.2.47): "text is not in the middle of the box" is measured, not judged.
// For every word of a state's draw list it draws a capital H at the word's own place and size and the box behind it, as
// ViceHook paints them, and reads the rows back. It fails when
//   * the space above and below the capitals in a box with one line differs by more than a pixel (a key's cap in its row
//     too), or, in a box with several lines, over the first and under the last by more than two;
//   * words of one size in one row do not stand on one line, a key's letter and its words included;
//   * words leave their box, touch its side, or are cut by its edge; rows of one kind are not evenly spaced;
//   * a colour is hard to read on its box over snow (contrast under 2.9: white on SixM's pink has 2.98), or words without a box have no dark edge.
// Included by hud_preview.cpp after its painting code.

namespace check {
struct Rows { int top, bottom; };  // [top, bottom)

struct Meter {
    Gfx &g;
    Com<IWICBitmap> bmp;
    Com<ID2D1RenderTarget> rt;
    Com<ID2D1SolidColorBrush> brush;
    static constexpr int W = 512, H = 640;
    std::vector<BYTE> px;
    explicit Meter(Gfx &gfx) : g(gfx), px(W * H * 4) {
        must(g.wic->CreateBitmap(W, H, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp), "bitmap");
        must(g.d2d->CreateWicBitmapRenderTarget(bmp, D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                 D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96), &rt), "render target");
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        must(rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush), "brush");
    }
    /// The rows at least half covered by what `draw` paints.
    template <class F> Rows drawn(F &&draw) {
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));
        draw();
        must(rt->EndDraw(), "drawing");
        must(bmp->CopyPixels(nullptr, W * 4, UINT(px.size()), px.data()), "pixels");
        int row[H]{}, most = 0;
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) row[y] = std::max(row[y], int(px[std::size_t(y * W + x) * 4 + 3]));
            most = std::max(most, row[y]);
        }
        Rows r{-1, -1};
        for (int y = 0; y < H; ++y)
            if (most && row[y] * 2 >= most) { if (r.top < 0) r.top = y; r.bottom = y + 1; }
        return r;
    }
    /// The rows a capital takes at a text item's place.
    Rows capital(const preview::Item &it, int h) {
        const float px = std::max(6.f, it.h * float(h)), y = it.y * float(h);
        const int whole = int(std::floor(y));
        Com<IDWriteTextFormat> fmt;
        must(g.dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px,
                                    L"en-us", &fmt), "text format");
        const float at = y - float(whole);
        auto r = drawn([&] { rt->DrawText(L"H", 1, fmt, D2D1::RectF(8, at, float(W), at + px * 2), brush); });
        return {r.top + whole, r.bottom + whole};
    }
    Rows box(const preview::Item &it, int h) {
        const float y0 = it.y * float(h), y1 = (it.y + it.h) * float(h);
        const auto edge = [&](float y) {  // one edge at a time: a box may be taller than the bitmap
            const int whole = int(std::floor(y));
            const auto r = drawn([&] { rt->FillRectangle(D2D1::RectF(0, 4 + y - float(whole), 8, 40), brush); });
            return whole + r.top - 4;
        };
        return {edge(y0), edge(y1)};
    }
};

double luminance(double r, double g, double b) {
    const auto f = [](double c) { return c <= .03928 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4); };
    return .2126 * f(r) + .7152 * f(g) + .0722 * f(b);
}

/// The faults in preview::items at w x h, printed; returns how many.
int run(Meter &m, const std::string &name, int w, int h) {
    using preview::Item;
    const auto &items = preview::items;
    int faults = 0;
    const auto fault = [&](const Item *it, const char *what, int a, int b) {
        char words[96]{};
        if (it) WideCharToMultiByte(CP_UTF8, 0, it->str.c_str(), -1, words, sizeof words - 1, nullptr, nullptr);
        std::printf("FAIL %s %dx%d \"%s\": %s (%d, %d)\n", name.c_str(), w, h, words, what, a, b);
        ++faults;
    };
    struct Box { const Item *it; float x0, x1; Rows y; std::size_t at; };
    struct Word { const Item *it; float x0, x1; Rows y; int box, darkEdges; };
    std::vector<Box> boxes;
    std::vector<Word> words;
    int dark = 0;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto &it = items[i];
        const float x = it.x * float(w);
        if (it.kind == preview::rect) {
            const bool dot = it.w * float(w) < 3 && it.h * float(h) < 3;
            if (!dot) boxes.push_back({&it, x, x + it.w * float(w), m.box(it, h), i});
        }
        if (it.kind != preview::text) continue;
        // A shadow: the same words come again within a few pixels.
        bool shadow = false;
        for (std::size_t k = i + 1; k < items.size() && k < i + 7 && items[k].kind == preview::text && !shadow; ++k)
            shadow = items[k].str == it.str && items[k].h == it.h && std::fabs(items[k].x - it.x) * float(w) < 9 && std::fabs(items[k].y - it.y) * float(h) < 9 &&
                     (it.rgba >> 8) != (items[k].rgba >> 8);
        if (shadow) { ++dark; continue; }
        const int edges = std::exchange(dark, 0);
        if (it.str[0] > 0x2000) continue;  // a marker, not words
        const float wide = overlayText().width(utf8(it.str), it.h) * float(w), x0 = it.align == 1 ? x - wide / 2 : it.align == 2 ? x - wide : x;
        words.push_back({&it, x0, x0 + wide, m.capital(it, h), -1, edges});
    }
    const bool tags = name == "name-tags";  // tags lie over each other
    for (auto &t : words) {
        const int rows = t.y.bottom - t.y.top;
        const float mid = (t.x0 + t.x1) / 2;
        for (std::size_t b = 0; b < boxes.size(); ++b) {
            const auto &box = boxes[b];
            const int tall = box.y.bottom - box.y.top;
            if (box.at > std::size_t(t.it - items.data()) || tall <= rows || box.x1 - box.x0 < (t.x1 - t.x0) * .6f || mid < box.x0 || mid > box.x1 ||
                box.it->h > .9f)
                continue;
            if (box.y.top <= t.y.top && box.y.bottom >= t.y.bottom) {
                if (t.box < 0 || tall < boxes[std::size_t(t.box)].y.bottom - boxes[std::size_t(t.box)].y.top) t.box = int(b);
            } else if (!tags && box.y.top < t.y.bottom && box.y.bottom > t.y.top) {
                fault(t.it, "cut by its box's edge", t.y.bottom - box.y.top, box.y.bottom - t.y.top);
            }
        }
        if (t.box < 0) {
            if (t.darkEdges < 4) fault(t.it, "words without a box have no dark edge: not readable over snow", t.darkEdges, 4);
            continue;
        }
        const auto &box = boxes[std::size_t(t.box)];
        if (t.x0 < box.x0 + 3 || t.x1 > box.x1 - 3) fault(t.it, "leaves its box or touches its side", int(t.x0 - box.x0), int(box.x1 - t.x1));
        // The box's colour over snow, all the boxes under the word on top of each other.
        double under[3] = {.96, .95, .93};
        for (const auto &b : boxes) {
            if (b.at > std::size_t(t.it - items.data()) || b.x0 > mid || b.x1 < mid || b.y.top > t.y.top || b.y.bottom < t.y.bottom) continue;
            const double a = double(b.it->rgba & 0xFF) / 255;
            for (int c = 0; c < 3; ++c) under[c] += (double((b.it->rgba >> (24 - 8 * c)) & 0xFF) / 255 - under[c]) * a;
        }
        const auto channel = [&](int c) { return double((t.it->rgba >> (24 - 8 * c)) & 0xFF) / 255; };
        const double l0 = luminance(channel(0), channel(1), channel(2)), l1 = luminance(under[0], under[1], under[2]);
        const double contrast = (std::max(l0, l1) + .05) / (std::min(l0, l1) + .05);
        if ((t.it->rgba & 0xFF) > 0xE0 && contrast < 2.9) fault(t.it, "colour hard to read over snow (contrast x100)", int(contrast * 100), 290);
    }
    // Each box with its own words.
    for (std::size_t b = 0; b < boxes.size(); ++b) {
        const auto &box = boxes[b];
        std::vector<const Word *> own;
        for (const auto &t : words) if (t.box == int(b)) own.push_back(&t);
        if (own.empty()) continue;
        int top = box.y.top, bottom = box.y.bottom;
        for (const auto &bar : boxes) {  // bars along the top and bottom belong to the edge
            const int tall = bar.y.bottom - bar.y.top;
            if (bar.at <= box.at || (bar.it->rgba & 0xFF) < 0x20 || tall * 5 > box.y.bottom - box.y.top || bar.x0 < box.x0 - 2 || bar.x1 > box.x1 + 2 ||
                std::fabs(bar.x0 - box.x0) > 2)
                continue;
            if (std::abs(bar.y.top - box.y.top) <= 1) top = std::max(top, bar.y.bottom);
            else if (std::abs(bar.y.bottom - box.y.bottom) <= 1) bottom = std::min(bottom, bar.y.top);
        }
        int first = INT_MAX, last = INT_MIN;
        bool several = false;
        for (const auto *t : own) {
            first = std::min(first, t->y.top);
            last = std::max(last, t->y.bottom);
            for (const auto *u : own) {
                const int apart = std::abs(t->y.bottom - u->y.bottom);
                if (apart * 2 > t->y.bottom - t->y.top) several = true;
                else if (apart && t->it->h == u->it->h) { if (t < u) fault(t->it, "not on one line with the words beside it", t->y.bottom, u->y.bottom); }
            }
        }
        for (const auto &in : boxes) {  // boxes in this one that hold words: a key's cap, or rows of their own
            const Word *has = nullptr;
            for (const auto &t : words) if (t.box >= 0 && &boxes[std::size_t(t.box)] == &in) has = &t;
            if (!has || in.at <= box.at || in.y.top < box.y.top || in.y.bottom > box.y.bottom || in.x0 < box.x0 || in.x1 > box.x1 ||
                in.y.bottom - in.y.top >= box.y.bottom - box.y.top)
                continue;
            const Word *beside = nullptr;
            for (const auto *t : own) if (t->y.top < in.y.bottom && t->y.bottom > in.y.top) beside = t;
            if (!beside) { first = std::min(first, in.y.top); last = std::max(last, in.y.bottom); several = true; continue; }
            if (has->it->h == beside->it->h && has->y.bottom != beside->y.bottom)
                fault(has->it, "the key's letter and its words are not on one line", has->y.bottom, beside->y.bottom);
            if (!several && std::abs((in.y.top - top) - (bottom - in.y.bottom)) > 1) fault(has->it, "the key is not in the middle of its row", in.y.top - top, bottom - in.y.bottom);
        }
        // The chat box's history fills from the bottom.
        const bool history = name.rfind("chat-box", 0) == 0 && bottom - top > 6 * (own[0]->y.bottom - own[0]->y.top);
        if (history) {
        } else if (!several) {
            for (const auto *t : own)
                if (std::abs((t->y.top - top) - (bottom - t->y.bottom)) > 1) fault(t->it, "not in the middle of its box: pixels above and below", t->y.top - top, bottom - t->y.bottom);
        } else if (std::abs((first - top) - (bottom - last)) > 2) {
            fault(own[0]->it, "more space at one end of the box: pixels over the first and under the last line", first - top, bottom - last);
        }
        // Rows of one kind: the same place across and the same height.
        std::vector<int> tops;
        for (const auto &o : boxes)
            if (std::fabs(o.x0 - box.x0) < 1 && std::fabs(o.x1 - box.x1) < 1 && std::abs((o.y.bottom - o.y.top) - (box.y.bottom - box.y.top)) <= 1 &&
                (tops.empty() || o.y.top > tops.back() + 1))
                tops.push_back(o.y.top);
        if (tops.size() > 2 && tops[0] == box.y.top)
            for (std::size_t i = 2; i < tops.size(); ++i)
                if (std::abs((tops[i] - tops[i - 1]) - (tops[1] - tops[0])) > 1) fault(own[0]->it, "rows not evenly spaced", tops[1] - tops[0], tops[i] - tops[i - 1]);
    }
    return faults;
}
}  // namespace check
