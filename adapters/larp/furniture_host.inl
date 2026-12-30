// SixM Online furniture in the game (server/examples/online.furniture, adapters/larp/furniture_records.hpp). Included on
// the ViceHook game script fiber by vicehook_callback.cpp. The server owns every layout; this only shows it and drives the
// editor for the page:
//   * the room: one frozen object per piece of the home the player is inside (FurnitureLayout from the client), created
//     a few a frame after the model is requested, moved when the server moves it, deleted when it leaves the layout or
//     the player leaves the home. A piece outside the home's zone is never created. Every player inside sees the same
//     room (each game creates its own objects from the same layout).
//   * H inside your own home: a SixM-drawn prompt, and H asks the server (through the client) to open the editor page.
//   * the editor, while its page is open and sends its input (FurnitureControl): a script camera that flies inside the
//     home (the page's right-drag looks, W A S D Q E move), the ray through the page's cursor, the placement preview (a
//     see-through object of the chosen model standing where the cursor points), dragging a piece, the piece under the
//     cursor; what it finds goes back to the page (FurnitureStatus). The page sends the server every change.
//
// Adapted from IMZ Map Editor (MIT License, Copyright (c) 2026 IMZ; third_party/imz-map-editor/LICENSE), src/editor.cpp:
// the script camera's creation, rendering and release (startCam, tryNextCam, applyCam, stopCam: camera type 0x019286A9,
// rotations in radians), the shape-test ray (ray: START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE + GET_SHAPE_TEST_RESULT
// 0xAEF704E212175383 into 16-byte cells), the model box (modelBox: GET_MODEL_DIMENSIONS called with the 64-bit model key),
// the placement preview (startPreview / previewTick: no collision, alpha 170, frozen) and the drag (dragTick: collision
// off while dragged). Changed for SixM: no world-object take-over or hiding, no XML maps (the server keeps the layout), the
// camera and pieces stay in the home's zone, models are requested without waiting (the fiber never blocks), and objects
// come from ViceHook's spawnObject (SixM's tested path for pool balls and golf balls) instead of IMZ's own async create.
// Camera and side-table preview exercised in the Y Hotel suite on VODKA 0.8.1.
class FurnitureHost {
    struct Standing {
        std::uint32_t id{};
        std::uint64_t key{};
        float x{}, y{}, z{}, rz{};  // world position, yaw in degrees
        float bottom{};
        Object obj{};
    };
    struct Box {
        std::uint64_t key{};
        FBox box{};
        bool known{};
    };
    struct Request {
        std::uint64_t key{};
        std::uint64_t since{};
    };
    FurnitureLayout lay_{};
    FZone zone_{};
    bool live_{}, logged_{};
    std::vector<Standing> standing_;
    std::vector<Box> boxes_;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> failed_;  // model key -> retry after (uptime)
    // The editor.
    bool editing_{};
    int cam_{-1};
    FlyCam fly_{};
    double lookX_{}, lookY_{};
    std::uint64_t lastFrame_{};
    FurnitureControl ctl_{};
    Object preview_{};
    std::uint64_t previewKey_{}, previewAsked_{};
    std::uint32_t previewState_{};
    std::uint32_t dragId_{};
    bool dropped_{};  // the drag ended: the piece waits for the server (heldUntil_)
    FVec dragAt_{};
    std::uint64_t heldUntil_{}, heldRevision_{};  // a dropped piece stays where it was dropped until the server answers
    HWND window_{};
    float aspect_{16.f / 9.f};
    FurnitureStatus status_{};
    // H.
    std::uint64_t requestSerial_{}, requestAt_{};

    static bool ok() { return returned(); }
    static Vector3 vec(FVec p) { return Vector3{p.x, p.y, p.z}; }
    static FVec fv(Vector3 p) { return FVec{p.x, p.y, p.z}; }
    static constexpr std::uint32_t joaat(const char *s) {
        std::uint32_t h = 0;
        for (; *s; ++s) {
            const char c = *s >= 'A' && *s <= 'Z' ? char(*s + 32) : *s;
            h += std::uint8_t(c); h += h << 10; h ^= h >> 6;
        }
        h += h << 3; h ^= h >> 11; h += h << 15;
        return h;
    }

