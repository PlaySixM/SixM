#pragma once
#include "observation_wire.hpp"
#include <optional>
#include <vector>
#include <winternl.h>

namespace sixm::larp {
// Local\ kernel objects stay in one Windows logon session. Default DACL, trusted local peers.
template<class Record> class RecordChannel {
    HANDLE mapping{}, mutex{};
    Record *view{};

  public:
    RecordChannel() = default;
    RecordChannel(const RecordChannel &) = delete;
    ~RecordChannel() { close(); }
    void close() noexcept {
        if (view)
            UnmapViewOfFile(view);
        if (mapping)
            CloseHandle(mapping);
        if (mutex)
            CloseHandle(mutex);
        view = nullptr;
        mapping = mutex = nullptr;
    }
    /// The receiver (owner) side, retried for up to `waitMs`: a game that still holds the previous session's mapping
    /// (HeldChannel below) lets go of it within one of its ticks, after which the name can be created again.
    bool openReceiver(DWORD pid, unsigned waitMs = 3000) noexcept {
        for (unsigned waited = 0;; waited += 50) {
            if (open(pid, true)) return true;
            close();
            if (waited >= waitMs) return false;
            Sleep(50);
        }
    }
    /// How many handles refer to the mapping (this one included), or 0 when unknown.
    unsigned long handleCount() const noexcept {
        using Query = LONG(NTAPI *)(HANDLE, int, PVOID, ULONG, PULONG);
        static const Query query = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryObject"));
        PUBLIC_OBJECT_BASIC_INFORMATION info{};
        if (!mapping || !query || query(mapping, 0 /* ObjectBasicInformation */, &info, sizeof info, nullptr) < 0) return 0;
        return info.HandleCount;
    }
    bool open(DWORD pid, bool receiver) noexcept {
        if (mapping || mutex)
            return false;
        wchar_t name[96];
        swprintf_s(name, L"Local\\SixM.Larp.%ls.v1.%lu", Record::channelName, pid);
        mapping = receiver ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                                sizeof(Record), name)
                           : OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
        if (!mapping || (receiver && GetLastError() == ERROR_ALREADY_EXISTS))
            return false;
        wcscat_s(name, L".Lock");
        mutex = receiver ? CreateMutexW(nullptr, FALSE, name)
                         : OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, name);
        if (!mutex)
            return false;
        view = static_cast<Record *>(
            MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(Record)));
        return view != nullptr;
    }
    bool transfer(Record &record, bool write) noexcept {
        if (!view)
            return false;
        DWORD wait = WaitForSingleObject(mutex, 0);
        if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED)
            return false;
        if (wait == WAIT_ABANDONED)
            *view = {};
        if (write)
            *view = record;
        else
            record = *view;
        ReleaseMutex(mutex);
        return true;
    }
};
// Game side of a channel the client owns, kept open between ticks (0.2.41.1 perf): opening, mapping and closing one is
// about 18 us of system calls, a held read under 1 us, and the game opened up to ten every 50 ms tick. A mapping held
// here would keep a finished session's name alive, and the next client's create would fail. So before each use the
// holder asks how many handles the mapping has: when it is the only one left (the client closed it: left the session,
// or exited), it lets go at once and reports no publisher, exactly as a failed open did. The client retries its create
// for a few seconds (RecordChannel::openReceiver) to cover the tick until the game notices.
// A holder that is not used for a while (the game only publishes its observation while it captures) is let go by
// HeldChannels::sweep(), which the game's loop calls on every pass (at least once a second).
class HeldChannels {
  public:
    virtual void releaseIfOrphaned() noexcept = 0;
    /// Lets go of every held mapping whose owner closed it. One NtQueryObject per held channel.
    static void sweep() noexcept { for (auto *h : all()) h->releaseIfOrphaned(); }
  protected:
    HeldChannels() { all().push_back(this); }
    ~HeldChannels() { auto &v = all(); for (auto it = v.begin(); it != v.end(); ++it) if (*it == this) { v.erase(it); break; } }
    HeldChannels(const HeldChannels &) = delete;
    HeldChannels &operator=(const HeldChannels &) = delete;
  private:
    static std::vector<HeldChannels *> &all() { static std::vector<HeldChannels *> v; return v; }
};
template<class Record> class HeldChannel final : public HeldChannels {
    std::optional<RecordChannel<Record>> held;
    bool ensure(DWORD pid) noexcept {
        releaseIfOrphaned();
        if (held) return true;
        held.emplace();
        if (held->open(pid, false)) return true;
        held.reset();
        return false;
    }
  public:
    HeldChannel() = default;
    void releaseIfOrphaned() noexcept override {
        if (held && held->handleCount() == 1) held.reset();  // the owner closed it
    }
    /// False: no publisher (nothing changed in `record`), or the writer holds the lock now.
    bool read(DWORD pid, Record &record) noexcept { return ensure(pid) && held->transfer(record, false); }
    bool write(DWORD pid, Record &record) noexcept { return ensure(pid) && held->transfer(record, true); }
    /// Whether a publisher's mapping exists (opened or held).
    bool available(DWORD pid) noexcept { return ensure(pid); }
    void release() noexcept { held.reset(); }
};
using ObservationChannel = RecordChannel<ObservationRecord>;
inline void publish(ObservationRecord &record) {
    static HeldChannel<ObservationRecord> channel;  // the game's script fiber only
    channel.write(record.pid, record);
}
} // namespace sixm::larp
