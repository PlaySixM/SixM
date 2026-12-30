// Server-sent game content (docs/developers/STREAM_CONTENT.md): name keys, the manifest, the Ogg Opus, PNG and .sxm
// checks (with mutation fuzzing: a damaged file must be refused or read, never crash or hang), and the server's reading
// of a resource's stream folder. Usage: stream-tests <suite> [fixtures folder]. Prints "<suite>: N checks passed".
#include "adapters/larp/stream_router.hpp"
#include "adapters/larp/stream_session.hpp"
#include "shared/stream_process.hpp"
#include "server/stream_content.hpp"
#include "shared/ogg_opus.hpp"
#include "shared/png_image.hpp"
#include "shared/rage_key.hpp"
#include "shared/stream_manifest.hpp"
#include "shared/sxm.hpp"

#ifdef SIXM_STREAM_TESTS_OPUS
#include <opus.h>
#endif
#ifdef SIXM_STREAM_TESTS_SOUNDS
#include "client/voice/sounds.hpp"
#include "server/stream_sounds.hpp"
#endif

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sixm;
using namespace sixm::stream;
namespace fs = std::filesystem;

namespace {
int checks = 0;
void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error("FAILED: " + what);
    ++checks;
}
fs::path fixtures;
std::string readFile(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + p.string());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
void writeFile(const fs::path &p, const std::string &bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// Damaged copies of `good`: flipped bytes, cut ends, inserted and removed runs. `accept` must return without crashing.
template <class F> void mutate(const std::string &good, unsigned rounds, F accept) {
    std::mt19937 rng(12345);
    for (unsigned r = 0; r < rounds; ++r) {
        std::string m = good;
        switch (rng() % 5) {
        case 0:
            for (unsigned k = 1 + rng() % 4; k--;) m[rng() % m.size()] ^= static_cast<char>(1 + rng() % 255);
            break;
        case 1: m.resize(rng() % m.size()); break;
        case 2: m.insert(rng() % m.size(), std::string(1 + rng() % 16, static_cast<char>(rng()))); break;
        case 3: {
            const auto at = rng() % m.size();
            m.erase(at, std::min<std::size_t>(1 + rng() % 16, m.size() - at));
            break;
        }
        case 4: m[rng() % m.size()] = static_cast<char>(rng() % 2 ? 0xFF : 0x00); break;
        }
        accept(m);
    }
}

void keys() {
    check(rage::key64("banshee") == 0x4892BE1F9E76DE37ull, "banshee key (model-swap/tools/rhash64.py)");
    check(rage::key64("BANSHEE") == rage::key64("banshee"), "keys fold case");
    check(rage::key64("") != rage::key64("a"), "empty name has a key");
    // Lengths across the 8 and 16 byte boundaries of the algorithm give distinct keys.
    std::vector<std::uint64_t> seen;
    for (int n = 0; n < 40; ++n) {
        const auto k = rage::key64(std::string(n, 'x'));
        check(std::find(seen.begin(), seen.end(), k) == seen.end(), "distinct key for length " + std::to_string(n));
        seen.push_back(k);
    }
    check(namePrefix("acme.shop") == "acme_shop", "name prefix of a resource id");
    check(validAddName("acme_shop_cube", "acme.shop"), "prefixed add name");
    check(!validAddName("acme_shop_", "acme.shop"), "nothing after the prefix");
    check(!validAddName("cube", "acme.shop"), "unprefixed add name");
    check(!validAddName("acme_shop_Cube", "acme.shop"), "upper case add name");
    check(!validGameName("1abc") && !validGameName("ab") && validGameName("abc"), "game name shape");
    Kind k{};
    check(kindOfPath("a/b.OPUS", k) && k == Kind::sound, "opus by extension");
    check(kindOfPath("x.png", k) && k == Kind::texture, "png");
    check(kindOfPath("x.sxm", k) && k == Kind::model, "sxm");
    check(!kindOfPath("x.ztd", k) && !refusalHint("x.ztd").empty(), "raw game dictionary refused with a hint");
    check(!kindOfPath("x.dll", k) && refusalHint("x.dll").find("programs") != std::string::npos, "programs refused");
    check(protectedName("sixm_hud") && protectedName("player_zero") && !protectedName("prop_bin_01a"), "protected names");
}

std::string hashOf(char c) { return std::string(64, c); }

void manifest() {
#ifdef _WIN32
    const auto pid = GetCurrentProcessId();
    const auto dir = sixm::stream::processFolder(pid);
    check(dir.filename().wstring().starts_with(std::to_wstring(pid) + L"-") &&
          dir == sixm::stream::processFolder(pid) && sixm::stream::processFolder(0).empty(), "game process isolation");
#endif
    std::vector<Entry> in{
        {Kind::texture, Mode::add, "acme.shop", "acme_shop_signs", "open", {}, "signs/open.png", hashOf('a'), 1000, true},
        {Kind::sound, Mode::add, "acme.shop", {}, "sounds/horn", {}, "sounds/horn.opus", hashOf('b'), 2000, false},
        {Kind::model, Mode::add, "acme.shop", "acme_shop_cube", {}, "prop_bin_01a", "models/cube.sxm", hashOf('c'), 3000, false},
        {Kind::model, Mode::replace, "b.res", "prop_bin_01a", {}, "prop_bin_01a", "m.sxm", hashOf('d'), 4, true},
    };
    const auto text = writeManifest(in);
    std::string err;
    auto out = parseManifest(text, err);
    check(out.has_value(), "manifest parses: " + err);
    Limits small;
    small.perResource = 5999;
    check(!parseManifest(text, err, small), "resource byte cap");
    small.perResource = 6000;
    check(parseManifest(text, err, small).has_value(), "resource limits independent");
    small.filesPerResource = 2;
    check(!parseManifest(text, err, small), "resource file cap");
    check(out->size() == 4, "four entries");
    check((*out)[0].path == "models/cube.sxm" && (*out)[3].resource == "b.res", "sorted by resource, then path");
    for (const auto &e : in) check(std::find(out->begin(), out->end(), e) != out->end(), "round trip keeps " + e.path);
    check(writeManifest(*out) == text, "writing is canonical");
    auto refused = [&](const std::string &t, const std::string &why) {
        std::string e;
        check(!parseManifest(t, e).has_value() && !e.empty(), "refused: " + why);
    };
    const std::string head = "sixm.stream.v1\n";
    refused("", "empty");
    refused("sixm.stream.v2\n", "wrong magic");
    refused(head + "sound add r - s - a.opus " + hashOf('a') + " 10 0", "no final line break");
    refused(head + "sound add r - s - a.opus " + hashOf('a') + " 10 0 x\n", "eleven fields");
    refused(head + "sound add r - s - a.opus " + hashOf('A') + " 10 0\n", "upper-case hash");
    refused(head + "sound add r - s - ../a.opus " + hashOf('a') + " 10 0\n", "parent path");
    refused(head + "sound add r - s - a.opus " + hashOf('a') + " 0 0\n", "empty file");
    refused(head + "sound add r - s - a.opus " + hashOf('a') + " 99999999999 0\n", "huge size");
    refused(head + "sound add r - s - a.opus " + hashOf('a') + " 10 2\n", "required 2");
    refused(head + "sound replace r - s - a.opus " + hashOf('a') + " 10 0\n", "sound replace");
    refused(head + "texture add acme.shop other_dict t - a.png " + hashOf('a') + " 10 0\n", "unprefixed dictionary");
    refused(head + "model add acme.shop acme_shop_x - - a.sxm " + hashOf('a') + " 10 0\n", "model without donor");
    refused(head + "sound add r - s - a.opus " + hashOf('a') + " 10 0\nsound add r - s - a.opus " + hashOf('b') + " 10 0\n",
            "the same path twice");
    refused(head + "model add r r_x - d1 a.sxm " + hashOf('a') + " 10 0\nmodel add q r_x - d2 b.sxm " + hashOf('b') + " 10 0\n",
            "two models with one name");
    refused(head + "sound add r - s\t1 - a.opus " + hashOf('a') + " 10 0\n", "a tab in a field");
    std::string big = head;
    for (int i = 0; i < 2049; ++i) big += "sound add r - s" + std::to_string(i) + " - a" + std::to_string(i) + ".opus " + hashOf('a') + " 10 0\n";
    refused(big, "more than 2048 files");
    mutate(text, 4000, [](const std::string &m) {
        std::string e;
        (void)parseManifest(m, e);
    });
}

// Synthetic Opus packets (valid TOC, any body) for the container checks.
std::vector<std::string> fakePackets(std::size_t n) {
    std::vector<std::string> p;
    for (std::size_t i = 0; i < n; ++i) p.push_back(std::string(1, static_cast<char>(0xFC)) + std::string(40 + i % 30, static_cast<char>(i)));  // CELT 20 ms
    return p;
}

void opus() {
    const auto file = writeOggOpus(fakePackets(100), 2);
    OggOpus o;
    std::string err;
    check(checkOggOpus(file, o, err), "a written Ogg Opus passes: " + err);
    check(o.channels == 2 && o.packets.size() == 100, "channels and packets");
    check(o.samples == 100 * 960 - 312, "length is granule minus pre-skip");
    check(oggdetail::packetSamples(std::string(1, char(0x00))) == 480, "SILK 10 ms");
    check(oggdetail::packetSamples(std::string("\x03\x05", 2)) == 5 * 480, "code 3, five frames");
    check(oggdetail::packetSamples(std::string("\x03\x0D", 2)) == 0, "code 3 longer than 120 ms refused");
    check(oggdetail::packetSamples(std::string("\x01\x00", 2)) == 0, "code 1 with odd body refused");
    check(oggdetail::packetSamples(std::string("\x01\x00\x00", 3)) == 960, "code 1, two 10 ms frames");
    // Over the length cap.
    check(!checkOggOpus(writeOggOpus(fakePackets(100), 1), o, err, 1), "longer than the cap refused");
    // Damaged files: refused, never crash.
    unsigned passed = 0;
    mutate(file, 3000, [&](const std::string &m) {
        OggOpus x;
        std::string e;
        if (checkOggOpus(m, x, e)) ++passed;
        else check(!e.empty(), "a refusal says why");
    });
    check(passed < 50, "damaged files are refused (" + std::to_string(passed) + " passed by chance)");
    // A second logical stream after the first.
    check(!checkOggOpus(file + writeOggOpus(fakePackets(3), 2, 312, 7), o, err), "chained stream refused");
    check(!checkOggOpus(file.substr(0, file.size() - 5), o, err), "cut off refused");
    check(!checkOggOpus(std::string("OggS") + std::string(40, '\0'), o, err), "garbage refused");
#ifdef SIXM_STREAM_TESTS_OPUS
    // Real Opus from libopus: a 1 s 440 Hz tone, mono.
    int e = 0;
    OpusEncoder *enc = opus_encoder_create(48000, 1, OPUS_APPLICATION_AUDIO, &e);
    check(e == OPUS_OK, "encoder");
    std::vector<std::string> packets;
    std::vector<float> pcm(960);
    for (int f = 0; f < 50; ++f) {
        for (int i = 0; i < 960; ++i) pcm[i] = 0.3f * std::sin(2 * 3.14159265f * 440 * (f * 960 + i) / 48000.f);
        unsigned char buf[1500];
        const int n = opus_encode_float(enc, pcm.data(), 960, buf, sizeof buf);
        check(n > 0, "encode");
        packets.emplace_back(reinterpret_cast<char *>(buf), n);
    }
    opus_encoder_destroy(enc);
    const auto real = writeOggOpus(packets, 1);
    check(checkOggOpus(real, o, err) && o.channels == 1 && o.packets.size() == 50, "libopus stream passes: " + err);
#endif
}

void png() {
    Image img;
    std::string err;
    const auto rgba = readFile(fixtures / "rgba-37x23.rgba");
    check(decodePng(readFile(fixtures / "rgba-37x23.png"), img, err) && img.width == 37 && img.height == 23, "zlib PNG decodes: " + err);
    check(std::string(img.rgba.begin(), img.rgba.end()) == rgba, "pixels match");
    check(decodePng(readFile(fixtures / "rgba-filters.png"), img, err), "all five row filters decode: " + err);
    check(std::string(img.rgba.begin(), img.rgba.end()) == rgba, "filtered rows give the same pixels");
    check(decodePng(readFile(fixtures / "palette-10x3.png"), img, err), "palette PNG decodes: " + err);
    check(img.rgba[0] == 255 && img.rgba[3] == 255 && img.rgba[4] == 0 && img.rgba[5] == 255 && img.rgba[7] == 128, "palette and tRNS");
    check(img.rgba[(2 * 10 + 2) * 4 + 2] == 255 && img.rgba[(2 * 10 + 2) * 4 + 3] == 255 && img.rgba[(2 * 10 + 4) * 4] == 255,
          "4-bit indices unpack");
    check(decodePng(readFile(fixtures / "grey16-4x2.png"), img, err), "16-bit grey decodes: " + err);
    check(img.rgba[4] == 0x80 && img.rgba[8] == 0xFF && img.rgba[12] == 0x12, "16-bit keeps the high byte");
    check(!decodePng(readFile(fixtures / "interlaced.png"), img, err) && err.find("interlac") != std::string::npos, "interlaced refused");
    const auto big = readFile(fixtures / "rgb-96.png");
    check(decodePng(big, img, err), "96x96 RGB with long matches decodes: " + err);
    std::string asRgba(img.rgba.begin(), img.rgba.end());
    check(readFile(fixtures / "rgb-96.sha256").substr(0, 64) == content::sha256Hex(asRgba), "96x96 pixels match Python's");
    check(!decodePng(big, img, err, 64), "larger than the side cap refused");
    // Our writer round trips.
    Image w;
    w.width = 5, w.height = 3;
    for (int i = 0; i < 15; ++i) w.rgba.insert(w.rgba.end(), {std::uint8_t(i), std::uint8_t(i * 2), std::uint8_t(i * 3), 200});
    check(decodePng(writePng(w), img, err) && img.rgba == w.rgba, "written PNG round trips: " + err);
    // Every chunk has a CRC: a changed file is refused; only a "change" that left the bytes as they were decodes.
    for (const char *name : {"rgba-37x23.png", "palette-10x3.png", "rgba-filters.png"}) {
        const auto good = readFile(fixtures / name);
        mutate(good, 3000, [&](const std::string &m) {
            Image x;
            std::string e;
            if (decodePng(m, x, e)) check(m == good && x.rgba.size() == std::size_t(x.width) * x.height * 4, "only the unchanged file decodes");
            else check(!e.empty(), "a refusal says why");
        });
    }
    // The inflater itself: damaged compressed data inside chunks with correct CRCs (so the chunk check passes and the
    // DEFLATE decoder sees the damage). Refused or decoded, never a crash, a hang or a wrong-sized image.
    {
        const auto good = readFile(fixtures / "rgba-37x23.png");
        std::string before, idat, after;
        for (std::size_t pos = 8; pos + 12 <= good.size();) {
            const std::uint32_t len = pngdetail::be32(reinterpret_cast<const std::uint8_t *>(good.data()) + pos);
            const auto type = good.substr(pos + 4, 4);
            if (type == "IDAT") idat += good.substr(pos + 8, len);
            else (idat.empty() ? before : after) += good.substr(pos, 12 + len);
            pos += 12 + len;
        }
        auto wrap = [&](const std::string &z) {
            std::string c;
            for (int i = 3; i >= 0; --i) c += static_cast<char>((z.size() >> (8 * i)) & 0xFF);
            const std::string body = "IDAT" + z;
            c += body;
            const auto v = pngdetail::crc(reinterpret_cast<const std::uint8_t *>(body.data()), body.size());
            for (int i = 3; i >= 0; --i) c += static_cast<char>((v >> (8 * i)) & 0xFF);
            return good.substr(0, 8) + before + c + after;
        };
        check(decodePng(wrap(idat), img, err), "re-wrapped IDAT decodes: " + err);
        unsigned decoded = 0;
        mutate(idat, 20000, [&](const std::string &z) {
            Image x;
            std::string e;
            if (decodePng(wrap(z), x, e)) ++decoded, check(x.rgba.size() == 37u * 23 * 4, "inflated size is the image's");
            else check(!e.empty(), "a refusal says why");
        });
        check(decoded < 200, "damaged compressed data is refused (" + std::to_string(decoded) + " decoded)");
    }
    // A bomb: a tiny file claiming a 4096x4096 image with too little data is refused without a crash.
    Image bomb;
    bomb.width = 1, bomb.height = 1;
    bomb.rgba = {1, 2, 3, 4};
    auto bombFile = writePng(bomb);
    bombFile[16] = 0, bombFile[17] = 0, bombFile[18] = 0x10, bombFile[19] = 0;  // width 4096, CRC now wrong
    check(!decodePng(bombFile, img, err), "a changed header fails its CRC");
}

Sxm cube() {
    const std::string obj =
        "# a unit cube\no cube\nv 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nv 0 0 1\nv 1 0 1\nv 1 1 1\nv 0 1 1\n"
        "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\nvn 0 0 -1\nvn 0 0 1\nusemtl Body Paint\n"
        "f 1/1/1 2/2/1 3/3/1 4/4/1\nf 5/1/2 6/2/2 7/3/2 8/4/2\nusemtl glass\nf 1/1 2/2 6/3 5/4\nf -1 -2 -3\n";
    Sxm m;
    const auto why = sxmFromObj(obj, m);
    check(why.empty(), "OBJ converts: " + why);
    return m;
}

void sxm() {
    auto m = cube();
    check(m.materials.size() == 2 && m.materials[0] == "body_paint" && m.materials[1] == "glass", "material slots from usemtl");
    check(m.lods.size() == 1 && m.lods[0].parts.size() == 2, "one part per material");
    check(m.lods[0].parts[0].indices.size() == 12, "quads become two triangles");
    check(m.min[0] == 0 && m.max[2] == 1, "bounds fit the vertices");
    const auto bytes = writeSxm(m);
    Sxm back;
    std::string err;
    check(checkSxm(bytes, back, err), "written .sxm passes: " + err);
    check(writeSxm(back) == bytes, "read and written again: same bytes");
    check(checkFile(Kind::model, bytes).empty(), "server check passes");
    auto broken = m;
    broken.lods[0].parts[0].indices[0] = 99;
    check(!checkSxm(writeSxm(broken), back, err) && err.find("index") != std::string::npos, "index past the vertices refused");
    broken = m;
    broken.max[0] = 0.5f;
    check(!checkSxm(writeSxm(broken), back, err), "vertex outside the bounds refused");
    broken = m;
    broken.lods[0].parts[0].positions[0] = NAN;
    check(!checkSxm(writeSxm(broken), back, err), "NaN refused");
    broken = m;
    broken.lods[0].parts[0].normals[0] = 5;
    check(!checkSxm(writeSxm(broken), back, err), "non-unit normal refused");
    broken = m;
    broken.lods[0].parts[1].material = 7;
    check(!checkSxm(writeSxm(broken), back, err), "unknown material refused");
    broken = m;
    broken.lods.push_back(m.lods[0]);
    check(!checkSxm(writeSxm(broken), back, err), "LOD distances must rise");
    broken.lods[1].distance = 400;
    check(checkSxm(writeSxm(broken), back, err), "two LODs pass: " + err);
    check(!checkSxm(bytes + std::string(4, '\0'), back, err), "trailing bytes refused");
    std::string e;
    check(!sxmFromObj("v 0 0 0\nf 1 2 3\n", back).empty(), "OBJ face past its vertices refused");
    check(!sxmFromObj("v 0 0 0\n", back).empty(), "OBJ without faces refused");
    // A damaged file is refused, or (a changed coordinate that is still inside the rules) read exactly as written.
    mutate(bytes, 5000, [&](const std::string &x) {
        Sxm s;
        std::string why;
        if (checkSxm(x, s, why)) check(writeSxm(s) == x, "an accepted mesh is read exactly");
        else check(!why.empty(), "a refusal says why");
    });
}

// A resource folder in the temporary directory.
struct TempResource {
    fs::path dir;
    explicit TempResource(const std::string &name) : dir(fs::temp_directory_path() / ("sixm-stream-test-" + name)) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);
        writeFile(dir / "resource.toml", "[resource]\nid = \"acme.shop\"\nversion = \"1.0.0\"\nscripts = []\n\n[client]\nstream = \"stream\"\n");
    }
    ~TempResource() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

