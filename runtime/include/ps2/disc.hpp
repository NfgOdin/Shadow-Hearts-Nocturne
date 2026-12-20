#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ps2::disc {

inline constexpr std::uint32_t kSector = 2048;

struct Entry {
    std::uint32_t sector;
    std::uint32_t size;
    bool directory;
};

using Reader = std::function<std::size_t(std::uint64_t offset, void *out, std::size_t size)>;
using Probe = std::function<bool(std::uint64_t offset, std::size_t size)>;

bool open(const std::string &path);
bool open(const std::string &name, std::uint64_t size, Reader reader, Probe probe = {});
bool is_open();
void set_discs(const std::vector<std::string> &paths);
int disc_count();
int active_disc();
bool switch_disc(int index);
// Manual disc swap (from F1 Quick Menu): mounts `index` and pulses the simulated CDVD tray open/close state
// so any game/region (NTSC-U / PAL / NTSC-J) polling sceCdTrayReq / sceCdDiskReady sees the disc change cleanly.
bool switch_disc_manual(int index);
bool tray_open();
void tray_vblank_tick();
bool read(std::uint32_t sector, std::uint32_t count, void *out);
bool ready(std::uint32_t sector, std::uint32_t count);
std::optional<Entry> find(const std::string &path);  // layer 0's file system first, as cdvdman's sceCdSearchFile
std::optional<Entry> find(const std::string &path, int layer);  // sceCdLayerSearchFile: layer 1's entry when it has one
std::uint32_t layer1_start();
std::uint64_t sector_count();

// Fast SSD disc loading (on by default): reduces artificial PS2 DVD read/seek delays while preserving safe async callback timing.
bool fast_loading();
void set_fast_loading(bool on);
// True for a disc that must never read faster than a real drive, whatever set_fast_loading says. From the New World queues
// a whole area's archives into one 3 MB buffer and empties it while the disc reads. An archive that arrives when the buffer
// is full is kept as a null pointer, the game then reads its own code as a model and stops on a black screen.
bool needs_drive_speed();
// The time one sector takes at that speed: a 4x DVD drive, 5.5 MB/s.
inline constexpr std::uint32_t kDriveSectorUsec = 370;
std::uint64_t read_bytes_total();

// Read SYSTEM.CNF's BOOT2 file from the open ISO without extracting it. Returns its guest path and exact ELF bytes.
// Host allocation limits: 64 KiB for SYSTEM.CNF and 128 MiB for the ELF (including non-loadable/debug data).
// On failure outputs are cleared and why explains the problem.
bool read_boot_elf(std::string &program, std::vector<std::uint8_t> &elf, std::string &why);

}
