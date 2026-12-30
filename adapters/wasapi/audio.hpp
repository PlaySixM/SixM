#pragma once
// Windows audio for proximity voice: shared-mode WASAPI, event driven, one thread for the
// microphone and one for the speakers. Windows converts to and from the engine's 48 kHz float
// format (AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM), so any device rate works.
#include "client/voice/audio.hpp"

#include <memory>

namespace sixm::voice {

std::unique_ptr<AudioBackend> makeWasapiAudio();

}  // namespace sixm::voice
