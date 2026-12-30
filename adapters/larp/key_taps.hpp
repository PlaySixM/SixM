#pragma once
// Key taps shorter than one game frame. ViceHook tells its keyboard handlers what changed since the last tick, from the
// keys as they are at that moment: at 20 fps a key pressed and let go inside 50 ms never happened (coordinator's test
// 2026-12-24: F11 tapped briefly did nothing). A small thread of the game module samples the keys every few
// milliseconds; a whole press the handler never reported is handed to it on the next frame.
//
// The rules only (no thread, no Windows), tested by tests/interact_tests.cpp: a press counts when the handler had the key
// up when it began and reported nothing until it ended. A key held while SixM keeps the keyboard from the game looks
// "pressed" to the sampler once that ends: the handler has it down, so it is no tap.
#include <array>
#include <atomic>
#include <cstdint>
#include <utility>

namespace sixm::larp_input {

class KeyTaps {
    struct Key {
        std::atomic<std::uint32_t> events{}, taps{};
        std::atomic<bool> handlerDown{};
        std::uint32_t eventsAtPress{};  // sampler only
        bool down{}, counts{};          // sampler only
    };
    std::array<Key, 256> keys_{};
    std::array<std::uint32_t, 256> taken_{};  // take()'s caller only

  public:
    /// The keyboard handler's report (the game's script tick).
    void handled(unsigned vk, bool down) {
        if (vk >= keys_.size()) return;
        keys_[vk].handlerDown = down;
        ++keys_[vk].events;
    }
    /// The sampler thread's reading. `front`: the game's window has the keyboard.
    void sample(unsigned vk, bool down, bool front) {
        if (vk >= keys_.size()) return;
        Key &k = keys_[vk];
        if (!front) { k.down = down; k.counts = false; return; }
        if (down == k.down) return;
        k.down = down;
        if (down) {
            k.eventsAtPress = k.events;
            k.counts = !k.handlerDown;
        } else if (k.counts) {
            k.counts = false;
            if (k.events == k.eventsAtPress) ++k.taps;
        }
    }
    /// Whether a tap was missed since the last call (several within one frame are one).
    bool take(unsigned vk) {
        const std::uint32_t n = count(vk);
        if (vk >= keys_.size() || taken_[vk] == n) return false;
        taken_[vk] = n;
        return true;
    }
    /// How many were missed so far (the F8 menu keeps its own mark: SixMMissedKeyTaps).
    std::uint32_t count(unsigned vk) const { return vk < keys_.size() ? keys_[vk].taps.load() : 0; }
};

/// Every change of one key with its time, from the sampler thread to one reader on the game's script tick. For keys whose
/// rhythm counts (a double tap): at 30 fps the reader looks every 33 ms, and at a hitch far less often.
class KeyTrace {
  public:
    struct Event { std::uint64_t at{}; bool down{}; };
    /// The sampler. The first look after it was off only says how the key stands: one held since before is no press.
    void sample(bool down, std::uint64_t now) {
        if (std::exchange(on_, true) && down != was_) {
            const std::uint32_t n = head_.load(std::memory_order_relaxed);
            ring_[n % ring_.size()].store(now << 1 | std::uint64_t(down), std::memory_order_relaxed);
            head_.store(n + 1, std::memory_order_release);
        }
        was_ = down;
    }
    void off() { on_ = false; }
    /// The reader: what is new, oldest first. A reader that was away gets the newest.
    template <class F> void read(F &&f) {
        const std::uint32_t head = head_.load(std::memory_order_acquire);
        if (head - read_ > ring_.size()) read_ = head - std::uint32_t(ring_.size());
        for (; read_ != head; ++read_) {
            const std::uint64_t e = ring_[read_ % ring_.size()].load(std::memory_order_relaxed);
            f(Event{e >> 1, (e & 1) != 0});
        }
    }
    static constexpr std::uint64_t staleMs = 1000;  ///< nobody read for that long: what was pressed then is no press now
    /// The key went down since the last call. For a key of which only the press counts.
    bool pressed(std::uint64_t now) {
        bool any = false;
        read([&](const Event &e) { any = any || (e.down && now < e.at + staleMs); });
        return any;
    }

  private:
    std::array<std::atomic<std::uint64_t>, 32> ring_{};
    std::atomic<std::uint32_t> head_{};
    std::uint32_t read_{};     // reader only
    bool on_{}, was_{};        // sampler only
};
/// Some keys of one feature, sampled only while it wants them.
template <int... Codes> struct TracedKeys {
    static constexpr int codes[] = {Codes...};
    static constexpr unsigned count = sizeof...(Codes);
    std::array<KeyTrace, count> key;
    std::atomic<bool> wanted{};
    /// `state(code)`: down now, with the game in front.
    template <class S> void sample(S &&state, std::uint64_t now) {
        for (unsigned i = 0; i < count; ++i)
            if (wanted) key[i].sample(state(codes[i]), now);
            else key[i].off();
    }
};
/// The keys of the powers (powers_host.inl, power_moves_host.inl), while the server grants one.
struct PowerKeys : TracedKeys<0x20, 'J', 'X', 'Z', 'K', 0x01> {  // VK_SPACE first, VK_LBUTTON last
    enum Name : unsigned { space, fly, slam, lift, pose, mouse };
};
/// The keys of the hoverbike that are pressed, not held (hover_host.inl), while the local player rides one.
struct HoverKeys : TracedKeys<'X', 0x01, 'R', 'G'> {  // VK_LBUTTON second
    enum Name : unsigned { toggle, fire, mode, flares };
};

}  // namespace sixm::larp_input
