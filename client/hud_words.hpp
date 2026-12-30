#pragma once
// The network client's side of the words a server replaces in the game's own drawing (shared/hud_words.hpp).
#include "shared/chat_history.hpp"
#include "shared/hud_words.hpp"

#include <msix/runtime/sdk/json.hpp>

#include <string>
#include <string_view>

namespace sixm::client {

/// online.texts {key = "text", ...}: every known key's word; a key left out goes back to English, so an empty table
/// takes all of it back. False: another event, or nothing changed.
inline bool applyTexts(std::string_view event, words::HudWords &out) {
    namespace json = msix::rt::json;
    if (event.find("\"online.texts\"") == std::string_view::npos) return false;
    json::Value v;
    json::ParseError err;
    if (!json::parse(std::string(event), v, err) || !v.is_object()) return false;
    const auto *name = v.find("name"), *data = v.find("data");
    if (!name || !name->is_string() || name->string() != "online.texts" || !data) return false;
    words::HudWords next{};
    if (data->is_object())
        for (const auto &entry : words::table)
            if (const auto *t = data->find(entry.key); t && t->is_string()) {
                // The one word with a colour of its own keeps SixM's markup; everywhere else ~ would be drawn as it is.
                std::string clean = entry.key == "race.back" ? t->string() : chat::cleanChatText(t->string(), words::HudWords::textBytes - 1);
                for (char &c : clean)
                    if (static_cast<unsigned char>(c) < 0x20) c = ' ';
                (void)words::set(next, entry.key, clean);
            }
    if (!std::memcmp(next.text, out.text, sizeof(next.text))) return false;
    std::memcpy(out.text, next.text, sizeof(next.text));
    return true;
}
}  // namespace sixm::client
