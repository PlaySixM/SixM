#include "server/stream_content.hpp"

#include <msix/scripting/manifest.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace sixm::stream {
namespace fs = std::filesystem;
namespace scr = msix::script;

namespace {

[[noreturn]] void fail(const std::string &what) { throw std::runtime_error(what); }

std::string readAll(const fs::path &file, std::uintmax_t size) {
    std::ifstream in(file, std::ios::binary);
    if (!in) fail(file.filename().string() + ": cannot be read");
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (size && !in.read(bytes.data(), static_cast<std::streamsize>(size))) fail(file.filename().string() + ": cannot be read");
    return bytes;
}

std::string stem(const std::string &path) {
    const auto slash = path.rfind('/');
    std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
    const auto dot = name.rfind('.');
    return dot == std::string::npos ? name : name.substr(0, dot);
}

// A sound's name: its path in the stream folder without the extension ("sounds/horn.opus" -> "sounds/horn").
std::string soundName(const std::string &path) {
    const auto dot = path.rfind('.');
    return dot == std::string::npos ? path : path.substr(0, dot);
}

const scr::Value &field(const scr::Value &table, std::string_view key) {
    static const scr::Value nil;
    const auto *v = table.is_map() ? table.find(key) : nullptr;
    return v ? *v : nil;
}

bool flag(const scr::Value &table, std::string_view key, const std::string &where, bool fallback) {
    const auto &v = field(table, key);
    if (v.is_nil()) return fallback;
    if (!v.is_bool()) fail("stream.toml " + where + ": " + std::string(key) + " is true or false");
    return v.as_bool();
}

std::string word(const scr::Value &table, std::string_view key, const std::string &where, bool required) {
    const auto &v = field(table, key);
    if (v.is_nil()) {
        if (required) fail("stream.toml " + where + ": " + std::string(key) + " is missing");
        return {};
    }
    if (!v.is_string()) fail("stream.toml " + where + ": " + std::string(key) + " is text");
    return v.as_string();
}

void onlyKeys(const scr::Value &table, std::initializer_list<std::string_view> keys, const std::string &where) {
    if (!table.is_map()) fail("stream.toml " + where + " must be a table");
    for (const auto &e : table.as_map())
        if (std::find(keys.begin(), keys.end(), e.key) == keys.end())
            fail("stream.toml " + where + " has an unknown key \"" + e.key.substr(0, 40) + "\"");
}

} // namespace

bool protectedName(std::string_view name) {
    // SixM's own interface and the player characters: a server never swaps these for its players.
    static const char *prefixes[] = {"sixm", "player", "mp_", "hud", "minimap", "frontend", "lucia", "jason", "pause_", "phone_"};
    for (const char *p : prefixes)
        if (name.substr(0, std::string_view(p).size()) == p) return true;
    return false;
}

std::string streamFolder(const fs::path &resourceDir) {
    std::ifstream in(resourceDir / "resource.toml", std::ios::binary);
    if (!in) return {};
    std::ostringstream text;
    text << in.rdbuf();
    auto parsed = scr::parse_toml(text.str(), "resource.toml");
    if (!parsed) fail(parsed.error().message());
    const auto &client = field(parsed.value(), "client");
    const auto &stream = field(client, "stream");
    if (stream.is_nil()) return {};
    if (!stream.is_string() || !content::validRelative(stream.as_string()))
        fail("[client] stream is one folder inside the resource, like \"stream\" (letters, digits, . _ -; no hidden or parent "
             "folders)");
    return stream.as_string();
}

