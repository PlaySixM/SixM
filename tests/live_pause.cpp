#include "adapters/larp/live_pause.hpp"
#include <algorithm>
#include <cstring>
#include <iterator>
#include <string_view>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool condition, const char *description) {
    if (!condition) throw std::runtime_error(description);
}

// A sparse stand-in for the game image: only the bytes the patches read exist. No game is involved.
struct FakeImage {
    std::map<uint64_t, uint8_t> bytes;
    std::vector<uint64_t> written;  // code writes, in order
    bool writeFails{};

    void put(uint64_t rva, const void *data, size_t n) {
        for (size_t i = 0; i < n; ++i) bytes[rva + i] = static_cast<const uint8_t *>(data)[i];
    }
    void put32(uint64_t rva, uint32_t v) { put(rva, &v, 4); }
    void putFloat(uint64_t rva, float v) { put(rva, &v, 4); }
    float getFloat(uint64_t rva) {
        float v = 0;
        read(rva, &v, 4);
        return v;
    }
    bool read(uint64_t rva, void *out, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(rva + i);
            if (it == bytes.end()) return false;
            static_cast<uint8_t *>(out)[i] = it->second;
        }
        return true;
    }
    bool writeCode(uint64_t rva, uint8_t value) {
        if (writeFails || !bytes.count(rva)) return false;
        written.push_back(rva);
        bytes[rva] = value;
        return true;
    }
    bool writeData(uint64_t rva, const void *data, size_t n) {
        if (writeFails) return false;
        for (size_t i = 0; i < n; ++i)
            if (!bytes.count(rva + i)) return false;
        put(rva, data, n);
        return true;
    }
    uint8_t at(const sixm::larp::live_pause::Patch &p, size_t edit) const { return bytes.at(p.rva + p.edits[edit].offset); }
    // The game's frame timer: `ms` of real time in `frames` frames, the world clock advancing `worldMs` of it.
    void run(uint32_t ms, uint32_t frames, uint32_t worldMs) {
        using namespace sixm::larp::live_pause;
        uint32_t c[2]{};
        read(realClock.byteRva, c, 8);
        c[0] += ms, c[1] += frames;
        put(realClock.byteRva, c, 8);
        read(worldClock.byteRva, c, 8);
        c[0] += worldMs, c[1] += worldMs ? frames : 0;
        put(worldClock.byteRva, c, 8);
    }
};

FakeImage stockImage() {
    using namespace sixm::larp::live_pause;
    FakeImage m;
    m.put32(0x3C, 0x108);
    m.put32(0x108 + 8, gameBuild);
    m.put32(0x108 + 0x18 + 0x38, imageSize);
    for (const Patch *p : patches) m.put(p->rva, p->code, p->length);
    for (const Patch &p : retiredSaves) m.put(p.rva, p.code, p.length);
    for (const Source *s : sources) m.put(s->readerRva, s->code, s->length);
    const uint8_t zero = 0;
    m.put(userPause.byteRva, &zero, 1);
    m.put(scriptPause.byteRva, &zero, 1);
    m.put(systemPause.byteRva, &zero, 1);
    m.putFloat(timeScale.byteRva, 1.0f);
    for (int i = 0; i < requestedScaleCount; ++i) m.putFloat(requestedScalesRva + 4 * i, 1.0f);
    const uint32_t clocks[2] = {100000, 4000}, held[2] = {0, 0};
    m.put(worldClock.byteRva, clocks, 8);
    m.put(realClock.byteRva, clocks, 8);
    m.put(heldRequests.byteRva, held, 8);
    return m;
}
bool allStock(const FakeImage &m, const sixm::larp::live_pause::Patch &p) {
    for (size_t i = 0; i < p.editCount; ++i)
        if (m.at(p, i) != p.edits[i].stock) return false;
    return true;
}
bool allLive(const FakeImage &m, const sixm::larp::live_pause::Patch &p) {
    for (size_t i = 0; i < p.editCount; ++i)
        if (m.at(p, i) != p.edits[i].live) return false;
    return true;
}
bool every(const FakeImage &m, bool live) {
    for (const auto *p : sixm::larp::live_pause::patches)
        if (live ? !allLive(m, *p) : !allStock(m, *p)) return false;
    return true;
}
size_t count(const std::vector<std::string> &log, const char *text) {
    size_t n = 0;
    for (const auto &l : log) n += l.find(text) != std::string::npos;
    return n;
}
// The rip-relative target of the 32-bit displacement at `disp` in an instruction at `rva` that ends at `end`.
uint32_t ripTarget(const unsigned char *code, uint32_t rva, size_t disp, size_t end) {
    int32_t d = 0;
    std::memcpy(&d, code + disp, 4);
    return static_cast<uint32_t>(rva + end + d);
}
}  // namespace