void server() {
    Image img;
    img.width = 4, img.height = 4;
    img.rgba.assign(64, 200);
    const auto pngBytes = writePng(img);
    const auto opusBytes = writeOggOpus(fakePackets(20), 1);
    const auto sxmBytes = writeSxm(cube());
    {
        TempResource r("ok");
        writeFile(r.dir / "stream/sounds/horn.opus", opusBytes);
        writeFile(r.dir / "stream/signs/open.png", pngBytes);
        writeFile(r.dir / "stream/signs/unused.png", pngBytes);
        writeFile(r.dir / "stream/models/cube.sxm", sxmBytes);
        writeFile(r.dir / "stream/README.txt", "notes");
        writeFile(r.dir / "stream/stream.toml",
                  "[sounds]\nrequired = true\n\n[[texture]]\ndictionary = \"acme_shop_signs\"\nfiles = [\"signs/open.png\"]\n\n"
                  "[[model]]\nname = \"acme_shop_cube\"\nfile = \"models/cube.sxm\"\ndonor = \"prop_bin_01a\"\nrequired = true\n");
        check(streamFolder(r.dir) == "stream", "[client] stream read");
        Store store;
        ServerConfig sc;
        sc.enabled = true;
        store.configure(sc);
        const auto problems = store.addResource("acme.shop", r.dir);
        check(problems.empty(), "resource accepted: " + (problems.empty() ? std::string() : problems[0].message));
        store.finish();
        check(store.entries().size() == 3, "sound, texture, model");
        check(store.warnings().size() == 1 && store.warnings()[0].find("unused.png") != std::string::npos, "unlisted PNG warned");
        const auto *horn = store.sound("acme.shop", "sounds/horn");
        check(horn && horn->required, "sound by name, required from [sounds]");
        check(store.digest().size() == 64, "manifest digest");
        const auto *manifestText = store.blob(store.digest());
        check(manifestText != nullptr, "manifest served by its digest");
        std::string err;
        const auto parsed = parseManifest(*manifestText, err);
        check(parsed && parsed->size() == 3, "served manifest parses: " + err);
        const auto *served = store.blob(horn->hash);
        check(served && *served == opusBytes, "sound served byte for byte");
        check(store.event().find("\"files\":3") != std::string::npos && store.event().find("\"sounds\":1") != std::string::npos, "event counts");
        // A file changed after the check is never served.
        writeFile(r.dir / "stream/models/cube.sxm", sxmBytes + "x");
        Store fresh;
        fresh.configure(sc);
        (void)fresh.addResource("acme.shop", r.dir);
        writeFile(r.dir / "stream/signs/open.png", pngBytes + "y");
        fresh.finish();
        for (const auto &e : fresh.entries())
            if (e.kind == Kind::texture) check(fresh.blob(e.hash) == nullptr, "changed file not served");
        // Off: nothing read.
        Store off;
        check(off.addResource("acme.shop", r.dir).empty() && off.entries().empty(), "switch off reads nothing");
    }
    auto refusedWith = [&](const std::string &name, auto setup, const std::string &needle, bool allowReplace = false) {
        TempResource r(name);
        setup(r.dir);
        Store store;
        ServerConfig sc;
        sc.enabled = true;
        sc.replace = allowReplace;
        store.configure(sc);
        const auto problems = store.addResource("acme.shop", r.dir);
        check(!problems.empty() && problems[0].message.find(needle) != std::string::npos,
              name + " refused with \"" + needle + "\"" + (problems.empty() ? "" : " (got: " + problems[0].message + ")"));
    };
    refusedWith("raw", [&](const fs::path &d) { writeFile(d / "stream/x.ztd", "RSC8"); }, "game files are never sent");
    refusedWith("dll", [&](const fs::path &d) { writeFile(d / "stream/x.dll", "MZ"); }, "programs");
    refusedWith("badopus", [&](const fs::path &d) { writeFile(d / "stream/x.opus", "OggS not really"); }, "Ogg Opus");
    refusedWith("badpng", [&](const fs::path &d) { writeFile(d / "stream/x.png", pngBytes.substr(0, 30)); }, "PNG");
    refusedWith("prefix", [&](const fs::path &d) {
        writeFile(d / "stream/a.png", pngBytes);
        writeFile(d / "stream/stream.toml", "[[texture]]\ndictionary = \"other_signs\"\nfiles = [\"a.png\"]\n");
    }, "acme_shop_");
    refusedWith("replace-off", [&](const fs::path &d) {
        writeFile(d / "stream/a.sxm", sxmBytes);
        writeFile(d / "stream/stream.toml", "[[model]]\nname = \"prop_bin_01a\"\ndonor = \"prop_bin_01a\"\nfile = \"a.sxm\"\nmode = \"replace\"\n");
    }, "off on this server");
    refusedWith("protected", [&](const fs::path &d) {
        writeFile(d / "stream/a.png", pngBytes);
        writeFile(d / "stream/stream.toml", "[[texture]]\ndictionary = \"hud_icons\"\nmode = \"replace\"\nfiles = [\"a.png\"]\n");
    }, "cannot be replaced", true);
    refusedWith("missing", [&](const fs::path &d) {
        writeFile(d / "stream/stream.toml", "[[texture]]\ndictionary = \"acme_shop_x\"\nfiles = [\"nope.png\"]\n");
    }, "not in the stream folder");
    refusedWith("unknown-key", [&](const fs::path &d) { writeFile(d / "stream/stream.toml", "[[model]]\ncolour = 1\n"); }, "unknown key");
    refusedWith("texture-name", [&](const fs::path &d) {
        writeFile(d / "stream/Open Sign.png", pngBytes);
    }, "file names use");
}