std::vector<Entry> readStream(const fs::path &resourceDir, const std::string &resource, const std::string &folder,
                              std::map<std::string, fs::path> &files, std::vector<std::string> &warnings, const Limits &limits,
                              bool allowReplace) {
    std::error_code ec;
    const fs::path root = resourceDir / fs::path(folder);
    if (fs::is_symlink(root, ec) || !fs::is_directory(root, ec)) fail("[client] stream \"" + folder + "\" is not a folder in the resource");

    // Every file in the folder, checked for its name and kind; read once.
    struct Found {
        Kind kind;
        std::string hash;
        std::uint32_t size;
        bool used = false;
    };
    std::map<std::string, Found> found;
    std::uint64_t sourceBytes = 0;
    std::string tomlText;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const auto rel = it->path().lexically_relative(root).generic_string();
        const std::string where = folder + "/" + rel;
        if (it->is_symlink(ec)) fail(where + ": links are not sent to players");
        if (it->is_directory(ec)) {
            if (!content::validRelative(rel)) fail(where + ": folder names use letters, digits, . _ - and are not hidden");
            continue;
        }
        if (!it->is_regular_file(ec)) fail(where + ": not a regular file");
        if (!content::validRelative(rel)) fail(where + ": file names use letters, digits, . _ -, are not hidden, at most 8 folders deep");
        const auto size = it->file_size(ec);
        if (ec) fail(where + ": " + ec.message());
        if (rel == "stream.toml") {
            if (size > (256u << 10)) fail(where + ": larger than 256 KiB");
            tomlText = readAll(it->path(), size);
            continue;
        }
        Kind kind{};
        if (!kindOfPath(rel, kind)) {
            const auto hint = refusalHint(rel);
            if (!hint.empty()) fail(where + ": " + hint);
            const auto dot = rel.rfind('.');
            const std::string ext = dot == std::string::npos ? std::string() : rel.substr(dot);
            if (ext == ".txt" || ext == ".md") continue;  // notes beside the files are fine, never sent
            fail(where + ": not a kind of file SixM sends (Ogg Opus sounds, PNG textures, .sxm models)");
        }
        const std::uint32_t cap = kind == Kind::sound ? limits.sound : kind == Kind::texture ? limits.texture : limits.model;
        if (size > cap) fail(where + ": larger than " + std::to_string(cap >> 20) + " MiB");
        if (found.size() >= limits.filesPerResource) fail(folder + ": more than " + std::to_string(limits.filesPerResource) + " files");
        if ((sourceBytes += size) > limits.perResource)
            fail(where + ": resource exceeds " + std::to_string(limits.perResource >> 20) + " MiB");
        auto bytes = readAll(it->path(), size);
        if (const auto why = checkFile(kind, bytes, limits); !why.empty()) fail(where + ": " + why);
        const auto hash = content::sha256Hex(bytes);
        files.emplace(hash, it->path());
        found.emplace(rel, Found{kind, hash, static_cast<std::uint32_t>(size)});
    }
    if (ec) fail(folder + ": " + ec.message());

    scr::Value toml;
    if (!tomlText.empty()) {
        auto parsed = scr::parse_toml(tomlText, "stream.toml");
        if (!parsed) fail(folder + "/" + std::string(parsed.error().message()));
        toml = parsed.value();
        onlyKeys(toml, {"sounds", "texture", "model"}, "");
    }

    std::vector<Entry> out;
    auto take = [&](const std::string &path, Kind kind, const std::string &where) -> Found & {
        if (!content::validRelative(path)) fail("stream.toml " + where + ": \"" + path.substr(0, 80) + "\" is not a file path in the folder");
        const auto it = found.find(path);
        if (it == found.end()) fail("stream.toml " + where + ": " + path + " is not in the stream folder");
        if (it->second.kind != kind) fail("stream.toml " + where + ": " + path + " is not a " + std::string(kindName(kind)));
        if (it->second.used) fail("stream.toml " + where + ": " + path + " is listed twice");
        it->second.used = true;
        return it->second;
    };
    auto modeOf = [&](const scr::Value &t, const std::string &where) {
        Mode mode = Mode::add;
        const auto m = word(t, "mode", where, false);
        if (!m.empty() && !parseMode(m, mode)) fail("stream.toml " + where + ": mode is \"add\" or \"replace\"");
        if (mode == Mode::replace && !allowReplace)
            fail("stream.toml " + where + ": replacing the game's own textures and models is off on this server (gameplay.toml "
                 "[stream] replace = true turns it on)");
        return mode;
    };

    // Sounds: every Ogg Opus file, named by its path without the extension.
    const auto &sounds = field(toml, "sounds");
    if (!sounds.is_nil()) onlyKeys(sounds, {"required"}, "[sounds]");
    const bool soundsRequired = flag(sounds, "required", "[sounds]", false);
    for (auto &[path, f] : found)
        if (f.kind == Kind::sound) {
            f.used = true;
            out.push_back({Kind::sound, Mode::add, resource, {}, soundName(path), {}, path, f.hash, f.size, soundsRequired});
        }

    const auto &textures = field(toml, "texture");
    if (!textures.is_nil() && !textures.is_array()) fail("stream.toml: texture is a list of [[texture]] tables");
    for (std::size_t i = 0; textures.is_array() && i < textures.as_array().size(); ++i) {
        const auto &t = textures.as_array()[i];
        const std::string where = "[[texture]] " + std::to_string(i + 1);
        onlyKeys(t, {"dictionary", "files", "mode", "required"}, where);
        const auto mode = modeOf(t, where);
        const auto dictionary = word(t, "dictionary", where, true);
        if (!validGameName(dictionary)) fail("stream.toml " + where + ": dictionary is 3-63 of a-z 0-9 _, starting with a letter");
        if (mode == Mode::add && !validAddName(dictionary, resource))
            fail("stream.toml " + where + ": a new dictionary's name starts with \"" + namePrefix(resource) + "_\"");
        if (mode == Mode::replace && protectedName(dictionary)) fail("stream.toml " + where + ": " + dictionary + " cannot be replaced");
        const bool required = flag(t, "required", where, false);
        const auto &list = field(t, "files");
        if (!list.is_array() || list.as_array().empty()) fail("stream.toml " + where + ": files lists the PNG files");
        for (const auto &p : list.as_array()) {
            if (!p.is_string()) fail("stream.toml " + where + ": files lists file paths");
            auto &f = take(p.as_string(), Kind::texture, where);
            const auto name = stem(p.as_string());
            if (!validGameName(name))
                fail("stream.toml " + where + ": " + p.as_string() + ": a texture is named after its file, so the name is 3-63 of "
                     "a-z 0-9 _ starting with a letter");
            out.push_back({Kind::texture, mode, resource, dictionary, name, {}, p.as_string(), f.hash, f.size, required});
        }
    }

    const auto &models = field(toml, "model");
    if (!models.is_nil() && !models.is_array()) fail("stream.toml: model is a list of [[model]] tables");
    for (std::size_t i = 0; models.is_array() && i < models.as_array().size(); ++i) {
        const auto &t = models.as_array()[i];
        const std::string where = "[[model]] " + std::to_string(i + 1);
        onlyKeys(t, {"name", "file", "donor", "mode", "required"}, where);
        const auto mode = modeOf(t, where);
        const auto name = word(t, "name", where, true), donor = word(t, "donor", where, true), file = word(t, "file", where, true);
        if (!validGameName(name) || !validGameName(donor))
            fail("stream.toml " + where + ": name and donor are 3-63 of a-z 0-9 _, starting with a letter");
        if (mode == Mode::add && !validAddName(name, resource))
            fail("stream.toml " + where + ": a new model's name starts with \"" + namePrefix(resource) + "_\"");
        if (mode == Mode::replace && name != donor) fail("stream.toml " + where + ": a replacement's donor is the model it replaces");
        if (protectedName(donor) || (mode == Mode::replace && protectedName(name)))
            fail("stream.toml " + where + ": " + donor + " cannot be used");
        auto &f = take(file, Kind::model, where);
        out.push_back({Kind::model, mode, resource, name, {}, donor, file, f.hash, f.size, flag(t, "required", where, false)});
    }

    for (const auto &[path, f] : found)
        if (!f.used)
            warnings.push_back(folder + "/" + path + " is not listed in stream.toml, so it is not sent (textures go in a [[texture]] "
                               "files list, models in a [[model]])");
    // Duplicate game names inside the resource (the manifest parser checks across resources).
    for (std::size_t i = 0; i < out.size(); ++i)
        for (std::size_t k = i + 1; k < out.size(); ++k)
            if (out[i].kind == out[k].kind && out[i].kind != Kind::sound && out[i].target == out[k].target && out[i].name == out[k].name)
                fail(folder + ": " + out[i].path + " and " + out[k].path + " are both " + out[i].target +
                     (out[i].name.empty() ? "" : "/" + out[i].name));
    return out;
}

