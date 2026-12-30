// F8 menu > Online > Leave and Quit Game, the game side (quit_plan.hpp). Included by vicehook_callback.cpp after
// leave_host.inl. The window gets WM_CLOSE, what Alt+F4 sends: the game closes itself as it always does.
class QuitHost {
    HeldChannel<quit::QuitRecord> channel_;
    RecordChannel<quit::QuitState> state_;  // for the menu: made at the first request
    quit::Plan plan_;
    bool told_{};
    std::uint64_t deafSerial_{};
    ULONGLONG next_{};

    static BOOL CALLBACK pick(HWND w, LPARAM param) {
        auto *best = reinterpret_cast<std::pair<HWND, LONG> *>(param);
        DWORD pid{};
        RECT r{};
        GetWindowThreadProcessId(w, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(w) || GetWindow(w, GW_OWNER) || !GetClientRect(w, &r)) return TRUE;
        // ViceHook's drawing window lies over the game's, as large and found first: closing that one closes nothing.
        if (GetWindowLongW(w, GWL_EXSTYLE) & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT)) return TRUE;
        if (const LONG area = (r.right - r.left) * (r.bottom - r.top); area > best->second) *best = {w, area};
        return TRUE;
    }

  public:
    void update(bool live, bool restoring, quit::Hold hold) {
        const ULONGLONG now = GetTickCount64();
        if (now < next_) return;
        next_ = now + 200;
        const DWORD pid = GetCurrentProcessId();
        quit::QuitRecord r{};
        if (!channel_.read(pid, r)) r = {};
        switch (plan_.tick(r, pid, live, restoring, now)) {
        case quit::Plan::Say::waiting: logLine("SixM quit: asked from the menu; the game closes once the server is left"); break;
        case quit::Plan::Say::cancelled: logLine("SixM quit: stopped from the menu: the game stays open"); break;
        case quit::Plan::Say::rejoined: logLine("SixM quit: back in a session: the game stays open"); break;
        case quit::Plan::Say::gaveUp: logLine("SixM quit: what SixM changed could not all be put back in 60 s: the game stays open"); break;
        case quit::Plan::Say::close: {
            std::pair<HWND, LONG> best{};
            EnumWindows(pick, reinterpret_cast<LPARAM>(&best));
            logLine(best.first && PostMessageW(best.first, WM_CLOSE, 0, 0) ? "SixM quit: closing the game"
                                                                             : "SixM quit: the game's window was not found");
            break;
        }
        default: break;
        }
        if (!r.serial) return;
        if (!told_) {
            state_.close();
            told_ = state_.open(pid, true);
            if (!told_ && r.serial != deafSerial_) {  // once for each press
                deafSerial_ = r.serial;
                logLine("SixM quit: the state for the menu could not be made: the menu gets no answer and says the game can't be closed from here");
            }
        }
        auto s = plan_.state(pid, hold);
        if (told_) state_.transfer(s, true);
    }
};
