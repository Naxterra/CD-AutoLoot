#include "ui_sound.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>

namespace nax {

namespace {

constexpr uint32_t kSampleRate = 44100u;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kPi = 3.14159265358979323846;

struct ChimeNote {
    double freq_hz = 0.0;
    double start_sec = 0.0;
    double duration_sec = 0.0;
    double gain = 0.0;
    double decay_rate = 24.0;
};

struct ChimeSpec {
    double total_sec = 0.12;
    std::array<ChimeNote, 3> notes{};
    size_t note_count = 0;
};

ChimeSpec get_chime_spec(UiSoundKind kind) noexcept {
    switch (kind) {
        case UiSoundKind::MenuOpen:
            // Warm, subtle ascending wooden-glass two-note chime (D5 -> A5)
            return ChimeSpec{0.145, {{{587.33, 0.000, 0.095, 0.13, 28.0},
                                      {880.00, 0.036, 0.109, 0.12, 26.0},
                                      {}}}, 2};
        case UiSoundKind::MenuClose:
            // Very gentle descending two-note close tick (A5 -> D5)
            return ChimeSpec{0.115, {{{880.00, 0.000, 0.070, 0.10, 34.0},
                                      {587.33, 0.028, 0.087, 0.09, 32.0},
                                      {}}}, 2};
        case UiSoundKind::ToggleOn:
            // Bright soft fifth chime (C5 -> G5)
            return ChimeSpec{0.155, {{{523.25, 0.000, 0.100, 0.15, 25.0},
                                      {783.99, 0.042, 0.113, 0.15, 24.0},
                                      {}}}, 2};
        case UiSoundKind::ToggleOff:
            // Soft descending fourth (G4 -> D4)
            return ChimeSpec{0.135, {{{392.00, 0.000, 0.085, 0.13, 28.0},
                                      {293.66, 0.036, 0.099, 0.12, 27.0},
                                      {}}}, 2};
        case UiSoundKind::ActionSweep:
            // Soft sparkling E-major triad shimmer (E5 -> G#5 -> B5)
            return ChimeSpec{0.175, {{{659.25, 0.000, 0.095, 0.12, 26.0},
                                      {830.61, 0.032, 0.105, 0.12, 26.0},
                                      {987.77, 0.064, 0.111, 0.13, 24.0}}}, 3};
        case UiSoundKind::ActionRange:
            // Clean soft marimba tap (E5)
            return ChimeSpec{0.085, {{{659.25, 0.000, 0.085, 0.14, 38.0},
                                      {},
                                      {}}}, 1};
        case UiSoundKind::ActionDump:
            // Neutral soft wood tap (C5)
            return ChimeSpec{0.085, {{{523.25, 0.000, 0.085, 0.13, 38.0},
                                      {},
                                      {}}}, 1};
        case UiSoundKind::ActionSell:
            // Gentle coin-chime sparkle (B5 -> E6)
            return ChimeSpec{0.165, {{{987.77, 0.000, 0.100, 0.12, 26.0},
                                      {1318.51, 0.038, 0.127, 0.13, 24.0},
                                      {}}}, 2};
        default:
            return ChimeSpec{0.085, {{{587.33, 0.000, 0.085, 0.12, 34.0}, {}, {}}}, 1};
    }
}

void write_u32_le(std::vector<uint8_t>& buf, size_t off, uint32_t v) noexcept {
    buf[off + 0] = static_cast<uint8_t>(v & 0xFFu);
    buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    buf[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    buf[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void write_u16_le(std::vector<uint8_t>& buf, size_t off, uint16_t v) noexcept {
    buf[off + 0] = static_cast<uint8_t>(v & 0xFFu);
    buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

constexpr size_t kSoundCount = 8;

struct SoundBank {
    std::once_flag init_once;
    std::array<std::vector<uint8_t>, kSoundCount> wavs;

    using FnPlaySoundW = BOOL(WINAPI*)(LPCWSTR, HMODULE, DWORD);
    FnPlaySoundW fn_play_sound_w = nullptr;

    void ensure_initialized() {
        std::call_once(init_once, [this]() {
            for (size_t i = 0; i < kSoundCount; ++i) {
                wavs[i] = build_ui_sound_wav(static_cast<UiSoundKind>(i));
            }
            // Pass the fully qualified System32 path so Windows does not resolve bare "winmm.dll"
            // to an already-loaded bin64\winmm.dll ASI loader proxy.
            wchar_t sys_dir[MAX_PATH]{};
            const UINT len = GetSystemDirectoryW(sys_dir, MAX_PATH);
            if (len > 0 && len < MAX_PATH) {
                std::wstring sys_winmm(sys_dir, len);
                if (!sys_winmm.empty() && sys_winmm.back() != L'\\') {
                    sys_winmm.push_back(L'\\');
                }
                sys_winmm.append(L"winmm.dll");
                HMODULE sys_winmm_mod = LoadLibraryW(sys_winmm.c_str());
                if (sys_winmm_mod) {
                    fn_play_sound_w = reinterpret_cast<FnPlaySoundW>(GetProcAddress(sys_winmm_mod, "PlaySoundW"));
                }
            }
        });
    }
};

SoundBank& sound_bank() {
    static SoundBank* bank = new SoundBank();
    return *bank;
}

constexpr DWORD kSndAsync = 0x0001u;
constexpr DWORD kSndNoDefault = 0x0002u;
constexpr DWORD kSndMemory = 0x0004u;

VOID CALLBACK async_play_sound_cb(PTP_CALLBACK_INSTANCE, PVOID context) {
    const size_t idx = static_cast<size_t>(reinterpret_cast<uintptr_t>(context));
    if (idx >= kSoundCount) {
        return;
    }
    try {
        auto& bank = sound_bank();
        bank.ensure_initialized();
        if (bank.fn_play_sound_w && !bank.wavs[idx].empty()) {
            bank.fn_play_sound_w(
                reinterpret_cast<LPCWSTR>(bank.wavs[idx].data()),
                nullptr,
                kSndMemory | kSndAsync | kSndNoDefault);
        }
    } catch (...) {
    }
}

} // namespace

std::vector<uint8_t> build_ui_sound_wav(UiSoundKind kind) {
    const ChimeSpec spec = get_chime_spec(kind);
    const uint32_t sample_count = std::max<uint32_t>(
        64u, static_cast<uint32_t>(std::lround(spec.total_sec * static_cast<double>(kSampleRate))));
    const uint32_t data_bytes = sample_count * sizeof(int16_t);
    const uint32_t file_bytes = 44u + data_bytes;

    std::vector<uint8_t> wav(file_bytes, 0u);
    std::memcpy(wav.data() + 0, "RIFF", 4);
    write_u32_le(wav, 4, file_bytes - 8u);
    std::memcpy(wav.data() + 8, "WAVE", 4);
    std::memcpy(wav.data() + 12, "fmt ", 4);
    write_u32_le(wav, 16, 16u);                  // PCM fmt chunk size
    write_u16_le(wav, 20, 1u);                   // PCM format
    write_u16_le(wav, 22, 1u);                   // Mono
    write_u32_le(wav, 24, kSampleRate);          // Sample rate
    write_u32_le(wav, 28, kSampleRate * 2u);     // Byte rate
    write_u16_le(wav, 32, 2u);                   // Block align
    write_u16_le(wav, 34, 16u);                  // Bits per sample
    std::memcpy(wav.data() + 36, "data", 4);
    write_u32_le(wav, 40, data_bytes);

    constexpr double kAttackSec = 0.004;
    constexpr double kTailFadeSec = 0.012;
    const double total_sec = static_cast<double>(sample_count) / static_cast<double>(kSampleRate);

    for (uint32_t i = 0; i < sample_count; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSampleRate);
        double mixed = 0.0;

        for (size_t n = 0; n < spec.note_count; ++n) {
            const auto& note = spec.notes[n];
            const double nt = t - note.start_sec;
            if (nt < 0.0 || nt > note.duration_sec) {
                continue;
            }
            const double attack = (nt < kAttackSec)
                ? (0.5 * (1.0 - std::cos(kPi * nt / kAttackSec)))
                : 1.0;
            const double env_f1 = std::exp(-note.decay_rate * nt);
            const double env_f2 = std::exp(-(note.decay_rate * 2.1) * nt);
            const double env_f3 = std::exp(-(note.decay_rate * 3.6) * nt);

            const double phase = kTwoPi * note.freq_hz * nt;
            const double wave =
                std::sin(phase) * env_f1 +
                0.22 * std::sin(2.0 * phase) * env_f2 +
                0.06 * std::sin(3.0 * phase) * env_f3;
            mixed += note.gain * attack * wave;
        }

        // Smooth end fade-out so the audio buffer terminates cleanly at zero without a pop.
        const double remaining = total_sec - t;
        if (remaining < kTailFadeSec) {
            const double tail = std::clamp(remaining / kTailFadeSec, 0.0, 1.0);
            mixed *= 0.5 * (1.0 - std::cos(kPi * tail));
        }

        const double clamped = std::clamp(mixed, -0.90, 0.90);
        const int16_t pcm = static_cast<int16_t>(std::lround(clamped * 32767.0));
        write_u16_le(wav, 44u + static_cast<size_t>(i) * 2u, static_cast<uint16_t>(pcm));
    }

    return wav;
}

void play_ui_sound_async(UiSoundKind kind) noexcept {
    const uintptr_t idx = static_cast<uintptr_t>(kind);
    TrySubmitThreadpoolCallback(async_play_sound_cb, reinterpret_cast<PVOID>(idx), nullptr);
}

} // namespace nax
