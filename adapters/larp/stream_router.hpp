#pragma once
// SixM stream seam, portable part (docs/developers/STREAM_CONTENT.md):
// the decisions the game module makes for each game file SixM built for a server session, kept free of <windows.h> so
// they run in unit tests against a stand-in game (tests/stream_tests.cpp "seam").
//
// Ported from VISE's vise-vfs (plugins/vise-vfs/src/stream_index.hpp: StreamRouter, plan_stream_sync,
// matches_map_override, request_registered_map_types; commit 33ab404), MIT License, Copyright (c) 2026 letilav0;
// notice in THIRD_PARTY_NOTICES.md. Changed for SixM: the entries come from a list the SixM client writes for this
// game process (stream_session.hpp), never from scanning a folder; there is one list per session, replaced as a whole.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace sixm::larp::stream {

inline constexpr std::uint16_t invalidRawEntry = 0xFFFFu;
inline constexpr std::uint32_t invalidFileType = 0xFFu;
inline constexpr std::uint32_t invalidLocalSlot = 0x3FFFFFu;
inline constexpr std::uint32_t invalidStrIndex = 0xFFFFFFFFu;
inline constexpr std::uint32_t gameInvalidStrIndex = 0x0FFFFFFFu;
inline constexpr std::uint32_t staticBoundsFileType = 0x06u;
inline constexpr std::uint32_t mapDataFileType = 0x49u;
inline constexpr std::uint32_t mapTypesFileType = 0x4Au;

inline bool validStrIndex(std::uint32_t i) { return i < gameInvalidStrIndex; }
/// Map data and static bounds bind only when the game mounts the archive that holds the stock file (VISE).
inline bool mountOnlyType(std::uint32_t type) { return type == staticBoundsFileType || type == mapDataFileType; }

enum class State : std::uint8_t {
    pending,             ///< listed, not yet known to the game's raw streamer
    boundToRaw,          ///< the raw streamer has it (entry index, type, keys)
    interceptedAtMount,  ///< replaced a stock file as the game mounted its archive
    registeredAddon,     ///< a new name, registered in its streaming module
    replacedLate,        ///< replaced a stock file that was not loaded yet
    skippedLoaded,       ///< the stock file was already loaded: not touched (sticky until restart)
    failed,
    requestedMapTypes,   ///< a new archetype file, requested permanently so its models exist
};
inline const char *stateName(State s) {
    switch (s) {
    case State::pending: return "pending";
    case State::boundToRaw: return "bound_to_raw";
    case State::interceptedAtMount: return "intercepted_at_mount";
    case State::registeredAddon: return "registered_addon";
    case State::replacedLate: return "replaced_late";
    case State::skippedLoaded: return "skipped_loaded";
    case State::failed: return "failed";
    case State::requestedMapTypes: return "requested_map_types";
    }
    return "unknown";
}

/// What the game says about one file of a collection.
struct AssetMeta {
    std::uint32_t fileType = invalidFileType;
    std::uint32_t hash32 = 0;
    std::uint64_t hash64 = 0;
    bool isResource = false;
    std::uint32_t resourceVersion = 0x100;  ///< outside the two-nibble RSC8 version until read
};

/// A stock map file may be replaced only by one of the same key and RSC8 version (VISE matches_map_override).
inline bool matchesMapOverride(const AssetMeta &stock, const AssetMeta &loose) {
    return stock.fileType == loose.fileType && stock.hash64 != 0 && stock.hash64 == loose.hash64 && stock.isResource &&
           loose.isResource && stock.resourceVersion < 0x100 && stock.resourceVersion == loose.resourceVersion;
}

struct Entry {
    std::string path;  ///< absolute, UTF-8, inside the session folder
    bool replace = false;  ///< the list allows replacing a stock file of this name (server [stream] replace)
    std::uint32_t fileType = invalidFileType, hash32 = 0;
    std::uint64_t hash64 = 0;
    std::uint16_t rawIndex = invalidRawEntry;
    std::uint32_t strIndex = invalidStrIndex;
    bool isResource = false;
    State state = State::pending;
    bool needsMapTypes() const { return state == State::registeredAddon && isResource && fileType == mapTypesFileType && validStrIndex(strIndex); }
};

