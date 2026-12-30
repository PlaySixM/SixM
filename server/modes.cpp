#include "server/modes.hpp"
#include "shared/command_keys.hpp"
#include "sixm_modes.hpp" // generated from server/modes/*.toml (CMakeLists.txt)

#include <msix/scripting/manifest.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>

namespace sixm::modes {
namespace fs = std::filesystem;
namespace scr = msix::script;

namespace {

std::string commandLineMode;

bool validName(const std::string &n) {
    return !n.empty() && n.size() <= 32 && n.front() >= 'a' && n.front() <= 'z' &&
           std::all_of(n.begin(), n.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; });
}

const Value *find(const Value &v, std::string_view key) { return v.is_map() ? v.find(key) : nullptr; }

Value without(const Value &v, std::initializer_list<std::string_view> keys) {
    if (!v.is_map())
        return v;
    Value::Map out;
    for (const auto &e : v.as_map())
        if (std::find(keys.begin(), keys.end(), e.key) == keys.end())
            out.push_back(e);
    return Value(std::move(out));
}

std::string jsonString(const std::string &s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\')
            out += '\\', out += static_cast<char>(c);
        else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            out += buf;
        } else
            out += static_cast<char>(c);
    }
    return out + "\"";
}

std::string json(const Value &v) {
    switch (v.kind()) {
    case Value::Kind::Nil: return "null";
    case Value::Kind::Bool: return v.as_bool() ? "true" : "false";
    case Value::Kind::Int: return std::to_string(v.as_int());
    case Value::Kind::Number: {
        std::ostringstream s;
        s << v.as_number();
        return s.str();
    }
    case Value::Kind::String: return jsonString(v.as_string());
    case Value::Kind::Array: {
        std::string out = "[";
        for (std::size_t i = 0; i < v.as_array().size(); ++i)
            out += (i ? "," : "") + json(v.as_array()[i]);
        return out + "]";
    }
    case Value::Kind::Map: {
        std::string out = "{";
        bool first = true;
        for (const auto &e : v.as_map()) {
            out += (first ? "" : ",") + jsonString(e.key) + ":" + json(e.value);
            first = false;
        }
        return out + "}";
    }
    }
    return "null";
}

// Keys of `over` (not "+"/"-" edits) that replace a different value of `base`.
void replacedKeys(const Value &base, const Value &over, const std::string &prefix, std::vector<std::string> &out) {
    if (!base.is_map() || !over.is_map())
        return;
    for (const auto &e : over.as_map()) {
        if (e.key.empty() || e.key.back() == '+' || e.key.back() == '-')
            continue;
        const Value *cur = base.find(e.key);
        if (!cur)
            continue;
        const std::string path = prefix.empty() ? e.key : prefix + "." + e.key;
        if (cur->is_map() && e.value.is_map())
            replacedKeys(*cur, e.value, path, out);
        else if (!(*cur == e.value))
            out.push_back(path);
    }
}

// Only recognise the unmodified command and UI lists distributed with the community
// 0.2.44 preset. Custom allowlists (even with one command added or removed) must keep winning.
bool exactList(const Value &table, std::string_view key, std::string_view names) {
    const Value *list = find(table, key);
    if (!list || !list->is_array()) return false;
    for (const auto &v : list->as_array()) {
        auto sep = names.find(' ');
        if (!v.is_string() || names.empty() || v.as_string() != names.substr(0, sep)) return false;
        names.remove_prefix(sep == std::string_view::npos ? names.size() : sep + 1);
    }
    return names.empty();
}

/// What a list has on top of `names`: every one of them is there, in order. Empty optional: one is missing or moved.
std::optional<std::vector<std::string>> addedTo(const Value &table, std::string_view key, std::string_view names) {
    const Value *list = find(table, key);
    if (!list || !list->is_array()) return std::nullopt;
    std::vector<std::string> added;
    for (const auto &v : list->as_array()) {
        if (!v.is_string()) return std::nullopt;
        const auto sep = names.find(' ');
        if (!names.empty() && v.as_string() == names.substr(0, sep)) names.remove_prefix(sep == std::string_view::npos ? names.size() : sep + 1);
        else added.push_back(v.as_string());
    }
    if (!names.empty()) return std::nullopt;
    return added;
}

