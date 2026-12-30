#pragma once
// msix.interact, the network client's part (adapters/larp/interact_records.hpp, server/interact.hpp).
//
// InteractState turns the server's notices into the InteractRecord the game module draws from:
//   sixm.interact.show {n, title, options {id, label, key?}, entity | x, y, z | models, radius, height, vehicle}
//   sixm.interact.hide {n}   sixm.interact.react {entity, kind, to, serial}
// and the module's InteractPress into the command that tells the server. Every field is checked and bounded; a notice that
// does not fit is dropped whole. InteractLink owns the record's mapping and republishes it every 500 ms (the module drops
// one older than 5 s, so a client that went away leaves no prompt behind).
#include "adapters/larp/interact_records.hpp"
#include "adapters/larp/observation_channel.hpp"
#include "shared/presentation.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sixm::client {

class InteractState {
  public:
    using Record = larp::InteractRecord;
    using Prompt = larp::InteractPrompt;
    const Record &record() const { return r_; }
    void clear() { r_ = Record{}; }

    /// One server notice (the client's raw text). True when the record changed.
    bool apply(std::string_view wire, std::uint64_t now) {
        if (wire.size() > 8192 || wire.find("\"sixm.interact.") == std::string_view::npos) return false;
        namespace json = msix::rt::json;
        json::Value msg;
        json::ParseError error;
        if (!json::parse(wire, msg, error) || !msg.is_object()) return false;
        const auto *t = msg.find("t"), *name = msg.find("name"), *data = msg.find("data");
        if (!t || !t->is_string() || t->string() != "event" || !name || !name->is_string() || !data || !data->is_object()) return false;
        if (name->string() == "sixm.interact.show") return show(*data);
        if (name->string() == "sixm.interact.hide") return hide(*data);
        if (name->string() == "sixm.interact.react") return react(*data, now);
        return false;
    }

    /// The game module's press as the command for the server; empty when it is old, already taken or names an option this
    /// player is not offered any more.
    std::string command(const larp::InteractPress &p, std::uint64_t now) {
        if (p.version != 1 || !p.serial || p.serial <= taken_ || !larp::interactFresh(p.stamp, now, larp::interactPressMs)) return {};
        taken_ = p.serial;
        for (std::uint32_t i = 0; i < r_.count; ++i) {
            const Prompt &q = r_.prompts[i];
            if (q.n != p.n) continue;
            for (std::uint32_t k = 0; k < q.options; ++k)
                if (!std::strncmp(q.option[k].id, p.option, sizeof p.option) && !std::strncmp(q.option[k].label, p.label, sizeof p.label))
                    return R"(ui {"id":4,"method":"sixm.interact.use","params":{"n":)" + std::to_string(q.n) + R"(,"option":")" +
                           q.option[k].id + R"(","label":")" + escaped(q.option[k].label) + "\"}}";
        }
        return {};
    }

    /// The keys that open the server's pages here, for texts the server writes. A page without a key is left out.
    static std::string keysCommand(const std::vector<std::pair<std::string, std::string>> &pages) {
        std::string list;
        for (const auto &[page, key] : pages)
            if (!key.empty()) list += (list.empty() ? "\"" : ",\"") + escaped(page) + "\":\"" + escaped(key) + '"';
        return R"(ui {"id":5,"method":"sixm.interact.keys","params":{"pages":{)" + list + "}}}";
    }

  private:
    Record r_{};
    std::uint64_t taken_{};
    using Value = msix::rt::json::Value;

    static std::string escaped(std::string_view s) {
        std::string out;
        for (const char c : s) {
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
        return out;
    }
    static bool number(const Value &v, const char *key, double lo, double hi, double &out) {
        const auto *p = v.find(key);
        if (!p || !p->is_number() || !std::isfinite(p->number()) || p->number() < lo || p->number() > hi) return false;
        out = p->number();
        return true;
    }
    static bool id(const Value &v, const char *key, std::uint64_t &out) {
        const auto *p = v.find(key);
        if (!p || !p->is_string() || p->string().empty() || p->string().size() > 20) return false;
        const auto &s = p->string();
        const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
        return r.ec == std::errc{} && r.ptr == s.data() + s.size() && out != 0;
    }
    template <std::size_t N> static bool words(const Value *v, char (&out)[N], bool empty) {
        if (!v || !v->is_string()) return empty && !v;
        const auto &s = v->string();
        if (s.size() >= N || (s.empty() && !empty)) return false;
        for (const unsigned char c : s)
            if (c < 0x20 || c == 0x7F) return false;
        std::memcpy(out, s.data(), s.size());
        return true;
    }

    bool show(const Value &d) {
        Prompt p{};
        double n = 0, radius = 0, height = 0, vehicle = 0;
        if (!number(d, "n", 1, 4294967295., n) || !number(d, "radius", 0.1, 60, radius) || !number(d, "height", 0.1, 20, height) ||
            !number(d, "vehicle", 0, 2, vehicle) || !words(d.find("title"), p.title, true))
            return false;
        p.n = std::uint32_t(n);
        p.radius = float(radius);
        p.height = float(height);
        p.vehicle = std::uint32_t(vehicle);
        const auto *options = d.find("options");
        if (!options || !options->is_array() || options->array().empty() || options->array().size() > Prompt::maxOptions) return false;
        int wanted[Prompt::maxOptions] = {-1, -1, -1, -1};
        for (const auto &o : options->array()) {
            auto &to = p.option[p.options];
            if (!o.is_object() || !words(o.find("id"), to.id, false) || !words(o.find("label"), to.label, false)) return false;
            if (const auto *key = o.find("key"); key && key->is_string()) wanted[p.options] = larp::interactSlot(key->string());
            ++p.options;
        }
        larp::interactAssign(p, wanted);
        double x = 0, y = 0, z = 0;
        if (d.find("entity")) {
            if (!id(d, "entity", p.entity)) return false;
            const auto *who = d.find("player");
            p.target = who && who->is_bool() && who->boolean() ? Prompt::player : Prompt::npc;
        } else if (const auto *models = d.find("models")) {
            if (!models->is_array() || models->array().empty() || models->array().size() > Prompt::maxModels) return false;
            for (const auto &m : models->array()) {
                if (!m.is_string() || m.string().empty() || m.string().size() > 64) return false;
                p.model[p.modelCount++] = murmur64(m.string());
            }
            p.target = Prompt::models;
        } else if (number(d, "x", -1e5, 1e5, x) && number(d, "y", -1e5, 1e5, y) && number(d, "z", -1e4, 1e4, z)) {
            p.target = Prompt::place;
            p.x = float(x), p.y = float(y), p.z = float(z);
        } else return false;
        for (std::uint32_t i = 0; i < r_.count; ++i)
            if (r_.prompts[i].n == p.n) { r_.prompts[i] = p; return true; }
        if (r_.count >= r_.prompts.size()) return false;
        r_.prompts[r_.count++] = p;
        return true;
    }
    bool hide(const Value &d) {
        double n = 0;
        if (!number(d, "n", 0, 4294967295., n)) return false;
        const std::uint32_t was = r_.count;
        std::uint32_t kept = 0;
        for (std::uint32_t i = 0; i < was; ++i)
            if (n != 0 && r_.prompts[i].n != std::uint32_t(n)) r_.prompts[kept++] = r_.prompts[i];
        for (std::uint32_t i = kept; i < was; ++i) r_.prompts[i] = Prompt{};
        r_.count = kept;
        return kept != was;
    }
    bool react(const Value &d, std::uint64_t now) {
        larp::InteractReact e{};
        double serial = 0;
        const auto *kind = d.find("kind");
        if (!id(d, "entity", e.entity) || !id(d, "to", e.to) || !number(d, "serial", 1, 9007199254740991., serial) || !kind || !kind->is_string()) return false;
        const auto &k = kind->string();
        e.kind = k == "greet" ? larp::InteractReact::greet : k == "nod" ? larp::InteractReact::nod : k == "refuse" ? larp::InteractReact::refuse
                 : k == "handover" ? larp::InteractReact::handover : k == "bye" ? larp::InteractReact::bye : k == "face" ? larp::InteractReact::face
                 : k == "attend" ? larp::InteractReact::attend : 0;
        if (!e.kind) return false;
        e.serial = std::uint64_t(serial);
        e.at = now;
        r_.reacts[r_.reactCount++ % Record::maxReacts] = e;
        return true;
    }
};