enum class SyncAction : std::uint8_t { none, registerAddon, replaceLate, skipLoaded };
struct SyncPlan {
    SyncAction action = SyncAction::none;
    std::uint32_t localIndex = invalidLocalSlot, strIndex = invalidStrIndex;
};
/// No stock slot: a new name. A slot not loaded: rebind it. A loaded slot: never touched (VISE: mutating a live slot
/// trips the game's own assertion).
inline SyncPlan planSync(std::uint32_t localIndex, std::uint32_t strIndex, bool loaded) {
    SyncPlan p{SyncAction::none, localIndex, strIndex};
    if (localIndex == invalidLocalSlot) p.action = SyncAction::registerAddon;
    else if (strIndex == invalidStrIndex) p.action = SyncAction::none;
    else if (!loaded) p.action = SyncAction::replaceLate;
    else p.action = SyncAction::skipLoaded;
    return p;
}

struct SyncSummary {
    std::size_t bound = 0, addons = 0, replacedLate = 0, skippedLoaded = 0, failures = 0, notReady = 0, mapTypes = 0;
};

enum class MapTypesResult { requested, notReady, failed };

/// The game, as the router needs it (live: stream_seam.cpp; tests: a stand-in).
class Backend {
  public:
    virtual ~Backend() = default;
    /// The raw streamer's entry for a local file (invalidRawEntry on failure) and what the game reads from it.
    virtual std::uint16_t bindRawFile(const std::string &path, AssetMeta &meta) = 0;
    /// What a collection handle (packfile or raw) holds.
    virtual bool queryCollectionAsset(std::uint32_t handle, AssetMeta &meta, bool readVersion) = 0;
    /// The game's own RegisterStreamingFile (through the hook's trampoline).
    virtual bool registerStreamingFile(std::uint32_t handle, std::uint32_t &strIndex) = 0;
    /// False when the file type's streaming module is not ready; localIndex invalidLocalSlot when there is no stock
    /// slot of these keys.
    virtual bool findExistingSlot(std::uint32_t fileType, std::uint32_t hash32, std::uint64_t hash64, std::uint32_t &localIndex,
                                  std::uint32_t &strIndex) = 0;
    virtual bool isLoaded(std::uint32_t strIndex) = 0;  ///< fail closed: true when it cannot tell
    virtual bool replaceObjectHandle(std::uint32_t strIndex, std::uint32_t rawHandle, bool isResource) = 0;
    virtual MapTypesResult requestMapTypes(std::uint32_t strIndex) = 0;
};

using LogFn = void (*)(const char *event, const std::string &path, const char *detail, void *user);

/// The list of one session and what happened to each file. Replaced as a whole (generation) when the session changes.
class Router {
  public:
    Router(Backend &backend, LogFn log = nullptr, void *user = nullptr) : backend_(backend), log_(log), user_(user) {}

    void setEntries(std::vector<Entry> entries) {
        std::lock_guard lock(mutex_);
        // A file the game already took (a new list of the same session lists it again: SixM never writes over a file
        // the game was given) keeps what happened to it instead of being registered a second time.
        std::uint32_t bound = 0;
        for (auto &e : entries) {
            for (const auto &old : entries_)
                if (old.path == e.path && old.state != State::pending && old.state != State::failed) {
                    const bool replace = e.replace;
                    e = old;
                    e.replace = replace;
                    break;
                }
            bound += e.state == State::boundToRaw;
        }
        entries_ = std::move(entries);
        ++generation_;
        bound_.store(bound, std::memory_order_release);
    }
    std::vector<Entry> entries() const {
        std::lock_guard lock(mutex_);
        return entries_;
    }
    std::size_t size() const {
        std::lock_guard lock(mutex_);
        return entries_.size();
    }
    /// Files waiting for the game (pending, bound, or a map types request due).
    bool work() const {
        std::lock_guard lock(mutex_);
        for (const auto &e : entries_)
            if (e.state == State::pending || e.state == State::boundToRaw || e.needsMapTypes()) return true;
        return false;
    }