/// The commands SixM itself added to the stock list: 0.2.46's, and whatever its online mode has (a later preset's are in
/// it). Anything else in such a list is an owner's own.
std::set<std::string> onlineCommands() {
    std::set<std::string> out{"texts", "deal", "courier", "city"};
    for (const char *mode : {"freeroam", "online"}) {
        const auto v = msix::script::parse_toml(builtInText(mode), mode);
        const Value *cmd = v ? find(v.value(), "player_commands") : nullptr;
        for (const char *key : {"allowed", "allowed+"})
            if (const Value *list = cmd ? find(*cmd, key) : nullptr; list && list->is_array())
                for (const auto &c : list->as_array())
                    if (c.is_string()) out.insert(c.as_string());
    }
    return out;
}

/// `own`: the commands an owner added to the stock list. The list is theirs then and stays as it is.
bool communityRoleplay(Value &over, std::vector<std::string> &own) {
    const auto *online = find(over, "online");
    const auto *realm = online ? find(*online, "realm") : nullptr;
    if (!realm || !realm->is_string() || realm->as_string() != "community") return false;
    static constexpr std::string_view commands =
        "characters character-create character-select character-menu online-profile activities activity-join "
        "activity-leave activity-invite race mission online-session session-public session-solo "
        "session-invite-only session-invite session-accept home home-move home-spawn home-route home-inside "
        "home-invite home-knock home-letin home-leave home-kick home-measure home-try home-check homes money-give "
        "money-take money furnish pv pv-register pv-request pv-release pv-list pv-select creator creator-set "
        "creator-reset emote emote-stop emotes nametags minigolf streetrace taxi rob rob-site pool spawncar dv "
        "getin getout vehicle heal-self repair-car lock-car unlock-car player-list voice-state chat players";
    bool changed = false;
    if (const auto *cmd = find(over, "player_commands"); cmd && exactList(*cmd, "no_session", ""))
        if (const auto added = addedTo(*cmd, "allowed", commands)) {
            const auto shipped = onlineCommands();
            for (const auto &name : *added)
                if (!shipped.contains(name)) own.push_back(name);
            if (own.empty()) {
                over.set("player_commands", without(*cmd, {"allowed", "no_session"}));
                changed = true;
            }
        }
    if (const auto *ui = find(over, "ui"); ui && exactList(*ui, "resources", "hud notifications chat players") &&
        exactList(*ui, "hud_modules", "")) {
        over.set("ui", without(*ui, {"resources", "hud_modules"}));
        changed = true;
    }
    return changed;
}

std::vector<Value> givenFiles() {
    std::vector<Value> out;
    for (const char *text : kGivenFiles)
        if (auto v = scr::parse_toml(text, "gameplay.toml")) out.push_back(v.value());
    return out;
}

/// How many of the settings in `given` the file has too, with the same value.
void compare(const Value &given, const Value *file, std::size_t &all, std::size_t &same) {
    for (const auto &e : given.as_map()) {
        const Value *mine = file ? find(*file, e.key) : nullptr;
        if (e.value.is_map()) compare(e.value, mine, all, same);
        else ++all, same += mine && *mine == e.value;
    }
}

