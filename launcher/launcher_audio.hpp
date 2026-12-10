// Written by NFG.
#pragma once

// Lightweight zero-dependency 8-voice polyphonic Gothic UI & Card Duel synthesizer (WinMM waveOut).
// Pre-synthesizes harmonic crystal, brass, parchment, and Duel SFX PCM buffers in memory
// and mixes up to 8 overlapping voices cleanly without cutting off rapid sweep chimes.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace launcher {

enum class SoundCue : int {
    Hover = 0,
    Click = 1,
    TabSwitch = 2,
    LaunchPlay = 3,
    PageTurn = 4,
    CardSlam = 5,
    CardFuse = 6,
    ClashHit = 7,
    ChainBell = 8,
    WardBlock = 9,
    DuelVictory = 10,
    Back = 11,
    Error = 12,
    RingMiss = 13,
    Count = 14
};

class ChimeAudio {
public:
    ChimeAudio();
    ~ChimeAudio();
    ChimeAudio(const ChimeAudio &) = delete;
    ChimeAudio &operator=(const ChimeAudio &) = delete;

    void set_enabled(bool enabled) { enabled_ = enabled; }
    bool enabled() const { return enabled_; }
    void set_volume(int percent);  // 0..100
    void play(SoundCue cue);
    std::uint64_t play_seq() const noexcept { return play_seq_.load(std::memory_order_relaxed); }

    // Custom Card Game Soundtrack Player (loops .mp3 / .wav from assets/cards/music/)
    void play_music_file(const std::filesystem::path &path);
    void stop_music();
    void set_music_enabled(bool enabled);
    bool music_enabled() const { return music_enabled_; }
    const std::string &current_music_name() const { return music_name_; }
    const std::filesystem::path &current_music_path() const { return music_path_; }

    // One-shot custom audio cue (e.g., Card Game win/lose/draw .mp3 / .wav)
    bool play_sfx_file(const std::filesystem::path &path);
    void stop_sfx();

private:
    struct ActiveVoice {
        int cue_idx = -1;
        std::size_t pos = 0;
    };

    void synthesize_all();
    void ensure_mixer_started();
    void stop_mixer();
    void mixer_loop();
    void apply_music_volume();

    bool enabled_ = true;
    std::atomic<int> volume_{75};
    bool music_enabled_ = true;
    bool music_open_ = false;
    bool sfx_open_ = false;
    std::filesystem::path music_path_;
    std::string music_name_;
    std::vector<std::int16_t> pcm_buffers_[static_cast<int>(SoundCue::Count)];
    std::mutex voice_mu_;
    std::condition_variable voice_cv_;
    std::vector<ActiveVoice> voices_;
    std::atomic<std::uint64_t> play_seq_{0};
    std::atomic<bool> mixer_running_{false};
    std::thread mixer_thread_;
};

}  // namespace launcher