    /// The RegisterStreamingFile detour's decision, run on the game's mount thread for every file it registers: a
    /// packfile entry whose (type, keys) a listed replacement names is registered from the listed file instead.
    /// Returns the handle to register.
    std::uint32_t onRegister(std::uint32_t handle, std::size_t &matched, std::uint64_t &generation) {
        matched = SIZE_MAX;
        ++registerCalls;
        if ((handle >> 16) == 0) return handle;  // raw handles: our own calls
        // A list present before the game mounted its archives (pre-launch content): bind it on the mount thread at
        // the first archive file, and register new names as soon as their streaming module is ready, so they exist
        // before the game reads its archetype files (VISE: bind_at_mount, early add-ons).
        if (mountPass_.load(std::memory_order_acquire) && !inMountPass_) {
            inMountPass_ = true;
            const auto s = sync(true);
            if (s.notReady == 0 || ++mountPasses_ > 20000) mountPass_.store(false, std::memory_order_release);
            inMountPass_ = false;
        }
        if (bound_.load(std::memory_order_acquire) == 0) return handle;
        AssetMeta meta;
        if (!backend_.queryCollectionAsset(handle, meta, false) || meta.fileType >= invalidFileType) return handle;
        std::uint16_t raw = invalidRawEntry;
        std::string path;
        {
            std::lock_guard lock(mutex_);
            for (std::size_t i = 0; i < entries_.size(); ++i) {
                const auto &e = entries_[i];
                if (e.replace && e.state == State::boundToRaw && e.fileType == meta.fileType &&
                    ((e.hash64 && e.hash64 == meta.hash64) || (!e.hash64 && e.hash32 == meta.hash32))) {
                    matched = i;
                    raw = e.rawIndex;
                    path = e.path;
                    generation = generation_;
                    break;
                }
            }
        }
        if (matched == SIZE_MAX) return handle;
        if (mountOnlyType(meta.fileType)) {
            AssetMeta stock, loose;
            if (!backend_.queryCollectionAsset(handle, stock, true) || !backend_.queryCollectionAsset(raw, loose, true) ||
                !matchesMapOverride(stock, loose)) {
                log("sync_error", path, "a map file replaces only one of the same key and RSC8 version");
                matched = SIZE_MAX;
                return handle;
            }
        }
        return raw;
    }
    /// After the game registered the swapped handle.
    void afterRegister(std::size_t matched, std::uint64_t generation, std::uint32_t strIndex) {
        if (matched == SIZE_MAX) return;
        std::string path;
        {
            std::lock_guard lock(mutex_);
            if (generation != generation_ || matched >= entries_.size()) return;
            auto &e = entries_[matched];
            e.state = validStrIndex(strIndex) ? State::interceptedAtMount : State::failed;
            e.strIndex = strIndex;
            path = e.path;
        }
        log(validStrIndex(strIndex) ? "intercepted_at_mount" : "sync_error", path,
            validStrIndex(strIndex) ? "replaced the stock file as its archive mounted" : "the game gave no streaming index");
    }

