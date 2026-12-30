// Server modes (docs/developers/SERVER_MODES.md): what kind of server this is (freeroam, online,
// roleplay or a mode of your own), as data plus resources.
//
// A mode is a TOML layer with the same sections as gameplay.toml, plus:
//   [mode]       name, description, extends (another mode, applied first)
//   [resources]  start = [ids]: the resources this server starts (with their dependencies); the
//                others in resources/ stay installed and stopped (resource ensure starts one)
//   [client]     options sent to every player in the ui.profile event: name tags, keybinds, F8 menu
//                sections, native HUD parts, world features (validated here)
//
// The effective configuration is: the extended modes, then the mode, then gameplay.toml on top.
// Tables merge key by key; other values replace. In a later layer a key "name+" appends to the list
// "name" (skipping items it has) and "name-" removes items from it, so gameplay.toml can say
// `[resources] "start+" = ["acme.taxi"]` or `[player_commands] "allowed-" = ["spawncar"]`.
//
// Which mode: `sixm-server --server-mode <name>`, else the SIXM_MODE environment variable (the Pterodactyl
// egg's variable), else `mode = "<name>"` at the top of gameplay.toml. None: gameplay.toml alone, as
// before modes existed. `modes/<name>.toml` in the data folder overrides a built-in mode of that name.
#pragma once

#include <msix/scripting/value.hpp>

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace sixm::modes {

using msix::script::Value;

struct Mode {
    std::string name;                 ///< Empty: no mode.
    std::string description;
    std::vector<std::string> chain;   ///< Applied in this order (the base first), the mode last.
    std::vector<std::string> sources; ///< Where each came from: "built-in" or the file path.
    /// Settings of the mode that gameplay.toml replaces (lists and values, as "section.key"): a
    /// full gameplay.toml from before modes hides most of a mode, and the server says so.
    std::vector<std::string> replaced;
    bool communityDefaults = false;  ///< Legacy community preset inherited the Roleplay command or UI lists.
    /// Commands an owner added to that preset's list: the list stays theirs, Roleplay's commands are off.
    std::vector<std::string> ownCommands;
    /// Commands the mode adds that gameplay.toml's own [player_commands] allowed leaves out: players cannot use them.
    std::vector<std::string> missingCommands;
    /// Settings in gameplay.toml that are still as SixM's own files have them: the arcade mode's are used instead.
    std::vector<std::string> untouched;
    /// Commands of the heroes mode added to a list that has all of freeroam's (the one setup writes), or of the arcade mode.
    std::vector<std::string> addedCommands;
    bool characterFallback = false;  ///< Character picker disabled. Select last character at sign-in.
};

/// Built-in modes: arcade, freeroam, heroes, online, roleplay (server/modes/*.toml, compiled in).
[[nodiscard]] std::vector<std::string> builtIn();
/// The TOML text of a built-in mode, or empty.
[[nodiscard]] std::string builtInText(const std::string &name);

/// --server-mode on the command line (main.cpp); wins over SIXM_MODE and gameplay.toml.
void setCommandLine(std::string name);
/// The mode asked for, and where from ("--server-mode", "SIXM_MODE", "gameplay.toml"); empty name: none.
[[nodiscard]] std::string requested(const Value &gameplay, std::string *from = nullptr);

/// A mode named where it does nothing: [listing] mode is only the word the server list shows, and a `mode` line below any
/// other [section] belongs to that section. {the section, the mode}, or two empty strings. Only without a mode; "online" and
/// "freeroam" under [listing] are ordinary there (the presets have them).
[[nodiscard]] std::pair<std::string, std::string> misplaced(const std::filesystem::path &dataDir, const Value &gameplay);

/// Merges `over` onto `base` with the rules above.
[[nodiscard]] Value merge(const Value &base, const Value &over);

/// The effective configuration for `name` (non-empty) with gameplay.toml on top. Throws
/// std::runtime_error naming the file and the problem (unknown mode, cycle, bad [mode] table).
[[nodiscard]] Value apply(const std::filesystem::path &dataDir, const std::string &name, const Value &gameplay, Mode &out);

/// [resources] start of the effective configuration: the ids to start, or nullptr when the server
/// starts every resource (no list). Throws on an invalid list.
[[nodiscard]] const std::vector<std::string> *startList(const Value &cfg, std::vector<std::string> &storage);

/// [resources] update_unedited (default true): resources nobody edited follow the server package (server/stock_resources.hpp).
[[nodiscard]] bool updateUnedited(const Value &cfg);

/// The [client] table as compact JSON for the ui.profile event ("{}" when absent). Throws
/// std::runtime_error naming an unknown key or a value out of range.
[[nodiscard]] std::string clientOptionsJson(const Value &cfg);

/// One player's own [client.world] options and [client.command_keys] options (msix.players.set_client_options): what the "client.options" event tells the
/// game: the server's value for every option `before` had changed, then `over` ({world = {name = bool}}, or nil for the
/// server's own options). Throws std::runtime_error naming what is wrong.
[[nodiscard]] Value clientOptionsFor(const Value &cfg, const Value &before, const Value &over);

} // namespace sixm::modes
