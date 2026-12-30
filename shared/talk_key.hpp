#pragma once
// A talk key (push to talk, the radio key) and somebody who types. The keys are read from Windows, so the letter N in a chat
// line opened the microphone too. A press that begins while text is typed (the game's chat box, a page, a text box of the F8
// menu) is a letter, not talk, until it is let go. A key held since before keeps talking: opening a page cuts nobody off.
// Mouse buttons, F keys, Ctrl, Alt, Caps Lock and controllers write nothing and always talk. Tests: chat_tests "talk-key".
#include <cstdint>

namespace sixm::voice {

/// The key writes or edits text (Windows virtual-key code).
constexpr bool writes(std::uint32_t vk) {
    return vk == 0x08 || vk == 0x0D || vk == 0x20 || (vk >= 0x30 && vk <= 0x39) || (vk >= 'A' && vk <= 'Z') || (vk >= 0x60 && vk <= 0x6F) ||
           (vk >= 0xBA && vk <= 0xC0) || (vk >= 0xDB && vk <= 0xDF) || vk == 0xE2;
}
class TalkKey {
  public:
    /// `down`: the key is held; `typing`: text is typed now. Whether it means talk.
    bool update(bool down, bool typing, std::uint32_t vk) {
        if (!down) letter_ = false;
        else if (!was_ && typing && writes(vk)) letter_ = true;
        was_ = down;
        return down && !letter_;
    }

  private:
    bool was_{}, letter_{};
};

}  // namespace sixm::voice
