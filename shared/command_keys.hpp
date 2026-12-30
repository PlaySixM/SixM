#pragma once
// gameplay.toml [client.command_keys]: a key that runs one of the server's own player commands, as if the player had
// typed it (X = "handsup"). The server checks the table (server/modes.cpp) and sends it with the other [client] options;
// msix.players.set_client_options changes it for one player. The client presses nothing by itself: one key press, one
// command, and the server decides about it like about any typed one.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::command_keys {

inline constexpr std::size_t most = 16, longest = 100;  ///< keys a server, characters a command
inline constexpr std::uint64_t restMs = 300;            ///< between two commands

/// A-Z, 0-9 and NUM0-NUM9 as Windows virtual keys; 0: not a key a server can have. W, A, S, D walk, E and F are the
/// game's use and get-in keys, and every F key is a page's or the port's.
inline std::uint32_t code(std::string_view name) {
    if (name.size() == 1) {
        const char c = name.front();
        if (c >= '0' && c <= '9') return std::uint32_t(c);
        if (c >= 'A' && c <= 'Z' && std::string_view("WASDEF").find(c) == std::string_view::npos) return std::uint32_t(c);
        return 0;
    }
    if (name.size() == 4 && name.starts_with("NUM") && name[3] >= '0' && name[3] <= '9') return 0x60u + std::uint32_t(name[3] - '0');
    return 0;
}
/// One command line, without the slash: "handsup", "me waves".
inline bool command(std::string_view line) {
    if (line.empty() || line.size() > longest || line.front() == ' ' || line.front() == '/') return false;
    for (const char c : line)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) return false;
    return true;
}

struct Key {
    std::uint32_t vk{};
    std::string line;
};

/// The keys in the options of a ui.profile or client.options event; nullopt: the event does not name them. Whatever is
/// not valid is left out, so a newer server never breaks this client. A template: the server is built without the client's JSON.
template <class Json> std::optional<std::vector<Key>> read(const Json *options) {
    const auto *table = options && options->is_object() ? options->find("command_keys") : nullptr;
    if (!table || !table->is_object()) return std::nullopt;
    std::vector<Key> out;
    for (const auto &[name, line] : table->object())
        if (const auto vk = code(name); vk && line.is_string() && command(line.string()) && out.size() < most) out.push_back({vk, line.string()});
    return out;
}

/// Which command a press means. A key that was down already when the player came back to the game is no press.
class Presses {
  public:
    void set(std::vector<Key> keys) { keys_ = std::move(keys), held_.assign(keys_.size(), true); }
    [[nodiscard]] bool empty() const { return keys_.empty(); }
    /// `listening`: the game has the keyboard and no page, menu or text box of SixM is open. `down(vk)`: held now.
    template <class Down> std::string update(std::uint64_t now, bool listening, Down &&down) {
        std::string pressed;
        for (std::size_t i = 0; i < keys_.size(); ++i) {
            const bool is = !listening || down(keys_[i].vk);
            if (listening && is && !held_[i] && pressed.empty() && now >= next_) pressed = keys_[i].line, next_ = now + restMs;
            held_[i] = is;
        }
        return pressed;
    }

  private:
    std::vector<Key> keys_;
    std::vector<bool> held_;
    std::uint64_t next_{};
};

} // namespace sixm::command_keys
