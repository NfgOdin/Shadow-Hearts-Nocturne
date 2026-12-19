// Written by NFG.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <iosfwd>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace psx {

class System;

// Virtual 4-Disc PS1 CD-ROM Controller (0x1F801800..0x1F801803).
// Serves Mode 2 Form 1 (2048 B), Mode 2 Form 2 / Real-Time RAW2352 (XA/STR),
// ISO9660 metadata (iso_meta.bin), and constant-byte FILL ranges directly from
// games/koudelka/disc_files/disc_manifest.tsv with zero ISO files needed.
class Cdrom {
public:
    enum class StorageKind : std::uint8_t {
        Meta = 0,
        Form1 = 1,
        Raw2352 = 2,
        Fill = 3,
    };

    struct Entry {
        std::uint32_t start_lba = 0;
        std::uint32_t end_lba = 0;      // exclusive
        std::uint32_t size_bytes = 0;
        StorageKind kind = StorageKind::Form1;
        std::uint8_t fill_byte = 0;
        std::string iso_path;
        std::string rel_path;           // relative to disc_files_root (or full override path)
        std::string resolved_path;      // pre-resolved host path (eliminates per-sector join_path)
        std::uint32_t cache_id = 0;     // stable non-zero file ID for O(1) RAM cache lookup
        bool is_mod_override = false;   // Layer 1a mod override (re-stamps MSF header to target LBA)
        bool is_realtime_av = false;    // Precomputed .STR / .MCF / .XA stream flag
    };

    struct DiscImage {
        int disc_num = 0;               // 1..4
        std::string disc_id;            // e.g. KOUDELKA_D1
        std::string boot_exe;           // e.g. SLUS_010.51, SLES_028.99, SLPS_024.60
        std::uint32_t total_sectors = 0;
        std::vector<Entry> entries;     // sorted by start_lba
        // A Layer 1a .STR/.XA override longer than its slot is placed past the disc end;
        // a Setloc anywhere inside the old slot is sent to the same offset in the new one.
        struct Redirect {
            std::uint32_t from_start = 0;
            std::uint32_t from_end = 0;  // exclusive
            std::uint32_t to_start = 0;
        };
        std::vector<Redirect> redirects;
    };

    using XaAudioCallback = std::function<void(const std::uint8_t *raw2352, std::uint8_t file, std::uint8_t channel)>;

    Cdrom();
    ~Cdrom();
    Cdrom(const Cdrom &) = delete;
    Cdrom &operator=(const Cdrom &) = delete;

    void reset();

    // Load unified disc_manifest.tsv (discs 1..4) from a virtual disc root directory.
    bool load_manifest(const std::string &disc_files_root, std::string *err_out = nullptr);

    // Load a synthetic in-memory disc (for unit tests).
    void clear_discs();
    void set_disc_root(const std::string &root);
    void add_disc(DiscImage disc);

    // Active disc (1-based: 1..4) and seamless 4-disc swap (simulates lid open -> close -> spinup).
    int active_disc() const noexcept { return active_disc_; }
    int disc_count() const noexcept { return static_cast<int>(discs_.size()); }
    std::string active_boot_exe() const;
    char active_region_letter() const noexcept;  // 'A' (NTSC-U), 'E' (PAL), 'I' (NTSC-J)
    bool set_active_disc_immediate(int disc_num);
    bool swap_disc(int disc_num);
    bool lid_open() const noexcept { return shell_open_cycles_ > 0; }

    // Direct sector read (2352 raw bytes or 2048 user bytes) for verification, DMA, or tests.
    bool read_sector_raw2352(int disc_num, std::uint32_t lba, std::uint8_t out[2352]) const;
    bool read_sector_user2048(int disc_num, std::uint32_t lba, std::uint8_t out[2048]) const;
    std::uint32_t disc_total_sectors(int disc_num) const;
    // Where a file sits on a disc, by its ISO path ("MENU/ITEMS/001.TX4", any case, ";1" and a leading "/" ignored).
    bool find_file(int disc_num, const std::string &iso_path, std::uint32_t &start_lba, std::uint32_t &size_bytes) const;