/// `over` without what the mode decides and nobody wrote themselves: values that stand like this in a file SixM gave out.
Value edited(const Value &over, const Value &mode, const std::vector<const Value *> &given, const std::string &prefix, std::vector<std::string> &dropped) {
    Value::Map out;
    for (const auto &e : over.as_map()) {
        const Value *theirs = find(mode, e.key);
        std::vector<const Value *> stock;
        for (const Value *g : given)
            if (const Value *v = find(*g, e.key)) stock.push_back(v);
        if (theirs && theirs->is_map() && e.value.is_map()) {
            out.push_back({e.key, edited(e.value, *theirs, stock, prefix + e.key + ".", dropped)});
            continue;
        }
        if (theirs && !(*theirs == e.value) && std::any_of(stock.begin(), stock.end(), [&](const Value *v) { return *v == e.value; }))
            dropped.push_back(prefix + e.key);
        else out.push_back(e);
    }
    return Value(std::move(out));
}

struct Layer {
    Value value;
    std::string source;
};

Layer load(const fs::path &dataDir, const std::string &name) {
    const fs::path file = dataDir / "modes" / (name + ".toml");
    std::string text, source;
    if (fs::exists(file)) {
        std::ifstream in(file, std::ios::binary);
        std::ostringstream s;
        s << in.rdbuf();
        text = s.str();
        source = file.string();
    } else {
        text = builtInText(name);
        source = "built-in";
        if (text.empty()) {
            std::string known;
            for (const auto &b : builtIn())
                known += (known.empty() ? "" : ", ") + b;
            throw std::runtime_error("mode \"" + name + "\" does not exist: the built-in modes are " + known + ", or write " + file.string());
        }
    }
    auto parsed = scr::parse_toml(text, source == "built-in" ? "mode " + name : source);
    if (!parsed)
        throw std::runtime_error(parsed.error().message());
    const Value *mode = find(parsed.value(), "mode");
    if (!mode || !mode->is_map())
        throw std::runtime_error((source == "built-in" ? "mode " + name : source) + ": a [mode] table with name = \"" + name + "\" is required");
    for (const auto &e : mode->as_map())
        if (e.key != "name" && e.key != "description" && e.key != "extends")
            throw std::runtime_error(source + ": [mode] has an unknown key \"" + e.key + "\" (name, description, extends)");
    const Value *n = find(*mode, "name");
    if (!n || !n->is_string() || n->as_string() != name)
        throw std::runtime_error(source + ": [mode] name must be \"" + name + "\" (the file name)");
    return {parsed.value(), source};
}

