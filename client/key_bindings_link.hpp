#pragma once
// Runs on the SixM network loop: the key bindings the F8 menu changes (shared/key_bindings.hpp). This client owns both
// mappings for its game process and keys.cfg (beside voice.cfg, %LOCALAPPDATA%\SixM). It applies a proposal with a
// newer serial only after keys::check() and the caller's apply() (the in-game UI rebinding its hotkeys) accept it,
// and says in KeyStatus what is in effect, or why a proposal was refused.
#include "shared/service.hpp"
#include "adapters/larp/observation_channel.hpp"
#include "shared/key_bindings.hpp"

#include "shared/types.hpp"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace sixm::client {

inline std::filesystem::path defaultKeysFile() {
    if (const char *local = std::getenv("LOCALAPPDATA"); local && *local) return std::filesystem::path(local) / SIXM_SERVICE_FOLDER / "keys.cfg";
    return "keys.cfg";
}

class KeyBindingsLink {
    larp::RecordChannel<keys::KeysRecord> proposals_;
    larp::RecordChannel<keys::KeyStatusRecord> status_;
    larp::RecordChannel<keys::MenuOpenRecord> menuOpen_;
    keys::KeyStatusRecord value_{};
    std::filesystem::path file_;
    Id nextRead_{}, nextWrite_{};
    bool bound_{};

  public:
    explicit KeyBindingsLink(std::filesystem::path file = defaultKeysFile()) : file_(std::move(file)) {
        std::ifstream in(file_, std::ios::binary);
        if (in) {
            std::stringstream text;
            text << in.rdbuf();
            value_.keys = keys::parse(text.str());
        }
    }
    /// Owns both mappings for the game process `pid` (false: another client already does).
    bool bind(DWORD pid) {
        if (bound_) return true;
        if (!proposals_.open(pid, true) || !status_.open(pid, true)) return false;
        (void)menuOpen_.open(pid, true);  // without it the menu counts as closed
        value_.pid = pid;
        bound_ = true;
        return true;
    }
    [[nodiscard]] const keys::Bindings &keys() const { return value_.keys; }
    /// Whether the F8 menu is open (it has the controller then).
    [[nodiscard]] bool menuOpen(Id now) {
        keys::MenuOpenRecord r{};
        return bound_ && menuOpen_.transfer(r, false) && r.open(value_.pid, now);
    }
    /// A text box of the F8 menu is open.
    [[nodiscard]] bool typing(Id now) {
        keys::MenuOpenRecord r{};
        return bound_ && menuOpen_.transfer(r, false) && r.open(value_.pid, now) && r.typing;
    }
    /// The F-keys that open a SixM page now (KeyStatusRecord::pageKeys); a change is published at the next tick.
    void setPageKeys(std::uint32_t mask) {
        if (mask == value_.pageKeys) return;
        value_.pageKeys = mask;
        nextWrite_ = 0;
    }

    /// Takes a newer proposal (every 100 ms) and republishes the status (every 250 ms). pttKey: push to talk in effect
    /// (0: none). apply(bindings, why): the UI takes the bindings, or says why not. Returns true when the keys changed.
    template<class Apply>
    bool tick(Id now, std::uint32_t pttKey, Apply apply) {
        if (!bound_) return false;
        bool changed = false;
        if (now >= nextRead_) {
            nextRead_ = now + 100;
            keys::KeysRecord r{};
            if (proposals_.transfer(r, false) && r.version == keys::KeysRecord::currentVersion && r.pid == value_.pid &&
                r.serial > value_.applied) {
                value_.applied = r.serial;
                std::string why;
                if (r.keys == value_.keys) {
                    value_.refused[0] = 0;
                } else if (keys::check(r.keys, pttKey, &why) && apply(r.keys, why)) {
                    value_.keys = r.keys;
                    value_.refused[0] = 0;
                    save();
                    changed = true;
                } else {
                    copy(why.empty() ? std::string("That key can't be used") : why);
                }
                nextWrite_ = 0;
            }
        }
        if (now >= nextWrite_) {
            value_.stamp = now;
            if (status_.transfer(value_, true)) nextWrite_ = now + 250;
        }
        return changed;
    }

  private:
    void copy(const std::string &text) {
        const std::size_t n = text.size() < sizeof(value_.refused) - 1 ? text.size() : sizeof(value_.refused) - 1;
        std::memcpy(value_.refused, text.data(), n);
        value_.refused[n] = 0;
    }
    void save() const {
        std::error_code ec;
        if (file_.has_parent_path()) std::filesystem::create_directories(file_.parent_path(), ec);
        std::ofstream out(file_, std::ios::binary | std::ios::trunc);
        out << keys::serialize(value_.keys);
    }
};

}  // namespace sixm::client
