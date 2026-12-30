#pragma once
// SixM stream seam (docs/developers/STREAM_CONTENT.md): gives the game's
// streamer the game files SixM built for this server session (stream_session.hpp), through the game's own
// strPackfileManager::RegisterStreamingFile and RawStreamer, as VISE's vise-vfs does for its mods/stream folder.
//
// Ported from VISE (plugins/vise-vfs/src/stream_hook.cpp, core/src/hook_memory.cpp, core/src/thread_suspend.cpp;
// commit 33ab404), MIT License, Copyright (c) 2026 letilav0 (THIRD_PARTY_NOTICES.md). Game build GTA VI 1.0.2.1
// (game_scarlett_master.exe, image size 0x0B06D000, time stamp 0x6AF783D4) only: every address is checked against that
// build and every hooked function's first bytes before anything is patched; any mismatch leaves the seam off and the
// join goes on without server content.
//
// Off by default: nothing is hooked until a session list exists for this game process. It refuses to run beside VISE's
// vise-vfs.asi (one owner of the hook).
#include "own_fate.hpp"
#include "stream_router.hpp"
#include "stream_session.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace sixm::larp::stream {

enum class InstallResult { installed, alreadyInstalled, gameNotFound, streamerNotReady, prologueMismatch, otherOwner, allocFailed, protectFailed, busy, unsupported };
const char *installResultName(InstallResult r);

/// The session folder of this game process: %LOCALAPPDATA%\SixM\Launcher\stream\<pid>-<creation FILETIME>.
std::filesystem::path sessionFolder(unsigned long pid);

class Seam {
  public:
    using Log = std::function<void(const std::string &line)>;
    explicit Seam(Log log);
    ~Seam();
    Seam(const Seam &) = delete;
    Seam &operator=(const Seam &) = delete;

    /// At module load: claims a list the launcher left before starting the game (pre-launch content) and, if there is
    /// one, starts a watcher thread that installs the hook as soon as the game's streamer exists.
    void start();
    /// Every pass of the game module's script: reads a new or changed session list, installs the hook when needed
    /// (at most every 30 passes), and gives pending files to the game.
    void tick();
    /// Something from SixM's own files (client/own_models.hpp) is used in the game for the first time: if the game ends
    /// within `ms`, the launcher counts it against that list, and after three such starts in a row it leaves it out.
    void watch(unsigned ms, std::string_view list);
    /// Removes the hook (module unload).
    void stop();

  private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace sixm::larp::stream