#ifdef SIXM_STREAM_TESTS_SOUNDS
std::vector<std::string> tonePackets(int frames, float hz, int channels = 1) {
    int e = 0;
    OpusEncoder *enc = opus_encoder_create(48000, channels, OPUS_APPLICATION_AUDIO, &e);
    std::vector<std::string> packets;
    std::vector<float> pcm(960 * channels);
    for (int f = 0; f < frames; ++f) {
        for (int i = 0; i < 960; ++i)
            for (int c = 0; c < channels; ++c) pcm[i * channels + c] = 0.3f * std::sin(2 * 3.14159265f * hz * (f * 960 + i) / 48000.f);
        unsigned char buf[1500];
        const int n = opus_encode_float(enc, pcm.data(), 960, buf, sizeof buf);
        packets.emplace_back(reinterpret_cast<char *>(buf), n > 0 ? n : 0);
    }
    opus_encoder_destroy(enc);
    return packets;
}

double energy(const std::vector<float> &stereo, int channel) {
    double e = 0;
    for (std::size_t i = channel; i < stereo.size(); i += 2) e += double(stereo[i]) * stereo[i];
    return e;
}

void sounds() {
    using namespace sixm::voice;
    float gain = 0, pan = 0;
    Pose me{0, 0, 0, 0};  // heading 0: forward is +y, right is +x
    soundGeometry(me, 0, 1, 0, 30, gain, pan);
    check(gain == 1.f && std::fabs(pan) < 1e-5f, "close ahead: full and centred");
    soundGeometry(me, 10, 0, 0, 30, gain, pan);
    check(gain > 0 && gain < 1 && pan > 0.99f, "to the right: pan right");
    soundGeometry(me, -10, 0, 0, 30, gain, pan);
    check(pan < -0.99f, "to the left: pan left");
    soundGeometry(me, 0, 40, 0, 30, gain, pan);
    check(gain == 0.f, "past the range: silent");
    soundGeometry({0, 0, 90, 0}, 0, 10, 0, 30, gain, pan);
    check(pan < -0.99f, "turned right (heading 90), a sound ahead in +y is on the left");

    auto clip = std::make_shared<OggOpus>();
    std::string err;
    check(checkOggOpus(writeOggOpus(tonePackets(25, 440), 1), *clip, err), "tone clip: " + err);  // 0.5 s
    Sounds mixer;
    SoundStart s;
    s.id = 1, s.clip = clip;
    check(mixer.play(s), "plays");
    std::vector<float> out(960 * 2 * 40, 0.f);
    for (int b = 0; b < 40; ++b) mixer.render(out.data() + b * 960 * 2, 960);
    const double first = energy(std::vector<float>(out.begin(), out.begin() + 960 * 2 * 20), 0);
    const double last = energy(std::vector<float>(out.begin() + 960 * 2 * 30, out.end()), 0);
    check(first > 1.0 && last == 0.0, "a 0.5 s tone sounds, then ends (" + std::to_string(first) + ", " + std::to_string(last) + ")");
    check(mixer.stats().finished == 1 && mixer.stats().playing == 0, "finished");

    // Looping goes on; stop ends it.
    s.id = 2, s.loop = true;
    check(mixer.play(s), "loop plays");
    std::fill(out.begin(), out.end(), 0.f);
    for (int b = 0; b < 40; ++b) mixer.render(out.data() + b * 960 * 2, 960);
    check(energy(std::vector<float>(out.begin() + 960 * 2 * 30, out.end()), 0) > 1.0, "a looping sound goes on past its length");
    mixer.stop(2);
    check(mixer.stats().playing == 0 && mixer.stats().stopped == 1, "stopped");

    // Positional: far away is silent, to the right is louder on the right.
    s.id = 3, s.loop = false, s.positional = true, s.x = 8, s.y = 0, s.range = 30;
    mixer.setListener(me);
    check(mixer.play(s), "positional plays");
    std::fill(out.begin(), out.end(), 0.f);
    for (int b = 0; b < 10; ++b) mixer.render(out.data() + b * 960 * 2, 960);
    check(energy(out, 1) > 2 * energy(out, 0), "to the right: louder in the right ear");
    mixer.stopAll();
    s.id = 4, s.x = 0, s.y = 500;
    check(mixer.play(s), "far sound plays");
    std::fill(out.begin(), out.end(), 0.f);
    for (int b = 0; b < 10; ++b) mixer.render(out.data() + b * 960 * 2, 960);
    check(energy(out, 0) == 0 && energy(out, 1) == 0, "beyond its range: silent");
    mixer.stopAll();
    // Volume 0 mutes.
    mixer.setVolume(0);
    s.positional = false, s.id = 5;
    check(mixer.play(s), "muted plays");
    std::fill(out.begin(), out.end(), 0.f);
    for (int b = 0; b < 10; ++b) mixer.render(out.data() + b * 960 * 2, 960);
    check(energy(out, 0) == 0, "the player's volume 0 mutes server sounds");
    mixer.stopAll();
    mixer.setVolume(1);
    // At most 8 at once.
    for (Id i = 10; i < 18; ++i) {
        s.id = i;
        check(mixer.play(s), "sound " + std::to_string(i));
    }
    s.id = 99;
    check(!mixer.play(s) && mixer.stats().refused == 1, "a ninth sound is refused");
    mixer.stopAll();
    // Packets libopus cannot decode (they passed the container check: valid TOC, junk body): silence, no crash, ends.
    auto junk = std::make_shared<OggOpus>();
    check(checkOggOpus(writeOggOpus(fakePackets(30), 2), *junk, err), "junk clip passes the container check");
    s.id = 100, s.clip = junk, s.loop = true;
    check(mixer.play(s), "junk plays");
    for (int b = 0; b < 100; ++b) mixer.render(out.data(), 960);
    check(true, "junk packets did not crash the mixer");
    mixer.stopAll();
    // Stereo clip.
    auto stereoClip = std::make_shared<OggOpus>();
    check(checkOggOpus(writeOggOpus(tonePackets(10, 660, 2), 2), *stereoClip, err), "stereo clip");
    s.id = 101, s.clip = stereoClip, s.loop = false;
    check(mixer.play(s), "stereo plays");
    std::fill(out.begin(), out.end(), 0.f);
    for (int b = 0; b < 15; ++b) mixer.render(out.data() + b * 960 * 2, 960);
    check(energy(out, 0) > 0.5 && energy(out, 1) > 0.5 && mixer.stats().playing == 0, "stereo sounds in both ears and ends");

    // Server side: the notices and the per-resource budget.
    sixm::stream::SoundPlay p;
    p.id = 7, p.resource = "acme.shop", p.name = "sounds/horn", p.hash = std::string(64, 'a'), p.positional = true, p.x = 1.5f;
    const auto text = sixm::stream::soundPlayText(p);
    check(text.find("\"op\":\"play\"") != std::string::npos && text.find("\"at\":[1.500,0.000,0.000]") != std::string::npos, "play notice");
    check(sixm::stream::soundStopText(7).find("\"op\":\"stop\",\"id\":7") != std::string::npos, "stop notice");
    sixm::stream::SoundBudget budget;
    int taken = 0;
    for (int i = 0; i < 20; ++i) taken += budget.take("r", 1000 + i);
    check(taken == 10, "10 starts per 5 s");
    check(budget.take("other", 1000), "per resource");
    check(budget.take("r", 1000 + 5000), "the window moves");
    sixm::stream::SoundsPlaying playing;
    playing.started(1, "a", {"s1", "s2"}, false);
    playing.started(2, "b", {"s3"}, true);
    check(playing.sessions(1, "a") && playing.sessions(1, "a")->size() == 2 && !playing.sessions(1, "b"), "a resource moves only its own sounds");
    check(playing.stopResource("a").size() == 1 && !playing.sessions(1, "a"), "a stopped resource's sounds stop");
}
#endif