// [client]: the keys a client reads, with their types and ranges.
void checkClient(const Value &client) {
    auto fail = [](const std::string &what) { throw std::runtime_error("[client] " + what); };
    auto keysOf = [&](const Value &t, const std::string &where, std::initializer_list<std::string_view> allowed) {
        if (!t.is_map())
            fail(where + " must be a table");
        for (const auto &e : t.as_map())
            if (std::find(allowed.begin(), allowed.end(), e.key) == allowed.end()) {
                std::string list;
                for (auto a : allowed)
                    list += (list.empty() ? "" : ", ") + std::string(a);
                fail(where + ": unknown key \"" + e.key + "\" (" + list + ")");
            }
    };
    auto strings = [&](const Value *v, const std::string &where, std::initializer_list<std::string_view> allowed) {
        if (!v)
            return;
        if (!v->is_array())
            fail(where + " must be a list");
        for (const auto &x : v->as_array())
            if (!x.is_string() || std::find(allowed.begin(), allowed.end(), x.as_string()) == allowed.end()) {
                std::string list;
                for (auto a : allowed)
                    list += (list.empty() ? "" : ", ") + std::string(a);
                fail(where + ": \"" + (x.is_string() ? x.as_string() : x.to_string()) + "\" is not one of " + list);
            }
    };
    keysOf(client, "", {"nametags", "keybinds", "menu", "hud", "world", "command_keys"});
    if (const Value *t = find(client, "nametags")) {
        keysOf(*t, "nametags", {"show", "distance_m", "roles"});
        if (const Value *s = find(*t, "show"); s && (!s->is_string() || (s->as_string() != "all" && s->as_string() != "none" && s->as_string() != "staff")))
            fail("nametags.show is \"all\", \"none\" or \"staff\" (only operators see name tags)");
        if (const Value *d = find(*t, "distance_m"); d && (!(d->is_int() || d->kind() == Value::Kind::Number) || d->as_number() < 1 || d->as_number() > 500))
            fail("nametags.distance_m is 1-500");
        if (const Value *r = find(*t, "roles"); r && !r->is_bool())
            fail("nametags.roles is true or false (operators' role tag next to their name)");
    }
    if (const Value *k = find(client, "keybinds")) {
        keysOf(*k, "keybinds", {"menu", "player_list", "chat", "push_to_talk"});
        for (const auto &e : k->as_map()) {
            const bool ok = e.value.is_string() && !e.value.as_string().empty() && e.value.as_string().size() <= 12 &&
                            std::all_of(e.value.as_string().begin(), e.value.as_string().end(),
                                        [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; });
            if (!ok)
                fail("keybinds." + e.key + " is a key name such as \"F8\", \"Z\", \"T\", \"CAPSLOCK\" (A-Z, 0-9, _)");
        }
    }
    if (const Value *m = find(client, "menu")) {
        keysOf(*m, "menu", {"sections"});
        strings(find(*m, "sections"), "menu.sections", {"vehicles", "players", "chat", "voice", "controls", "server_info"});
    }
    if (const Value *h = find(client, "hud")) {
        keysOf(*h, "hud", {"hide"});
        strings(find(*h, "hide"), "hud.hide", {"minimap", "health", "armour", "wanted", "weapon", "money", "status", "online_map", "area_name", "vehicle_name"});
    }
    if (const Value *w = find(client, "world")) {
        keysOf(*w, "world", {"wanted_level", "police_dispatch", "ambient_vehicles", "ambient_peds", "lock_on", "idle_camera", "vehicle_keys"});
        for (const auto &e : w->as_map())
            if (!e.value.is_bool())
                fail("world." + e.key + " is true or false");
    }
    if (const Value *k = find(client, "command_keys")) {
        if (!k->is_map() || k->as_map().size() > command_keys::most)
            fail("command_keys is a table of at most " + std::to_string(command_keys::most) + " keys: X = \"handsup\"");
        for (const auto &e : k->as_map()) {
            if (!command_keys::code(e.key))
                fail("command_keys: \"" + e.key + "\" is not a key it can use (A-Z without W, A, S, D, E and F, 0-9, NUM0-NUM9)");
            if (!e.value.is_string() || !command_keys::command(e.value.as_string()))
                fail("command_keys." + e.key + " is a player command without the slash, such as \"handsup\" (1-" + std::to_string(command_keys::longest) + " characters)");
        }
    }
}

} // namespace

std::vector<std::string> builtIn() {
    std::vector<std::string> names;
    for (const auto &m : kBuiltInModes)
        names.emplace_back(m.name);
    return names;
}

std::string builtInText(const std::string &name) {
    for (const auto &m : kBuiltInModes)
        if (name == m.name)
            return m.text;
    return {};
}

void setCommandLine(std::string name) { commandLineMode = std::move(name); }

std::string requested(const Value &gameplay, std::string *from) {
    auto pick = [&](std::string name, const char *source) {
        if (from)
            *from = source;
        if (!validName(name))
            throw std::runtime_error(std::string(source) + ": mode \"" + name.substr(0, 40) + "\" is not a mode name (1-32 of a-z 0-9 _ -)");
        return name;
    };
    if (!commandLineMode.empty())
        return pick(commandLineMode, "--server-mode");
    if (const char *env = std::getenv("SIXM_MODE"); env && *env)
        return pick(env, "SIXM_MODE");
    if (const Value *m = find(gameplay, "mode")) {
        if (!m->is_string())
            throw std::runtime_error("gameplay.toml: mode = \"<name>\" is a string at the top of the file, before any [section]");
        if (!m->as_string().empty())
            return pick(m->as_string(), "gameplay.toml");
    }
    if (from)
        from->clear();
    return {};
}

