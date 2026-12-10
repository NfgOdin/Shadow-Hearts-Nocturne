// Written by NFG.
#include "psx/spu.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

namespace psx {

namespace {

// Sony PS1 SPU / XA ADPCM filter coefficients (64-scale fixed point).
constexpr std::int32_t kAdpcmPos[5] = {0, 60, 115, 98, 122};
constexpr std::int32_t kAdpcmNeg[5] = {0, 0, -52, -55, -60};

// 33.8688 MHz / 48,000 Hz = 705.6 CPU cycles per 48 kHz output sample (exact ratio: 3528 / 5).
constexpr std::uint32_t kCyclesNum = 5u;
constexpr std::uint32_t kCyclesPer48kScaled = 3528u;
constexpr std::size_t kAudioBatchFrames = 256u;

// psx-spx "4-Point Gaussian Interpolation" table (512 entries, index from pitch counter bits 4..11).
constexpr std::int32_t kGauss[512] = {
    -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1,
    0, 0, 0, 0, 0, 0, 0, 1,
    1, 1, 1, 2, 2, 2, 3, 3,
    3, 4, 4, 5, 5, 6, 7, 7,
    8, 9, 9, 10, 11, 12, 13, 14,
    15, 16, 17, 18, 19, 21, 22, 24,
    25, 27, 28, 30, 32, 33, 35, 37,
    39, 41, 44, 46, 48, 51, 53, 56,
    58, 61, 64, 67, 70, 73, 77, 80,
    84, 87, 91, 95, 99, 103, 107, 111,
    116, 120, 125, 130, 135, 140, 145, 150,
    156, 161, 167, 173, 179, 186, 192, 199,
    205, 212, 219, 227, 234, 242, 250, 257,
    266, 274, 283, 291, 300, 309, 319, 328,
    338, 348, 358, 369, 379, 390, 401, 412,
    424, 436, 448, 460, 473, 485, 498, 512,
    525, 539, 553, 567, 582, 597, 612, 627,
    643, 659, 675, 692, 708, 726, 743, 761,
    779, 797, 816, 835, 854, 874, 894, 914,
    935, 956, 977, 999, 1020, 1043, 1066, 1089,
    1112, 1136, 1160, 1184, 1209, 1234, 1260, 1286,
    1312, 1339, 1366, 1394, 1422, 1450, 1479, 1508,
    1537, 1567, 1598, 1628, 1660, 1691, 1723, 1756,
    1789, 1822, 1856, 1890, 1924, 1959, 1995, 2031,
    2067, 2104, 2141, 2179, 2217, 2256, 2295, 2334,
    2374, 2415, 2456, 2497, 2539, 2582, 2624, 2668,
    2712, 2756, 2801, 2846, 2892, 2938, 2985, 3032,
    3079, 3128, 3176, 3225, 3275, 3325, 3376, 3427,
    3479, 3531, 3584, 3637, 3691, 3745, 3799, 3855,
    3910, 3967, 4023, 4081, 4138, 4197, 4255, 4315,
    4374, 4435, 4495, 4557, 4619, 4681, 4744, 4807,
    4871, 4935, 5000, 5065, 5131, 5197, 5264, 5332,
    5399, 5468, 5536, 5606, 5676, 5746, 5817, 5888,
    5959, 6032, 6104, 6177, 6251, 6325, 6400, 6475,
    6550, 6626, 6702, 6779, 6856, 6934, 7012, 7091,
    7170, 7249, 7329, 7409, 7490, 7571, 7653, 7735,
    7817, 7900, 7983, 8066, 8150, 8234, 8319, 8404,
    8489, 8575, 8661, 8748, 8834, 8922, 9009, 9097,
    9185, 9273, 9362, 9451, 9541, 9630, 9720, 9811,
    9901, 9992, 10083, 10174, 10266, 10358, 10450, 10542,
    10635, 10727, 10820, 10913, 11007, 11100, 11194, 11288,
    11382, 11476, 11571, 11665, 11760, 11855, 11950, 12045,
    12140, 12236, 12331, 12427, 12522, 12618, 12714, 12809,
    12905, 13001, 13097, 13193, 13289, 13385, 13481, 13577,
    13673, 13769, 13865, 13961, 14056, 14152, 14248, 14343,
    14439, 14534, 14630, 14725, 14820, 14915, 15010, 15104,
    15199, 15293, 15387, 15481, 15575, 15669, 15762, 15855,
    15948, 16041, 16133, 16226, 16317, 16409, 16500, 16592,
    16682, 16773, 16863, 16953, 17042, 17131, 17220, 17308,
    17396, 17484, 17571, 17658, 17744, 17830, 17916, 18001,
    18086, 18170, 18254, 18337, 18420, 18502, 18584, 18665,
    18746, 18826, 18905, 18985, 19063, 19141, 19219, 19295,
    19372, 19447, 19522, 19597, 19671, 19744, 19816, 19888,
    19959, 20030, 20100, 20169, 20238, 20306, 20373, 20439,
    20505, 20570, 20634, 20698, 20760, 20822, 20884, 20944,
    21004, 21063, 21121, 21178, 21235, 21290, 21345, 21399,
    21452, 21505, 21556, 21607, 21657, 21706, 21754, 21801,
    21848, 21893, 21938, 21982, 22025, 22066, 22107, 22148,
    22187, 22225, 22262, 22299, 22334, 22369, 22402, 22435,
    22467, 22498, 22527, 22556, 22584, 22611, 22637, 22662,
    22686, 22709, 22731, 22752, 22772, 22791, 22809, 22826,
    22842, 22857, 22872, 22885, 22897, 22908, 22918, 22927,
    22935, 22942, 22948, 22953, 22957, 22960, 22962, 22963,
};

// psx-spx "Reverb Buffer Resampling": 39-tap FIR used on the way into and out of the 22.05 kHz reverb unit.
constexpr std::int32_t kReverbFir[39] = {
    -0x0001, 0x0000, 0x0002, 0x0000, -0x000A, 0x0000, 0x0023, 0x0000,
    -0x0067, 0x0000, 0x010A, 0x0000, -0x0268, 0x0000, 0x0534, 0x0000,
    -0x0B90, 0x0000, 0x2806, 0x4000, 0x2806, 0x0000, -0x0B90, 0x0000,
    0x0534, 0x0000, -0x0268, 0x0000, 0x010A, 0x0000, -0x0067, 0x0000,
    0x0023, 0x0000, -0x000A, 0x0000, 0x0002, 0x0000, -0x0001,
};

inline std::int16_t clamp16(std::int32_t v) noexcept {
    return static_cast<std::int16_t>(std::clamp(v, -32768, 32767));
}

// Gentle soft-knee master limiter: bit-exact for normal levels (|v| <= 28672), smoothly compresses
// loud SPU1 + XA peaks into 28672..32767 instead of harsh digital clipping.
inline std::int16_t soft_limit16(std::int32_t v) noexcept {
    constexpr std::int32_t kKnee = 28672;
    const std::int32_t av = (v < 0) ? -v : v;
    if (av <= kKnee) return static_cast<std::int16_t>(v);
    const std::int32_t over = av - kKnee;
    const std::int32_t head = 32767 - kKnee;
    const std::int32_t compressed = kKnee + static_cast<std::int32_t>((static_cast<std::int64_t>(head) * over) / (over + head));
    return static_cast<std::int16_t>(v < 0 ? -compressed : compressed);
}

inline std::int16_t decode_vol(std::uint16_t raw) noexcept {
    if (raw & 0x8000u) return 0x3FFF;  // Sweep mode fallback to full volume
    return static_cast<std::int16_t>(raw << 1);
}

}  // namespace

Spu::Spu() : ram(kSpuRamSize, 0) {
    reset();
}

void Spu::reset() {
    std::fill(ram.begin(), ram.end(), 0u);
    for (auto &v : voices) v = Voice{};
    active_voice_mask_ = 0u;
    regs.fill(0u);
    main_vol_l = 0x7FFF;
    main_vol_r = 0x7FFF;
    cd_vol_l = 0x7FFF;
    cd_vol_r = 0x7FFF;
    kon = 0;
    koff = 0;
    endx = 0x00FFFFFFu;
    spucnt = 0;
    spustat = 0;
    transfer_addr = 0;
    irq_addr = 0;
    cycle_accum_ = 0;
    batch_pcm_.clear();
    batch_pcm_.reserve(kAudioBatchFrames * 2u);
    voice_prev_pcm_.fill(0);
    for (auto &h : voice_hist_) h.fill(0);
    noise_timer_ = 0;
    noise_level_ = 0;
    reverb_addr_ = 0;
    clear_xa_queue();
    xa_s1_[0] = xa_s1_[1] = 0;
    xa_s2_[0] = xa_s2_[1] = 0;
    xa_last_lr_[0] = xa_last_lr_[1] = 0;
    xa_last_file_ = -1;
    xa_last_channel_ = -1;
}

void Spu::check_irq(std::uint32_t byte_addr) {
    if ((spucnt & 0x0040u) == 0) return;
    if ((byte_addr & kSpuRamMask & ~15u) == (irq_addr & kSpuRamMask & ~15u)) {
        if ((spustat & 0x0040u) == 0) {
            spustat |= 0x0040u;
            if (irq_cb_) irq_cb_();
        }
    }
}

void Spu::key_on_voice(int idx) {
    Voice &v = voices[idx];
    v.cur_addr = (static_cast<std::uint32_t>(v.start_addr) << 3) & kSpuRamMask & ~15u;
    v.pitch_counter = 0;
    v.phase = EnvPhase::Attack;
    active_voice_mask_ |= (1u << idx);
    v.env_level = 0;
    v.env_timer = 0;
    v.repeat_written = false;
    v.end_after_block = false;
    v.s1 = 0;
    v.s2 = 0;
    std::memset(v.block_pcm, 0, sizeof(v.block_pcm));
    v.block_idx = 28;
    voice_prev_pcm_[idx] = 0;
    voice_hist_[idx].fill(0);
    endx &= ~(1u << idx);
}

void Spu::key_off_voice(int idx) {
    Voice &v = voices[idx];
    if (v.phase != EnvPhase::Off) {
        v.phase = EnvPhase::Release;
        v.env_timer = 0;
    }
}

void Spu::step_envelope(Voice &v) {
    if (v.phase == EnvPhase::Off) {
        v.env_level = 0;
        return;
    }
    const int sustain_level = std::min<int>(0x7FFF, ((v.adsr1 & 0xF) + 1) * 0x800);
    switch (v.phase) {
    case EnvPhase::Attack: {
        const bool exp_mode = (v.adsr1 & 0x8000u) != 0;
        const int shift = (v.adsr1 >> 10) & 0x1F;
        const int step_idx = (v.adsr1 >> 8) & 3;
        int cycles = (shift > 11) ? (1 << std::min(20, shift - 11)) : 1;
        if (exp_mode && v.env_level > 0x6000) cycles <<= 2;
        if (++v.env_timer < cycles) return;
        v.env_timer = 0;
        const int step = (7 - step_idx) << std::max(0, 11 - shift);
        v.env_level = static_cast<std::int16_t>(std::min(0x7FFF, v.env_level + step));
        if (v.env_level >= 0x7FFF) {
            v.phase = EnvPhase::Decay;
            v.env_timer = 0;
        }
        break;
    }
    case EnvPhase::Decay: {
        const int shift = (v.adsr1 >> 4) & 0xF;
        const int cycles = (shift > 11) ? (1 << (shift - 11)) : 1;
        if (++v.env_timer < cycles) return;
        v.env_timer = 0;
        const int base = 8 << std::max(0, 11 - shift);
        const int delta = std::max(1, (base * v.env_level) >> 15);
        v.env_level = static_cast<std::int16_t>(std::max(sustain_level, v.env_level - delta));
        if (v.env_level <= sustain_level) {
            v.phase = EnvPhase::Sustain;
            v.env_timer = 0;
        }
        break;
    }
    case EnvPhase::Sustain: {
        const bool exp_mode = (v.adsr2 & 0x8000u) != 0;
        const bool dec = (v.adsr2 & 0x4000u) != 0;
        const int shift = (v.adsr2 >> 8) & 0x1F;
        const int step_idx = (v.adsr2 >> 6) & 3;
        if (shift == 0x1F && step_idx == 3) break;  // Infinite sustain hold
        int cycles = (shift > 11) ? (1 << std::min(20, shift - 11)) : 1;
        if (!dec && exp_mode && v.env_level > 0x6000) cycles <<= 2;
        if (++v.env_timer < cycles) return;
        v.env_timer = 0;
        if (dec) {
            const int base = (8 - step_idx) << std::max(0, 11 - shift);
            const int delta = exp_mode ? std::max(1, (base * v.env_level) >> 15) : base;
            v.env_level = static_cast<std::int16_t>(std::max(0, v.env_level - delta));
        } else {
            const int step = (7 - step_idx) << std::max(0, 11 - shift);
            v.env_level = static_cast<std::int16_t>(std::min(0x7FFF, v.env_level + step));
        }
        break;
    }
    case EnvPhase::Release: {
        const bool exp_mode = (v.adsr2 & 0x0020u) != 0;
        const int shift = v.adsr2 & 0x1F;
        const int cycles = (shift > 11) ? (1 << std::min(20, shift - 11)) : 1;
        if (++v.env_timer < cycles) return;
        v.env_timer = 0;
        const int base = 8 << std::max(0, 11 - shift);
        const int delta = exp_mode ? std::max(1, (base * v.env_level) >> 15) : base;
        v.env_level = static_cast<std::int16_t>(std::max(0, v.env_level - delta));
        if (v.env_level == 0) v.phase = EnvPhase::Off;
        break;
    }
    default: break;
    }
}

void Spu::decode_voice_block(Voice &v) {
    const std::uint32_t addr = v.cur_addr & kSpuRamMask & ~15u;
    check_irq(addr);

    const std::uint8_t shift_filter = ram[addr];
    const std::uint8_t flags = ram[addr + 1u];

    int shift = shift_filter & 0xFu;
    if (shift > 12) shift = 9;  // Real PS1 SPU hardware treats shifts 13..15 as 9
    const int filter = std::min<int>(4, (shift_filter >> 4) & 0x7u);
    const std::int32_t f0 = kAdpcmPos[filter];
    const std::int32_t f1 = kAdpcmNeg[filter];

    if ((flags & 4u) && !v.repeat_written) {
        v.repeat_addr = static_cast<std::uint16_t>(addr >> 3);
    }

    const int vidx = static_cast<int>(&v - voices.data());
    voice_hist_[vidx][0] = v.block_pcm[25];
    voice_hist_[vidx][1] = v.block_pcm[26];
    voice_hist_[vidx][2] = v.block_pcm[27];
    voice_prev_pcm_[vidx] = v.block_pcm[27];

    for (int i = 0; i < 28; ++i) {
        const std::uint8_t byte = ram[addr + 2u + static_cast<std::uint32_t>(i >> 1)];
        const int nibble = (i & 1) ? (byte >> 4) : (byte & 0xFu);
        const std::int32_t signed_nib = static_cast<std::int16_t>(nibble << 12) >> shift;
        const std::int32_t pcm = signed_nib + ((v.s1 * f0 + v.s2 * f1 + 32) >> 6);
        const std::int16_t clamped = clamp16(pcm);
        v.block_pcm[i] = clamped;
        v.s2 = v.s1;
        v.s1 = clamped;
    }

    v.cur_addr = (addr + 16u) & kSpuRamMask;

    if (flags & 1u) {  // Loop end
        endx |= (1u << vidx);
        if (flags & 2u) {  // Loop repeat
            v.cur_addr = (static_cast<std::uint32_t>(v.repeat_addr) << 3) & kSpuRamMask & ~15u;
        } else {
            v.end_after_block = true;
        }
    }
}

void Spu::clear_xa_queue() {
    xa_queue_.clear();
    rev_down_l_.fill(0);
    rev_down_r_.fill(0);
    rev_up_l_.fill(0);
    rev_up_r_.fill(0);
    rev_ring_pos_ = 0;
    reverb_odd_ = false;
    reverb_addr_valid_ = false;  // re-seeded from ESA on the next reverb step (regs load after this call)
    resample_phase_ = 0;
    core_hist_l_.fill(0);
    core_hist_r_.fill(0);
    voice_out_.fill(0);
}

// psx-spx "SPU Noise Generator": one step per 44.1 kHz sample, rate from SPUCNT bits 8..13.
void Spu::step_noise() {
    const int shift = (spucnt >> 10) & 0xF;
    const int step = ((spucnt >> 8) & 3) + 4;
    noise_timer_ -= step;
    if (noise_timer_ < 0) {
        const std::uint16_t lvl = noise_level_;
        const std::uint16_t parity = static_cast<std::uint16_t>(((lvl >> 15) ^ (lvl >> 12) ^ (lvl >> 11) ^ (lvl >> 10) ^ 1u) & 1u);
        noise_level_ = static_cast<std::uint16_t>((lvl << 1) | parity);
        noise_timer_ += 0x20000 >> shift;
        if (noise_timer_ < 0) noise_timer_ += 0x20000 >> shift;
    }
}

// Reverb work area access. Offsets are bytes relative to the current buffer address and wrap inside
// ESA..0x7FFFE (psx-spx "SPU Reverb Formula", Notes).
std::int32_t Spu::reverb_read(std::int32_t byte_off) const {
    const std::uint32_t base = (static_cast<std::uint32_t>(regs[0xD1]) << 3) & 0x7FFFEu;
    const std::int64_t size = static_cast<std::int64_t>(0x80000u - base);
    std::int64_t rel = (static_cast<std::int64_t>(reverb_addr_) - base + byte_off) % size;
    if (rel < 0) rel += size;
    const std::uint32_t addr = (base + static_cast<std::uint32_t>(rel)) & 0x7FFFEu;
    std::int16_t v = 0;
    std::memcpy(&v, ram.data() + addr, 2);
    return v;
}

void Spu::reverb_write(std::int32_t byte_off, std::int32_t val) {
    const std::uint32_t base = (static_cast<std::uint32_t>(regs[0xD1]) << 3) & 0x7FFFEu;
    const std::int64_t size = static_cast<std::int64_t>(0x80000u - base);
    std::int64_t rel = (static_cast<std::int64_t>(reverb_addr_) - base + byte_off) % size;
    if (rel < 0) rel += size;
    const std::uint32_t addr = (base + static_cast<std::uint32_t>(rel)) & 0x7FFFEu;
    const std::int16_t v = clamp16(val);
    std::memcpy(ram.data() + addr, &v, 2);
}

// psx-spx "SPU Reverb Formula" at 22.05 kHz. Registers 0x1F801DC0..0x1F801DFE live in regs[0xE0..0xFF].
// Input comes in and goes out through the 39-tap half-band FIR from "Reverb Buffer Resampling".
void Spu::run_reverb(std::int32_t in_l, std::int32_t in_r, std::int32_t &out_l, std::int32_t &out_r) {
    const std::uint32_t pos = rev_ring_pos_;
    rev_down_l_[pos] = in_l;
    rev_down_r_[pos] = in_r;
    rev_ring_pos_ = (pos + 1u) & (kReverbFirRing - 1u);

    const std::int16_t evol_l = static_cast<std::int16_t>(regs[0xC2]);
    const std::int16_t evol_r = static_cast<std::int16_t>(regs[0xC3]);
    const bool master = (spucnt & 0x0080u) != 0;
    if (!master && evol_l == 0 && evol_r == 0) {
        rev_up_l_[pos] = 0;
        rev_up_r_[pos] = 0;
        out_l = out_r = 0;
        reverb_odd_ = !reverb_odd_;
        return;
    }

    auto fir = [&](const std::array<std::int32_t, kReverbFirRing> &ring) -> std::int64_t {
        std::int64_t acc = 0;
        for (std::uint32_t k = 0; k < 39u; ++k) {
            const std::int32_t c = kReverbFir[k];
            if (c != 0) acc += static_cast<std::int64_t>(c) * ring[(pos - k) & (kReverbFirRing - 1u)];
        }
        return acc;
    };

    reverb_odd_ = !reverb_odd_;
    std::int32_t wet_l = 0;
    std::int32_t wet_r = 0;
    if (reverb_odd_) {
        const std::uint32_t base = (static_cast<std::uint32_t>(regs[0xD1]) << 3) & 0x7FFFEu;
        if (!reverb_addr_valid_ || reverb_addr_ < base || reverb_addr_ > 0x7FFFEu) {
            reverb_addr_ = base;
            reverb_addr_valid_ = true;
        }
        auto r16 = [&](int idx) -> std::int32_t { return static_cast<std::int16_t>(regs[idx]); };
        auto a8 = [&](int idx) -> std::int32_t { return static_cast<std::int32_t>(regs[idx]) << 3; };
        auto mul = [](std::int64_t a, std::int64_t b) -> std::int32_t { return static_cast<std::int32_t>((a * b) >> 15); };

        const std::int32_t lin = mul(r16(0xFE), clamp16(static_cast<std::int32_t>(fir(rev_down_l_) >> 15)));
        const std::int32_t rin = mul(r16(0xFF), clamp16(static_cast<std::int32_t>(fir(rev_down_r_) >> 15)));
        const std::int32_t v_iir = r16(0xE2);
        const std::int32_t v_wall = r16(0xE7);

        if (master) {
            // Same side reflection
            const std::int32_t lsame_prev = reverb_read(a8(0xEA) - 2);
            const std::int32_t rsame_prev = reverb_read(a8(0xEB) - 2);
            const std::int32_t lsame = mul(lin + mul(reverb_read(a8(0xF0)), v_wall) - lsame_prev, v_iir) + lsame_prev;
            const std::int32_t rsame = mul(rin + mul(reverb_read(a8(0xF1)), v_wall) - rsame_prev, v_iir) + rsame_prev;
            // Different side reflection
            const std::int32_t ldiff_prev = reverb_read(a8(0xF2) - 2);
            const std::int32_t rdiff_prev = reverb_read(a8(0xF3) - 2);
            const std::int32_t ldiff = mul(lin + mul(reverb_read(a8(0xF9)), v_wall) - ldiff_prev, v_iir) + ldiff_prev;
            const std::int32_t rdiff = mul(rin + mul(reverb_read(a8(0xF8)), v_wall) - rdiff_prev, v_iir) + rdiff_prev;
            reverb_write(a8(0xEA), lsame);
            reverb_write(a8(0xEB), rsame);
            reverb_write(a8(0xF2), ldiff);
            reverb_write(a8(0xF3), rdiff);
        }

        // Early echo (comb)
        std::int32_t l = clamp16(mul(r16(0xE3), reverb_read(a8(0xEC))) + mul(r16(0xE4), reverb_read(a8(0xEE))) +
                                 mul(r16(0xE5), reverb_read(a8(0xF4))) + mul(r16(0xE6), reverb_read(a8(0xF6))));
        std::int32_t r = clamp16(mul(r16(0xE3), reverb_read(a8(0xED))) + mul(r16(0xE4), reverb_read(a8(0xEF))) +
                                 mul(r16(0xE5), reverb_read(a8(0xF5))) + mul(r16(0xE6), reverb_read(a8(0xF7))));

        // Late reverb, two all-pass stages
        const std::int32_t d_apf1 = a8(0xE0);
        const std::int32_t d_apf2 = a8(0xE1);
        const std::int32_t v_apf1 = r16(0xE8);
        const std::int32_t v_apf2 = r16(0xE9);
        const std::int32_t l_apf1 = reverb_read(a8(0xFA) - d_apf1);
        const std::int32_t r_apf1 = reverb_read(a8(0xFB) - d_apf1);
        l = clamp16(l - mul(v_apf1, l_apf1));
        r = clamp16(r - mul(v_apf1, r_apf1));
        if (master) {
            reverb_write(a8(0xFA), l);
            reverb_write(a8(0xFB), r);
        }
        l = clamp16(mul(l, v_apf1) + l_apf1);
        r = clamp16(mul(r, v_apf1) + r_apf1);

        const std::int32_t l_apf2 = reverb_read(a8(0xFC) - d_apf2);
        const std::int32_t r_apf2 = reverb_read(a8(0xFD) - d_apf2);
        l = clamp16(l - mul(v_apf2, l_apf2));
        r = clamp16(r - mul(v_apf2, r_apf2));
        if (master) {
            reverb_write(a8(0xFC), l);
            reverb_write(a8(0xFD), r);
        }
        l = clamp16(mul(l, v_apf2) + l_apf2);
        r = clamp16(mul(r, v_apf2) + r_apf2);

        wet_l = mul(l, evol_l);
        wet_r = mul(r, evol_r);
        if (master) ++reverb_steps;
        reverb_peak = std::max({reverb_peak, wet_l < 0 ? -wet_l : wet_l, wet_r < 0 ? -wet_r : wet_r});

        const std::uint32_t next = (reverb_addr_ + 2u) & 0x7FFFEu;
        reverb_addr_ = std::max(base, next);
    }

    // Zero-stuffed 22.05 kHz output through the same FIR. Only every other tap holds a sample, so the
    // passband gain is half: shift by 14 instead of 15.
    rev_up_l_[pos] = wet_l;
    rev_up_r_[pos] = wet_r;
    out_l = static_cast<std::int32_t>(fir(rev_up_l_) >> 14);
    out_r = static_cast<std::int32_t>(fir(rev_up_r_) >> 14);
}

// One native SPU sample at 44.1 kHz (psx-spx "Pitch Counter", "4-Point Gaussian Interpolation").
void Spu::sample_core(std::int32_t &out_l, std::int32_t &out_r) {
    std::int32_t mix_l = 0;
    std::int32_t mix_r = 0;
    std::int32_t rev_in_l = 0;
    std::int32_t rev_in_r = 0;

    // EON 0x1F801D98/9A, PMON 0x1F801D90/92 (voice 0 can't be modulated), NON 0x1F801D94/96
    const std::uint32_t eon_mask = static_cast<std::uint32_t>(regs[0xCC]) | (static_cast<std::uint32_t>(regs[0xCD]) << 16);
    const std::uint32_t pmon_mask = (static_cast<std::uint32_t>(regs[0xC8]) | (static_cast<std::uint32_t>(regs[0xC9]) << 16)) & 0x00FFFFFEu;
    const std::uint32_t non_mask = static_cast<std::uint32_t>(regs[0xCA]) | (static_cast<std::uint32_t>(regs[0xCB]) << 16);

    step_noise();
    voice_out_.fill(0);

    if ((spucnt & 0x8000u) && active_voice_mask_ != 0u) {
        std::uint32_t mask = active_voice_mask_;
        while (mask != 0u) {
            const int i = std::countr_zero(mask);
            mask &= (mask - 1u);
            Voice &v = voices[i];
            if (v.phase == EnvPhase::Off) {
                active_voice_mask_ &= ~(1u << i);
                continue;
            }
            while (v.block_idx >= 28) {
                if (v.end_after_block) {
                    v.phase = EnvPhase::Off;
                    v.env_level = 0;
                    v.end_after_block = false;
                    active_voice_mask_ &= ~(1u << i);
                    break;
                }
                decode_voice_block(v);
                v.block_idx -= 28;
            }
            if (v.phase == EnvPhase::Off) {
                active_voice_mask_ &= ~(1u << i);
                continue;
            }

            step_envelope(v);
            if (v.phase == EnvPhase::Off) active_voice_mask_ &= ~(1u << i);

            std::int32_t smp = 0;
            if (non_mask & (1u << i)) {
                smp = static_cast<std::int16_t>(noise_level_);
            } else {
                // Gaussian over the 4 most recent decoded samples (new, old, older, oldest).
                const int idx = std::clamp(v.block_idx, 0, 27);
                auto sample_at = [&](int k) -> std::int32_t {
                    if (k >= 0) return v.block_pcm[k];
                    const int hk = 3 + k;
                    return (hk >= 0 && hk < 3) ? voice_hist_[i][hk] : 0;
                };
                const int gi = static_cast<int>((v.pitch_counter >> 4) & 0xFFu);
                smp = ((kGauss[0x0FF - gi] * sample_at(idx - 3)) >> 15) +
                      ((kGauss[0x1FF - gi] * sample_at(idx - 2)) >> 15) +
                      ((kGauss[0x100 + gi] * sample_at(idx - 1)) >> 15) +
                      ((kGauss[0x000 + gi] * sample_at(idx)) >> 15);
            }

            const std::int32_t s = (smp * v.env_level) >> 15;
            voice_out_[i] = s;
            const std::int32_t vl = (s * v.vol_l) >> 15;
            const std::int32_t vr = (s * v.vol_r) >> 15;
            mix_l += vl;
            mix_r += vr;
            if (eon_mask & (1u << i)) {
                rev_in_l += vl;
                rev_in_r += vr;
            }

            std::uint32_t step = v.pitch;
            if (pmon_mask & (1u << i)) {
                // Factor is the previous voice's output this sample, as 0.0 .. 1.99. Pitch above 0x7FFF
                // is sign-extended and the sign dropped afterwards, same as the hardware glitch.
                const std::int32_t factor = voice_out_[i - 1] + 0x8000;
                const std::int32_t st = (static_cast<std::int32_t>(static_cast<std::int16_t>(v.pitch)) * factor) >> 15;
                step = static_cast<std::uint32_t>(st) & 0xFFFFu;
            }
            if (step > 0x3FFFu) step = 0x4000u;
            v.pitch_counter += step;
            v.block_idx += static_cast<int>(v.pitch_counter >> 12);
            v.pitch_counter &= 0xFFFu;
        }
    }

    std::int32_t wet_l = 0;
    std::int32_t wet_r = 0;
    run_reverb(clamp16(rev_in_l), clamp16(rev_in_r), wet_l, wet_r);

    out_l = mix_l + wet_l;
    out_r = mix_r + wet_r;
}

// Resample the 44.1 kHz core to the 48 kHz host stream, then mix XA and apply master volume.
void Spu::mix_output_48k(std::int16_t &out_l, std::int16_t &out_r) {
    resample_phase_ += 147u;
    while (resample_phase_ >= 160u) {
        resample_phase_ -= 160u;
        std::int32_t l = 0, r = 0;
        sample_core(l, r);
        core_hist_l_ = {core_hist_l_[1], core_hist_l_[2], core_hist_l_[3], l};
        core_hist_r_ = {core_hist_r_[1], core_hist_r_[2], core_hist_r_[3], r};
    }
    const float t = static_cast<float>(resample_phase_) * (1.0f / 160.0f);
    auto catmull = [t](const std::array<std::int32_t, 4> &y) -> float {
        const float y0 = static_cast<float>(y[0]), y1 = static_cast<float>(y[1]);
        const float y2 = static_cast<float>(y[2]), y3 = static_cast<float>(y[3]);
        return y1 + 0.5f * t * ((y2 - y0) + t * ((2.0f * y0 - 5.0f * y1 + 4.0f * y2 - y3) + t * (3.0f * (y1 - y2) + y3 - y0)));
    };
    std::int32_t mix_l = static_cast<std::int32_t>(catmull(core_hist_l_) * sfx_gain);
    std::int32_t mix_r = static_cast<std::int32_t>(catmull(core_hist_r_) * sfx_gain);

    // Mix queued XA-ADPCM stereo audio
    if (xa_queue_.size() >= 2u) {
        const std::int32_t xl = xa_queue_.front(); xa_queue_.pop_front();
        const std::int32_t xr = xa_queue_.front(); xa_queue_.pop_front();
        mix_l += static_cast<std::int32_t>(((xl * cd_vol_l) >> 15) * bgm_gain);
        mix_r += static_cast<std::int32_t>(((xr * cd_vol_r) >> 15) * bgm_gain);
    }

    mix_l = static_cast<std::int32_t>((static_cast<std::int64_t>(mix_l) * main_vol_l) >> 15);
    mix_r = static_cast<std::int32_t>((static_cast<std::int64_t>(mix_r) * main_vol_r) >> 15);
    out_l = soft_limit16(mix_l);
    out_r = soft_limit16(mix_r);
}

void Spu::tick(std::uint32_t cycles) {
    cycle_accum_ += cycles * kCyclesNum;
    while (cycle_accum_ >= kCyclesPer48kScaled) {
        cycle_accum_ -= kCyclesPer48kScaled;
        std::int16_t l = 0, r = 0;
        mix_output_48k(l, r);
        batch_pcm_.push_back(l);
        batch_pcm_.push_back(r);
        if (batch_pcm_.size() >= kAudioBatchFrames * 2u) {
            if (audio_cb_) {
                audio_cb_(batch_pcm_.data(), kAudioBatchFrames);
            }
            batch_pcm_.clear();
        }
    }
}

void Spu::decode_xa_sector(const std::uint8_t *raw2352) {
    if (!raw2352) return;
    const int file = static_cast<int>(raw2352[16]);
    const int channel = static_cast<int>(raw2352[17]);
    if (file != xa_last_file_ || channel != xa_last_channel_) {
        xa_s1_[0] = xa_s1_[1] = 0;
        xa_s2_[0] = xa_s2_[1] = 0;
        xa_last_lr_[0] = xa_last_lr_[1] = 0;
        xa_last_file_ = file;
        xa_last_channel_ = channel;
    }

    const std::uint8_t coding = raw2352[19];
    const bool stereo = (coding & 3u) == 1u;
    const bool rate_18900 = ((coding >> 2) & 3u) == 1u;
    const bool bits_8 = ((coding >> 4) & 3u) == 1u;

    const std::uint8_t *payload = raw2352 + 24;
    std::vector<std::int16_t> decoded_lr;
    decoded_lr.reserve(8064);

    // 18 sound groups per Mode 2 Form 2 XA sector (128 bytes each)
    const int num_blks = bits_8 ? 4 : 8;
    for (int sg = 0; sg < 18; ++sg) {
        const std::uint8_t *grp = payload + sg * 128;
        for (int blk = 0; blk < num_blks; ++blk) {
            const std::uint8_t hdr = grp[4 + blk];
            int shift = hdr & 0xFu;
            if (shift > 12) shift = 9;
            const int filter = std::min<int>(3, (hdr >> 4) & 3u);
            const std::int32_t f0 = kAdpcmPos[filter];
            const std::int32_t f1 = kAdpcmNeg[filter];
            const int ch = stereo ? (blk & 1) : 0;

            std::int16_t unit_pcm[28];
            for (int w = 0; w < 28; ++w) {
                std::int32_t sn = 0;
                if (bits_8) {
                    const std::int8_t sb = static_cast<std::int8_t>(grp[16 + w * 4 + blk]);
                    sn = (static_cast<std::int32_t>(sb) << 8) >> shift;
                } else {
                    const std::uint8_t b = grp[16 + w * 4 + (blk >> 1)];
                    const int nib = (blk & 1) ? (b >> 4) : (b & 0xFu);
                    sn = static_cast<std::int16_t>(nib << 12) >> shift;
                }
                const std::int32_t p = sn + ((xa_s1_[ch] * f0 + xa_s2_[ch] * f1 + 32) >> 6);
                const std::int16_t cl = clamp16(p);
                unit_pcm[w] = cl;
                xa_s2_[ch] = xa_s1_[ch];
                xa_s1_[ch] = cl;
            }

            if (!stereo) {
                for (int w = 0; w < 28; ++w) {
                    decoded_lr.push_back(unit_pcm[w]);
                    decoded_lr.push_back(unit_pcm[w]);
                }
            } else if ((blk & 1) == 0) {
                for (int w = 0; w < 28; ++w) {
                    decoded_lr.push_back(unit_pcm[w]);
                    decoded_lr.push_back(0);
                }
            } else {
                const std::size_t base = decoded_lr.size() - 56u;
                for (int w = 0; w < 28; ++w) {
                    decoded_lr[base + static_cast<std::size_t>(w) * 2u + 1u] = unit_pcm[w];
                }
            }
        }
    }

    // 4-tap Catmull-Rom cubic resample from 37,800 Hz (or 18,900 Hz) to 48,000 Hz stereo
    // for cleaner voice acting and CD soundtrack highs without linear aliasing.
    const int src_rate = rate_18900 ? 18900 : 37800;
    const std::size_t src_frames = decoded_lr.size() / 2u;
    if (src_frames == 0) return;
    const std::size_t dst_frames = (src_frames * kOutputRate) / static_cast<std::size_t>(src_rate);

    if (xa_queue_.size() > kOutputRate * 4u) {
        xa_queue_.erase(xa_queue_.begin(), xa_queue_.begin() + static_cast<std::ptrdiff_t>(dst_frames * 2u));
    }

    auto src_at = [&](std::int64_t idx, std::size_t ch) -> float {
        if (idx < 0) return static_cast<float>(xa_last_lr_[ch]);
        const std::size_t clamped = std::min<std::size_t>(static_cast<std::size_t>(idx), src_frames - 1u);
        return static_cast<float>(decoded_lr[clamped * 2u + ch]);
    };
    auto catmull = [](float y0, float y1, float y2, float y3, float t) -> std::int16_t {
        const float t2 = t * t;
        const float t3 = t2 * t;
        const float v = 0.5f * ((2.0f * y1) +
                                (-y0 + y2) * t +
                                (2.0f * y0 - 5.0f * y1 + 4.0f * y2 - y3) * t2 +
                                (-y0 + 3.0f * y1 - 3.0f * y2 + y3) * t3);
        return clamp16(static_cast<std::int32_t>(v + (v >= 0.0f ? 0.5f : -0.5f)));
    };

    for (std::size_t i = 0; i < dst_frames; ++i) {
        const std::uint64_t pos_fp = (static_cast<std::uint64_t>(i) * static_cast<std::uint64_t>(src_rate) << 12) / kOutputRate;
        const std::int64_t sidx = static_cast<std::int64_t>(pos_fp >> 12);
        const float t = static_cast<float>(pos_fp & 0xFFFu) * (1.0f / 4096.0f);
        xa_queue_.push_back(catmull(src_at(sidx - 2, 0), src_at(sidx - 1, 0), src_at(sidx, 0), src_at(sidx + 1, 0), t));
        xa_queue_.push_back(catmull(src_at(sidx - 2, 1), src_at(sidx - 1, 1), src_at(sidx, 1), src_at(sidx + 1, 1), t));
    }
    xa_last_lr_[0] = decoded_lr[(src_frames - 1u) * 2u + 0u];
    xa_last_lr_[1] = decoded_lr[(src_frames - 1u) * 2u + 1u];
}

std::uint16_t Spu::read_reg(std::uint32_t phys) {
    if (phys < 0x1F801C00u || phys >= 0x1F801E00u) return 0u;
    const std::uint32_t off = phys - 0x1F801C00u;

    if (off < 0x180u) {
        const int vidx = static_cast<int>(off >> 4);
        const std::uint32_t vreg = off & 0xFu;
        const Voice &v = voices[vidx];
        switch (vreg) {
        case 0x0Cu: return static_cast<std::uint16_t>(v.env_level);
        case 0x0Eu: return v.repeat_addr;
        default: return regs[off >> 1];
        }
    }

    switch (phys) {
    case 0x1F801D88u: return static_cast<std::uint16_t>(kon & 0xFFFFu);
    case 0x1F801D8Au: return static_cast<std::uint16_t>(kon >> 16);
    case 0x1F801D8Cu: return static_cast<std::uint16_t>(koff & 0xFFFFu);
    case 0x1F801D8Eu: return static_cast<std::uint16_t>(koff >> 16);
    case 0x1F801D9Cu: return static_cast<std::uint16_t>(endx & 0xFFFFu);
    case 0x1F801D9Eu: return static_cast<std::uint16_t>(endx >> 16);
    case 0x1F801DAAu: return spucnt;
    case 0x1F801DAEu:
        return static_cast<std::uint16_t>((spucnt & 0x3Fu) | (spustat & 0x0040u) | ((spucnt & 0x30u) ? 0x80u : 0u));
    default: return regs[off >> 1];
    }
}

void Spu::write_reg(std::uint32_t phys, std::uint16_t val) {
    if (phys < 0x1F801C00u || phys >= 0x1F801E00u) return;
    const std::uint32_t off = phys - 0x1F801C00u;
    regs[off >> 1] = val;

    if (off < 0x180u) {
        const int vidx = static_cast<int>(off >> 4);
        const std::uint32_t vreg = off & 0xFu;
        Voice &v = voices[vidx];
        switch (vreg) {
        case 0x00u: v.vol_l = decode_vol(val); break;
        case 0x02u: v.vol_r = decode_vol(val); break;
        case 0x04u: v.pitch = val; break;
        case 0x06u: v.start_addr = val; break;
        case 0x08u: v.adsr1 = val; break;
        case 0x0Au: v.adsr2 = val; break;
        case 0x0Cu: v.env_level = static_cast<std::int16_t>(val); break;
        case 0x0Eu: v.repeat_addr = val; v.repeat_written = true; break;
        }
        return;
    }

    switch (phys) {
    case 0x1F801D80u: main_vol_l = decode_vol(val); break;
    case 0x1F801D82u: main_vol_r = decode_vol(val); break;
    case 0x1F801D88u:
        kon = (kon & 0xFFFF0000u) | val;
        for (int i = 0; i < 16; ++i) { if (val & (1u << i)) key_on_voice(i); }
        break;
    case 0x1F801D8Au:
        kon = (kon & 0x0000FFFFu) | (static_cast<std::uint32_t>(val) << 16);
        for (int i = 0; i < 8; ++i) { if (val & (1u << i)) key_on_voice(16 + i); }
        break;
    case 0x1F801D8Cu:
        koff = (koff & 0xFFFF0000u) | val;
        for (int i = 0; i < 16; ++i) { if (val & (1u << i)) key_off_voice(i); }
        break;
    case 0x1F801D8Eu:
        koff = (koff & 0x0000FFFFu) | (static_cast<std::uint32_t>(val) << 16);
        for (int i = 0; i < 8; ++i) { if (val & (1u << i)) key_off_voice(16 + i); }
        break;
    case 0x1F801DA2u:  // ESA: writing it also moves the current reverb buffer address there
        reverb_addr_ = (static_cast<std::uint32_t>(val) << 3) & 0x7FFFEu;
        reverb_addr_valid_ = true;
        break;
    case 0x1F801DA4u: irq_addr = static_cast<std::uint32_t>(val) << 3; break;
    case 0x1F801DA6u: transfer_addr = (static_cast<std::uint32_t>(val) << 3) & kSpuRamMask; break;
    case 0x1F801DA8u: write_dma16(val); break;
    case 0x1F801DAAu:
        spucnt = val;
        if ((val & 0x0040u) == 0) {
            spustat &= ~0x0040u;  // Disabling IRQ9 acknowledges/clears SPUSTAT bit 6
        }
        break;
    case 0x1F801DB0u: cd_vol_l = static_cast<std::int16_t>(val); break;
    case 0x1F801DB2u: cd_vol_r = static_cast<std::int16_t>(val); break;
    default: break;
    }
}

void Spu::write_dma16(std::uint16_t val) {
    const std::uint32_t addr = transfer_addr & kSpuRamMask & ~1u;
    check_irq(addr);
    std::memcpy(ram.data() + addr, &val, 2);
    transfer_addr = (addr + 2u) & kSpuRamMask;
}

std::uint16_t Spu::read_dma16() {
    const std::uint32_t addr = transfer_addr & kSpuRamMask & ~1u;
    check_irq(addr);
    std::uint16_t val = 0;
    std::memcpy(&val, ram.data() + addr, 2);
    transfer_addr = (addr + 2u) & kSpuRamMask;
    return val;
}

}  // namespace psx
