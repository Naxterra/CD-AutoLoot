#pragma once

#include <cstdint>
#include <vector>

namespace nax {

enum class UiSoundKind : uint8_t {
    MenuOpen = 0,
    MenuClose = 1,
    ToggleOn = 2,
    ToggleOff = 3,
    ActionSweep = 4,
    ActionRange = 5,
    ActionDump = 6,
    ActionSell = 7,
};

// Synthesize a soft 44.1 kHz 16-bit mono PCM RIFF/WAVE chime buffer for the requested UI event.
std::vector<uint8_t> build_ui_sound_wav(UiSoundKind kind);

// Play a pre-synthesized soft UI chime asynchronously via System32 winmm.dll PlaySoundW (never blocks caller).
void play_ui_sound_async(UiSoundKind kind) noexcept;

} // namespace nax
