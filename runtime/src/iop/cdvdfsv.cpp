#include "kernel.hpp"
#include "sif.hpp"

#include "ps2/disc.hpp"
#include "ps2/memory.hpp"

#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

namespace ps2::iop {
// libs.cpp: a guest size that reaches past the end of memory is said there (rate-limited).
void bad_span(const char *what, std::uint32_t address, std::uint64_t size, const char *outcome);
}

namespace ps2::iop::kernel {

namespace {

// A read the EE asks for is cut to the sectors that reach the end of the memory it goes to (the last one may be partial, as before),
// so a bad count does not ask the host for a buffer of up to 8 TB: up to the end of EE memory, or 2 MiB for the IOP (mirrored).
std::uint32_t ee_sectors(std::uint32_t dst, std::uint32_t count) {
    const std::uint32_t most = (ps2::kRamSize - (dst & (ps2::kRamSize - 1)) + disc::kSector - 1) / disc::kSector;
    if (count <= most) return count;
    bad_span("cdvdfsv read to EE", dst, std::uint64_t{count} * disc::kSector, "cut at the end of EE memory");
    return most;
}

std::uint32_t iop_sectors(std::uint32_t dst, std::uint32_t count) {
    constexpr std::uint32_t kMost = kRamSize / disc::kSector;
    if (count <= kMost) return count;
    bad_span("cdvdfsv read to IOP", dst, std::uint64_t{count} * disc::kSector, "cut to 2 MiB");
    return kMost;
}

// A name in EE memory, read byte by byte round the 32 MiB and at most `limit` long, so one without its 0 cannot run past g_ram.
std::string ee_text(std::uint32_t a, std::size_t limit) {
    std::string s;
    for (std::size_t i = 0; i < limit; ++i) {
        const char ch = static_cast<char>(ps2::g_ram[(a + i) & (ps2::kRamSize - 1)]);
        if (!ch) break;
        s += ch;
    }
    return s;
}

std::uint32_t ee32(std::uint32_t a) { return load<std::uint32_t>(ps2::g_ram + (a & (ps2::kRamSize - 1))); }
void set_ee32(std::uint32_t a, std::uint32_t v) { store<std::uint32_t>(ps2::g_ram + (a & (ps2::kRamSize - 1)), v); }

std::uint8_t bcd(int v) { return static_cast<std::uint8_t>(((v / 10) << 4) | (v % 10)); }

bool g_streaming = false;
std::uint32_t g_stream_pos = 0;
std::uint32_t g_sh2_pvd_polls = 0;
bool g_sh2_marker_found = false;
// The stream buffer the game set up with sceCdStInit (ps2sdk cdvdstm.c, command 5: the buffer's size in sectors and its number of banks);
// not part of a save state (0 after loading one: sceCdStStat then answers kStreamBufferDefault until the game sets the stream up again).
std::uint32_t g_stream_buffer = 0;
std::uint32_t g_stream_banks = 0;
constexpr std::uint32_t kStreamBufferDefault = 16;

// sceCdStStat of a full buffer. cdvdstm.c fills one bank after the other and never the bank the reader is in, so a full buffer holds all
// banks but one: (banks - 1) times the sectors of a bank.
std::uint32_t stream_full() {
    if (!g_stream_buffer) return kStreamBufferDefault;
    if (g_stream_banks < 2) return g_stream_buffer;
    return (g_stream_banks - 1) * (g_stream_buffer / g_stream_banks);
}

}

// Shadow Hearts: Covenant (NTSC-U): SSHSys::DiskChange (marker string at 0x00435000) sets state 3 at 0x0043FC68 and the
// wanted disc (0 or 1) at 0x0043FC70. In state 3 the game's disc thread waits for the tray to open and close and only then
// reads the new disc's PVD. Measured 2026-12-13 at the end of disc 1: it polls the status calls of server 0x80000593 for
// that and never reads sector 16 first, so swapping only on the PVD read left a black screen. Swapping as soon as either
// is asked starts the faked tray cycle (disc::switch_disc), so the game sees the tray open and close on the new disc.
bool cdvdfsv_follow_disc_change() {
    if (disc::disc_count() < 2 || std::memcmp(ps2::g_ram + 0x00435000u, "##SSHSys::DiskChange", 20) != 0) return false;
    if (ee32(0x0043FC68u) != 3u) return false;
    const std::uint32_t target = ee32(0x0043FC70u);
    if (target >= static_cast<std::uint32_t>(disc::disc_count()) || static_cast<int>(target) == disc::active_disc()) return false;
    return disc::switch_disc(static_cast<int>(target));
}

namespace {

std::uint64_t delay(std::uint32_t sectors) {
    if (disc::fast_loading())
        return usec_to_cycles(20) + static_cast<std::uint64_t>(sectors) * usec_to_cycles(2);
    return usec_to_cycles(400) + static_cast<std::uint64_t>(sectors) * usec_to_cycles(disc::needs_drive_speed() ? disc::kDriveSectorUsec : 200);
}

void read_to_ee(std::uint32_t sector, std::uint32_t count, std::uint32_t dst) {
    const std::uint32_t at = dst & (ps2::kRamSize - 1);
    const std::size_t total = static_cast<std::size_t>(count) * disc::kSector;
    const std::size_t writable = std::min<std::size_t>(total, ps2::kRamSize - at);
    if (total <= ps2::kRamSize - at) {
        disc::read(sector, count, ps2::g_ram + at);
    } else {
        static std::vector<std::uint8_t> scratch;
        scratch.resize(total);
        disc::read(sector, count, scratch.data());
        std::memcpy(ps2::g_ram + at, scratch.data(), writable);
    }
    ps2::watch_span(at, static_cast<std::uint32_t>(writable), "cdvd:read");
}

}

void install_cdvdfsv() {
    g_streaming = false;
    g_stream_pos = 0;
    g_stream_buffer = 0;
    g_stream_banks = 0;
    g_sh2_pvd_polls = 0;
    g_sh2_marker_found = false;
    register_job(kJobFsvRead, [](const Job &j) {
        if (g_trace_hle) std::fprintf(stderr, "[cdvdfsv] stream write lsn %u count %u to 0x%08X\n", j.a, j.b, j.c);
        if (!disc::ready(j.a, j.b)) {
            schedule(now() + usec_to_cycles(1000), j);
            return;
        }
        read_to_ee(j.a, j.b, j.c);
        sif::complete_call(0x80000595u);
    });
    register_job(kJobFsvComplete, [](const Job &) { sif::complete_call(0x80000595u); });
    register_job(kJobFsvIopRead, [](const Job &j) {
        if (!disc::ready(j.a, j.b)) {
            schedule(now() + usec_to_cycles(1000), j);
            return;
        }
        const std::size_t bytes = static_cast<std::size_t>(j.b) * disc::kSector;
        static std::vector<std::uint8_t> iop_scratch;
        iop_scratch.resize(bytes);
        disc::read(j.a, j.b, iop_scratch.data());
        if (g_watch_lo != g_watch_hi) {
            for (std::size_t i = 0; i < bytes; ++i) write8(j.c + static_cast<std::uint32_t>(i), iop_scratch[i]);
        } else {
            std::uint32_t off = phys(j.c) & (kRamSize - 1u);
            std::size_t rem = bytes;
            const std::uint8_t *src = iop_scratch.data();
            while (rem > 0) {
                const std::size_t chunk = std::min<std::size_t>(rem, kRamSize - off);
                std::memcpy(g_ram + off, src, chunk);
                src += chunk;
                rem -= chunk;
                off = 0u;
            }
        }
        sif::complete_call(0x80000595u);
    });
    sif::register_hle_server(0x80000592u, [](std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t ret, std::uint32_t ret_size) {
        if (ret_size >= 16) set_ee32(ret + 12, 0xFF);
        return true;
    });
    sif::register_hle_server(0x80000593u, [](std::uint32_t method, std::uint32_t args, std::uint32_t, std::uint32_t ret, std::uint32_t ret_size) {
        cdvdfsv_follow_disc_change();
        switch (method) {
        case 0x01: {
            // in Japan time (UTC+9) as the console's clock chip keeps it, the whole date shifted (cdvd.cpp write_clock)
            const std::time_t t = static_cast<std::time_t>(rtc_seconds() + 9 * 3600);
            std::tm tm{};
#ifdef _WIN32
            if (gmtime_s(&tm, &t) != 0) tm = {};
#else
            if (!gmtime_r(&t, &tm)) tm = {};
#endif
            set_ee32(ret, 1);
            const std::uint8_t clock_bytes[8] = {
                0,
                bcd(tm.tm_sec),
                bcd(tm.tm_min),
                bcd(tm.tm_hour),
                0,
                bcd(tm.tm_mday),
                bcd(tm.tm_mon + 1),
                bcd(tm.tm_year % 100),
            };
            for (std::uint32_t i = 0; i < 8u; ++i)
                ps2::g_ram[(ret + 4u + i) & (ps2::kRamSize - 1u)] = clock_bytes[i];
            break;
        }
        case 0x03: set_ee32(ret, disc::tray_open() ? 0x00u : 0x14u); break;
        case 0x04: set_ee32(ret, 0); break;
        case 0x05: set_ee32(ret, 1); set_ee32(ret + 4, disc::tray_open() ? 1u : 0u); break;
        case 0x0C: set_ee32(ret, disc::tray_open() ? 0x01u : (g_streaming ? 0x12u : 0x0Au)); break;
        case 0x16: set_ee32(ret, 1); break;
        case 0x22: set_ee32(ret, 1); break;
        case 0x27:
            set_ee32(ret, 1);
            set_ee32(ret + 4, disc::layer1_start() ? 1u : 0u);
            if (ret_size >= 12) set_ee32(ret + 8, disc::layer1_start());
            break;
        default:
            std::fprintf(stderr, "[cdvdfsv] S command 0x%X\n", method);
            set_ee32(ret, 1);
            break;
        }
        (void)args;
        return true;
    });
    sif::register_hle_server(0x80000595u, [](std::uint32_t method, std::uint32_t args, std::uint32_t, std::uint32_t ret, std::uint32_t ret_size) {
        const std::uint32_t sector = ee32(args), dst = ee32(args + 8);
        std::uint32_t count = ee32(args + 4);
        if (g_trace_hle) std::fprintf(stderr, "[cdvdfsv] N 0x%X sector %u count %u to 0x%08X\n", method, sector, count, dst);
        switch (method) {
        case 0x01:
            if (ret_size >= 4) set_ee32(ret, 0);
            // Shadow Hearts: Covenant seamless multi-disc auto-swap:
            // 1. NTSC-U (SLUS-21041 / SLUS-21044) exact fast path: SSHSys::DiskChange writes state=3 to
            //    gp-32136 (0x0043FC68) and target disc index (0/1) to gp-32128 (0x0043FC70), then reads PVD sector 16.
            // 2. PAL (SLES-82030 / SLES-82031) or relocated fan-translation ELFs: byte-aligned scan of EE RAM for
            //    "##SSHSys::DiskChange"; if the game rejects the current disc's PVD and polls sector 16 again
            //    consecutively, toggle to the next disc automatically.
            {
                if (sector == 16u && count == 1u && disc::disc_count() > 1) {
                    if (std::memcmp(ps2::g_ram + 0x00435000u, "##SSHSys::DiskChange", 20) == 0) {
                        cdvdfsv_follow_disc_change();
                    } else {
                        if (!g_sh2_marker_found) {
                            constexpr const char kSig[] = "##SSHSys::DiskChange";
                            constexpr std::size_t kSigLen = 20;
                            constexpr std::size_t kScanStart = 0x00100000u;
                            constexpr std::size_t kScanEnd = 0x00800000u;
                            const std::uint8_t *cur = ps2::g_ram + kScanStart;
                            const std::uint8_t *end = ps2::g_ram + kScanEnd;
                            while (cur + kSigLen <= end) {
                                const auto *hit = static_cast<const std::uint8_t *>(
                                    std::memchr(cur, '#', static_cast<std::size_t>(end - cur)));
                                if (!hit || hit + kSigLen > end) break;
                                if (std::memcmp(hit, kSig, kSigLen) == 0) {
                                    g_sh2_marker_found = true;
                                    break;
                                }
                                cur = hit + 1;
                            }
                        }
                        if (g_sh2_marker_found) {
                            ++g_sh2_pvd_polls;
                            if (g_sh2_pvd_polls >= 2u) {
                                const int next_disc = (disc::active_disc() + 1) % disc::disc_count();
                                disc::switch_disc(next_disc);
                                g_sh2_pvd_polls = 0;
                            }
                        }
                    }
                } else if (sector != 16u) {
                    g_sh2_pvd_polls = 0;
                }
            }
            count = ee_sectors(dst, count);
            disc::ready(sector, count);
            schedule(now() + delay(count), Job{kJobFsvRead, sector, count, dst});
            return false;
        case 0x04: set_ee32(ret, 1); return true;
        case 0x05: return true;
        case 0x08:
            schedule(now() + delay(0), Job{kJobFsvComplete});
            return false;
        case 0x09: {
            const std::uint32_t cmd = ee32(args + 12);
            if (g_trace_hle) std::fprintf(stderr, "[cdvdfsv] stream cmd %u (pos %u)\n", cmd, g_stream_pos);
            switch (cmd) {
            case 1: g_stream_pos = sector; g_streaming = true; set_ee32(ret, 1); return true;
            case 2: {
                count = ee_sectors(dst, count);
                const std::uint32_t pos = g_stream_pos;
                g_stream_pos += count;
                set_ee32(ret, count);
                disc::ready(pos, count);
                schedule(now() + delay(count), Job{kJobFsvRead, pos, count, dst});
                return false;
            }
            case 3: g_streaming = false; set_ee32(ret, 1); return true;
            case 4: case 9: g_stream_pos = sector; set_ee32(ret, 1); return true;
            case 5: g_stream_buffer = sector; g_stream_banks = count; set_ee32(ret, 1); return true;
            // sceCdStStat: how many sectors the stream buffer holds now (ps2sdk cdvdstm.c, command 6: the filled banks times the sectors
            // per bank). The disc is always ahead here, so a started stream has its buffer full, a stopped one nothing.
            // This used to answer the lbn field of the call, which is 0, so a game waiting for data in the buffer waited for ever.
            case 6: set_ee32(ret, g_streaming ? stream_full() : 0u); return true;
            default: set_ee32(ret, 1); return true;
            }
        }
        case 0x0D:
            if (ret_size >= 4) set_ee32(ret, 0);
            count = iop_sectors(dst, count);
            disc::ready(sector, count);
            schedule(now() + delay(count), Job{kJobFsvIopRead, sector, count, dst});
            return false;
        case 0x0E: set_ee32(ret, 2); return true;
        default:
            std::fprintf(stderr, "[cdvdfsv] N command 0x%X\n", method);
            set_ee32(ret, 1);
            return true;
        }
    });
    sif::register_hle_server(0x80000596u, [](std::uint32_t method, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
        return method != 0x01;
    });
    sif::register_hle_server(0x80000597u, [](std::uint32_t, std::uint32_t args, std::uint32_t size, std::uint32_t ret, std::uint32_t) {
        const std::uint32_t offset = size == 0x124 ? 0x20u : 0x24u;
        const std::string path = ee_text((args & (ps2::kRamSize - 1)) + offset, 1024);
        // The 0x12C packet (ps2sdk libcdvd-rpc.h cdvdfsv_rpc4_sz12c_inpacket_t: file, attributes, path, EE address, layer) is
        // sceCdLayerSearchFile; the newer EE library's sceCdSearchFile sends it too, with layer 0. The smaller packets have no layer.
        const int layer = size == 0x12C ? static_cast<int>(ee32(args + 0x128)) : 0;
        const auto entry = disc::find(path, layer);
        if (entry) {
            set_ee32(args, entry->sector);
            set_ee32(args + 4, entry->size);
        }
        std::fprintf(stderr, "[cdvdfsv] search %s%s -> %s\n", path.c_str(), layer ? " (layer 1)" : "", entry ? "found" : "missing");
        set_ee32(ret, entry ? 1u : 0u);
        return true;
    });
    const auto ready = [](std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t ret, std::uint32_t) {
        set_ee32(ret, 2);
        return true;
    };
    sif::register_hle_server(0x8000059Au, ready);
    sif::register_hle_server(0x8000059Cu, ready);
}

}

namespace ps2::iop::kernel {

void cdvdfsv_state(ps2::state::Stream &s) {
    s.tag("cdvdfsv");
    s.pod(g_streaming);
    s.pod(g_stream_pos);
    if (s.loading()) {
        g_sh2_pvd_polls = 0;
        g_sh2_marker_found = false;
    }
    if (s.version() >= 11) {
        std::int32_t active = disc::active_disc();
        s.pod(active);
        if (s.loading() && active >= 0 && active < disc::disc_count() && active != disc::active_disc()) {
            disc::switch_disc(active);
        }
        return;
    }
    if (s.loading() && disc::disc_count() > 1 &&
        std::memcmp(ps2::g_ram + 0x00435000u, "##SSHSys::DiskChange", 20) == 0) {
        const std::uint32_t saved_disc = ee32(0x0043FC70u);
        if (saved_disc < static_cast<std::uint32_t>(disc::disc_count()) &&
            static_cast<int>(saved_disc) != disc::active_disc()) {
            disc::switch_disc(static_cast<int>(saved_disc));
        }
    }
}

}