    // Register interface at 0x1F801800..0x1F801803.
    std::uint8_t read_reg(std::uint32_t offset);
    void write_reg(System &sys, std::uint32_t offset, std::uint8_t val);

    // DMA3 (CD-ROM -> RAM) word read.
    std::uint32_t read_dma32();
    bool data_ready() const noexcept { return data_pos_ < data_buf_.size(); }

    // Advance controller state machine by CPU cycles (fires IRQ2 via sys when responses/sectors arrive).
    void tick(System &sys, std::uint32_t cycles);

    // Optional XA-ADPCM audio callback (hooked by Milestone 3 SPU1/XA mixer).
    void set_xa_callback(XaAudioCallback cb) { xa_cb_ = std::move(cb); }

    // Wave D/4: Smart Fast-Loading (16x/24x CD data throughput for Form1 data while keeping exact 1x/2x cadence for XA, STR & MCF).
    void set_fast_loading(bool on) noexcept { fast_loading_ = on; }
    bool fast_loading() const noexcept { return fast_loading_; }
    void set_fast_load_divisor(std::uint32_t div) noexcept {
        fast_load_divisor_ = (div < 1u) ? 1u : (div > 24u ? 24u : div);
    }
    std::uint32_t fast_load_divisor() const noexcept { return fast_load_divisor_; }
    bool is_realtime_stream_active() const noexcept {
        return reading_ && (active_str_.active || (mode_ & 0x60u) != 0u || realtime_av_reading_);
    }
    bool is_fast_data_reading() const noexcept;
    // True when no command, seek, read, reply or disc swap is in flight. A save state does not hold the reply FIFOs or
    // pending IRQs, so a snapshot is only put back safely when this is true (Photo Mode free camera).
    bool idle_for_snapshot() const noexcept { return busy_reason() == nullptr; }
    // What keeps it from being idle, for the log ("reading", "IRQ queued", ...), or nullptr when idle.
    const char *busy_reason() const noexcept {
        if (reading_) return "reading";
        if (seeking_) return "seeking";
        if (setloc_pending_) return "setloc pending";
        if (playing_cdda_) return "playing CD audio";
        if (!irq_queue_.empty()) return "IRQ queued";
        if (!resp_fifo_.empty()) return "reply waiting";
        if (!param_fifo_.empty()) return "parameters waiting";
        if (data_pos_ < data_buf_.size()) return "sector data waiting";
        if (shell_open_cycles_ != 0 || pending_swap_disc_ != 0) return "disc swap";
        return nullptr;
    }
    std::uint64_t form1_sectors_delivered() const noexcept { return form1_sectors_delivered_; }
    std::size_t hot_cache_bytes() const noexcept { return hot_cache_bytes_; }
    std::size_t hot_cache_max_bytes() const noexcept { return kHotCacheMaxBytes; }
    std::size_t hot_cache_entries() const noexcept { return hot_cache_.size(); }
    std::uint64_t hot_cache_hits() const noexcept { return hot_cache_hits_; }
    std::uint64_t hot_cache_misses() const noexcept { return hot_cache_misses_; }
    std::uint64_t large_win_hits() const noexcept { return large_win_hits_; }
    std::uint64_t large_win_misses() const noexcept { return large_win_misses_; }
    std::uint64_t prefetch_hits() const noexcept { return prefetch_hits_; }

    // Active .STR video stream tracking (used by Layer 1c / HD MP4 video overrides in psx_main)
    struct ActiveStrStream {
        bool active = false;
        int disc_num = 0;
        std::string iso_path;
        std::uint32_t start_lba = 0;
        std::uint32_t cur_lba = 0;
        std::uint32_t total_sectors = 0;
        double elapsed_sec = 0.0;
    };
    const ActiveStrStream &active_str_stream() const noexcept { return active_str_; }
    void clear_active_str_stream() noexcept { active_str_ = {}; }

    // Where the drive stands in a movie or cutscene file (.STR, .MCF): the last sector it read, counted from the start of
    // the file. Also answers while the drive is paused between reads, so the caller decides when a stream is over.
    // Computed on the spot: no new members, because sizeof(Cdrom) is part of the game module layout check.
    struct StreamPosition {
        const std::string *iso_path = nullptr;  // owned by the disc table, nullptr = not in such a file
        std::uint32_t sector = 0;
        std::uint32_t total_sectors = 0;
        bool reading = false;
    };
    StreamPosition stream_position() const noexcept;

