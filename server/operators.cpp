#include "server/operators.hpp"

#include <msix/scripting/manifest.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace sixm::operators {
namespace scr = msix::script;
namespace fs = std::filesystem;

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (auto &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::int64_t nowSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

bool validProviderId(std::string_view identity) {
    const auto colon = identity.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon > 16 || identity.size() - colon - 1 < 1 || identity.size() - colon - 1 > 64)
        return false;
    const auto provider = identity.substr(0, colon), id = identity.substr(colon + 1);
    if (!(provider[0] >= 'a' && provider[0] <= 'z')) return false;
    for (char c : provider)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    for (char c : id)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '_' && c != '-' && c != '@') return false;
    // Reserved: the console and management API keys are never operators.
    return provider != "console" && provider != "api";
}

std::string tomlString(std::string_view s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += static_cast<char>(c); }
        else if (c < 0x20 || c == 0x7f) { char buf[8]; std::snprintf(buf, sizeof buf, "\\u%04x", c); out += buf; }
        else out += static_cast<char>(c);
    }
    return out + "\"";
}

std::vector<std::string> split(std::string_view line) {
    std::vector<std::string> words;
    std::istringstream in{std::string(line)};
    for (std::string w; in >> w;) words.push_back(w);
    return words;
}

std::string join(const std::vector<std::string> &words, std::size_t from) {
    std::string out;
    for (std::size_t i = from; i < words.size(); ++i) out += (out.empty() ? "" : " ") + words[i];
    return out;
}

bool digits(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

}  // namespace

std::optional<unsigned> permissionsOf(std::string_view role) {
    if (role == "owner") return view | configure | moderate | team | security;
    if (role == "admin") return view | configure | moderate;
    if (role == "developer") return view | configure;
    if (role == "moderator") return view | moderate;
    if (role == "viewer") return view;
    return std::nullopt;
}

const char *permissionName(Permission p) {
    switch (p) {
    case view: return "view";
    case configure: return "configure";
    case moderate: return "moderate";
    case team: return "team";
    case security: return "security";
    }
    return "?";
}

std::string describe(unsigned permissions) {
    std::string out;
    for (Permission p : {view, configure, moderate, team, security})
        if (permissions & p) out += (out.empty() ? "" : ", ") + std::string(permissionName(p));
    return out.empty() ? "none" : out;
}

bool validAccountId(std::string_view id) {
    if (id.size() != 14 || !id.starts_with("sxm_")) return false;
    // The accounts service's alphabet: 0-9 and a-z without i, l, o and u.
    return std::all_of(id.begin() + 4, id.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z' && c != 'i' && c != 'l' && c != 'o' && c != 'u');
    });
}

std::string identityOf(std::string_view id, bool otherProviders) {
    if (validAccountId(id)) return "sixm:" + std::string(id);
    if (id.starts_with("sixm:")) return validAccountId(id.substr(5)) ? std::string(id) : std::string{};
    if (otherProviders && validProviderId(id)) return std::string(id);
    return {};
}

std::string shortId(std::string_view identity) {
    if (identity.starts_with("sixm:") && validAccountId(identity.substr(5))) return std::string(identity.substr(5));
    return std::string(identity);
}

// ---- store -------------------------------------------------------------------------------------

Store::Store(fs::path file, bool otherProviders) : file_(std::move(file)), otherProviders_(otherProviders) {}

void Store::load() {
    std::error_code ec;
    if (file_.empty() || !fs::exists(file_, ec)) {
        std::erase_if(entries_, [](const auto &e) { return e.second.source != "config"; });
        return;
    }
    std::ifstream in(file_, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + file_.string());
    std::ostringstream s;
    s << in.rdbuf();
    parse(s.str());
}