// The game module's stream seam against a stand-in game: what it registers, replaces, leaves alone and refuses.
namespace seamtest {
using namespace sixm::larp::stream;
struct FakeGame : Backend {
    struct File { std::uint32_t type; std::uint64_t key; };
    std::map<std::string, File> loose;                        // path -> what the raw streamer reads
    std::map<std::uint32_t, File> packfiles;                  // packfile handle -> stock file
    std::map<std::pair<std::uint32_t, std::uint64_t>, std::uint32_t> slots;  // (type, key) -> str index (stock)
    std::set<std::uint32_t> loaded;
    bool moduleReady = true;
    std::vector<std::uint32_t> registered;                    // handles the game registered
    std::map<std::uint32_t, std::uint32_t> rebound;           // str index -> raw handle
    std::vector<std::uint32_t> typeRequests;
    std::uint32_t nextStr = 5000;
    std::vector<std::string> rawPaths;
    std::uint16_t bindRawFile(const std::string &path, AssetMeta &meta) override {
        auto it = loose.find(path);
        if (it == loose.end()) return invalidRawEntry;
        rawPaths.push_back(path);
        meta.fileType = it->second.type, meta.hash64 = it->second.key, meta.hash32 = std::uint32_t(it->second.key), meta.isResource = true;
        return static_cast<std::uint16_t>(rawPaths.size() - 1);
    }
    bool queryCollectionAsset(std::uint32_t handle, AssetMeta &meta, bool readVersion) override {
        if ((handle >> 16) == 0) {
            if (handle >= rawPaths.size()) return false;
            const auto &f = loose.at(rawPaths[handle]);
            meta.fileType = f.type, meta.hash64 = f.key, meta.isResource = true;
            if (readVersion) meta.resourceVersion = 0x2F;
            return true;
        }
        auto it = packfiles.find(handle);
        if (it == packfiles.end()) return false;
        meta.fileType = it->second.type, meta.hash64 = it->second.key, meta.hash32 = std::uint32_t(it->second.key), meta.isResource = true;
        if (readVersion) meta.resourceVersion = 0x2F;
        return true;
    }
    bool registerStreamingFile(std::uint32_t handle, std::uint32_t &strIndex) override {
        registered.push_back(handle);
        strIndex = nextStr++;
        return true;
    }
    bool findExistingSlot(std::uint32_t type, std::uint32_t, std::uint64_t key, std::uint32_t &local, std::uint32_t &str) override {
        if (!moduleReady) return false;
        auto it = slots.find({type, key});
        if (it == slots.end()) return local = invalidLocalSlot, true;
        local = it->second - 1000, str = it->second;
        return true;
    }
    bool isLoaded(std::uint32_t str) override { return loaded.contains(str); }
    bool replaceObjectHandle(std::uint32_t str, std::uint32_t raw, bool) override { return rebound[str] = raw, true; }
    MapTypesResult requestMapTypes(std::uint32_t str) override { return typeRequests.push_back(str), MapTypesResult::requested; }
};
std::vector<std::string> events;
void logEvent(const char *event, const std::string &path, const char *, void *) { events.push_back(std::string(event) + " " + path); }
} // namespace seamtest