    void serialize_state(std::ostream &os) const;
    bool deserialize_state(std::istream &is);

    // BCD / MSF helpers (PS1 MSF has 00:02:00 = 150 sector pregap).
    static std::uint8_t to_bcd(std::uint32_t v) noexcept;
    static std::uint32_t from_bcd(std::uint8_t bcd) noexcept;
    static void lba_to_msf(std::uint32_t lba, std::uint8_t &m, std::uint8_t &s, std::uint8_t &f) noexcept;
    static std::uint32_t msf_to_lba(std::uint8_t m_bcd, std::uint8_t s_bcd, std::uint8_t f_bcd) noexcept;

private:
    struct PendingIrq {
        std::uint8_t type = 0;          // 1=INT1(data), 2=INT2(complete), 3=INT3(ack), 5=INT5(error)
        std::vector<std::uint8_t> resp;
        std::uint32_t delay_cycles = 0;
        bool is_sector = false;
        std::uint32_t sector_lba = 0;
        std::vector<std::uint8_t> sector_data;
    };

    const DiscImage *find_disc(int disc_num) const noexcept;
    std::uint32_t redirect_lba(std::uint32_t lba) const noexcept;
    bool is_fast_data_lba(std::uint32_t lba) const noexcept;
    std::uint32_t sector_period_cycles(std::uint32_t lba) const noexcept;
    std::uint32_t seek_delay_cycles() const noexcept;
    std::uint32_t head_travel_cycles(std::uint32_t from_lba, std::uint32_t to_lba) const noexcept;
    std::uint32_t cmd_ack_delay() const noexcept;
    std::uint8_t status_byte() const noexcept;
    void queue_irq(std::uint8_t type, std::initializer_list<std::uint8_t> resp, std::uint32_t delay_cycles);
    void finalize_disc_entries();
    void clear_file_caches();
    void execute_command(System &sys, std::uint8_t cmd);
    void deliver_sector(System &sys, std::uint32_t lba);
    void update_irq_line(System &sys);

    std::string root_dir_;
    std::vector<DiscImage> discs_;
    int active_disc_ = 1;
    int pending_swap_disc_ = 0;
    std::uint32_t shell_open_cycles_ = 0;

    // Hardware register state
    std::uint8_t index_ = 0;
    std::uint8_t irq_enable_ = 0x1Fu;
    std::uint8_t irq_flag_ = 0;
    std::uint8_t mode_ = 0;             // Setmode: bit7=2x speed, bit6=XA-ADPCM, bit5=sector size(2340), bit3=XA filter
    std::uint8_t filter_file_ = 0;
    std::uint8_t filter_channel_ = 0;
    bool muted_ = false;
    bool motor_on_ = true;
    bool reading_ = false;
    bool seeking_ = false;
    bool playing_cdda_ = false;
    bool shell_was_opened_ = false;

    std::uint32_t setloc_lba_ = 0;
    std::uint32_t cur_lba_ = 0;
    std::uint32_t read_start_lba_ = 0;
    bool setloc_pending_ = false;
    std::uint32_t read_timer_ = 0;

    std::deque<std::uint8_t> param_fifo_;
    std::deque<std::uint8_t> resp_fifo_;
    std::deque<PendingIrq> irq_queue_;

    // Current sector data buffer exposed to CPU/DMA3 when BFRD (0x80) is written to 0x1F801803.0
    std::array<std::uint8_t, 2352> last_raw_sector_ = {};
    std::vector<std::uint8_t> data_buf_;
    std::size_t data_pos_ = 0;
    bool bfrd_enabled_ = false;

    // Last sector header/subheader for GetlocL
    std::array<std::uint8_t, 8> last_loc_l_ = {};

    // Volume/XA mixing registers (Index 2/3)
    std::uint8_t vol_ll_ = 0x80, vol_lr_ = 0x00, vol_rl_ = 0x00, vol_rr_ = 0x80;
    bool fast_loading_ = false;
    std::uint32_t fast_load_divisor_ = 12u;
    bool realtime_av_reading_ = false;
    std::uint64_t form1_sectors_delivered_ = 0;