void Store::parse(std::string_view text) {
    auto doc = scr::parse_toml(text, "operators.toml");
    if (!doc) throw std::runtime_error("operators.toml: " + doc.error().message());
    std::map<std::string, Operator, std::less<>> read;
    for (auto &[k, e] : entries_)
        if (e.source == "config") read.emplace(k, e);
    const scr::Value *list = doc.value().is_map() ? doc.value().find("operator") : nullptr;
    if (list && !list->is_array()) throw std::runtime_error("operators.toml: [[operator]] entries expected");
    std::size_t n = 0;
    if (list)
        for (const auto &row : list->as_array()) {
            ++n;
            const auto where = "operators.toml: operator " + std::to_string(n);
            if (!row.is_map()) throw std::runtime_error(where + " is not a table");
            auto str = [&](const char *key) -> std::string {
                const scr::Value *v = row.find(key);
                if (!v) return {};
                if (!v->is_string()) throw std::runtime_error(where + ": " + key + " must be a string");
                return v->as_string();
            };
            Operator op;
            const std::string id = str("id");
            op.identity = identityOf(id, otherProviders_);
            if (op.identity.empty()) throw std::runtime_error(where + ": id must be a SixM account id (sxm_...), not \"" + id.substr(0, 40) + "\"");
            op.role = str("role");
            if (!permissionsOf(op.role)) throw std::runtime_error(where + " (" + id + "): role must be owner, admin, developer, moderator or viewer");
            op.source = str("source");
            if (op.source.empty()) op.source = "local";
            if (op.source != "local" && op.source != "website") throw std::runtime_error(where + " (" + id + "): source must be local or website");
            op.name = str("name").substr(0, 64);
            op.by = str("set_by").substr(0, 80);
            if (const scr::Value *at = row.find("set_at"); at && at->is_int()) op.at = at->as_int();
            if (read.contains(op.identity)) {
                if (read.at(op.identity).source == "config") continue;  // gameplay.toml [operators] wins
                throw std::runtime_error(where + ": " + id + " is listed twice");
            }
            read.emplace(op.identity, std::move(op));
        }
    entries_ = std::move(read);
}

std::string Store::serialize() const {
    std::string out =
        "# SixM server operators (docs/hosting/OPERATORS.md). Roles: owner, admin, developer, moderator, viewer.\n"
        "# Change them with the server console (operator set / operator remove) or the website dashboard.\n"
        "# source = \"website\" entries follow the dashboard team; \"local\" entries are this machine's own.\n"
        "# Owners in gameplay.toml [operators] owners are not listed here.\n";
    for (const auto &[k, e] : entries_) {
        if (e.source == "config") continue;
        out += "\n[[operator]]\nid = " + tomlString(shortId(e.identity)) + "\nrole = " + tomlString(e.role) +
               "\nsource = " + tomlString(e.source) + "\n";
        if (!e.name.empty()) out += "name = " + tomlString(e.name) + "\n";
        if (!e.by.empty()) out += "set_by = " + tomlString(e.by) + "\n";
        if (e.at) out += "set_at = " + std::to_string(e.at) + "\n";
    }
    return out;
}

bool Store::save(std::string &error) const {
    if (file_.empty()) return true;
    const fs::path tmp = file_.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) { error = "cannot write " + tmp.string(); return false; }
        out << serialize();
        out.flush();
        if (!out) { error = "cannot write " + tmp.string(); return false; }
    }
    std::error_code ec;
    fs::rename(tmp, file_, ec);
    if (ec) { error = "cannot replace " + file_.string() + ": " + ec.message(); return false; }
    return true;
}

void Store::setConfigOwners(const std::vector<std::string> &identities) {
    std::erase_if(entries_, [](const auto &e) { return e.second.source == "config"; });
    for (const auto &id : identities) {
        Operator op{id, "owner", "config", {}, "config", 0};
        entries_.insert_or_assign(id, std::move(op));
    }
}

const Operator *Store::find(std::string_view identity) const {
    auto it = entries_.find(identity);
    return it == entries_.end() ? nullptr : &it->second;
}