std::pair<std::string, std::string> misplaced(const fs::path &dataDir, const Value &gameplay) {
    if (!gameplay.is_map())
        return {};
    for (const auto &e : gameplay.as_map()) {
        const Value *m = find(e.value, "mode");
        if (!m || !m->is_string() || !validName(m->as_string()))
            continue;
        const std::string &name = m->as_string();
        if (e.key == "listing" && (name == "online" || name == "freeroam"))
            continue;
        std::error_code ec;
        if (!builtInText(name).empty() || fs::exists(dataDir / "modes" / (name + ".toml"), ec))
            return {e.key, name};
    }
    return {};
}

Value merge(const Value &base, const Value &over) {
    if (!base.is_map() || !over.is_map())
        return over;
    Value out = base;
    for (const auto &e : over.as_map()) {
        const std::string &k = e.key;
        if (k.size() > 1 && (k.back() == '+' || k.back() == '-')) {
            const std::string target = k.substr(0, k.size() - 1);
            if (!e.value.is_array())
                throw std::runtime_error("\"" + k + "\" must be a list");
            Value::Array list;
            if (const Value *cur = out.find(target)) {
                if (!cur->is_array())
                    throw std::runtime_error("\"" + k + "\" edits \"" + target + "\", which is not a list");
                list = cur->as_array();
            }
            for (const auto &item : e.value.as_array()) {
                auto it = std::find(list.begin(), list.end(), item);
                if (k.back() == '+' && it == list.end())
                    list.push_back(item);
                else if (k.back() == '-' && it != list.end())
                    list.erase(it);
            }
            out.set(target, Value(std::move(list)));
            continue;
        }
        const Value *cur = out.find(k);
        out.set(k, cur && cur->is_map() && e.value.is_map() ? merge(*cur, e.value) : e.value);
    }
    return out;
}