    // Wave 4: 64 MiB byte-budgeted O(1) LRU hot-file RAM cache (files <= 16 MiB) +
    // 4-slot sliding 256 KiB read-ahead window + async PrefetchWorker (files > 16 MiB).
    static constexpr std::size_t kHotCacheMaxBytes = 64u * 1024u * 1024u;
    static constexpr std::size_t kHotFileMaxBytes = 16u * 1024u * 1024u;
    struct HotCacheSlot {
        std::uint64_t last_tick = 0;
        std::list<std::uint32_t>::iterator lru_it;
        std::vector<std::uint8_t> bytes;
    };
    struct LargeWindowSlot {
        std::uint32_t cache_id = 0;
        std::uint64_t last_tick = 0;
        std::FILE *fp = nullptr;
        std::uint64_t win_offset = 0;
        std::size_t win_len = 0;
        std::vector<std::uint8_t> win_bytes;
    };
    struct PrefetchWorker;
    mutable std::uint64_t cache_tick_ = 0;
    mutable std::size_t hot_cache_bytes_ = 0;
    mutable std::uint64_t hot_cache_hits_ = 0;
    mutable std::uint64_t hot_cache_misses_ = 0;
    mutable std::uint64_t large_win_hits_ = 0;
    mutable std::uint64_t large_win_misses_ = 0;
    mutable std::uint64_t prefetch_hits_ = 0;
    mutable std::unordered_map<std::uint32_t, HotCacheSlot> hot_cache_;
    mutable std::list<std::uint32_t> hot_cache_lru_;
    mutable std::array<LargeWindowSlot, 4> large_cache_ = {};
    mutable std::unique_ptr<PrefetchWorker> prefetch_;

    XaAudioCallback xa_cb_;
    ActiveStrStream active_str_;

public:
    // What of the drive a save state leaves out: the FIFOs, queued IRQs and sector buffer, plus a disc swap under way.
    // The drive keeps reading during play (Koudelka streams music and MDT files nonstop), so a reply is nearly always
    // in flight. The Photo Mode free camera keeps one of these beside its in-memory save and puts both back together.
    struct Transient {
        std::deque<std::uint8_t> param_fifo;
        std::deque<std::uint8_t> resp_fifo;
        std::deque<PendingIrq> irq_queue;
        std::array<std::uint8_t, 2352> last_raw_sector = {};
        std::vector<std::uint8_t> data_buf;
        std::size_t data_pos = 0;
        bool bfrd_enabled = false;
        bool shell_was_opened = false;
        bool realtime_av_reading = false;
        int pending_swap_disc = 0;
        std::uint32_t shell_open_cycles = 0;
        ActiveStrStream active_str;
    };
    void save_transient(Transient &out) const {
        out.param_fifo = param_fifo_;
        out.resp_fifo = resp_fifo_;
        out.irq_queue = irq_queue_;
        out.last_raw_sector = last_raw_sector_;
        out.data_buf = data_buf_;
        out.data_pos = data_pos_;
        out.bfrd_enabled = bfrd_enabled_;
        out.shell_was_opened = shell_was_opened_;
        out.realtime_av_reading = realtime_av_reading_;
        out.pending_swap_disc = pending_swap_disc_;
        out.shell_open_cycles = shell_open_cycles_;
        out.active_str = active_str_;
    }
    // Call right after the matching save state was loaded (deserialize_state clears these).
    void restore_transient(const Transient &in) {
        param_fifo_ = in.param_fifo;
        resp_fifo_ = in.resp_fifo;
        irq_queue_ = in.irq_queue;
        last_raw_sector_ = in.last_raw_sector;
        data_buf_ = in.data_buf;
        data_pos_ = in.data_pos;
        bfrd_enabled_ = in.bfrd_enabled;
        shell_was_opened_ = in.shell_was_opened;
        realtime_av_reading_ = in.realtime_av_reading;
        pending_swap_disc_ = in.pending_swap_disc;
        shell_open_cycles_ = in.shell_open_cycles;
        active_str_ = in.active_str;
    }
};

}  // namespace psx
