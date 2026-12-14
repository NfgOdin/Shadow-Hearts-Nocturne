// Written by NFG.
#pragma once

#include "psx/system.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

namespace psx {

// PlayStation 1 SPU1 (24 ADPCM voices, 512 KiB Sound RAM at 0x1F801C00..0x1F801DFF)
// plus CD-ROM XA-ADPCM 4-bit/8-bit stereo/mono stream decoder.
// Mixes to 48,000 Hz stereo PCM frames compatible with Nocturne's SoundPipe time-stretcher.
class Spu final : public SpuSink {
public:
    static constexpr std::uint32_t kSpuRamSize = 512u * 1024u;  // 512 KiB
    static constexpr std::uint32_t kSpuRamMask = kSpuRamSize - 1u;
    static constexpr int kNumVoices = 24;
    static constexpr int kOutputRate = 48000;

    enum class EnvPhase : std::uint8_t { Off = 0, Attack, Decay, Sustain, Release };

    struct Voice {
        std::int16_t vol_l = 0;
        std::int16_t vol_r = 0;
        std::uint16_t pitch = 0;
        std::uint16_t start_addr = 0;     // in 8-byte units
        std::uint16_t adsr1 = 0;
        std::uint16_t adsr2 = 0;
        std::int16_t env_level = 0;
        std::uint16_t repeat_addr = 0;    // in 8-byte units

        std::uint32_t cur_addr = 0;       // byte offset in SPU RAM
        std::uint32_t pitch_counter = 0;  // 16.12 fixed point
        EnvPhase phase = EnvPhase::Off;
        int env_timer = 0;
        bool repeat_written = false;
        bool end_after_block = false;
        std::int32_t s1 = 0, s2 = 0;
        std::int16_t block_pcm[28] = {};
        int block_idx = 28;
    };

    using AudioCallback = std::function<void(const std::int16_t *stereo_lr, std::size_t frames)>;
    using IrqCallback = std::function<void()>;

    std::vector<std::uint8_t> ram;
    std::array<Voice, kNumVoices> voices = {};
    std::array<std::uint16_t, 0x100> regs = {};

    std::int16_t main_vol_l = 0x7FFF;
    std::int16_t main_vol_r = 0x7FFF;
    std::int16_t cd_vol_l = 0x7FFF;
    std::int16_t cd_vol_r = 0x7FFF;
    std::uint32_t kon = 0;
    std::uint32_t koff = 0;
    std::uint32_t endx = 0x00FFFFFFu;
    std::uint16_t spucnt = 0;
    std::uint16_t spustat = 0;
    std::uint32_t transfer_addr = 0;
    std::uint32_t irq_addr = 0;

    float bgm_gain = 1.0f;  // XA / CD-DA gain from F1 Audio settings
    float sfx_gain = 1.0f;  // SPU voice gain from F1 Audio settings

    // Headless telemetry: 22.05 kHz reverb steps that wrote the work area, and the loudest reverb output.
    std::uint64_t reverb_steps = 0;
    std::int32_t reverb_peak = 0;

    Spu();
    ~Spu() override = default;

    void reset() override;
    std::uint16_t read_reg(std::uint32_t phys) override;
    void write_reg(std::uint32_t phys, std::uint16_t val) override;
    void write_dma16(std::uint16_t val) override;
    std::uint16_t read_dma16() override;
    void tick(std::uint32_t cycles) override;

    // Decode a 2352-byte Mode 2 Form 2 XA-ADPCM audio sector from Cdrom.
    void decode_xa_sector(const std::uint8_t *raw2352);

    void set_audio_callback(AudioCallback cb) { audio_cb_ = std::move(cb); }
    void set_irq_callback(IrqCallback cb) { irq_cb_ = std::move(cb); }
    // Drops queued XA audio and the runtime-only mixer state (reverb FIR history, resampler history,
    // reverb buffer address). The reverb work area itself lives in SPU RAM and is kept.
    void clear_xa_queue();
    void rebuild_active_voice_mask() noexcept {
        std::uint32_t m = 0u;
        for (int i = 0; i < kNumVoices; ++i) {
            if (voices[i].phase != EnvPhase::Off) m |= (1u << i);
        }
        active_voice_mask_ = m;
    }

private:
    void key_on_voice(int v);
    void key_off_voice(int v);
    void check_irq(std::uint32_t byte_addr);
    void decode_voice_block(Voice &v);
    void step_envelope(Voice &v);
    void step_noise();
    void sample_core(std::int32_t &out_l, std::int32_t &out_r);  // one native 44.1 kHz SPU sample
    void run_reverb(std::int32_t in_l, std::int32_t in_r, std::int32_t &out_l, std::int32_t &out_r);
    std::int32_t reverb_read(std::int32_t byte_off) const;
    void reverb_write(std::int32_t byte_off, std::int32_t val);
    void mix_output_48k(std::int16_t &out_l, std::int16_t &out_r);

    std::uint32_t cycle_accum_ = 0;  // scaled by 5 for exact 705.6 cyc/sample (3528 units = 1 sample @ 48 kHz)
    std::uint32_t active_voice_mask_ = 0;  // 24-bit runtime bitmask of active voices (not serialized; sizeof(Voice) unchanged)
    std::vector<std::int16_t> batch_pcm_;
    std::array<std::int16_t, kNumVoices> voice_prev_pcm_ = {};
    std::array<std::array<std::int16_t, 3>, kNumVoices> voice_hist_ = {};
    std::array<std::int32_t, kNumVoices> voice_out_ = {};  // VxOUTX of this sample, for pitch modulation

    // The SPU core runs at 44.1 kHz; output is resampled to 48 kHz. 160 phase units = one core sample,
    // each 48 kHz output advances 147 (44100 / 48000 = 147 / 160).
    std::uint32_t resample_phase_ = 0;
    std::array<std::int32_t, 4> core_hist_l_ = {};
    std::array<std::int32_t, 4> core_hist_r_ = {};

    // Noise generator (shared by all NON voices). Runtime only.
    std::int32_t noise_timer_ = 0;
    std::uint16_t noise_level_ = 0;

    // Reverb unit: work area in SPU RAM from ESA to 0x7FFFE, run at 22.05 kHz through the 39-tap
    // resampling FIR. The FIR history and buffer address are runtime only; the work area is saved with RAM.
    static constexpr std::size_t kReverbFirRing = 64;
    std::array<std::int32_t, kReverbFirRing> rev_down_l_ = {};
    std::array<std::int32_t, kReverbFirRing> rev_down_r_ = {};
    std::array<std::int32_t, kReverbFirRing> rev_up_l_ = {};
    std::array<std::int32_t, kReverbFirRing> rev_up_r_ = {};
    std::uint32_t rev_ring_pos_ = 0;
    std::uint32_t reverb_addr_ = 0;  // current buffer address in bytes
    bool reverb_odd_ = false;
    bool reverb_addr_valid_ = false;

    // XA-ADPCM resampled 48 kHz stereo queue
    std::deque<std::int16_t> xa_queue_;
    std::int32_t xa_s1_[2] = {};
    std::int32_t xa_s2_[2] = {};
    std::int16_t xa_last_lr_[2] = {};
    int xa_last_file_ = -1;
    int xa_last_channel_ = -1;

    AudioCallback audio_cb_;
    IrqCallback irq_cb_;
};

}  // namespace psx