void seam() {
    using namespace seamtest;
    constexpr std::uint32_t ztd = 0x10, zdr = 0x11;
    // Session lists.
    std::string err;
    const std::string h(64, 'a');
    auto parsed = parseSession(writeSession({{h, false, "acme_x.ztyp"}, {h, false, "acme_x.zdr"}, {h, true, "prop_bin.zdr"}}), err);
    check(parsed && parsed->size() == 3 && (*parsed)[2].name == "acme_x.ztyp", "a list parses, archetype files last: " + err);
    check(writeSession(*parsed).find("prop_bin.zdr") != std::string::npos && (*parsed)[1].replace, "replace flag kept");
    for (const char *bad : {"../x.ztd", "x.dll", "X.ztd", "a.b.ztd", "x", ".ztd", "x.ztd ", "dir\\x.ztd"})
        check(!parseSession(std::string(sessionMagic) + "\n" + h + " 0 " + bad + "\n", err), std::string("file name refused: ") + bad);
    check(!parseSession(std::string(sessionMagic) + "\n" + h + " 2 a.ztd\n", err), "replace is 0 or 1");
    check(!parseSession(std::string(sessionMagic) + "\n" + std::string(64, 'G') + " 0 a.ztd\n", err), "hash refused");
    check(!parseSession(std::string(sessionMagic) + "\n" + h + " 0 a.ztd\n" + h + " 0 a.ztd\n", err), "a file twice refused");
    check(!parseSession("sixm.stream-session.v2\n", err), "unknown version refused");
    mutate(writeSession(*parsed), 3000, [](const std::string &m) {
        std::string e;
        (void)parseSession(m, e);
    });
    std::string head("RSC8\x00\x1F\x00\x00\x00\x01\x00\x00\x00\x00\x00\x00", 16);
    check(plausibleRsc8(head, 16 + 0x100), "an RSC8 header that fits its file");
    check(!plausibleRsc8(head, 16 + 0x200) && !plausibleRsc8("RSC7" + head.substr(4), 16 + 0x100), "one that does not, refused");

    FakeGame game;
    game.loose["s/acme_signs.ztd"] = {ztd, 0xA1};
    game.loose["s/acme_cube.zdr"] = {zdr, 0xA2};
    game.loose["s/acme_cube.ztyp"] = {mapTypesFileType, 0xA3};
    game.loose["s/prop_a.zdr"] = {zdr, 0xB1};     // stock name, not loaded
    game.loose["s/prop_b.zdr"] = {zdr, 0xB2};     // stock name, loaded
    game.loose["s/prop_c.zdr"] = {zdr, 0xB3};     // stock name, but the list does not replace
    game.slots[{zdr, 0xB1}] = 2001;
    game.slots[{zdr, 0xB2}] = 2002;
    game.slots[{zdr, 0xB3}] = 2003;
    game.loaded.insert(2002);
    events.clear();
    Router router(game, &logEvent);
    std::vector<sixm::larp::stream::Entry> list;
    for (auto [path, replace] : std::vector<std::pair<const char *, bool>>{{"s/acme_signs.ztd", false}, {"s/acme_cube.zdr", false}, {"s/acme_cube.ztyp", false},
                                                                          {"s/prop_a.zdr", true}, {"s/prop_b.zdr", true}, {"s/prop_c.zdr", false},
                                                                          {"s/missing.ztd", false}}) {
        sixm::larp::stream::Entry e;
        e.path = path, e.replace = replace;
        list.push_back(e);
    }
    router.setEntries(list);
    game.moduleReady = false;
    auto s1 = router.sync();
    check(s1.bound == 6 && s1.failures == 1 && s1.notReady == 6 && s1.addons == 0, "streaming modules not ready: bound, waiting");
    game.moduleReady = true;
    auto s2 = router.sync();
    check(s2.addons == 3 && s2.replacedLate == 1 && s2.skippedLoaded == 1 && s2.failures == 1 && s2.mapTypes == 1,
          "new names registered, the unloaded stock file replaced, the loaded one left, the unlisted replacement refused, archetypes requested");
    const auto entries = router.entries();
    auto state = [&](const char *path) {
        for (const auto &e : entries)
            if (e.path == path) return e.state;
        return State::pending;
    };
    check(state("s/acme_signs.ztd") == State::registeredAddon && state("s/acme_cube.ztyp") == State::requestedMapTypes, "add-on states");
    check(state("s/prop_a.zdr") == State::replacedLate && game.rebound.contains(2001), "replaced late");
    check(state("s/prop_b.zdr") == State::skippedLoaded && !game.rebound.contains(2002), "a loaded stock file is never touched");
    check(state("s/prop_c.zdr") == State::failed && !game.rebound.contains(2003), "a stock name the list does not replace is never touched");
    check(state("s/missing.ztd") == State::failed, "a file the raw streamer does not take fails");
    check(game.typeRequests.size() == 1, "one archetype request");
    check(!router.work(), "nothing left to do");
    auto s3 = router.sync();
    check(s3.addons == 0 && game.registered.size() == 3, "a second sync registers nothing again");

    // Mount time: a listed replacement stands in for the stock file as its archive mounts; other files are untouched.
    FakeGame g2;
    g2.loose["s/prop_a.zdr"] = {zdr, 0xB1};
    g2.loose["s/acme_new.zdr"] = {zdr, 0xC1};
    g2.packfiles[0x00030007] = {zdr, 0xB1};
    g2.packfiles[0x00030008] = {zdr, 0xB9};
    Router mount(g2, &logEvent);
    sixm::larp::stream::Entry a, b;
    a.path = "s/prop_a.zdr", a.replace = true;
    b.path = "s/acme_new.zdr";
    mount.setEntries({a, b});
    mount.armMountPass();
    std::size_t matched = 0;
    std::uint64_t gen = 0;
    const auto handle = mount.onRegister(0x00030008, matched, gen);  // the first archive file: binds and registers add-ons
    check(handle == 0x00030008 && matched == SIZE_MAX, "an unrelated stock file is registered as it is");
    check(g2.registered.size() == 1 && g2.registered[0] < 0x10000, "the new name was registered at the first mount");
    const auto swapped = mount.onRegister(0x00030007, matched, gen);
    check(swapped < 0x10000 && matched != SIZE_MAX, "the listed replacement's raw handle stands in for the stock file");
    mount.afterRegister(matched, gen, 777);
    check(mount.entries()[0].state == State::interceptedAtMount && mount.entries()[0].strIndex == 777, "intercepted at mount");
    // The same session lists a registered file again (a re-join of the same server): it is not registered twice.
    {
        const auto before = game.registered.size();
        router.setEntries(list);
        const auto again = router.sync();
        check(game.registered.size() == before && again.addons == 0 && again.failures == 2 && again.mapTypes == 0,
              "files the game took are kept, not registered again (only the two that failed are tried again)");
    }
    // One pass at a time: a sync started while another runs does nothing (mount thread vs script thread).
    {
        struct Reentrant final : FakeGame {
            Router *router = nullptr;
            SyncSummary inner{};
            std::uint16_t bindRawFile(const std::string &path, AssetMeta &meta) override {
                if (router) inner = router->sync();
                return FakeGame::bindRawFile(path, meta);
            }
        } g3;
        g3.loose["s/acme_x.zdr"] = {zdr, 0xD1};
        Router r3(g3, &logEvent);
        sixm::larp::stream::Entry e;
        e.path = "s/acme_x.zdr";
        r3.setEntries({e});
        g3.router = &r3;
        const auto outer = r3.sync();
        check(g3.inner.notReady == 1 && g3.inner.bound == 0 && outer.addons == 1 && g3.registered.size() == 1,
              "a second sync while one runs does nothing; the file is registered once");
    }
    // A new list (another server) replaces the old one; an old swap cannot land in the new list.
    sixm::larp::stream::Entry c;
    c.path = "s/other.zdr";
    mount.setEntries({c, b});
    mount.afterRegister(0, gen, 778);
    check(mount.entries()[0].state == State::pending, "a stale mount result does not touch the new list");
    check(mount.entries()[1].state == State::registeredAddon, "the new name registered at mount is kept in the new list");
}