// The live pause patches: which images they accept, the bytes they change and in which order, when the controller
// engages and what it logs. The x86 meaning of each byte is in live_pause.hpp and the research note.
void livePauseTest() {
    using namespace sixm::larp::live_pause;
    using C = Controller<FakeImage>;
    for (const Patch *p : patches)
        for (size_t i = 0; i < p->editCount; ++i)
            check(p->code[p->edits[i].offset] == p->edits[i].stock, "each edit's stock byte is in the recorded code");
    for (const Patch *a : patches)
        for (const Patch *b : patches)
            check(a == b || a->rva + a->length <= b->rva || b->rva + b->length <= a->rva, "no two patches overlap");
    check(requestCode[0x26] == 0x75 && requestCode[0x27] == 0xE3, "the menu gate is the jne back to the return");
    check(requestCode[0x3B] == 0xE8, "the request calls the pause pool");
    // vmaxss / vminss xmm8, xmm1, xmm0 (C5 72 5F|5D C0): ModRM before VEX on the way in.
    check(scaleCode[0x7E] == 0xC5 && scaleCode[0x80] == 0x5F && scaleCode[0x98] == 0xC5 && scaleCode[0x9A] == 0x5D,
          "the two combines are vmaxss and vminss");
    check(scaleEdits[0].offset == 0x81 && scaleEdits[1].offset == 0x7F && scaleEdits[2].offset == 0x9B &&
              scaleEdits[3].offset == 0x99, "ModRM first, then VEX");
    // worldpause: the two jumps skip setting the category-1 bit and the script pause; the code names those globals.
    check(pauseCode[0x0B] == 0x75 && pauseCode[0x0C] == 0x14 && pauseCode[0x0F] == 0xE8, "jne over the set-bit call");
    check(ripTarget(pauseCode, worldPause.rva, 2, 7) == heldRequests.byteRva, "the held category-1 count");
    check(pauseCode[0x66] == 0x80 && ripTarget(pauseCode + 0x66, worldPause.rva + 0x66, 2, 7) == 0x0744627A && pauseCode[0x6C] == 1,
          "cmp byte [script pause wanted], 1");
    check(pauseCode[0x6D] == 0x75 && pauseCode[0x6E] == 0x0E &&
              ripTarget(pauseCode + 0x6F, worldPause.rva + 0x6F, 2, 7) == scriptPause.byteRva, "jne over setting the script pause");
    // slowmotion: each store is vmovss [slot], xmm (C5 FA 11, rip-relative) into its own slot; 10 is its load.
    for (const Patch &p : slowMotion) {
        const uint32_t slotRva = requestedScalesRva + 4u * static_cast<uint32_t>(p.slot);
        if (p.edits == storeEdits) {
            check(p.code[8] == 0xC5 && p.code[9] == 0xFA && p.code[10] == 0x11 && (p.code[11] & 0xC7) == 0x05,
                  "a scalar store, rip-relative");
            check(ripTarget(p.code + 8, p.rva + 8, 4, 8) == slotRva, "the store's target is its slot");
        } else {
            check(p.code[8] == 0xC7 && p.code[9] == 0x05 && ripTarget(p.code + 8, p.rva + 8, 2, 10) == slotRva, "mov dword [slot 2], imm");
            unsigned char imm[4];
            std::memcpy(imm, p.code + 0x0E, 4);
            float v = 0;
            std::memcpy(&v, imm, 4);
            check(v > 0.0999f && v < 0.1001f, "the cinematic asks for 0.1");
            for (size_t k = 0; k < p.editCount; ++k) {  // every state on the way in is a sane scale
                imm[p.edits[k].offset - 0x0E] = p.edits[k].live;
                std::memcpy(&v, imm, 4);
                check(v >= 0.99f && v <= 1.7f, "each intermediate immediate is about 1");
            }
            check(v == 1.0f, "the immediate ends at 1.0");
        }
    }

    {  // stock image: every patch binds, engages in order, releases in reverse
        FakeImage m = stockImage();
        check(bindImage(m) == Bind::ok, "stock binds");
        for (const Patch *p : patches) check(bindPatch(m, *p) == Bind::ok, "each patch binds");
        check(setLive(m, worldScale, true) && allLive(m, worldScale), "time scale engaged");
        check(m.written == std::vector<uint64_t>{0x02226686, 0x02226684, 0x022266A0, 0x0222669E}, "engage order");
        check(bindPatch(m, worldScale) == Bind::ok && isLive(m, worldScale), "an engaged image still binds");
        m.written.clear();
        check(setLive(m, worldScale, false) && allStock(m, worldScale), "time scale released");
        check(m.written == std::vector<uint64_t>{0x0222669E, 0x022266A0, 0x02226684, 0x02226686}, "release order");
        m.written.clear();
        check(setLive(m, worldPause, true) && m.written == std::vector<uint64_t>{0x0222657C, 0x022265DE}, "world pause edits");
        check(setLive(m, slowMotion[0], true) && m.written.back() == 0x00F52142 && m.bytes[0x00F52142] == 0x10, "store becomes a load");
        m.written.clear();
        check(setLive(m, slowMotion[4], true) && m.written == std::vector<uint64_t>{0x022592DE, 0x022592DD, 0x022592DC, 0x022592DB},
              "the immediate, high byte first");
        check(m.getFloat(0x022592DB) == 1.0f, "the cinematic now asks for 1.0");
        check(setLive(m, slowMotion[4], false) && m.getFloat(0x022592DB) > 0.0999f && m.getFloat(0x022592DB) < 0.1001f, "and back");
        check(setLive(m, menuPause, true) && m.at(menuPause, 0) == 0xEB, "menu engaged");
        const size_t writes = m.written.size();
        check(setLive(m, menuPause, true) && m.written.size() == writes, "engaging twice writes nothing");
        // a half-engaged patch (an instance stopped between two bytes) still binds and completes
        m = stockImage();
        m.bytes[worldScale.rva + 0x81] = 0xC6;
        check(bindPatch(m, worldScale) == Bind::ok && setLive(m, worldScale, true) && allLive(m, worldScale), "half engaged completes");
    }
    {  // story saves (0.2.43 fix): each request answers "queued" (mov al, 1) and queues nothing; every step a valid instruction
        check(saveOpCode[0x03] == 0x0F && saveOpCode[0x04] == 0x86 && saveOpCode[0x09] == 0x31 && saveOpCode[0x0B] == 0xC3 &&
                  std::memcmp(saveOpCode + 3, saveParamCode + 3, 2) == 0 && std::memcmp(saveOpCode + 9, saveParamCode + 9, 3) == 0,
              "both queue requests: cmp ecx, 1 / jbe queue / xor eax, eax / ret");
        check(scriptSaveCode[0x0B] == 0x75 && scriptSaveCode[0x0B + 2 + scriptSaveCode[0x0C]] == 0x31 && scriptSaveCode[0x3B] == 0xE9,
              "the autosave's first jne goes to its refusal, its save is the tail jump");
        check(ripTarget(scriptSaveCode + 0x27, 0x044817F0 + 0x27, 2, 7) == 0x09DF77C0 &&
                  ripTarget(autoSaveCode, 0x04481C60, 2, 7) == 0x09DF77C0, "both autosaves read the game's saves-blocked byte");
        check(autoSaveCode[0x07] == 0x0F && autoSaveCode[0x08] == 0x84 && autoSaveCode[0x0D] == 0x31, "cmp byte, 0 / je queue / xor eax, eax");
        FakeImage m = stockImage();
        for (const Patch &p : storySaves) {
            check(std::strcmp(p.flag, "saves") == 0 && bindPatch(m, p) == Bind::ok, "a story save binds");
            m.written.clear();
            check(setLive(m, p, true) && allLive(m, p), "a story save engaged");
            check(m.written.front() == p.rva + p.edits[0].offset && m.written.size() == p.editCount, "the answer first, then the gate");
        }
        check(std::size(storySaves) == 2 && m.bytes[0x03E9A209] == 0x31 && m.bytes[0x03E9A20A] == 0xC0 && m.bytes[0x03E9A202] == 0x01 &&
                  m.bytes[0x03E9A204] == 0x86 && m.bytes[0x03E9A219] == 0x31,
              "final fix: the _PLM_QUEUE_SAVEGAME_OPERATION pair is never patched (only the two autosave requests)");
        for (const Patch *p : patches) check(p->rva != 0x03E9A200 && p->rva != 0x03E9A210, "the _PLM pair is not in the patched set");
        check(m.bytes[0x044817FB] == 0xEB && m.bytes[0x04481820] == 0xB0 && m.bytes[0x04481821] == 0x01, "autosave: always the refusal, answering 1");
        check(m.bytes[0x04481C68] == 0x82 && m.bytes[0x04481C6D] == 0xB0, "auto save: jb after cmp with 0, answering 1");
        for (const Patch &p : storySaves) check(setLive(m, p, false) && allStock(m, p), "a story save released");
        check(std::find(std::begin(flags), std::end(flags), std::string_view("saves")) != std::end(flags), "the saves flag file exists");
    }
    {  // other builds and other code: refused, nothing written
        FakeImage m = stockImage();
        m.put32(0x108 + 8, gameBuild + 1);
        check(bindImage(m) == Bind::wrongBuild, "another PE stamp");
        m = stockImage();
        m.put32(0x108 + 0x18 + 0x38, imageSize - 0x1000);
        check(bindImage(m) == Bind::wrongBuild, "a smaller image");
        m = stockImage();
        m.put32(0x108 + 0x18 + 0x38, imageSize + 0x1000);  // a port that converts the game into a program of its own adds sections
        check(bindImage(m) == Bind::ok, "a bigger image of the same build");
        m = stockImage();
        m.bytes[menuPause.rva + 0x3C] ^= 0x01;  // the call's target moved
        check(bindPatch(m, menuPause) == Bind::codeMismatch && bindPatch(m, worldScale) == Bind::ok, "one patch's code differs");
        m = stockImage();
        m.bytes[worldScale.rva + 0x0C] ^= 0x01;  // the 1.0 constant moved
        check(bindPatch(m, worldScale) == Bind::codeMismatch, "the timer's code differs");
        m = stockImage();
        m.bytes[slowMotion[3].rva + 0x0C] ^= 0x04;  // the store goes elsewhere
        check(bindPatch(m, slowMotion[3]) == Bind::codeMismatch, "a writer's store differs");
        for (const Source *s : sources) {
            m = stockImage();
            m.bytes[s->readerRva + 3] ^= 0x10;
            check(bindImage(m) == Bind::codeMismatch, "a global's reader differs");
        }
        m = stockImage();
        m.bytes[menuPause.rva + 0x26] = 0x90;
        check(bindPatch(m, menuPause) == Bind::gateUnknown && !setLive(m, menuPause, true) && m.written.empty(),
              "someone else's byte is left alone");
        FakeImage none;
        check(bindImage(none) == Bind::noImage, "no image");
    }
    {  // a failed write is a failure
        FakeImage m = stockImage();
        m.writeFails = true;
        check(!setLive(m, menuPause, true) && allStock(m, menuPause), "write failure");
    }
    {  // snapshot and log text
        FakeImage m = stockImage();
        m.bytes[userPause.byteRva] = 1;
        m.bytes[systemPause.byteRva] = 1;
        m.putFloat(requestedScalesRva + 8, 0.1f);
        m.putFloat(timeScale.byteRva, 0.4f);
        m.put32(heldRequests.byteRva, 2);
        Snapshot s{};
        check(readSnapshot(m, &s) && s.user == 1 && s.script == 0 && s.system == 1 && s.menuRequests == 2 && s.loadRequests == 0 &&
                  percent(s.scale) == 40 && percent(s.slots[2]) == 10 && s.realMs == 100000 && s.worldFrames == 4000,
              "snapshot read");
        check(speedBucket(1000, 1000) == 100 && speedBucket(960, 1000) == 100 && speedBucket(940, 1000) == 90 &&
                  speedBucket(400, 1000) == 40 && speedBucket(0, 1000) == 0 && speedBucket(5, 0) == -1, "speed buckets");
        char line[400];
        format(report(s, 40), line, sizeof(line));
        const std::string t = line;
        check(t.find("world at 40% of real time, applied time scale 40%, pause user=0x1 script=0 system=1, held requests menu=2 "
                     "load=0, slots below 100%: slot2=10%") != std::string::npos, "the line's facts");
        check(t.find("fell behind") != std::string::npos && t.find("slow motion applied") != std::string::npos &&
                  t.find("a world pause is set") != std::string::npos && t.find("held and ignored") == std::string::npos,
              "the line's verdicts");
    }
    {  // the controller: only while connected, measures the world, released 5 s after
        FakeImage m = stockImage();
        C c;
        std::vector<std::string> log;
        const auto add = [&](const char *line) { log.emplace_back(line); };
        c.update(m, false, 1000, add);
        check(c.current() == C::State::idle && every(m, false), "offline: stock");
        check(count(log, "ready for build 1794606036") == C::patchCount && count(log, "menu pause ready") == 1 &&
                  count(log, "world pause requests ready") == 1 && count(log, "slow motion slot") == 10, "ready logged");
        c.update(m, true, 2000, add);
        check(c.current() == C::State::live && every(m, true), "connected: all engaged");
        check(count(log, "engaged") == 1 && count(log, "world speed pending, applied time scale 100%, pause user=0x0 script=0 "
                                                       "system=0, held requests menu=0 load=0, slots below 100%: none") == 1,
              "engaged and first line logged");
        size_t lines = log.size();
        m.run(250, 10, 250);
        c.update(m, true, 2250, add);
        check(log.size() == lines, "no change, no line");
        m.run(750, 30, 750);
        c.update(m, true, 3000, add);
        check(log.size() == lines + 1 && count(log, "world at 100% of real time") == 1, "the world's speed measured");
        m.put32(heldRequests.byteRva, 1);  // a menu holds a pause request; the mask stays clear
        m.run(250, 10, 250);
        c.update(m, true, 3250, add);
        check(c.menuOpen(m), "the menu is open");
        check(count(log, "held requests menu=1") == 1 && count(log, "a pause request is held and ignored") == 1, "held, ignored");
        m.put32(heldRequests.byteRva, 0);
        check(!c.menuOpen(m), "and closed");
        m.run(750, 30, 750);
        c.update(m, true, 4000, add);
        check(count(log, "world at 100% of real time") == 3, "still running");
        m.run(1000, 40, 0);  // something this module doesn't cover stops the world
        c.update(m, true, 5000, add);
        check(count(log, "world at 0% of real time") == 1 && count(log, "the world clock stood still") == 1, "a stopped world is named");
        m.putFloat(requestedScalesRva + 12, 0.25f);  // a writer this module doesn't patch
        m.putFloat(timeScale.byteRva, 0.25f);
        m.run(250, 10, 250);
        c.update(m, true, 5250, add);
        check(count(log, "applied time scale 25%") == 1 && count(log, "slot3=25%") == 1 && count(log, "slow motion applied") >= 1,
              "an applied slowdown is named, not hidden");
        lines = log.size();
        c.update(m, false, 6000, add);
        check(c.current() == C::State::live && every(m, true), "a short drop keeps it");
        c.update(m, false, 5250 + C::releaseAfterMs - 1, add);
        check(allLive(m, menuPause), "still within the grace");
        c.update(m, false, 5250 + C::releaseAfterMs, add);
        check(c.current() == C::State::idle && every(m, false), "released after 5 s");
        check(count(log, "released") == 1, "release logged");
    }
    {  // 0.2.43 review fix: the story's saves stay held after leaving while the wallet still holds SixM's cash
        FakeImage m = stockImage();
        C c;
        std::vector<std::string> log;
        const auto add = [&](const char *line) { log.emplace_back(line); };
        c.update(m, true, 1000, add, true);
        check(c.current() == C::State::live && c.savesHeld() && every(m, true), "connected: everything on");
        c.update(m, false, 1000 + C::releaseAfterMs, add, true);
        check(c.current() == C::State::idle && allStock(m, menuPause) && c.savesHeld(), "released, but the story's saves stay held");
        for (const Patch &p : storySaves) check(allLive(m, p), "a story save patch still on");
        c.update(m, false, 1000 + 10 * C::releaseAfterMs, add, true);
        check(c.savesHeld(), "held for as long as the wallet is not put back (no timeout releases it)");
        c.update(m, false, 1000 + 11 * C::releaseAfterMs, add, false);
        check(!c.savesHeld() && every(m, false) && count(log, "story saves released") == 1, "the wallet put back: saves released");
        c.update(m, true, 200000, add, false);
        check(c.savesHeld() && every(m, true), "a new session: held again while connected");
        c.update(m, false, 200000 + C::releaseAfterMs, add, false);
        check(!c.savesHeld() && every(m, false), "nothing in the wallet: released with the rest");
    }
    {  // r3 review fix 8: the module unloaded (LivePause::unload: released as if a day had passed) and registered again
        // in the same game run (LivePause::reload): the controller engages again on the next connected tick
        FakeImage m = stockImage();
        C c;
        std::vector<std::string> log;
        const auto add = [&](const char *line) { log.emplace_back(line); };
        c.update(m, true, 1000, add);
        check(c.current() == C::State::live && every(m, true), "r3 #8: connected: engaged");
        c.update(m, false, 1000 + 24ull * 3600 * 1000, add);  // unload()
        check(c.current() == C::State::idle && every(m, false), "r3 #8: unloaded: released");
        c.update(m, true, 3000, add);  // registered again: the real clock, behind the unload's
        check(c.current() == C::State::live && every(m, true), "r3 #8: registered again and connected: engaged again");
        c.update(m, true, 3500, add);
        check(c.current() == C::State::live, "r3 #8: and it stays engaged");
    }
    {  // this script held by a menu: how far the game and the world got meanwhile
        FakeImage m = stockImage();
        C c;
        std::vector<std::string> log;
        const auto add = [&](const char *line) { log.emplace_back(line); };
        c.update(m, true, 1000, add);
        m.run(12700, 500, 0);
        c.update(m, true, 13800, add);
        check(count(log, "this script was held for 12.8 s; meanwhile the game ran 500 frames (12.7 s of game time) and the world "
                         "clock advanced 0.0 s (the world was stopped or slowed while the game ran)") == 1, "stopped world during a hold");
        check(count(log, "world at 0% of real time") == 1, "the speed window covers the hold");
        m.run(12700, 500, 12700);
        c.update(m, true, 26600, add);
        check(count(log, "(the world kept running)") == 1 && count(log, "world at 100% of real time") == 1, "running world during a hold");
        c.update(m, true, 40000, add);
        check(count(log, "ran 0 frames") == 1 && count(log, "(the whole game loop stood still)") == 1, "a stalled game loop");
    }
    {  // a slot left low when engaging is set to 1.0, only when all its writers are patched
        FakeImage m = stockImage();
        m.putFloat(requestedScalesRva + 12, 0.25f);
        m.putFloat(requestedScalesRva + 4, 0.5f);
        m.bytes[slowMotion[2].rva + 0x20] ^= 0xFF;  // one of slot 1's two writers is refused
        C c;
        std::vector<std::string> log;
        c.update(m, true, 1000, [&](const char *line) { log.emplace_back(line); });
        check(m.getFloat(requestedScalesRva + 12) == 1.0f && count(log, "scale slot 3 was at 25% when engaging; set to 100%") == 1,
              "slot 3 reset");
        check(m.getFloat(requestedScalesRva + 4) == 0.5f && count(log, "scale slot 1") == 0, "slot 1 left to its unpatched writer");
        check(count(log, "slow motion slot 1 (SET_TIME_SCALE) refused") == 1 && !c.patchUsable(5) && c.patchUsable(4), "refusal named");
    }
    {  // one patch refused: the others still work
        FakeImage m = stockImage();
        m.bytes[worldScale.rva + 0x20] ^= 0xFF;
        C c;
        std::vector<std::string> log;
        const auto add = [&](const char *line) { log.emplace_back(line); };
        c.update(m, true, 1000, add);
        check(c.patchUsable(0) && !c.patchUsable(1) && c.patchUsable(2), "only the time-scale patch unusable");
        check(allLive(m, menuPause) && allStock(m, worldScale) && allLive(m, worldPause), "the others engaged");
        check(count(log, "world time scale refused, the game's code isn't the expected one") == 1, "refusal named");
    }
    {  // a group switched off by its flag file: never engaged, a byte left on is put back, the others still work
        FakeImage m = stockImage();
        C left;
        left.update(m, true, 1000, [](const char *) {});
        check(every(m, true), "an earlier instance left everything on");
        C c;
        c.disable("slowmotion");
        c.disable("timescale");
        std::vector<std::string> log;
        const auto add = [&](const char *line) { log.emplace_back(line); };
        c.update(m, true, 2000, add);
        check(c.patchUsable(0) && !c.patchUsable(1) && c.patchUsable(2) && !c.patchUsable(3) && !c.patchUsable(12), "groups off");
        for (const Patch &p : slowMotion) check(allStock(m, p), "the switched-off group is back to stock");
        check(allLive(m, menuPause) && allLive(m, worldPause) && allStock(m, worldScale), "the others engaged");
        check(count(log, "switched off (flag files: sixm-livepause-slowmotion.off") == 10 &&
                  count(log, "world time scale switched off (flag files: sixm-livepause-timescale.off") == 1, "the switch is logged");
    }
    {  // final fix: the saves group is opt-in (.on), .off always wins; the others are on unless .off
        check(!groupWanted("saves", false, false) && groupWanted("saves", true, false) && !groupWanted("saves", true, true) &&
                  !groupWanted("saves", false, true),
              "saves: off by default, on with sixm-livepause-saves.on, .off always wins");
        for (const char *f : {"menu", "timescale", "worldpause", "slowmotion"})
            check(groupWanted(f, false, false) && !groupWanted(f, false, true) && !groupWanted(f, true, true), "other groups: on unless .off");
        FakeImage m = stockImage();
        C c;
        for (const char *f : flags) c.configure(f, false, false);  // no flag files at all (the shipped state)
        std::vector<std::string> log;
        const auto add = [&](const char *line) { log.emplace_back(line); };
        c.update(m, true, 1000, add, true);
        for (const Patch &p : storySaves) check(allStock(m, p), "no flag file: the story's saves are never touched");
        check(allLive(m, menuPause) && allLive(m, worldPause) && !c.savesHeld(), "the rest engaged; saves not held");
        check(count(log, "story saves not held: the saves group is opt-in") == 1, "the engaged line says the saves are not held");
        c.update(m, false, 1000 + C::releaseAfterMs, add, true);
        check(c.current() == C::State::idle && every(m, false) && !c.savesHeld(), "released: nothing stays held (no saves group)");
        FakeImage n = stockImage();
        C on;
        for (const char *f : flags) on.configure(f, std::strcmp(f, "saves") == 0, false);
        on.update(n, true, 1000, [](const char *) {});
        for (const Patch &p : storySaves) check(allLive(n, p), "with sixm-livepause-saves.on: the two autosave requests are held");
        for (const Patch &p : retiredSaves) check(allStock(n, p), "and the _PLM pair still never");
    }
    {  // final fix: a _PLM byte left on by an earlier instance is put back, and said
        FakeImage m = stockImage();
        for (const Patch &p : retiredSaves)
            for (size_t i = 0; i < p.editCount; ++i) m.bytes[p.rva + p.edits[i].offset] = p.edits[i].live;
        C c;
        std::vector<std::string> log;
        c.update(m, true, 1000, [&](const char *line) { log.emplace_back(line); });
        for (const Patch &p : retiredSaves) check(allStock(m, p), "a retired patch left on is back to stock");
        check(count(log, "(retired) was left on by an earlier instance: put back") == 2, "and logged");
    }
    {  // refused on another build: logs once, never writes
        FakeImage m = stockImage();
        m.put32(0x108 + 8, 1794606037u);
        C c;
        std::vector<std::string> log;
        const auto add = [&](const char *line) { log.emplace_back(line); };
        c.update(m, true, 1000, add);
        c.update(m, true, 2000, add);
        check(c.current() == C::State::off && m.written.empty(), "refused: no write");
        check(log.size() == 1 && count(log, "refused, not game build") == 1 && count(log, "1794606037") == 1, "refusal logged once");
    }
    {  // bytes left on by an earlier instance are put back while offline
        FakeImage m = stockImage();
        for (const Patch *p : patches)
            for (size_t i = 0; i < p->editCount; ++i) m.bytes[p->rva + p->edits[i].offset] = p->edits[i].live;
        C c;
        std::vector<std::string> log;
        c.update(m, false, 1000, [&](const char *line) { log.emplace_back(line); });
        check(every(m, false) && c.current() == C::State::idle, "left-on bytes restored");
        check(count(log, "left on by an earlier instance") == C::patchCount, "left-on noted");
    }
    {  // a fault while engaging switches everything off for the session and leaves the stock bytes
        FakeImage m = stockImage();
        C c;
        std::vector<std::string> log;
        const auto add = [&](const char *line) { log.emplace_back(line); };
        c.update(m, false, 1000, add);
        m.writeFails = true;
        c.update(m, true, 2000, add);
        check(c.current() == C::State::off && every(m, false), "write fault: off, stock");
        check(count(log, "off for this session") == 1, "fault logged");
        m.writeFails = false;
        c.update(m, true, 3000, add);
        check(every(m, false), "off stays off");
    }
}