    /// Binds pending files and reconciles bound ones: new names registered, unloaded stock slots rebound, loaded ones
    /// left alone; then new archetype files requested. Runs on the game's script thread (never inside the detour).
    /// `addonsOnly` (inside the detour at startup): bind, then register only new names; replacements wait for the mount
    /// intercept or the script thread.
    SyncSummary sync(bool addonsOnly = false) {
        SyncSummary s;
        // One pass at a time: the mount thread (inside the detour) and the script thread must never both register the
        // same file (VISE: StreamIndex::try_sync).
        if (syncing_.test_and_set(std::memory_order_acquire)) {
            s.notReady = 1;
            return s;
        }
        struct Done {
            std::atomic_flag &f;
            ~Done() { f.clear(std::memory_order_release); }
        } done{syncing_};
        std::uint64_t gen;
        std::vector<Entry> snapshot;
        {
            std::lock_guard lock(mutex_);
            gen = generation_;
            snapshot = entries_;
        }
        for (std::size_t i = 0; i < snapshot.size(); ++i) {
            auto &e = snapshot[i];
            if (e.state != State::pending) continue;
            AssetMeta meta;
            const auto raw = backend_.bindRawFile(e.path, meta);
            if (raw == invalidRawEntry || meta.fileType >= invalidFileType || (meta.hash32 == 0 && meta.hash64 == 0)) {
                ++s.failures;
                set(gen, i, State::failed);
                log("bind_failed", e.path,
                    raw == invalidRawEntry ? "the raw streamer did not take the file" : meta.fileType >= invalidFileType ? "unknown file type" : "no keys");
                e.state = State::failed;
                continue;
            }
            e.rawIndex = raw, e.fileType = meta.fileType, e.hash32 = meta.hash32, e.hash64 = meta.hash64, e.isResource = meta.isResource;
            e.state = State::boundToRaw;
            {
                std::lock_guard lock(mutex_);
                if (gen != generation_ || i >= entries_.size()) return s;
                entries_[i] = e;
            }
            bound_.fetch_add(1, std::memory_order_acq_rel);
            ++s.bound;
            log("bound", e.path, "known to the raw streamer");
        }
        for (std::size_t i = 0; i < snapshot.size(); ++i) {
            auto &e = snapshot[i];
            if (e.state != State::boundToRaw || mountOnlyType(e.fileType)) continue;
            std::uint32_t local = invalidLocalSlot, str = invalidStrIndex;
            if (!backend_.findExistingSlot(e.fileType, e.hash32, e.hash64, local, str)) {
                ++s.notReady;  // its streaming module is not ready yet: next time
                continue;
            }
            const bool loaded = local != invalidLocalSlot && str != invalidStrIndex ? backend_.isLoaded(str) : false;
            const auto plan = planSync(local, str, loaded);
            if (!e.replace) {
                // A new name: registered when the game has no file of that name; a stock name is never touched.
                if (plan.action == SyncAction::registerAddon) {
                    std::uint32_t fresh = invalidStrIndex;
                    if (backend_.registerStreamingFile(e.rawIndex, fresh) && validStrIndex(fresh)) {
                        set(gen, i, State::registeredAddon, fresh);
                        ++s.addons;
                        log("registered_addon", e.path, "a new name in its streaming module");
                    } else {
                        set(gen, i, State::failed);
                        ++s.failures;
                        log("sync_error", e.path, "the game did not register the new file");
                    }
                } else if (!addonsOnly) {
                    set(gen, i, State::failed);
                    ++s.failures;
                    log("sync_error", e.path, "the game already has a file of this name and the list only adds new names");
                }
                continue;
            }
            // A replacement: only for a stock file that exists, never while it is loaded.
            if (plan.action == SyncAction::registerAddon) {
                if (addonsOnly) continue;  // its archive may not be mounted yet
                set(gen, i, State::failed);
                ++s.failures;
                log("sync_error", e.path, "the game has no file of this name to replace");
            } else if (addonsOnly) {
                continue;  // the mount intercept or the script thread replaces it
            } else if (plan.action == SyncAction::replaceLate) {
                if (backend_.replaceObjectHandle(plan.strIndex, e.rawIndex, e.isResource)) {
                    set(gen, i, State::replacedLate, plan.strIndex);
                    ++s.replacedLate;
                    log("replaced_late", e.path, "rebound the stock slot before it loaded");
                } else {
                    set(gen, i, State::failed);
                    ++s.failures;
                    log("sync_error", e.path, "the stock slot could not be rebound");
                }
            } else if (plan.action == SyncAction::skipLoaded) {
                set(gen, i, State::skippedLoaded, plan.strIndex);
                ++s.skippedLoaded;
                log("skipped_loaded", e.path, "the stock file is loaded: left alone until the game restarts");
            }
        }
        // Archetype files after every drawable they name was registered.
        if (addonsOnly) return s;  // the stock loader reads archetype files itself at startup
        for (const auto &e : entries()) {
            if (!e.needsMapTypes()) continue;
            const auto r = backend_.requestMapTypes(e.strIndex);
            std::lock_guard lock(mutex_);
            if (gen != generation_) return s;
            for (auto &x : entries_)
                if (x.path == e.path) {
                    if (r == MapTypesResult::requested) x.state = State::requestedMapTypes, ++s.mapTypes;
                    else if (r == MapTypesResult::failed) x.state = State::failed, ++s.failures;
                    else ++s.notReady;
                }
            if (r != MapTypesResult::notReady)
                log(r == MapTypesResult::requested ? "requested_map_types" : "sync_error", e.path,
                    r == MapTypesResult::requested ? "archetypes requested" : "the archetype file was not requested");
        }
        return s;
    }

    /// Arms the startup pass: the list was there before the game mounted its archives.
    void armMountPass() { mountPass_.store(true, std::memory_order_release); }

    std::atomic<std::uint64_t> registerCalls{0};

  private:
    void set(std::uint64_t gen, std::size_t i, State state, std::uint32_t strIndex = invalidStrIndex) {
        std::lock_guard lock(mutex_);
        if (gen != generation_ || i >= entries_.size()) return;
        entries_[i].state = state;
        if (strIndex != invalidStrIndex) entries_[i].strIndex = strIndex;
    }
    void log(const char *event, const std::string &path, const char *detail) {
        if (log_) log_(event, path, detail, user_);
    }

    Backend &backend_;
    LogFn log_;
    void *user_;
    mutable std::mutex mutex_;
    std::vector<Entry> entries_;
    std::uint64_t generation_ = 0;
    std::atomic<std::uint32_t> bound_{0};
    std::atomic<bool> mountPass_{false};
    std::atomic_flag syncing_ = ATOMIC_FLAG_INIT;
    bool inMountPass_ = false;  // the mount thread only
    unsigned mountPasses_ = 0;
};

} // namespace sixm::larp::stream