#ifdef _WIN32
class InteractLink {
    larp::RecordChannel<larp::InteractRecord> channel_;
    InteractState state_;
    DWORD pid_{};
    bool bound_{};
    std::uint64_t nextWrite_{}, nextRead_{}, nextBind_{}, nextKeys_{};
    std::string keysSent_;

  public:
    void notice(std::string_view text, std::uint64_t now) {
        if (state_.apply(text, now)) nextWrite_ = 0;
    }
    void tick(DWORD pid, std::uint64_t now, std::uint64_t self) {
        if (!bound_) {
            if (now < nextBind_) return;
            nextBind_ = now + 1000;
            channel_.close();  // a failed open leaves its half behind
            if (!(bound_ = channel_.open(pid, true))) return;
            pid_ = pid;
        }
        if (now < nextWrite_) return;
        larp::InteractRecord out = state_.record();
        out.pid = pid_;
        out.self = self;
        out.stamp = now ? now : 1;
        if (channel_.transfer(out, true)) nextWrite_ = now + 500;
    }
    /// A key the player pressed at a prompt goes to the server (true). Called while the client holds a live admission.
    template <class Send> bool press(std::uint64_t now, Send send) {
        if (!bound_ || now < nextRead_) return false;
        nextRead_ = now + 30;
        larp::InteractPress p{};
        larp::RecordChannel<larp::InteractPress> channel;  // the game module owns it; opened for this read only
        if (!channel.open(pid_, false) || !channel.transfer(p, false) || p.pid != pid_) return false;
        const std::string command = state_.command(p, now);
        if (!command.empty()) send(command);
        return !command.empty();
    }
    /// Which key opens which server page, sent when it changed (looked at once a second).
    [[nodiscard]] bool keysDue(std::uint64_t now) const { return now >= nextKeys_; }
    template <class Send> void keys(std::uint64_t now, const std::vector<std::pair<std::string, std::string>> &pages, Send send) {
        nextKeys_ = now + 1000;
        std::string command = InteractState::keysCommand(pages);
        if ((pages.empty() && keysSent_.empty()) || command == keysSent_ || !send(command)) return;
        keysSent_ = std::move(command);
    }
    /// Leaving a server: no prompt stays.
    void clear(std::uint64_t now) {
        state_.clear();
        keysSent_.clear();
        nextWrite_ = 0;
        if (bound_) tick(pid_, now, 0);
    }
};
#endif

}  // namespace sixm::client
