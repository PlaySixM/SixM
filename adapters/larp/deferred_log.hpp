#pragma once
#include <windows.h>
#include <atomic>
#include <cstring>

namespace sixm::larp {
// A single module-lifetime queue. Producers can run on other game threads,
// including during startup. Only the script loop schedules a drain, never
// DllMain. No waits for disk, no pointers into the caller's stack.
class DeferredLog {
public:
    using Sink = void (*)(const char*);
    static constexpr unsigned capacity = 256;
    static constexpr unsigned lineSize = 2048;

    void push(const char* line) noexcept {
        if (!line || !TryAcquireSRWLockExclusive(&guard_)) { ++dropped_; return; }
        if (count_ == capacity) {
            ++dropped_;
        } else {
            auto& slot = lines_[(head_ + count_) % capacity];
            const auto n = strnlen_s(line, lineSize);
            if (n == lineSize) {
                ++dropped_; // never emit a misleading partial record
            } else {
                std::memcpy(slot, line, n + 1);
                ++count_;
            }
        }
        ReleaseSRWLockExclusive(&guard_);
    }

    // The queue and sink must reside in this module for its entire lifetime.
    // The worker holds a Windows module reference up to its actual return.
    void pump(Sink sink) noexcept {
        if (!TryAcquireSRWLockExclusive(&guard_)) return;
        const bool start = count_ && !running_;
        if (start) { running_ = true; sink_ = sink; }
        ReleaseSRWLockExclusive(&guard_);
        if (!start) return;
        HMODULE module{};
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                               reinterpret_cast<LPCWSTR>(&drain), &module)) {
            module_ = module;
            if (TrySubmitThreadpoolCallback(drain, this, nullptr)) return;
            FreeLibrary(module);
        }
        // Scheduling failed. Preserve the queue for the next frame.
        AcquireSRWLockExclusive(&guard_);
        running_ = false;
        ReleaseSRWLockExclusive(&guard_);
        ++submitFailures_;
    }

    unsigned dropped() const noexcept { return dropped_.load(); }
    unsigned submitFailures() const noexcept { return submitFailures_.load(); }
    unsigned slowWrites() const noexcept { return slowWrites_.load(); }

private:
    static void CALLBACK drain(PTP_CALLBACK_INSTANCE instance, void* context) noexcept {
        auto& q = *static_cast<DeferredLog*>(context);
        FreeLibraryWhenCallbackReturns(instance, q.module_);
        char copy[lineSize];
        // Bound a single pool job even while new records keep arriving.
        for (unsigned i = 0; i < capacity; ++i) {
            AcquireSRWLockExclusive(&q.guard_);
            if (!q.count_) {
                q.running_ = false;
                ReleaseSRWLockExclusive(&q.guard_);
                return;
            }
            std::memcpy(copy, q.lines_[q.head_], lineSize);
            q.head_ = (q.head_ + 1) % capacity;
            --q.count_;
            ReleaseSRWLockExclusive(&q.guard_);
            const auto start = GetTickCount64();
            q.sink_(copy);
            if (GetTickCount64() - start >= 100) ++q.slowWrites_;
        }
        AcquireSRWLockExclusive(&q.guard_);
        q.running_ = false;
        ReleaseSRWLockExclusive(&q.guard_);
    }

    SRWLOCK guard_ = SRWLOCK_INIT;
    char lines_[capacity][lineSize]{};
    unsigned head_{}, count_{};
    bool running_{};
    Sink sink_{};
    HMODULE module_{};
    std::atomic<unsigned> dropped_{}, submitFailures_{}, slowWrites_{};
};
}