Value apply(const fs::path &dataDir, const std::string &name, const Value &gameplay, Mode &out) {
    out = {};
    std::vector<Layer> layers;
    std::set<std::string> seen;
    for (std::string next = name; !next.empty();) {
        if (!seen.insert(next).second)
            throw std::runtime_error("mode " + name + ": \"extends\" goes round in a circle at " + next);
        if (seen.size() > 8)
            throw std::runtime_error("mode " + name + ": more than 8 modes extend each other");
        Layer layer = load(dataDir, next);
        const Value &mode = *find(layer.value, "mode");
        const Value *ext = find(mode, "extends");
        if (ext && (!ext->is_string() || (!ext->as_string().empty() && !validName(ext->as_string()))))
            throw std::runtime_error(layer.source + ": [mode] extends is the name of another mode");
        if (next == name)
            if (const Value *d = find(mode, "description"); d && d->is_string())
                out.description = d->as_string();
        layers.push_back(std::move(layer));
        next = ext ? ext->as_string() : std::string{};
    }
    std::reverse(layers.begin(), layers.end());
    Value cfg = Value(Value::Map{});
    for (const auto &l : layers) {
        out.chain.push_back(find(*find(l.value, "mode"), "name")->as_string());
        out.sources.push_back(l.source);
        try {
            cfg = merge(cfg, without(l.value, {"mode"}));
        } catch (const std::runtime_error &e) {
            throw std::runtime_error(l.source + ": " + e.what());
        }
    }
    out.name = name;
    Value over = without(gameplay, {"mode"});
    // A data-folder mode with the same name is the host's own policy.
    if (name == "roleplay" && out.sources.back() == "built-in")
        out.communityDefaults = communityRoleplay(over, out.ownCommands);
    // The files SixM gives out are whole servers of another kind: under a mode line they would leave little of this one. Only a
    // file that is still mostly one of them; in any other every line is the owner's.
    if (name == "arcade" && out.sources.back() == "built-in") {
        const auto files = givenFiles();
        std::vector<const Value *> given;
        bool derived = false;
        for (const auto &f : files) {
            std::size_t all = 0, same = 0;
            compare(f, &over, all, same);
            derived = derived || same * 2 >= all;
            given.push_back(&f);
        }
        if (derived) over = edited(over, cfg, given, "", out.untouched);
    }
    replacedKeys(cfg, over, "", out.replaced);
    const auto commandsOf = [](const Value &v) {
        std::vector<std::string> names;
        const Value *t = find(v, "player_commands"), *list = t ? find(*t, "allowed") : nullptr;
        if (list && list->is_array())
            for (const auto &c : list->as_array())
                if (c.is_string())
                    names.push_back(c.as_string());
        return names;
    };
    // What the mode itself brings, not what it extends: a list that leaves those out is an owner's choice as before.
    std::vector<std::string> brings;
    if (const Value *t = find(layers.back().value, "player_commands"))
        for (const char *key : {"allowed", "allowed+"})
            if (const Value *list = find(*t, key); list && list->is_array())
                for (const auto &c : list->as_array())
                    if (c.is_string())
                        brings.push_back(c.as_string());
    try {
        cfg = merge(cfg, over);
    } catch (const std::runtime_error &e) {
        throw std::runtime_error(std::string("gameplay.toml: ") + e.what());
    }
    if (const Value *t = find(over, "player_commands"); t && find(*t, "allowed")) {
        const auto have = commandsOf(cfg);
        for (const auto &c : brings)
            if (std::find(have.begin(), have.end(), c) == have.end())
                out.missingCommands.push_back(c);
        // The list setup writes was there before the owner chose heroes: nobody left /hero out of it. It is one that has every
        // command of the mode heroes extends. A shorter list is the owner's own and stays as it is; "allowed-" takes them out.
        // Without /arcade there is no arcade: it is added to any list.
        if ((name == "heroes" || name == "arcade") && out.sources.back() == "built-in" && !out.missingCommands.empty()) {
            Value base = Value(Value::Map{});
            for (std::size_t i = 0; i + 1 < layers.size(); ++i)
                base = merge(base, without(layers[i].value, {"mode"}));
            const auto extended = commandsOf(base);
            const auto listed = [](const std::vector<std::string> &all, const std::string &c) { return std::find(all.begin(), all.end(), c) != all.end(); };
            const auto own = commandsOf(over);
            std::vector<std::string> removed;
            if (const Value *list = find(*t, "allowed-"); list && list->is_array())
                for (const auto &c : list->as_array())
                    if (c.is_string()) removed.push_back(c.as_string());
            if (name == "arcade" || std::all_of(extended.begin(), extended.end(), [&](const std::string &c) { return listed(own, c); })) {
                Value cmds = *find(cfg, "player_commands");
                Value::Array all = find(cmds, "allowed")->as_array();
                for (const auto &c : out.missingCommands)
                    if (!listed(removed, c)) {
                        all.push_back(Value(c));
                        out.addedCommands.push_back(c);
                    }
                cmds.set("allowed", Value(std::move(all)));
                cfg.set("player_commands", std::move(cmds));
                out.missingCommands.clear();
            }
        }
    }
    // A host can deliberately omit the picker. Keep that choice and let the stock
    // character resource resume the last character instead of waiting indefinitely.
    if (name == "roleplay" && out.sources.back() == "built-in") {
        const auto *ui = find(cfg, "ui");
        const auto *pages = ui ? find(*ui, "resources") : nullptr;
        const auto *config = find(cfg, "resource_config");
        const auto *chars = config ? find(*config, "gameplay.characters") : nullptr;
        if (pages && pages->is_array() && chars && chars->is_map() &&
            std::none_of(pages->as_array().begin(), pages->as_array().end(), [](const Value &page) {
                return page.is_string() && page.as_string() == "character";
            })) {
            Value updated = *chars, overrides = *config;
            const auto *customConfig = find(over, "resource_config");
            const auto *customChars = customConfig ? find(*customConfig, "gameplay.characters") : nullptr;
            // Hosts with a custom selection flow can still opt out of either default.
            for (const char *key : {"auto_create", "auto_select"}) {
                if (customChars && find(*customChars, key)) continue;
                updated.set(key, Value(true));
                out.characterFallback = true;
            }
            overrides.set("gameplay.characters", std::move(updated));
            cfg.set("resource_config", std::move(overrides));
        }
    }
    return cfg;
}

