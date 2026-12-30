#pragma once
// Rules for a page a game server sends (docs/developers/CLIENT_CONTENT.md), shared by the server (what it
// agrees to send), the client's download (what it agrees to store) and the in-game UI (what it agrees to
// show). Header-only and without OpenSSL, so the UI code can use it too.
#include <algorithm>
#include <string>
#include <string_view>

namespace sixm::content {

/// A page id the UI host accepts: 1-40 of a-z 0-9 '-', not starting or ending with '-', no "--".
inline bool validPageId(std::string_view id) {
    if (id.empty() || id.size() > 40 || id.front() == '-' || id.back() == '-' || id.find("--") != std::string_view::npos)
        return false;
    return std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

/// A permission a server's page may request: its own resource's methods and events
/// ("app.call:<resource>.<...>", "app.events:<resource>.<...>") and keyboard focus ("ui.focus"). Nothing
/// else: never another resource's methods (the bank's, say), never a whole capability.
inline bool serverPagePermission(std::string_view permission, std::string_view resource) {
    if (permission == "ui.focus")
        return true;
    if (resource.empty())
        return false;
    const auto colon = permission.find(':');
    if (colon == std::string_view::npos)
        return false;
    const auto cap = permission.substr(0, colon), scope = permission.substr(colon + 1);
    const std::string own = std::string(resource) + ".";
    return (cap == "app.call" || cap == "app.events") && scope.size() > own.size() && scope.starts_with(own);
}

/// An HTML file's inline code: a <script> element without src, or an on...= event attribute. The page's
/// Content-Security-Policy (script-src 'self') blocks both, so the page draws but none of that code runs:
/// a click handler never fires and the player's input seems to go nowhere. Returns what was found, or "".
inline std::string inlineScriptIn(std::string_view html) {
    std::string low(html);
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    for (std::size_t at = low.find("<script"); at != std::string::npos; at = low.find("<script", at + 7)) {
        const auto end = low.find('>', at);
        const auto tag = std::string_view(low).substr(at, end == std::string::npos ? std::string::npos : end - at);
        if (tag.size() > 7 && tag[7] != ' ' && tag[7] != '\t' && tag[7] != '\n' && tag[7] != '\r' && tag[7] != '>' && tag[7] != '/')
            continue; // <scripts>, not a script element
        if (tag.find(" src=") == std::string_view::npos && tag.find("\tsrc=") == std::string_view::npos &&
            tag.find("\nsrc=") == std::string_view::npos)
            return "an inline <script>";
    }
    static constexpr std::string_view handlers[] = {" onclick=", " onload=", " onsubmit=", " onchange=", " oninput=", " onkeydown=",
                                                    " onkeyup=", " onmousedown=", " onmouseup=", " onpointerdown="};
    for (auto h : handlers)
        if (low.find(h) != std::string::npos)
            return "an inline event handler (" + std::string(h.substr(1, h.size() - 2)) + ")";
    return {};
}

/// A method a page's api.json may declare for the UI host: its required permission names the method itself
/// ("app.call:acme.shop.buy"); the UI host refuses a wildcard there, and the method is then unknown to the page.
inline bool apiMethodPermission(std::string_view method, std::string_view permission) {
    return permission == "app.call:" + std::string(method);
}

} // namespace sixm::content