// Writes valid files of each kind for tests/stream-content.py: tone.opus (a real 2 s 440 Hz Opus tone when libopus is
// linked), sign.png (64x32), cube.sxm, and a few damaged ones.
void makeFiles(const fs::path &dir) {
    std::vector<std::string> packets = fakePackets(100);
#ifdef SIXM_STREAM_TESTS_OPUS
    packets.clear();
    int e = 0;
    OpusEncoder *enc = opus_encoder_create(48000, 1, OPUS_APPLICATION_AUDIO, &e);
    std::vector<float> pcm(960);
    for (int f = 0; f < 100; ++f) {
        for (int i = 0; i < 960; ++i) pcm[i] = 0.3f * std::sin(2 * 3.14159265f * 440 * (f * 960 + i) / 48000.f);
        unsigned char buf[1500];
        const int n = opus_encode_float(enc, pcm.data(), 960, buf, sizeof buf);
        packets.emplace_back(reinterpret_cast<char *>(buf), n > 0 ? n : 0);
    }
    opus_encoder_destroy(enc);
#endif
    writeFile(dir / "tone.opus", writeOggOpus(packets, 1));
    Image img;
    img.width = 64, img.height = 32;
    for (std::uint32_t y = 0; y < 32; ++y)
        for (std::uint32_t x = 0; x < 64; ++x)
            img.rgba.insert(img.rgba.end(), {std::uint8_t(x * 4), std::uint8_t(y * 8), std::uint8_t((x ^ y) * 8), 255});
    writeFile(dir / "sign.png", writePng(img));
    writeFile(dir / "cube.sxm", writeSxm(cube()));
    auto opusBad = writeOggOpus(packets, 1);
    opusBad[opusBad.size() / 2] ^= 0x55;
    writeFile(dir / "broken.opus", opusBad);
    writeFile(dir / "fake.png", "not a png at all");
    std::cout << "wrote test files to " << dir.string() << "\n";
}

} // namespace