void Store::configure(ServerConfig config) {
    config_ = std::move(config);
    config_.maxBytes = std::min<std::uint64_t>(config_.maxBytes, Limits{}.maxPerServer);
    stockKeys_.clear();
    if (!config_.stockKeys.empty()) {
        std::ifstream in(config_.stockKeys, std::ios::binary);
        if (!in) fail("gameplay.toml [stream] stock_keys: " + config_.stockKeys.string() + " cannot be read");
        std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (bytes.size() % 8 != 0) fail("gameplay.toml [stream] stock_keys: not a list of 64-bit keys");
        for (std::size_t i = 0; i < bytes.size(); i += 8) {
            std::uint64_t k = 0;
            for (int b = 7; b >= 0; --b) k = (k << 8) | static_cast<unsigned char>(bytes[i + b]);
            stockKeys_.push_back(k);
        }
        std::sort(stockKeys_.begin(), stockKeys_.end());
    }
}

std::vector<content::Problem> Store::addResource(const std::string &resource, const fs::path &dir) {
    if (!config_.enabled) return {};
    try {
        const auto folder = streamFolder(dir);
        if (folder.empty()) return {};
        Limits limits;
        std::map<std::string, fs::path> files;
        std::vector<std::string> warnings;
        auto added = readStream(dir, resource, folder, files, warnings, limits, config_.replace);
        std::uint64_t bytes = 0;
        for (const auto &e : added) {
            bytes += e.size;
            // New names may not be a stock name's key or another resource's.
            if (e.kind != Kind::sound && e.mode == Mode::add) {
                const auto key = rage::key64(e.target);
                if (std::binary_search(stockKeys_.begin(), stockKeys_.end(), key))
                    fail(e.path + ": " + e.target + " is already a name in the game; pick another");
                for (const auto &o : entries_)
                    if (o.kind != Kind::sound && rage::key64(o.target) == key && (o.resource != resource))
                        fail(e.path + ": " + e.target + " is already sent by " + o.resource);
            }
            if (e.kind != Kind::sound)
                for (const auto &o : entries_)
                    if (o.kind == e.kind && o.target == e.target && o.name == e.name)
                        fail(e.path + ": " + e.target + (e.name.empty() ? "" : "/" + e.name) + " is already sent by " + o.resource);
        }
        if (entries_.size() + added.size() > limits.filesPerServer)
            fail("the server would send more than " + std::to_string(limits.filesPerServer) + " stream files");
        if (total_ + bytes > config_.maxBytes)
            fail("the server's stream files would pass " + std::to_string(config_.maxBytes >> 20) + " MiB (gameplay.toml [stream] max_mib)");
        total_ += bytes;
        for (auto &[h, p] : files) files_.emplace(h, p);
        for (auto &w : warnings) warnings_.push_back(resource + ": " + w);
        for (auto &e : added) entries_.push_back(std::move(e));
    } catch (const std::exception &e) {
        return {{resource, e.what()}};
    }
    return {};
}