std::vector<Operator> Store::list() const {
    std::vector<Operator> out;
    for (const auto &[k, e] : entries_) out.push_back(e);
    return out;
}

unsigned Store::permissions(std::string_view identity) const {
    const auto *op = find(identity);
    return op ? permissionsOf(op->role).value_or(0) : 0;
}

std::string Store::roleOf(std::string_view identity) const {
    const auto *op = find(identity);
    return op ? op->role : std::string{};
}

Change Store::set(Operator op) {
    if (!permissionsOf(op.role)) return {false, false, "unknown role " + op.role.substr(0, 32) + ": owner, admin, developer, moderator or viewer"};
    if (op.identity.empty()) return {false, false, "not a SixM account id"};
    if (op.source != "local" && op.source != "website") return {false, false, "source must be local or website"};
    const std::string who = shortId(op.identity);
    if (auto *old = find(op.identity)) {
        if (old->source == "config") return {false, false, who + " is an owner in gameplay.toml [operators]: change it there"};
        if (op.source == "website" && old->source == "local")
            return {true, false, who + " is set locally (" + old->role + "): the website team does not change it"};
        if (old->role == op.role && old->source == op.source) {
            if (!op.name.empty()) seen(op.identity, op.name);
            return {true, false, who + " is already " + op.role};
        }
        if (op.name.empty()) op.name = old->name;
    }
    if (!op.at) op.at = nowSeconds();
    const std::string text = who + " is now " + op.role + (op.source == "website" ? " (website team)" : "");
    entries_.insert_or_assign(op.identity, std::move(op));
    return {true, true, text};
}

Change Store::remove(std::string_view identity, std::string_view onlySource) {
    auto it = entries_.find(identity);
    const std::string who = shortId(identity);
    if (it == entries_.end()) return {true, false, who + " is not an operator"};
    if (it->second.source == "config") return {false, false, who + " is an owner in gameplay.toml [operators]: remove it there"};
    if (!onlySource.empty() && it->second.source != onlySource)
        return {true, false, who + " is set locally: the website team does not remove it"};
    entries_.erase(it);
    return {true, true, who + " is no longer an operator"};
}

void Store::seen(std::string_view identity, std::string_view name) {
    auto it = entries_.find(identity);
    if (it != entries_.end() && !name.empty()) it->second.name = std::string(name.substr(0, 64));
}

// ---- commands ----------------------------------------------------------------------------------

const std::vector<CommandInfo> &catalogue() {
    static const std::vector<CommandInfo> list{
        {"kick", moderate, "/kick <player> [reason]", "Disconnect a player"},
        {"ban", moderate, "/ban <player|sxm_id> [minutes] [reason]", "Ban a player (permanent without minutes)"},
        {"unban", moderate, "/unban <sxm_id|name>", "Lift a ban"},
        {"bans", moderate, "/bans", "Active bans"},
        {"mute", moderate, "/mute <player>", "Stop relaying a player's voice"},
        {"unmute", moderate, "/unmute <player>", "Relay a muted player's voice again"},
        {"announce", moderate, "/announce <text>", "A server notice to everyone"},
        {"time", configure, "/time <hour>[:<minute>]", "Set the world time"},
        {"weather", configure, "/weather <name|auto>", "Set and hold the weather (auto: the server's weather cycle again)"},
        {"density", configure, "/density <0-1>", "Ambient traffic and pedestrians (1 = the game's default)"},
        {"voicerange", configure, "/voicerange <metres>", "The server's proximity voice range"},
        {"resource restart", configure, "/resource restart <id>", "Restart a resource"},
        {"players", view, "/players", "Everyone on the server, with account ids and roles"},
        {"serverinfo", view, "/serverinfo", "Server name, players, world and voice"},
    };
    return list;
}

const std::map<std::string, std::string, std::less<>> &unavailable() {
    static const std::map<std::string, std::string, std::less<>> list{
        {"tp", "the server cannot move a player's character during a session yet"},
        {"bring", "the server cannot move a player's character during a session yet"},
        {"freeze", "the server cannot hold a player's character in place yet"},
        {"unfreeze", "the server cannot hold a player's character in place yet"},
    };
    return list;
}

