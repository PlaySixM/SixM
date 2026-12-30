// ---- Online > Emotes & Name Tags (SixM Online: online.social) ------------------------------------------------------
// Included by sixm_menu.cpp inside its anonymous namespace (after post() and the Online page's helpers). An emote is a
// request to the server (online.social.emote): the server checks it and plays it on you for everyone near you, so the
// answer is the only toast. Show Name Tags stays on this game (the game module's SocialPrefs record); Remember Options
// keeps it like any other toggle.
std::unique_ptr<sixm::menu::SocialLink> g_social;
bool g_showTags = true;
larp::SocialStatus g_socialStatus{};
bool g_haveSocialStatus = false;
uint64_t g_nextSocial = 0, g_socialRefusalSaid = 0;
int g_socialMenu = -1;

sixm::menu::SocialLink &socialLink() {
    if (!g_social) g_social = std::make_unique<sixm::menu::SocialLink>(GetCurrentProcessId());
    return *g_social;
}

void askEmote(larp::MenuAction action, const char *id) {
    using Post = sixm::menu::RequestPoster::Post;
    switch (poster().post(action, id, GetTickCount64())) {
    case Post::posted: g_quietAnswer = false; break;  // the server's answer is the toast
    case Post::busy: util::notify("Still waiting for the server's answer to your last request"); break;
    case Post::offline: util::notify("Join a SixM Online server first: emotes are shown to everyone through the server"); break;
    case Post::invalid: util::notify("That emote isn't one the SixM server knows"); break;
    }
}

std::string socialPlayingText() {
    if (!online()) return i18n::tr("Not connected");
    if (!g_haveSocialStatus) return std::string("--");
    std::string out;
    if (g_socialStatus.state == larp::SocialStatus::playing) {
        const std::string id = fieldText(g_socialStatus.emote, sizeof(g_socialStatus.emote));
        out = id;
        for (const auto &row : sixm::menu::kSocialEmotes)
            if (id == row.id) out = i18n::tr(row.label);
    }
    if (g_socialStatus.drunk) out += out.empty() ? i18n::tr("Drunk") : " / " + i18n::tr("Drunk");
    return out.empty() ? std::string("--") : out;
}

// Every menu tick: the toggle to the game module (every second), and a refusal from the game said once.
void socialTick(uint64_t now) {
    if (now < g_nextSocial) return;
    g_nextSocial = now + 250;
    (void)socialLink().showTags(g_showTags, now);
    larp::SocialStatus s{};
    const bool fresh = socialLink().status(now, s);
    const bool changed = fresh != g_haveSocialStatus ||
                         (fresh && (s.state != g_socialStatus.state || s.serial != g_socialStatus.serial || s.drunk != g_socialStatus.drunk));
    if (fresh) {
        if (s.state == larp::SocialStatus::refused && s.serial && s.serial != g_socialRefusalSaid && s.text[0]) {
            g_socialRefusalSaid = s.serial;
            util::notify("%s", fieldText(s.text, sizeof(s.text)).c_str());
        }
        g_socialStatus = s;
    }
    g_haveSocialStatus = fresh;
    if (changed && ui::isOpen() && ui::currentMenu() == g_socialMenu) ui::refresh();
}

int buildSocialMenu() {
    if (g_socialMenu >= 0) return g_socialMenu;
    g_socialMenu = ui::create("Emotes & Name Tags", "online");
    ui::get(g_socialMenu).rebuild = [](ui::Menu &m) {
        m.info("Now Playing", "The emote you are playing, as everyone near you sees it.", [] { return socialPlayingText(); });
        for (const auto &row : sixm::menu::kSocialEmotes) {
            const char *id = row.id;
            m.action(row.label, row.desc, [id] { askEmote(larp::MenuAction::emote, id); }).noSave();
        }
        m.action("Stop Emote", "Ends your emote for everyone. Walking away ends it too.", [] {
            askEmote(larp::MenuAction::emoteStop, nullptr);
        }).noSave();
        m.toggle("Show Name Tags", &g_showTags, "Names above the other players near you. Off hides them on your game only; "
                 "the server can also turn them off for everyone.", [] { (void)socialLink().showTags(g_showTags, GetTickCount64()); });
    };
    return g_socialMenu;
}