void Store::clear() {
    entries_.clear();
    warnings_.clear();
    files_.clear();
    manifest_.clear();
    digest_.clear();
    total_ = 0;
    cache_.clear();
    cached_ = 0;
}

void Store::finish() {
    if (entries_.empty()) {
        manifest_.clear();
        digest_.clear();
        return;
    }
    manifest_ = writeManifest(entries_);
    digest_ = content::sha256Hex(manifest_);
}

std::string Store::event() const {
    std::size_t counts[4]{};
    std::uint64_t required = 0;
    for (const auto &e : entries_) {
        ++counts[static_cast<int>(e.kind)];
        if (e.required) required += e.size;
    }
    return "{\"t\":\"event\",\"name\":\"content.stream\",\"script\":false,\"data\":{\"digest\":\"" + digest_ + "\",\"files\":" +
           std::to_string(entries_.size()) + ",\"bytes\":" + std::to_string(total_) + ",\"required_bytes\":" + std::to_string(required) +
           ",\"sounds\":" + std::to_string(counts[1]) + ",\"textures\":" + std::to_string(counts[2]) + ",\"models\":" +
           std::to_string(counts[3]) + "}}";
}

const std::string *Store::blob(std::string_view hash) {
    if (!digest_.empty() && hash == digest_) return &manifest_;
    for (auto it = cache_.begin(); it != cache_.end(); ++it)
        if (it->first == hash) {
            cache_.splice(cache_.begin(), cache_, it);
            return &cache_.front().second;
        }
    const auto f = files_.find(hash);
    if (f == files_.end()) return nullptr;
    std::error_code ec;
    const auto size = fs::file_size(f->second, ec);
    if (ec || size > maxStreamFile) return nullptr;
    std::string bytes;
    try {
        bytes = readAll(f->second, size);
    } catch (const std::exception &) {
        return nullptr;
    }
    if (content::sha256Hex(bytes) != hash) return nullptr;  // changed on disk since the check: never send unchecked bytes
    cached_ += bytes.size();
    cache_.emplace_front(std::string(hash), std::move(bytes));
    while (cached_ > cacheBytes && cache_.size() > 1) {
        cached_ -= cache_.back().second.size();
        cache_.pop_back();
    }
    return &cache_.front().second;
}

const Entry *Store::sound(std::string_view resource, std::string_view name) const {
    for (const auto &e : entries_)
        if (e.kind == Kind::sound && e.resource == resource && e.name == name) return &e;
    return nullptr;
}

} // namespace sixm::stream