std::string quote(std::string_view text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

std::string cleanText(std::string_view text, std::size_t max) {
    std::string out;
    bool space = false;
    for (unsigned char c : text) {
        if (c < 0x20 || c == 0x7f || c == '~') { space = space || c != '~'; continue; }
        if (c == ' ') { space = true; continue; }
        if (space && !out.empty()) out += ' ';
        space = false;
        out += static_cast<char>(c);
    }
    if (out.size() > max) {
        std::size_t cut = max;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;  // not inside a UTF-8 character
        out.resize(cut);
    }
    return out;
}

std::string Commands::help(unsigned permissions) const {
    std::string out = "/help  The commands you can use";
    for (const auto &c : catalogue())
        if (permissions & c.permission) out += "\n" + c.usage + "  " + c.description;
    if (!permissions) out += "\nServer staff have more commands.";
    return out;
}

std::string Commands::nameOf(const std::string &identity) const {
    auto it = names_.find(identity);
    return it == names_.end() ? shortId(identity) : it->second;
}

Commands::Target Commands::resolve(std::string_view who, const Player &actor) {
    (void)actor;
    if (who.empty()) return {std::nullopt, "name a player"};
    const auto everyone = host_.players();
    for (const auto &p : everyone) names_[p.identity] = p.name;
    const std::string want = lower(who);
    for (const auto &p : everyone)
        if (p.session == who || p.identity == who || shortId(p.identity) == who) return {p, {}};
    std::vector<const Player *> exact, prefix;
    for (const auto &p : everyone) {
        const std::string n = lower(p.name);
        if (n == want) exact.push_back(&p);
        else if (n.starts_with(want)) prefix.push_back(&p);
    }
    const auto &hits = exact.empty() ? prefix : exact;
    if (hits.size() == 1) return {*hits.front(), {}};
    if (hits.empty()) return {std::nullopt, "no player called \"" + cleanText(who, 40) + "\" is on the server"};
    std::string names;
    for (std::size_t i = 0; i < hits.size() && i < 5; ++i) names += (i ? ", " : "") + hits[i]->name;
    return {std::nullopt, "\"" + cleanText(who, 40) + "\" matches " + names + ": type more of the name"};
}

Reply Commands::run(const Player &actor, std::string_view line) {
    std::string_view rest = line;
    while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
    if (rest.empty() || rest.front() != '/') return {false, "Commands start with /. Type /help."};
    rest.remove_prefix(1);
    auto words = split(rest);
    if (words.size() > 32) return {false, "That command is too long."};
    names_[actor.identity] = actor.name;
    store_.seen(actor.identity, actor.name);
    const unsigned perms = store_.permissions(actor.identity);
    const std::string role = store_.roleOf(actor.identity);
    if (words.empty()) return {true, help(perms)};
    std::string name = lower(words.front());
    std::size_t first = 1;  // the first argument
    if (name == "help") return {true, help(perms)};
    if (name == "resource" && words.size() > 1 && lower(words[1]) == "restart") {
        name = "resource restart";
        first = 2;
    }
    if (auto it = unavailable().find(name); it != unavailable().end()) {
        if (perms) host_.record(actor, role, name, {}, "unavailable", it->second);
        return {false, "/" + name + " is not available yet: " + it->second + "."};
    }
    const auto info = std::find_if(catalogue().begin(), catalogue().end(), [&](const CommandInfo &c) { return c.name == name; });
    if (info == catalogue().end()) return {false, "Unknown command /" + cleanText(name, 32) + ". Type /help for the commands you can use."};
    if (!(perms & info->permission)) {
        host_.record(actor, role, name, {}, "denied", std::string("needs ") + permissionName(info->permission));
        if (!perms) return {false, "/" + name + " is for server staff."};
        return {false, "/" + name + " needs the " + permissionName(info->permission) + " permission; your role (" + role + ") does not have it."};
    }
    const auto arg = [&](std::size_t i) -> std::string { return first + i < words.size() ? words[first + i] : std::string{}; };
    const auto tail = [&](std::size_t i) { return join(words, first + i); };
    const auto usage = [&] { return Reply{false, "Usage: " + info->usage}; };
    const auto done = [&](const std::string &target, const Reply &r, const std::string &okText, const std::string &failText) {
        host_.record(actor, role, name, target, r.ok ? "ok" : "failed", r.text);
        return Reply{r.ok, r.ok ? okText : failText + (r.text.empty() ? "" : ": " + r.text)};
    };
    const auto label = [](const Player &p) { return shortId(p.identity) + " (" + p.name + ")"; };

    if (name == "kick") {
        if (arg(0).empty()) return usage();
        auto t = resolve(arg(0), actor);
        if (!t.player) return {false, "Cannot kick: " + t.error + "."};
        std::string reason = cleanText(tail(1), 200);
        if (reason.empty()) reason = "Kicked by " + cleanText(actor.name, 48);
        auto r = host_.execute(actor, "kick " + t.player->session + " " + quote(reason));
        return done(label(*t.player), r, "Kicked " + t.player->name + ".", "Could not kick " + t.player->name);
    }
    if (name == "ban") {
        if (arg(0).empty()) return usage();
        std::string identity = identityOf(arg(0), false), who = shortId(identity);
        if (identity.empty()) {
            auto t = resolve(arg(0), actor);
            if (!t.player) return {false, "Cannot ban: " + t.error + ". Use the account id (sxm_...) for a player who is not here."};
            identity = t.player->identity;
            who = t.player->name;
        }
        if (identity == actor.identity) return {false, "You cannot ban yourself."};
        std::size_t next = 1;
        std::string duration, minutesText;
        if (digits(arg(1))) {
            int minutes = 0;
            const auto m = arg(1);
            if (m.size() > 6 || std::from_chars(m.data(), m.data() + m.size(), minutes).ec != std::errc{} || minutes < 1 || minutes > 525600)
                return {false, "Minutes must be 1 to 525600 (a year). Leave them out for a permanent ban."};
            duration = std::to_string(minutes) + "m";
            minutesText = " for " + std::to_string(minutes) + " minute" + (minutes == 1 ? "" : "s");
            next = 2;
        }
        std::string reason = cleanText(tail(next), 200);
        if (reason.empty()) reason = "Banned by " + cleanText(actor.name, 48);
        // An optional duration that does not parse is skipped, unless it starts with a digit.
        if (duration.empty() && std::isdigit(static_cast<unsigned char>(reason.front()))) reason = "Reason: " + reason;
        auto r = host_.execute(actor, "ban add " + identity + (duration.empty() ? "" : " " + duration) + " " + quote(reason));
        return done(shortId(identity) + " (" + nameOf(identity) + ")", r, "Banned " + who + minutesText + ".", "Could not ban " + who);
    }
    if (name == "unban") {
        if (arg(0).empty()) return usage();
        std::string identity = identityOf(arg(0), false);
        if (identity.empty()) {
            const std::string want = lower(arg(0));
            for (const auto &[id, n] : names_)
                if (lower(n) == want) identity = id;
        }
        if (identity.empty()) return {false, "Cannot unban: use the account id (sxm_...). /bans lists them."};
        auto r = host_.execute(actor, "ban remove " + identity);
        return done(shortId(identity), r, "Unbanned " + nameOf(identity) + ".", "Could not unban " + nameOf(identity));
    }
    if (name == "bans") {
        auto r = host_.execute(actor, "ban list");
        host_.record(actor, role, name, {}, r.ok ? "ok" : "failed", {});
        return r;
    }
    if (name == "mute" || name == "unmute") {
        if (arg(0).empty()) return usage();
        auto t = resolve(arg(0), actor);
        const bool mute = name == "mute";
        if (!t.player) return {false, std::string("Cannot ") + name + ": " + t.error + "."};
        auto r = host_.mute(*t.player, mute);
        return done(label(*t.player), r, (mute ? "Muted " : "Unmuted ") + t.player->name + ".",
                    std::string("Could not ") + name + " " + t.player->name);
    }
    if (name == "announce") {
        const std::string text = cleanText(tail(0), 200);
        if (text.empty()) return usage();
        auto r = host_.execute(actor, "announce " + quote(text));
        return done({}, r, "Announced.", "Could not announce");
    }
    if (name == "time") {
        const std::string t = arg(0);
        const auto colon = t.find(':');
        const std::string h = t.substr(0, colon), m = colon == std::string::npos ? "0" : t.substr(colon + 1);
        if (!digits(h) || !digits(m) || h.size() > 2 || m.size() > 2 || std::stoi(h) > 23 || std::stoi(m) > 59) return {false, "Usage: /time <0-23>[:<0-59>], for example /time 21:30"};
        const int hour = std::stoi(h), minute = std::stoi(m);
        char text[8];
        std::snprintf(text, sizeof text, "%02d:%02d", hour, minute);
        auto r = host_.setTime(hour, minute);
        return done(text, r, std::string("World time is now ") + text + ".", "Could not set the time");
    }
    if (name == "weather") {
        const std::string w = lower(arg(0));
        if (w.empty() || w.size() > 32) return usage();
        auto r = host_.setWeather(w);
        if (w == "auto") return done(w, r, "The weather follows the server's cycle again.", "Could not resume the weather cycle");
        return done(w, r, "Weather is now " + w + ".", "Could not set the weather");
    }
    if (name == "density") {
        const std::string v = arg(0);
        double value = -1;
        try {
            std::size_t used = 0;
            value = v.empty() || v.size() > 8 ? -1 : std::stod(v, &used);
            if (used != v.size()) value = -1;
        } catch (...) {
            value = -1;
        }
        if (!(value >= 0 && value <= 1)) return {false, "Usage: /density <0-1>, for example /density 0.5 (1 = the game's default)"};
        auto r = host_.setDensity(value);
        return done(v, r, "Traffic and pedestrian density is now " + v + ".", "Could not set the density");
    }
    if (name == "voicerange") {
        const std::string v = arg(0);
        if (!digits(v) || v.size() > 3 || std::stoi(v) < 1 || std::stoi(v) > 50) return {false, "Usage: /voicerange <1-50> (metres)"};
        auto r = host_.voiceRange(static_cast<float>(std::stoi(v)));
        return done(v + " m", r, "Voice range is now " + v + " m.", "Could not set the voice range");
    }
    if (name == "resource restart") {
        const std::string id = arg(0);
        if (id.empty() || id.size() > 64 || !std::all_of(id.begin(), id.end(), [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
            }))
            return usage();
        auto r = host_.execute(actor, "resource restart " + id);
        return done(id, r, "Restarted " + id + ".", "Could not restart " + id);
    }
    if (name == "players") {
        auto everyone = host_.players();
        std::sort(everyone.begin(), everyone.end(), [](const Player &a, const Player &b) { return lower(a.name) < lower(b.name); });
        std::string out = std::to_string(everyone.size()) + (everyone.size() == 1 ? " player" : " players");
        for (const auto &p : everyone) {
            names_[p.identity] = p.name;
            const std::string r = store_.roleOf(p.identity);
            out += "\n" + p.name + "  " + shortId(p.identity) + (r.empty() ? "" : "  " + r);
        }
        host_.record(actor, role, name, {}, "ok", {});
        return {true, out};
    }
    if (name == "serverinfo") {
        host_.record(actor, role, name, {}, "ok", {});
        return {true, host_.serverInfo()};
    }
    return usage();
}

}  // namespace sixm::operators