    // ---- objects ----
    static void deleteObject(Object &o) {
        if (!o.valid()) return;
        const BOOL exists = ENTITY::DOES_ENTITY_EXIST(o);
        if (ok() && exists) {
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
            Entity ref = o;  // the DELETE natives take the address of a reference and clear it
            ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ref));
        }
        o = Object{};
    }
    bool modelFailed(std::uint64_t key, std::uint64_t now) const {
        for (const auto &f : failed_) if (f.first == key) return now < f.second;
        return false;
    }
    void noteFailed(std::uint64_t key, std::uint64_t now) {
        for (auto &f : failed_) if (f.first == key) { f.second = now + 10000; return; }
        failed_.push_back({key, now + 10000});
        char line[128];
        std::snprintf(line, sizeof line, "SixM furniture: model %016llX not created (spawnObject); retried in 10 s", (unsigned long long)key);
        logLine(line);
    }
    // REQUEST_MODEL / HAS_MODEL_LOADED with the 64-bit key (IMZ loadModel), without waiting: true once it is in memory.
    static bool modelReady(std::uint64_t key) {
        vh::invoke<void>(0x9DB903CF05D701C5ull, key, FALSE);  // REQUEST_MODEL
        const auto loaded = vh::invoke<std::uint64_t>(0x622A2E49ED7C4747ull, key);  // HAS_MODEL_LOADED
        return ok() && (loaded & 0xFF) != 0;
    }
    // The model's box in its own axes (IMZ modelBox: GET_MODEL_DIMENSIONS with the full key); a 1 m cube when unknown.
    const FBox &boxOf(std::uint64_t key) {
        for (const auto &b : boxes_) if (b.key == key) return b.box;
        alignas(16) float lo[8] = {}, hi[8] = {};
        vh::invoke<void>(0x2FAB58182347222Aull, key, reinterpret_cast<Any>(lo), reinterpret_cast<Any>(hi));
        Box b{key};
        const bool good = ok() && std::isfinite(lo[0]) && std::isfinite(hi[0]) && hi[0] > lo[0] && hi[1] > lo[1] && hi[2] > lo[2] &&
                          hi[0] - lo[0] < 20.f && hi[1] - lo[1] < 20.f && hi[2] - lo[2] < 20.f;
        if (good) { b.box = FBox{{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}}; b.known = true; }
        boxes_.push_back(b);
        if (boxes_.size() > 256) boxes_.erase(boxes_.begin());
        return boxes_.back().box;
    }
    static void place(const Object &o, FVec at, float rzDeg, bool solid) {
        ENTITY::FREEZE_ENTITY_POSITION(o, TRUE);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(o, vec(at), FALSE, FALSE, FALSE, -1.f);
        ENTITY::SET_ENTITY_HEADING(o, rzDeg * furnitureDeg);  // the game's heading is radians
        ENTITY::SET_ENTITY_COLLISION(o, solid ? TRUE : FALSE, solid ? TRUE : FALSE, FALSE);
    }
    // A new object of `key` at `at`, frozen; false while its model loads or when it cannot be made.
    bool create(std::uint64_t key, FVec at, float rzDeg, Object &out, std::uint64_t now) {
        if (modelFailed(key, now) || !modelReady(key)) return false;
        Object o{};
        if (!spawnObject(key, vec(at), &o) || !o.valid()) { noteFailed(key, now); return false; }
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
        place(o, at, rzDeg, true);
        ENTITY::SET_ENTITY_VISIBLE(o, TRUE);
        out = o;
        return true;
    }
    FVec world(const FurniturePiece &p) const { return FVec{lay_.baseX + p.x, lay_.baseY + p.y, lay_.baseZ + p.z}; }
    void clearAll() {
        for (auto &s : standing_) deleteObject(s.obj);
        standing_.clear();
        deleteObject(preview_);
        previewKey_ = 0;
    }
    // The room: what the layout says, a few creations a frame. Returns whether more is to do.
    bool sync(std::uint64_t now) {
        // Only the pieces inside the zone (the server checks too; a layout from another interior's point never shows).
        std::array<FurniturePiece, FurnitureLayout::maxPieces> want{};
        std::uint32_t n = 0;
        for (std::uint32_t i = 0; i < lay_.count && i < lay_.pieces.size(); ++i) {
            FurniturePiece p = lay_.pieces[i];
            if (!insideZone(zone_, world(p), 0.f)) continue;
            const FVec w = world(p);
            p.x = w.x; p.y = w.y; p.z = w.z;
            want[n++] = p;
        }
        // The piece being dragged (or just dropped) stays where the page has it.
        const bool holding = dragId_ && ((editing_ && ctl_.mode == FurnitureControl::dragging) || (now < heldUntil_ && lay_.revision == heldRevision_));
        if (!holding) { dragId_ = 0; dropped_ = false; }
        const auto plan = furniturePlan(standing_, standing_.size(), want.data(), n);
        for (std::uint32_t i = 0; i < plan.removeCount; ++i)
            for (auto it = standing_.begin(); it != standing_.end(); ++it)
                if (it->id == plan.remove[i]) { deleteObject(it->obj); standing_.erase(it); break; }
        for (std::uint32_t i = 0; i < plan.moveCount; ++i) {
            const auto &w = want[plan.move[i]];
            for (auto &s : standing_)
                if (s.id == w.id && s.id != dragId_) {
                    s.x = w.x; s.y = w.y; s.z = w.z; s.rz = w.rz;
                    if (s.obj.valid()) place(s.obj, FVec{s.x, s.y, s.z}, s.rz, true);
                }
        }
        // Pieces whose object is missing (created on an earlier frame failed) count as standing without one: retry.
        int made = 0;
        for (auto &s : standing_)
            if (!s.obj.valid() && made < 2 && create(s.key, FVec{s.x, s.y, s.z}, s.rz, s.obj, now)) ++made;
        bool more = false;
        for (std::uint32_t i = 0; i < plan.createCount; ++i) {
            const auto &w = want[plan.create[i]];
            Standing s{w.id, w.key, w.x, w.y, w.z, w.rz, w.bottom};
            if (made < 2 && create(w.key, FVec{w.x, w.y, w.z}, w.rz, s.obj, now)) ++made;
            standing_.push_back(s);
        }
        for (const auto &s : standing_) more = more || !s.obj.valid();
        return more;
    }

    // ---- the editor camera (IMZ startCam / applyCam / stopCam) ----
    void startEditor() {
        const Ped me = PLAYER::PLAYER_PED_ID();
        const Vector3 pos = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        const FVec at = ok() ? fv(pos) : zone_.base;
        const float heading = ENTITY::GET_ENTITY_HEADING(me);
        fly_ = roomView(zone_, at, ok() ? heading : 0.f);
        lookX_ = ctl_.lookX;
        lookY_ = ctl_.lookY;
        static const std::uint32_t types[] = {0x019286A9u, joaat("DEFAULT_SCRIPTED_CAMERA")};
        cam_ = -1;
        for (const auto t : types) {
            const int c = CAM::CREATE_CAMERA(t, FALSE);
            if (ok() && c >= 0) { cam_ = c; break; }
        }
        if (cam_ >= 0) {
            CAM::SET_CAM_ACTIVE(cam_, TRUE);
            applyCam();
            CAM::RENDER_SCRIPT_CAMS(TRUE, FALSE, 0, TRUE, FALSE, 0);
        }
        editing_ = true;
        lastFrame_ = GetTickCount64();
        char line[160];
        std::snprintf(line, sizeof line, "SixM furniture: editor on (%s), %u pieces in %s", cam_ >= 0 ? "script camera" : "no script camera",
                      unsigned(standing_.size()), lay_.home);
        logLine(line);
    }
    void applyCam() {
        if (cam_ < 0) return;
        CAM::SET_CAM_COORD(cam_, vec(fly_.at), FALSE);
        CAM::SET_CAM_ROT(cam_, Vector3{fly_.pitch * furnitureDeg, 0.f, fly_.yaw * furnitureDeg}, 2, FALSE);
        CAM::SET_CAM_FOV(cam_, 60.f);
    }
    void stopEditor(const char *why) {
        if (!editing_) return;
        if (cam_ >= 0) {
            CAM::SET_CAM_ACTIVE(cam_, FALSE);
            CAM::DESTROY_CAM(cam_, FALSE);
        }
        cam_ = -1;
        CAM::RENDER_SCRIPT_CAMS(FALSE, FALSE, 0, TRUE, FALSE, 0);
        deleteObject(preview_);
        previewKey_ = 0;
        previewState_ = FurnitureStatus::none;
        if (dragId_) {  // a drag cut short: the piece goes back to where the layout has it
            for (auto &s : standing_) if (s.id == dragId_ && s.obj.valid()) ENTITY::SET_ENTITY_COLLISION(s.obj, TRUE, TRUE, FALSE);
            dragId_ = 0;
            heldUntil_ = 0;
            for (auto &s : standing_) s.rz += 1000.f;  // every piece is placed again from the layout on the next sync
        }
        editing_ = false;
        status_ = FurnitureStatus{};
        writeStatus();
        char line[96];
        std::snprintf(line, sizeof line, "SixM furniture: editor off (%s)", why);
        logLine(line);
    }
    void writeStatus() {
        status_.version = 1;
        status_.pid = GetCurrentProcessId();
        status_.stamp = GetTickCount64();
        RecordChannel<FurnitureStatus> channel;
        if (channel.open(GetCurrentProcessId(), false)) channel.transfer(status_, true);
    }
    // The shape test along the cursor's ray (IMZ ray), ignoring `ignore`; false when it hits nothing within 40 m.
    bool probe(FVec from, FVec dir, Entity ignore, FVec &hit, Entity &what) {
        const FVec to = from + dir * 40.f;
        const int h = SHAPETEST::START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE(vec(from), vec(to), -1, ignore, 7);
        if (!ok()) return false;
        alignas(16) std::uint64_t got[2] = {}, end[2] = {}, normal[2] = {}, ent[2] = {};
        const auto st = vh::invoke<std::uint32_t>(0xAEF704E212175383ull, h, got, end, normal, ent, FALSE);  // GET_SHAPE_TEST_RESULT
        if (!ok() || st != 2 || !(got[0] & 0xFF)) return false;
        Vector3 at{};
        std::memcpy(&at, end, sizeof(Vector3));
        if (!std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z)) return false;
        hit = fv(at);
        what.a = ent[0];
        what.b = ent[1];
        return true;
    }
    void ensurePreview(std::uint64_t key, std::uint64_t now) {
        if (previewKey_ != key) {
            deleteObject(preview_);
            previewKey_ = key;
            previewAsked_ = now;
            previewState_ = key ? FurnitureStatus::loading : FurnitureStatus::none;
        }
        if (!key || preview_.valid() || previewState_ == FurnitureStatus::failed) return;
        if (modelFailed(key, now)) { previewState_ = FurnitureStatus::failed; return; }
        if (!modelReady(key)) {
            if (now - previewAsked_ > 8000) previewState_ = FurnitureStatus::failed;
            return;
        }
        Object o{};
        if (!spawnObject(key, vec(fly_.at), &o) || !o.valid()) { noteFailed(key, now); previewState_ = FurnitureStatus::failed; return; }
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
        place(o, fly_.at, ctl_.rz, false);
        ENTITY::SET_ENTITY_ALPHA(o, 170, FALSE);
        ENTITY::SET_ENTITY_INVINCIBLE(o, TRUE);
        preview_ = o;
        previewState_ = FurnitureStatus::ready;
    }
    // One editor frame: the camera, the ray, the preview, the drag, the piece under the cursor; the status for the page.
    void editorFrame(std::uint64_t now) {
        const float dt = float(now - lastFrame_) / 1000.f;
        lastFrame_ = now;
        fly_.look(float(ctl_.lookX - lookX_), float(ctl_.lookY - lookY_));
        lookX_ = ctl_.lookX;
        lookY_ = ctl_.lookY;
        fly_.step(ctl_.move, ctl_.fast != 0 && ctl_.mode == FurnitureControl::browse, dt, zone_);
        applyCam();
        status_ = FurnitureStatus{};
        status_.camera = cam_ >= 0 ? 1 : 0;
        status_.handled = ctl_.serial;
        const FVec dir = cursorRay(fly_.yaw, fly_.pitch, 60.f, aspect_, ctl_.x, ctl_.y);
        const Ped me = PLAYER::PLAYER_PED_ID();
        FVec hit{};
        Entity what{};
        const bool hitOk = ctl_.over && probe(fly_.at, dir, me, hit, what);
        status_.hit = hitOk ? 1 : 0;
        const bool placing = ctl_.mode == FurnitureControl::placing && ctl_.model;
        ensurePreview(placing ? ctl_.model : 0, now);
        status_.preview = previewState_;
        auto judge = [&](FVec at) {
            status_.x = at.x; status_.y = at.y; status_.z = at.z;
            const bool inside = insideZone(zone_, at, .5f);
            status_.valid = hitOk && inside ? 1 : 0;
            std::snprintf(status_.why, sizeof status_.why, "%s",
                          !hitOk ? words::cut(words::word(words::homeFloor), sizeof status_.why - 1).c_str() :
                          !inside ? words::cut(words::word(words::homeOutside), sizeof status_.why - 1).c_str() : "");
        };
        if (placing) {
            const FVec at = standAt(hit, ctl_.bottom, ctl_.lift);
            judge(at);
            if (preview_.valid() && hitOk) {
                place(preview_, at, ctl_.rz, false);
                ENTITY::SET_ENTITY_VISIBLE(preview_, TRUE);
            } else if (preview_.valid()) {
                ENTITY::SET_ENTITY_VISIBLE(preview_, FALSE);
            }
        } else if (ctl_.mode == FurnitureControl::dragging && ctl_.drag) {
            Standing *s = nullptr;
            for (auto &q : standing_) if (q.id == ctl_.drag) s = &q;
            if (s) {
                if ((dragId_ != s->id || dropped_) && s->obj.valid()) ENTITY::SET_ENTITY_COLLISION(s->obj, FALSE, FALSE, FALSE);  // the ray looks through it
                dragId_ = s->id;
                dropped_ = false;
                FVec at = hitOk ? standAt(hit, s->bottom, ctl_.lift) : FVec{s->x, s->y, s->z};
                if (!hitOk) { FVec p; if (planePoint(fly_.at, dir, s->z, p)) at = p; }  // no surface: slide level (IMZ)
                judge(at);
                status_.valid = insideZone(zone_, at, .5f) ? 1 : 0;
                dragAt_ = at;
                if (s->obj.valid()) place(s->obj, at, s->rz, false);
            }
        } else {
            if (dragId_ && !dropped_) {  // dropped: it waits there for the server's answer (3 s at most)
                dropped_ = true;
                for (auto &s : standing_)
                    if (s.id == dragId_ && s.obj.valid()) ENTITY::SET_ENTITY_COLLISION(s.obj, TRUE, TRUE, FALSE);
                heldUntil_ = now + 3000;
                heldRevision_ = lay_.revision;
            }
            if (hitOk) judge(standAt(hit, 0));
        }
        // The piece under the cursor: the ray against each piece's own box (IMZ), nearer than the wall it hit.
        if (ctl_.over && !placing) {
            const float wall = hitOk ? length(hit - fly_.at) + .35f : 40.f;
            float best = 1e9f;
            for (const auto &s : standing_) {
                if (!s.obj.valid() || s.id == (ctl_.mode == FurnitureControl::dragging ? ctl_.drag : 0)) continue;
                const float t = rayBox(fly_.at, dir, FVec{s.x, s.y, s.z}, s.rz, boxOf(s.key), std::min(wall, best));
                if (t >= 0 && t < best) { best = t; status_.hover = s.id; }
            }
        }
        std::uint32_t count = 0;
        for (const auto &s : standing_) count += s.obj.valid() ? 1 : 0;
        status_.count = count;
        writeStatus();
    }
    // A pink square over the selected piece and a white one over the piece under the cursor.
    void drawMarks() {
        auto mark = [&](std::uint32_t id, std::uint32_t rgba, float size) {
            if (!id) return;
            for (const auto &s : standing_) {
                if (s.id != id) continue;
                const FBox &b = boxOf(s.key);
                float x = 0, y = 0;
                const bool on = GRAPHICS::GET_SCREEN_COORD_FROM_WORLD_COORD(Vector3{s.x, s.y, s.z + b.hi.z + .15f}, reinterpret_cast<Any>(&x),
                                                                           reinterpret_cast<Any>(&y));
                if (!ok() || !on) return;
                const HudText &hud = overlayText();  // square on any screen shape
                const float h = hud.snapY(size), edge = 2 * hud.thin(), w = h * hud.pixelW() / hud.pixelH();
                x = hud.snapX(x - w / 2);
                y = hud.snapY(y - size - .002f);
                fillBox(hud, x - edge * hud.pixelW(), y - edge * hud.pixelH(), w + 2 * edge * hud.pixelW(), h + 2 * edge * hud.pixelH(), 0x0B0B0DC8u);
                fillBox(hud, x, y, w, h, rgba);
                return;
            }
        };
        mark(status_.hover != ctl_.selected ? status_.hover : 0, 0xF2F2F2FFu, .010f);
        mark(ctl_.selected, 0xEF3B72FFu, .014f);
    }

    // ---- H ----
    bool insideOwnHome() const {
        if (!live_ || !lay_.active || !lay_.edit) return false;
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(PLAYER::PLAYER_PED_ID(), FALSE);
        return ok() && insideZone(zone_, fv(p), 0.f);
    }
    void requestEditor(std::uint64_t now) {
        FurnitureRequest r{};
        r.pid = GetCurrentProcessId();
        r.connection = lay_.connection;
        r.serial = ++requestSerial_;
        r.stamp = now;
        r.kind = FurnitureRequest::open;
        RecordChannel<FurnitureRequest> channel;
        if (!channel.open(GetCurrentProcessId(), false) || !channel.transfer(r, true))
            logLine("SixM furniture: H could not be handed to the SixM client");
        else
            logLine("SixM furniture: H pressed inside your home; asking the server for the editor");
        requestAt_ = now;
    }
    void drawHint(std::uint64_t now) {
        // As the door prompt (home_door_host.inl): a dark box with the key cap, under where "E  Leave" sits.
        const bool waiting = requestAt_ && now - requestAt_ < 5000 && lay_.ackSerial == requestSerial_ && lay_.ackState == FurnitureLayout::sent;
        const bool refused = requestAt_ && now - requestAt_ < 5000 && lay_.ackSerial == requestSerial_ &&
                             (lay_.ackState == FurnitureLayout::refused || lay_.ackState == FurnitureLayout::failed);
        const char *text = waiting ? words::word(words::homeOpening) : refused && lay_.ackText[0] ? lay_.ackText : words::word(words::homeFurnish);
        promptRow("H", nullptr, text, 0.885f, refused ? 0xFF5D63u : 0xF2F2F2u);
    }

    bool readLayout(std::uint64_t now) {
        RecordChannel<FurnitureLayout> channel;
        FurnitureLayout next{};
        if (!channel.open(GetCurrentProcessId(), false) || !channel.transfer(next, false)) return false;
        if (next.version != 1 || next.pid != GetCurrentProcessId() || !furnitureFresh(next.stamp, now, 5000)) return false;
        next.home[sizeof(next.home) - 1] = next.owner[sizeof(next.owner) - 1] = next.ackText[sizeof(next.ackText) - 1] = 0;
        if (next.count > next.pieces.size()) next.count = std::uint32_t(next.pieces.size());
        if (!(next.radius > 0 && next.radius <= 200 && std::isfinite(next.baseX) && std::isfinite(next.baseY) && std::isfinite(next.baseZ)))
            next.active = 0;
        lay_ = next;
        zone_ = FZone{{lay_.baseX, lay_.baseY, lay_.baseZ}, lay_.radius, lay_.below, lay_.above};
        return true;
    }
    bool readControl(std::uint64_t now) {
        RecordChannel<FurnitureControl> channel;
        FurnitureControl next{};
        if (!channel.open(GetCurrentProcessId(), false) || !channel.transfer(next, false)) return false;
        if (next.version != 1 || next.pid != GetCurrentProcessId() || !furnitureFresh(next.stamp, now, 1000) || !next.open) return false;
        if (!std::isfinite(next.x) || !std::isfinite(next.y) || !std::isfinite(next.rz) || !std::isfinite(next.lift) || !std::isfinite(next.bottom) ||
            !std::isfinite(next.lookX) || !std::isfinite(next.lookY))
            return false;
        ctl_ = next;
        return true;
    }

  public:
    /// Each callback tick: the layout from the client.
    void update(const CharacterCapture &capture) {
        const auto now = GetTickCount64();
        const bool was = live_;
        live_ = readLayout(now) && lay_.active && capture.available;
        if (!live_) {
            if (was || !standing_.empty()) {
                stopEditor("left the home or the client stopped");
                clearAll();
                logLine("SixM furniture: no room to show; pieces removed");
            }
            return;
        }
        if (!was) {
            char line[160];
            std::snprintf(line, sizeof line, "SixM furniture: inside %s (%s), %u pieces", lay_.home, lay_.edit ? "your home" : "a host's home",
                          unsigned(lay_.count));
            logLine(line);
        }
    }
    /// Each frame while it returns true: creating the room, the editor and the H prompt.
    bool frame(const CharacterCapture &capture, bool keysBlocked) {
        const auto now = GetTickCount64();
        {  // the game window (the page's cursor fractions are of its client area)
            DWORD pid{};
            const HWND fg = GetForegroundWindow();
            GetWindowThreadProcessId(fg, &pid);
            if (pid == GetCurrentProcessId()) window_ = fg;
            RECT r{};
            if (window_ && GetClientRect(window_, &r) && r.bottom > r.top) aspect_ = float(r.right - r.left) / float(r.bottom - r.top);
        }
        if (!live_) { furnitureKey.reset(); return false; }
        const bool more = sync(now);
        const bool wantEditor = readControl(now) && lay_.edit && capture.available;
        if (wantEditor && !editing_) startEditor();
        if (!wantEditor && editing_) stopEditor("the editor page closed");
        if (editing_) {
            furnitureKey.reset();
            editorFrame(now);
            drawMarks();
            return true;
        }
        // H inside your own home (keyboard, the game window in front; never while the chat box or a page has the keys).
        const bool prompt = !keysBlocked && insideOwnHome();
        const bool enabled = prompt && furnitureKeyboardActive();
        const bool pressed = furnitureKey.frame(enabled, enabled && (GetAsyncKeyState('H') & 0x8000), now);
        if (prompt) {
            if (pressed && (!requestAt_ || now - requestAt_ > 1500)) requestEditor(now);
            drawHint(now);
            return true;
        }
        return more;
    }
    void shutdown() {
        furnitureKey.reset();
        stopEditor("SixM stopped");
        clearAll();
    }
};