int main(int argc, char **argv) try {
    const std::string suite = argc > 1 ? argv[1] : "";
    if (argc > 2) fixtures = argv[2];
    if (suite == "keys") keys();
    else if (suite == "manifest") manifest();
    else if (suite == "opus") opus();
    else if (suite == "png") png();
    else if (suite == "sxm") sxm();
    else if (suite == "server") server();
    else if (suite == "seam") seam();
#ifdef SIXM_STREAM_TESTS_SOUNDS
    else if (suite == "sounds") sounds();
#endif
    else if (suite == "bench-png") {  // timing only (not a ctest): stream-tests bench-png <file.png>
        const auto data = readFile(argv[2]);
        Image img;
        std::string err;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = decodePng(data, img, err);
        std::cout << (ok ? "decoded " : "failed " + err + " ") << img.width << "x" << img.height << " in "
                  << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count() << " ms\n";
        return ok ? 0 : 1;
    }
    else if (suite == "make-files") {
        makeFiles(argc > 2 ? fs::path(argv[2]) : fs::current_path());
        return 0;
    }
    else throw std::runtime_error("usage: stream-tests keys|manifest|opus|png|sxm|server [fixtures]");
    std::cout << suite << ": " << checks << " checks passed\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << "\n";
    return 1;
}
