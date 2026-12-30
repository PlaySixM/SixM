#pragma once
// One file's check for its kind (docs/developers/STREAM_CONTENT.md): the server runs it before it offers a file, the
// player's client again before it keeps one. Header only, so the client needs nothing of the server.
#include "shared/ogg_opus.hpp"
#include "shared/png_image.hpp"
#include "shared/stream_rules.hpp"
#include "shared/sxm.hpp"

#include <string>
#include <string_view>

namespace sixm::stream {

/// "" when `bytes` is a valid file of `kind` within the caps; else why not.
inline std::string checkFile(Kind kind, std::string_view bytes, const Limits &limits = {}) {
    std::string error;
    switch (kind) {
    case Kind::sound: {
        if (bytes.size() > limits.sound) return "larger than " + std::to_string(limits.sound >> 20) + " MiB";
        OggOpus o;
        if (!checkOggOpus(bytes, o, error, limits.soundSeconds)) return "not a valid Ogg Opus sound: " + error;
        return {};
    }
    case Kind::texture: {
        if (bytes.size() > limits.texture) return "larger than " + std::to_string(limits.texture >> 20) + " MiB";
        Image img;
        if (!decodePng(bytes, img, error, limits.textureSide)) return "not a valid PNG: " + error;
        return {};
    }
    case Kind::model: {
        if (bytes.size() > limits.model) return "larger than " + std::to_string(limits.model >> 20) + " MiB";
        Sxm m;
        if (!checkSxm(bytes, m, error)) return "not a valid SixM mesh: " + error;
        return {};
    }
    }
    return "unknown kind";
}

} // namespace sixm::stream
