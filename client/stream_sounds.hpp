#pragma once
// Server sounds on the client (docs/developers/STREAM_CONTENT.md "Sounds"): the stream.sound notice (play, move, stop)
// names one of the server's stream sounds by resource and name; the file must be one this client downloaded and checked
// (client/stream_fetch.hpp). It is read from the cache, its SHA-256 and Ogg Opus structure checked again, and played by
// voice::Sounds in the client's own audio output.
#include "client/stream_fetch.hpp"
#include "client/voice/sounds.hpp"
#include "shared/json.hpp"

#include <msix/runtime/sdk/json.hpp>

#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <string>

namespace sixm::client {

class StreamSoundPlayer {
  public:
    StreamSoundPlayer(const StreamFetcher &files, voice::Sounds &sounds) : files_(files), sounds_(sounds) {}

    /// Reads a server notice; true when it was a stream.sound event.
    bool notice(std::string_view text) {
        namespace json = msix::rt::json;
        if (text.empty() || text.front() != '{' || text.find("\"stream.sound\"") == std::string_view::npos) return false;
        json::Value v;
        json::ParseError err;
        if (!json::parse(text, v, err) || !v.is_object()) return false;
        const auto *n = v.find("name"), *d = v.find("data");
        if (!n || !n->is_string() || n->string() != "stream.sound" || !d || !d->is_object()) return false;
        const auto *op = d->find("op"), *id = d->find("id");
        if (!op || !op->is_string() || !id || !id->is_integer() || id->number() < 1) return true;
        const Id soundId = static_cast<Id>(id->number());
        float at[3]{};
        bool positional = false;
        if (const auto *a = d->find("at"); a && a->is_array() && a->array().size() == 3) {
            positional = true;
            for (int i = 0; i < 3; ++i) {
                const auto &c = a->array()[i];
                if (!c.is_number() || !std::isfinite(c.number())) positional = false;
                else at[i] = static_cast<float>(c.number());
            }
        }
        if (op->string() == "stop") {
            sounds_.stop(soundId);
            return true;
        }
        if (op->string() == "move") {
            if (positional) sounds_.move(soundId, at[0], at[1], at[2]);
            return true;
        }
        if (op->string() != "play") return true;
        const auto *res = d->find("resource"), *name = d->find("name"), *hash = d->find("hash");
        if (!res || !res->is_string() || !name || !name->is_string() || !hash || !hash->is_string()) return true;
        auto clip = load(res->string(), name->string(), hash->string());
        if (!clip) return true;
        voice::SoundStart s;
        s.id = soundId;
        s.clip = clip;
        s.positional = positional;
        s.x = at[0], s.y = at[1], s.z = at[2];
        auto number = [&](const char *key, float fallback, float lo, float hi) {
            const auto *x = d->find(key);
            return x && x->is_number() && std::isfinite(x->number()) ? std::clamp(static_cast<float>(x->number()), lo, hi) : fallback;
        };
        s.range = number("range", 30, 1, 200);
        s.volume = number("volume", 1, 0, 1);
        const auto *loop = d->find("loop");
        s.loop = loop && loop->is_bool() && loop->boolean();
        const bool ok = sounds_.play(s);
        std::cout << "{\"event\":\"sound_play\",\"id\":" << soundId << ",\"resource\":\"" << jsonEscape(res->string()) << "\",\"name\":\""
                  << jsonEscape(name->string()) << "\",\"ok\":" << (ok ? "true" : "false") << ",\"positional\":" << (positional ? "true" : "false")
                  << "}\n";
        return true;
    }

  private:
    std::shared_ptr<const stream::OggOpus> load(const std::string &resource, const std::string &name, const std::string &hash) {
        if (auto it = clips_.find(hash); it != clips_.end()) return it->second;
        const auto file = files_.sound(resource, name);
        auto missing = [&](const char *why) {
            std::cout << "{\"event\":\"sound_missing\",\"resource\":\"" << jsonEscape(resource) << "\",\"name\":\"" << jsonEscape(name)
                      << "\",\"error\":\"" << why << "\"}\n";
            return nullptr;
        };
        if (!file) return missing("not downloaded (declined, off, or still downloading)");
        std::ifstream in(*file, std::ios::binary);
        std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (content::sha256Hex(data) != hash) return missing("the cached file does not match");
        auto clip = std::make_shared<stream::OggOpus>();
        std::string err;
        if (!stream::checkOggOpus(data, *clip, err)) return missing("not a valid sound");
        if (clips_.size() >= 64) clips_.clear();  // keep at most 64 decoded-ready clips
        clips_[hash] = clip;
        return clip;
    }

    const StreamFetcher &files_;
    voice::Sounds &sounds_;
    std::map<std::string, std::shared_ptr<const stream::OggOpus>> clips_;
};

} // namespace sixm::client
