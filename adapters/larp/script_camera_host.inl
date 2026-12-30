// A script camera shown instead of the game's own while a body or a bike is moved by this module: the heroes' (powers_host.inl)
// and the hoverbike's (hover_host.inl). Where it stands is the owner's business; this makes it, shows it, sets it, eases back
// to the game's camera and destroys it when that is over. Included by vicehook_callback.cpp before both.
class ScriptCamera {
  public:
    struct Look { float yaw{}, pitch{}; };
    /// The game's own camera, which goes on turning with the player's hand underneath.
    static std::optional<Look> looking() {
        const Vector3 rot = CAM::GET_GAMEPLAY_CAM_ROT(2);
        if (!returned() || !finite(rot)) return std::nullopt;
        return Look{rot.z, rot.x};
    }
    static std::optional<Vec3f> gameEye() {
        const Vector3 eye = CAM::GET_GAMEPLAY_CAM_COORD();
        if (!returned() || !finite(eye)) return std::nullopt;
        return Vec3f{eye.x, eye.y, eye.z};
    }
    static float control(uint32_t name) {
        const float v = PAD::GET_CONTROL_NORMAL(0, Hash(name));
        return returned() && std::isfinite(v) ? v : 0.f;
    }
    /// The picture is the game's own: never taken from another script camera.
    static bool gameShows() {
        const BOOL own = CAM::IS_GAMEPLAY_CAM_RENDERING();
        return returned() && (uint32_t(own) & 0xFF) != 0;
    }

    bool shown() const { return shown_; }
    bool held() const { return cam_ >= 0; }
    /// It did not work here: not tried again this session.
    bool off() const { return off_; }
    float fov() const { return fov_; }
    /// Made and with the game's field of view. The owner aims it, then calls show().
    bool make(ULONGLONG now) {
        if (off_ || shown_) return false;
        drop(now, true);
        float fov = CAM::GET_GAMEPLAY_CAM_FOV();
        if (!returned() || !std::isfinite(fov) || fov <= 0.f) fov = 50.f;
        if (fov < 3.2f) fov *= 180.f / std::numbers::pi_v<float>;  // radians, as the rotations are
        for (const uint32_t type : {0x019286A9u, uint32_t(rworld::joaat("DEFAULT_SCRIPTED_CAMERA"))}) {  // as the furniture editor's
            const int c = CAM::CREATE_CAMERA(type, FALSE);
            if (returned() && c >= 0) { cam_ = c; break; }
        }
        if (cam_ < 0) return off_ = true, false;
        CAM::SET_CAM_ACTIVE(cam_, TRUE);
        fov_ = std::clamp(fov, 20.f, 110.f);
        CAM::SET_CAM_FOV(cam_, fov_);
        return shown_ = true;
    }
    bool show(ULONGLONG now) {
        CAM::RENDER_SCRIPT_CAMS(TRUE, FALSE, 0, TRUE, FALSE, 0);
        if (returned()) return true;
        off_ = true;
        away(now);
        return false;
    }
    /// Radians; `wide`: degrees more than the game's.
    bool set(const Vec3f &eye, float pitch, float roll, float yaw, float wide, ULONGLONG now) {
        if (!shown_) return false;
        CAM::SET_CAM_COORD(cam_, Vector3{eye.x, eye.y, eye.z}, FALSE);
        CAM::SET_CAM_ROT(cam_, Vector3{pitch, roll, yaw}, 2, FALSE);
        CAM::SET_CAM_FOV(cam_, std::clamp(fov_ + wide, 20.f, 110.f));
        if (returned()) return true;
        off_ = true;
        away(now);
        return false;
    }
    /// Back to the game's camera, eased (0: at once).
    void away(ULONGLONG now, int easeMs = 300) {
        if (!shown_) return;
        shown_ = false;
        CAM::RENDER_SCRIPT_CAMS(FALSE, easeMs > 0 ? TRUE : FALSE, easeMs, TRUE, FALSE, 0);
        (void)returned();
        goneAt_ = now + ULONGLONG(easeMs) + 50;
    }
    /// Destroyed once the ease is over. Every frame.
    void drop(ULONGLONG now, bool at_once = false) {
        if (cam_ < 0 || shown_ || (!at_once && now < goneAt_)) return;
        CAM::SET_CAM_ACTIVE(cam_, FALSE);
        CAM::DESTROY_CAM(cam_, FALSE);
        (void)returned();
        cam_ = -1;
    }

  private:
    static bool finite(const Vector3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
    int cam_{-1};
    bool off_{}, shown_{};
    float fov_{50.f};
    ULONGLONG goneAt_{};
};
