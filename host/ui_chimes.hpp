// Written by NFG.
#pragma once

// Lock-free harmonic 48 kHz stereo UI chime synthesizer shared by nfg_ps2 and nfg_psx.
// Called directly from the SDL audio device callback thread; mixes softly on top of game/silence audio.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>

namespace ui_chimes {

enum class Kind : int {
    None = 0,
    Saved = 1,
    Loaded = 2,
    Report = 3,
    Trouble = 4,
    Achievement = 5,
    MenuOpen = 6,
    MenuClose = 7,
    MenuMove = 8,
    MenuSelect = 9,
    MenuBack = 10,
};

class ChimeMixer {
public:
    void set_enabled(bool on) noexcept { enabled_.store(on, std::memory_order_relaxed); }
    bool enabled() const noexcept { return enabled_.load(std::memory_order_relaxed); }

    void set_volume(int percent) noexcept {
        vol_.store(std::clamp(percent, 0, 100), std::memory_order_relaxed);
    }
    int volume() const noexcept { return vol_.load(std::memory_order_relaxed); }

    void trigger(Kind k) noexcept {
        if (k != Kind::None && enabled_.load(std::memory_order_relaxed)) {
            req_.store(static_cast<int>(k), std::memory_order_relaxed);
        }
    }

    void trigger_raw(int kind_int) noexcept {
        if (kind_int > 0 && enabled_.load(std::memory_order_relaxed)) {
            req_.store(kind_int, std::memory_order_relaxed);
        }
    }

    // Mixes any active chime into `stereo_48k` (`frames` stereo S16 frames).
    void mix(std::int16_t *stereo_48k, std::size_t frames) noexcept {
        static constexpr Tone kSaved[]       = {{1047, 90}};
        static constexpr Tone kLoaded[]      = {{784, 75}, {0, 30}, {1047, 85}};
        static constexpr Tone kReport[]      = {{1047, 65}, {0, 35}, {784, 65}, {0, 35}, {523, 105}};
        static constexpr Tone kTrouble[]     = {{220, 95}, {196, 175}};
        static constexpr Tone kAchievement[] = {{659, 95}, {831, 95}, {988, 110}, {1319, 260}};
        static constexpr Tone kMenuOpen[]    = {{587, 55}, {880, 90}};
        static constexpr Tone kMenuClose[]   = {{880, 50}, {587, 85}};
        static constexpr Tone kMenuMove[]    = {{1175, 24}};
        static constexpr Tone kMenuSelect[]  = {{659, 45}, {988, 80}};
        static constexpr Tone kMenuBack[]    = {{740, 45}, {587, 75}};

        if (const int raw = req_.exchange(0, std::memory_order_relaxed)) {
            gain_ = 2800.0;
            switch (static_cast<Kind>(raw)) {
            case Kind::Saved:       seq_ = kSaved;       count_ = std::size(kSaved);       gain_ = 3600.0; break;
            case Kind::Loaded:      seq_ = kLoaded;      count_ = std::size(kLoaded);      gain_ = 3600.0; break;
            case Kind::Report:      seq_ = kReport;      count_ = std::size(kReport);      gain_ = 3500.0; break;
            case Kind::Trouble:     seq_ = kTrouble;     count_ = std::size(kTrouble);     gain_ = 3400.0; break;
            case Kind::Achievement: seq_ = kAchievement; count_ = std::size(kAchievement); gain_ = 4200.0; break;
            case Kind::MenuOpen:    seq_ = kMenuOpen;    count_ = std::size(kMenuOpen);    gain_ = 2600.0; break;
            case Kind::MenuClose:   seq_ = kMenuClose;   count_ = std::size(kMenuClose);   gain_ = 2400.0; break;
            case Kind::MenuMove:    seq_ = kMenuMove;    count_ = std::size(kMenuMove);    gain_ = 1350.0; break;
            case Kind::MenuSelect:  seq_ = kMenuSelect;  count_ = std::size(kMenuSelect);  gain_ = 2500.0; break;
            case Kind::MenuBack:    seq_ = kMenuBack;    count_ = std::size(kMenuBack);    gain_ = 2300.0; break;
            default:                seq_ = nullptr;      count_ = 0; break;
            }
            if (seq_ && count_ > 0) {
                index_ = 0;
                total_ = left_ = std::max(1, seq_[0].ms * 48);
                phase_ = 0.0;
            }
        }

        if (!seq_ || !stereo_48k || frames == 0) return;
        const double vol = static_cast<double>(vol_.load(std::memory_order_relaxed)) / 100.0;
        if (vol <= 0.0) {
            seq_ = nullptr;
            return;
        }

        for (std::size_t i = 0; seq_ && i < frames; ++i) {
            while (left_ <= 0) {
                if (++index_ >= count_) {
                    seq_ = nullptr;
                    return;
                }
                total_ = left_ = std::max(1, seq_[index_].ms * 48);
                phase_ = 0.0;
            }
            const int position = total_ - left_--;
            const int hz = seq_[index_].hz;
            if (hz <= 0) continue;

            const double atk = std::min(1.0, static_cast<double>(position) / 144.0);
            const double rel = std::min(1.0, static_cast<double>(left_) / 384.0);
            const double env = std::min(atk, rel);
            const double wave = 0.72 * std::sin(phase_) + 0.22 * std::sin(phase_ * 2.0) + 0.06 * std::sin(phase_ * 3.0);
            const int v = static_cast<int>(wave * env * gain_ * vol);
            phase_ += 2.0 * 3.14159265358979323846 * static_cast<double>(hz) / 48000.0;

            for (int ch = 0; ch < 2; ++ch) {
                const int mixed = static_cast<int>(stereo_48k[i * 2 + ch]) + v;
                stereo_48k[i * 2 + ch] = static_cast<std::int16_t>(std::clamp(mixed, -32768, 32767));
            }
        }
    }

private:
    struct Tone {
        int hz;
        int ms;
    };

    std::atomic<int> req_{0};
    std::atomic<int> vol_{75};
    std::atomic<bool> enabled_{true};

    // Audio-callback-thread-only playback cursor
    const Tone *seq_ = nullptr;
    std::size_t count_ = 0;
    std::size_t index_ = 0;
    int left_ = 0;
    int total_ = 0;
    double phase_ = 0.0;
    double gain_ = 2800.0;
};

}  // namespace ui_chimes