const std::vector<std::string> *startList(const Value &cfg, std::vector<std::string> &storage) {
    const Value *r = find(cfg, "resources");
    if (!r)
        return nullptr;
    if (!r->is_map())
        throw std::runtime_error("gameplay.toml: [resources] must be a table (start = [\"id\", ...])");
    for (const auto &e : r->as_map())
        if (e.key != "start" && e.key != "update_unedited")
            throw std::runtime_error("gameplay.toml: [resources] has an unknown key \"" + e.key + "\" (start, update_unedited)");
    const Value *s = find(*r, "start");
    if (!s)
        return nullptr;
    if (!s->is_array())
        throw std::runtime_error("gameplay.toml: [resources] start is a list of resource ids");
    storage.clear();
    for (const auto &x : s->as_array()) {
        if (!x.is_string() || !scr::valid_resource_id(x.as_string()))
            throw std::runtime_error("[resources] start: \"" + (x.is_string() ? x.as_string() : x.to_string()) + "\" is not a resource id");
        if (std::find(storage.begin(), storage.end(), x.as_string()) == storage.end())
            storage.push_back(x.as_string());
    }
    return &storage;
}

bool updateUnedited(const Value &cfg) {
    const Value *r = find(cfg, "resources");
    const Value *v = r ? find(*r, "update_unedited") : nullptr;
    if (v && !v->is_bool())
        throw std::runtime_error("gameplay.toml: [resources] update_unedited is true or false");
    return !v || v->as_bool();
}

std::string clientOptionsJson(const Value &cfg) {
    const Value *client = find(cfg, "client");
    if (!client)
        return "{}";
    checkClient(*client);
    std::string text = json(*client);
    if (text.size() > 1500)
        throw std::runtime_error("[client] is " + std::to_string(text.size()) + " bytes as JSON; at most 1500");
    return text;
}

Value clientOptionsFor(const Value &cfg, const Value &before, const Value &over) {
    if (!over.is_nil()) {
        const std::size_t known = over.is_map() ? std::size_t(!!find(over, "world")) + std::size_t(!!find(over, "command_keys")) : 0;
        if (!known || over.as_map().size() != known)
            throw std::runtime_error("expects {world = {name = true | false}, command_keys = {X = \"handsup\"}} (as [client.world] and "
                                     "[client.command_keys], one of them or both) or nil");
        checkClient(over);
    }
    const Value *client = find(cfg, "client"), *base = client ? find(*client, "world") : nullptr;
    Value world = Value(Value::Map{});
    if (const Value *w = find(before, "world"))
        for (const auto &e : w->as_map()) {
            const Value *own = base ? find(*base, e.key) : nullptr;
            world.set(e.key, own ? *own : Value(true));  // an option the server does not name: the game as it is
        }
    if (const Value *w = find(over, "world"))
        for (const auto &e : w->as_map()) world.set(e.key, e.value);
    Value out = Value(Value::Map{});
    out.set("world", std::move(world));
    // The player's keys are a whole list: theirs, or the server's own again.
    if (const Value *k = find(over, "command_keys")) out.set("command_keys", *k);
    else if (find(before, "command_keys")) {
        const Value *own = client ? find(*client, "command_keys") : nullptr;
        out.set("command_keys", own ? *own : Value(Value::Map{}));
    }
    return out;
}

} // namespace sixm::modes
