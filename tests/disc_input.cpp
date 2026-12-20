// No game data: damaged or crafted input from a disc image must be refused cleanly, never crash, over-read, allocate gigabytes
// or loop for ever. Covers the ISO 9660 directory walk (disc.cpp), reading a whole file from the disc (iop/cdvd.cpp), the IOP
// module loader (iop/kernel.cpp) and the boot ELF loader (system.cpp), each with tiny hand-made images, plus one valid image of
// each kind that must still load as before. Build: ninja ps2discinputtest, run build/.../ps2discinputtest (prints
// "disc input: 0 failed").
#include "eerecomp_gen.hpp"
#include "elf.hpp"
#include "iop/iop.hpp"
#include "iop/kernel.hpp"
#include "ps2/disc.hpp"
#include "ps2/disc_bundle.hpp"
#include "ps2/disc_patches.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace ps2::iop::kernel {
std::vector<std::uint8_t> read_disc_file(const std::string &path);
}

namespace {
namespace disc = ps2::disc;
namespace iop = ps2::iop;

int failed = 0, checks = 0;
void check(bool ok, const char *message) {
    ++checks;
    if (!ok) { ++failed; std::fprintf(stderr, "FAIL: %s\n", message); }
}

template <typename T> void put(std::vector<std::uint8_t> &v, std::size_t at, T value) { std::memcpy(v.data() + at, &value, sizeof value); }

// ---- ISO 9660 (ECMA-119): a primary volume descriptor at sector 16, directory records of 33 bytes plus the name ----

constexpr std::uint32_t kSectors = 64;

std::vector<std::uint8_t> image(std::uint32_t root_lba, std::uint32_t root_size) {
    std::vector<std::uint8_t> img(kSectors * disc::kSector);
    std::uint8_t *pvd = img.data() + 16 * disc::kSector;
    std::memcpy(pvd, "\x01" "CD001\x01", 7);
    std::memcpy(pvd + 80, &kSectors, 4);          // volume space size: no second layer to look for
    std::memcpy(pvd + 156 + 2, &root_lba, 4);     // the root directory record: extent ...
    std::memcpy(pvd + 156 + 10, &root_size, 4);   // ... and data length
    return img;
}

// Writes one directory record at byte `at` and returns the offset after it.
std::size_t record(std::vector<std::uint8_t> &img, std::size_t at, std::uint32_t lba, std::uint32_t size, bool dir, const std::string &name,
                   int length_override = -1) {
    const std::size_t length = (33 + name.size() + 1) & ~std::size_t{1};
    img[at] = static_cast<std::uint8_t>(length_override >= 0 ? length_override : length);
    put(img, at + 2, lba);
    put(img, at + 10, size);
    img[at + 25] = dir ? 2 : 0;
    img[at + 32] = static_cast<std::uint8_t>(name.size());
    std::memcpy(img.data() + at + 33, name.data(), name.size());
    return at + length;
}

std::size_t dots(std::vector<std::uint8_t> &img, std::size_t at, std::uint32_t self, std::uint32_t parent) {
    at = record(img, at, self, disc::kSector, true, std::string(1, '\0'));
    return record(img, at, parent, disc::kSector, true, std::string(1, '\1'));
}

void open_image(const std::vector<std::uint8_t> &img, const char *name) {
    disc::open(name, img.size(), [&img](std::uint64_t offset, void *out, std::size_t bytes) -> std::size_t {
        if (offset >= img.size()) return 0;
        const std::size_t n = std::min<std::size_t>(bytes, img.size() - offset);
        std::memcpy(out, img.data() + offset, n);
        return n;
    });
}

// From the New World hangs on a black screen when the disc outruns its loading buffer, so the fast setting must not reach it.
void drive_speed_tests() {
    const auto with_boot = [](const char *boot) {
        auto img = image(20, disc::kSector);
        const std::size_t at = dots(img, 20 * disc::kSector, 20, 20);
        record(img, at, 30, 100, false, boot);
        open_image(img, "speed.iso");
    };
    const bool before = disc::fast_loading();
    disc::set_fast_loading(true);
    for (const char *boot : {"SLUS_213.26;1", "SLES_547.11;1", "SLPM_660.70;1", "SLPM_660.71;1"}) {
        with_boot(boot);
        check(disc::needs_drive_speed() && !disc::fast_loading(), "drive speed: From the New World never loads fast");
    }
    with_boot("SLUS_210.41;1");
    check(!disc::needs_drive_speed() && disc::fast_loading(), "drive speed: the next disc loads fast again");
    disc::set_fast_loading(before);
}

void disc_tests() {
    const std::size_t S = disc::kSector;
    {   // a valid image: a file in the root and one in a sub-directory
        auto img = image(20, S);
        std::size_t at = dots(img, 20 * S, 20, 20);
        at = record(img, at, 30, 100, false, "SYSTEM.CNF;1");
        record(img, at, 21, S, true, "DATA");
        at = dots(img, 21 * S, 21, 20);
        record(img, at, 31, 5000, false, "A.BIN;1");
        std::memcpy(img.data() + 30 * S, "BOOT2 = cdrom0:\\X;1", 19);
        open_image(img, "valid.iso");
        const auto cnf = disc::find("cdrom0:\\SYSTEM.CNF;1");
        check(cnf && cnf->sector == 30 && cnf->size == 100 && !cnf->directory, "valid image: SYSTEM.CNF is found");
        const auto a = disc::find("cdrom0:\\DATA\\A.BIN;1");
        check(a && a->sector == 31 && a->size == 5000, "valid image: a file in a sub-directory is found");
        const auto data = iop::kernel::read_disc_file("cdrom0:\\SYSTEM.CNF;1");
        check(data.size() == 100 && std::memcmp(data.data(), "BOOT2", 5) == 0, "valid image: a whole file reads back");
    }
    {   // directories that point back at the root: 40 of them, which used to be followed 40^16 times
        auto img = image(20, S);
        std::size_t at = dots(img, 20 * S, 20, 20);
        for (int i = 0; i < 40; ++i) {
            char name[8];
            std::snprintf(name, sizeof name, "D%02d", i);
            at = record(img, at, 20, S, true, name);
        }
        const auto started = std::chrono::steady_clock::now();
        open_image(img, "loop.iso");
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        check(s < 5.0, "looping directories: indexing ends at once");
        check(disc::find("D00").has_value() && disc::find("D39").has_value(), "looping directories: the entries themselves are indexed");
    }
    {   // the last record of the directory says it is longer than what is left of the directory's sector
        auto img = image(20, S);
        std::size_t at = dots(img, 20 * S, 20, 20);
        at = record(img, at, 30, 10, false, "GOOD.BIN;1");
        while (at < S * 21 - 120) at = record(img, at, 31, 10, false, "F");  // fill the sector with small records (a zero length skips to the next sector)
        record(img, at, 31, 10, false, "BAD", 200);                          // less than 120 bytes before the end, says 200 bytes
        open_image(img, "long-record.iso");
        check(disc::find("GOOD.BIN").has_value(), "record past the end: the records before it are indexed");
        check(!disc::find("BAD").has_value(), "record past the end: it is refused");
    }
    {   // a record whose name length runs past its own length (and past the buffer)
        auto img = image(20, S);
        std::size_t at = dots(img, 20 * S, 20, 20);
        at = record(img, at, 30, 10, false, "GOOD.BIN;1");
        while (at < S * 21 - 68) at = record(img, at, 31, 10, false, "F");
        const std::size_t bad = at;
        record(img, bad, 31, 10, false, "B");
        img[bad] = 34;
        img[bad + 32] = 200;
        open_image(img, "long-name.iso");
        check(disc::find("GOOD.BIN").has_value(), "name past the record: the records before it are indexed");
        check(disc::find("GOOD.BIN") && disc::find("B") == std::nullopt, "name past the record: it is refused");
    }
    {   // a root directory of almost 4 GiB: the sector count used to wrap to 0, then the walk read past an empty buffer
        auto img = image(20, 0xFFFFF900u);
        dots(img, 20 * S, 20, 20);
        open_image(img, "huge-dir.iso");
        check(true, "huge directory: no crash");
    }
    {   // a sub-directory of 1 GiB: refused instead of allocated
        auto img = image(20, S);
        std::size_t at = dots(img, 20 * S, 20, 20);
        at = record(img, at, 21, 0x40000000u, true, "BIG");
        record(img, at, 30, 10, false, "AFTER.BIN;1");
        open_image(img, "big-dir.iso");
        check(disc::find("AFTER.BIN").has_value(), "big sub-directory: the walk goes on after it");
    }
    {   // a file of 4 GiB - 1: the size used to wrap, then the vector was grown to 4 GiB
        auto img = image(20, S);
        std::size_t at = dots(img, 20 * S, 20, 20);
        record(img, at, 30, 0xFFFFFFFFu, false, "HUGE.IRX;1");
        open_image(img, "huge-file.iso");
        check(disc::find("HUGE.IRX").has_value(), "huge file: it is in the index");
        check(iop::kernel::read_disc_file("cdrom0:\\HUGE.IRX;1").empty(), "huge file: reading it whole is refused");
    }
}

// ---- IOP modules (IRX): an ELF with an iopmod program header (type 0x70000080) and one PT_LOAD ----

struct Irx {
    std::uint32_t phoff = 52, iopmod_off = 0x80, load_off = 0x100, filesz = 0x200, memsz = 0x200;
    std::uint32_t text = 0x200, data = 0, bss = 0;
    std::uint32_t shoff = 0, rel_off = 0, rel_size = 0;
    std::uint16_t shnum = 0;
};

std::vector<std::uint8_t> irx(const Irx &m) {
    std::vector<std::uint8_t> elf(0x400);
    std::memcpy(elf.data(), "\177ELF\1\1\1", 7);
    put(elf, 16, std::uint16_t{0xFF80}); put(elf, 18, std::uint16_t{8}); put(elf, 20, 1u);
    put(elf, 28, m.phoff); put(elf, 32, m.shoff); put(elf, 40, std::uint16_t{52}); put(elf, 42, std::uint16_t{32});
    put(elf, 44, std::uint16_t{2}); put(elf, 46, std::uint16_t{40}); put(elf, 48, m.shnum);
    put(elf, 52, 0x70000080u); put(elf, 56, m.iopmod_off);
    put(elf, 84, 1u); put(elf, 88, m.load_off); put(elf, 100, m.filesz); put(elf, 104, m.memsz);
    put(elf, 0x84, 0x1E0u);  // the iopmod record: entry, gp, text, data, bss sizes
    put(elf, 0x8C, m.text); put(elf, 0x90, m.data); put(elf, 0x94, m.bss);
    put(elf, 0x100 + 0x1E0, 0x03E00008u);  // jr ra
    if (m.shnum) { put(elf, 0x300 + 4, 9u); put(elf, 0x300 + 16, m.rel_off); put(elf, 0x300 + 20, m.rel_size); }
    return elf;
}

void irx_tests() {
    iop::reset();
    check(iop::load_module_buffer(irx({}), "valid.irx", "") >= 0, "valid module: loads");
    {
        Irx m; m.shoff = 0x300; m.shnum = 1; m.rel_off = 0x380; m.rel_size = 8;
        check(iop::load_module_buffer(irx(m), "valid-rel.irx", "") >= 0, "valid module with a relocation table: loads");
    }
    const auto refused = [](const Irx &m, const char *message) { check(iop::load_module_buffer(irx(m), "bad.irx", "") == -1, message); };
    { Irx m; m.phoff = 0xFFFFFF00u; refused(m, "program headers past the end: refused"); }
    { Irx m; m.iopmod_off = 0xFFFFFFF0u; refused(m, "iopmod record past the end: refused"); }
    { Irx m; m.memsz = 0x10; m.text = 0x10; refused(m, "file size larger than the module's memory: refused"); }
    { Irx m; m.filesz = 0x10000; m.memsz = 0x10000; m.text = 0x10000; refused(m, "contents past the end of the file: refused"); }
    { Irx m; m.load_off = 0xFFFFFF00u; refused(m, "contents offset past the end: refused"); }
    { Irx m; m.text = 0xFFFFFFC0u; refused(m, "sizes that wrap round 4 GiB: refused"); }
    { Irx m; m.text = 0x00300000u; refused(m, "a module larger than IOP memory: refused"); }
    { Irx m; m.shoff = 0xFFFFFF00u; m.shnum = 1; refused(m, "section headers past the end: refused"); }
    { Irx m; m.shoff = 0x300; m.shnum = 1; m.rel_off = 0x7FFFFFF0u; m.rel_size = 0x80; refused(m, "relocation table past the end: refused"); }
    { Irx m; m.shoff = 0x300; m.shnum = 1; m.rel_off = 0x380; m.rel_size = 0xFFFFFFF8u; refused(m, "relocation table too long: refused"); }
    check(iop::load_module_buffer(irx({}), "valid-again.irx", "") >= 0, "valid module after the refused ones: loads");
}

// ---- booting directly from SYSTEM.CNF in an ISO ----

struct BootDisc {
    std::vector<std::uint8_t> bytes;
    std::size_t cnf_record, elf_record;
};

BootDisc boot_disc(const std::string &cnf) {
    BootDisc out{image(20, disc::kSector), 0, 0};
    auto at = dots(out.bytes, 20 * disc::kSector, 20, 20);
    out.cnf_record = at;
    at = record(out.bytes, at, 30, static_cast<std::uint32_t>(cnf.size()), false, "SYSTEM.CNF;1");
    out.elf_record = at;
    record(out.bytes, at, 31, 53, false, "BOOT.ELF;1");
    std::memcpy(out.bytes.data() + 30 * disc::kSector, cnf.data(), cnf.size());
    std::memcpy(out.bytes.data() + 31 * disc::kSector, "\177ELF\1\1\1", 7);
    return out;
}

void boot_disc_tests() {
    const std::string cnf = "BOOT2 = cdrom0:\\BOOT.ELF;1\r\nVER = 1.00\r\n";
    auto valid = boot_disc(cnf);
    open_image(valid.bytes, "boot.iso");
    std::string program, why;
    std::vector<std::uint8_t> elf;
    check(disc::read_boot_elf(program, elf, why) && program == "cdrom0:\\BOOT.ELF;1" && elf.size() == 53 && why.empty(),
          "ISO boot: BOOT2 path and exact ELF bytes, excluding sector padding");
    auto padded = boot_disc(std::string("\xEF\xBB\xBF\tboot2\t=\tcdrom0:\\BOOT.ELF;1 \n") + '\0' + "trailing padding");
    open_image(padded.bytes, "padded-cnf.iso");
    check(disc::read_boot_elf(program, elf, why) && elf.size() == 53, "ISO boot: BOM, mixed case, tabs, LF and NUL padding");
    auto relative = boot_disc("BOOT2 = BOOT.ELF;1\n");
    open_image(relative.bytes, "relative-boot.iso");
    check(disc::read_boot_elf(program, elf, why) && program == "cdrom0:\\BOOT.ELF;1",
          "ISO boot: relative BOOT2 becomes a guest disc path without duplicating ;1");
    const auto refuse = [&](BootDisc &bad, const char *what) {
        open_image(bad.bytes, "bad-boot.iso");
        program = "stale";
        elf.assign(4, 0xFF);
        check(!disc::read_boot_elf(program, elf, why) && program.empty() && elf.empty() && !why.empty(), what);
    };
    { auto bad = valid; bad.bytes[bad.cnf_record + 33] = 'X'; refuse(bad, "ISO boot: missing SYSTEM.CNF"); }
    { auto bad = valid; bad.bytes[bad.cnf_record + 25] = 2; refuse(bad, "ISO boot: SYSTEM.CNF is a directory"); }
    { auto bad = boot_disc("BOOT = cdrom0:\\BOOT.ELF;1\n"); refuse(bad, "ISO boot: missing BOOT2"); }
    { auto bad = boot_disc("BOOT2 = \t\r\n"); refuse(bad, "ISO boot: empty BOOT2"); }
    { auto bad = boot_disc("BOOT2 = host:BOOT.ELF\n"); refuse(bad, "ISO boot: host path is not opened"); }
    { auto bad = valid; bad.bytes[bad.elf_record + 33] = 'X'; refuse(bad, "ISO boot: missing boot program"); }
    { auto bad = valid; bad.bytes[bad.elf_record + 25] = 2; refuse(bad, "ISO boot: boot program is a directory"); }
    { auto bad = valid; bad.bytes[31 * disc::kSector] = 0; refuse(bad, "ISO boot: invalid ELF magic"); }
    { auto bad = valid; put(bad.bytes, bad.elf_record + 10, 51u); refuse(bad, "ISO boot: truncated ELF header"); }
    { auto bad = valid; put(bad.bytes, bad.cnf_record + 10, 65537u); refuse(bad, "ISO boot: configuration allocation is bounded"); }
    { auto bad = valid; put(bad.bytes, bad.elf_record + 10, 0xFFFFFFFFu); refuse(bad, "ISO boot: ELF allocation is bounded"); }
    { auto bad = valid; put(bad.bytes, bad.elf_record + 2, 0xFFFFFFFFu); refuse(bad, "ISO boot: ELF extent outside the image"); }
    disc::open("short-boot.iso", valid.bytes.size(), [&valid](std::uint64_t offset, void *out, std::size_t bytes) -> std::size_t {
        if (offset >= valid.bytes.size()) return 0;
        auto count = std::min<std::size_t>(bytes, valid.bytes.size() - offset);
        if (offset == 31 * disc::kSector && count) --count;
        std::memcpy(out, valid.bytes.data() + offset, count);
        return count;
    });
    check(!disc::read_boot_elf(program, elf, why) && why.find("short read") != std::string::npos,
          "ISO boot: a positive but short reader result is refused");
    auto nested = image(20, disc::kSector);
    const std::string nested_cnf = "BOOT2=cdrom0:\\DIR\\BOOT.ELF;1\n";
    auto at = dots(nested, 20 * disc::kSector, 20, 20);
    at = record(nested, at, 30, static_cast<std::uint32_t>(nested_cnf.size()), false, "SYSTEM.CNF;1");
    record(nested, at, 21, disc::kSector, true, "DIR");
    at = dots(nested, 21 * disc::kSector, 21, 20);
    record(nested, at, 31, 53, false, "BOOT.ELF;1");
    std::memcpy(nested.data() + 30 * disc::kSector, nested_cnf.data(), nested_cnf.size());
    std::memcpy(nested.data() + 31 * disc::kSector, "\177ELF\1\1\1", 7);
    open_image(nested, "nested-boot.iso");
    check(disc::read_boot_elf(program, elf, why) && program == "cdrom0:\\DIR\\BOOT.ELF;1", "ISO boot: program in a sub-directory");
}

// ---- the boot ELF: PT_LOAD segments copied into the 32 MiB of EE memory ----

struct Segment { std::uint32_t offset = 0x100, vaddr = 0x00100000, filesz = 0x10, memsz = 0x40; };

// The file holds the segment `s`, and after it `last` when given (a second program header at 84, like the empty entry that ends
// some retail boot ELFs).
bool boot(const Segment &s, std::uint32_t phoff, std::uint32_t &entry, const Segment *last = nullptr) {
    std::vector<std::uint8_t> elf(0x200);
    std::memcpy(elf.data(), "\177ELF\1\1\1", 7);
    put(elf, 24, 0x00100008u); put(elf, 28, phoff); put(elf, 42, std::uint16_t{32}); put(elf, 44, static_cast<std::uint16_t>(last ? 2 : 1));
    put(elf, 52, 1u); put(elf, 56, s.offset); put(elf, 60, s.vaddr); put(elf, 68, s.filesz); put(elf, 72, s.memsz);
    if (last) { put(elf, 84, 1u); put(elf, 88, last->offset); put(elf, 92, last->vaddr); put(elf, 100, last->filesz); put(elf, 104, last->memsz); }
    for (int i = 0; i < 16; ++i) elf[0x100 + i] = static_cast<std::uint8_t>(0xA0 + i);
    const auto path = std::filesystem::temp_directory_path() / "ps2-disc-input-test.elf";
    { std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(elf.data()), static_cast<std::streamsize>(elf.size())); }
    const bool ok = ps2::load_elf(path.string(), entry);
    std::filesystem::remove(path);
    return ok;
}
bool boot(const Segment &s, std::uint32_t phoff = 52) { std::uint32_t entry = 0; return boot(s, phoff, entry); }

void elf_tests() {
    std::memset(ps2::g_ram + 0x100000, 0xEE, 0x80);
    std::uint32_t entry = 0;
    check(boot({}, 52, entry) && entry == 0x00100008u, "valid boot ELF: loads");
    check(ps2::g_ram[0x100000] == 0xA0 && ps2::g_ram[0x10000F] == 0xAF && ps2::g_ram[0x100010] == 0 && ps2::g_ram[0x10003F] == 0 &&
          ps2::g_ram[0x100040] == 0xEE, "valid boot ELF: contents copied, the rest of the segment cleared, nothing more");
    { Segment s; s.memsz = 0xFFF00000u; check(!boot(s), "boot ELF memory size that wraps: refused"); }
    { Segment s; s.offset = 0xFFFFFFF0u; s.filesz = 0x20; s.memsz = 0x20; check(!boot(s), "boot ELF file offset that wraps: refused"); }
    { Segment s; s.vaddr = ps2::kRamSize - 0x10; s.filesz = 0x100; s.memsz = 0x10; check(!boot(s), "boot ELF contents past the end of memory: refused"); }
    check(!boot({}, 0xFFFFFF00u), "boot ELF program headers past the end: refused");

    // The empty entry that ends the boot ELFs of Pro Evolution Soccer 2 and 2008 (as the tester reported them): no contents,
    // 0x800 bytes, wholly past the 32 MiB of memory. Built here without a disc.
    for (const std::uint32_t at : {0x03000000u, 0x04000000u}) {
        char name[96];
        std::uint8_t *const guard = ps2::g_ram + ps2::kRamSize;    // the bytes just past the end of memory must stay as they are
        std::memset(ps2::g_ram + 0x100000, 0xEE, 0x80);
        std::memset(guard, 0x5A, 64);
        Segment empty; empty.vaddr = at; empty.filesz = 0; empty.memsz = 0x800; empty.offset = 0;
        entry = 0;
        std::snprintf(name, sizeof name, "boot ELF with an empty segment at 0x%08X: loads", at);
        check(boot({}, 52, entry, &empty) && entry == 0x00100008u, name);
        std::snprintf(name, sizeof name, "boot ELF with an empty segment at 0x%08X: the real segment copied, nothing else touched", at);
        bool guard_ok = true;
        for (int i = 0; i < 64; ++i) guard_ok = guard_ok && guard[i] == 0x5A;
        check(ps2::g_ram[0x100000] == 0xA0 && ps2::g_ram[0x10000F] == 0xAF && ps2::g_ram[0x100010] == 0 && ps2::g_ram[0x10003F] == 0 &&
              ps2::g_ram[0x100040] == 0xEE && guard_ok, name);
        Segment real = empty; real.filesz = 0x10;               // contents outside memory
        std::snprintf(name, sizeof name, "boot ELF with contents at 0x%08X: refused", at);
        check(!boot({}, 52, entry, &real), name);
        real = empty; real.offset = 0x100; real.filesz = 0x10;
        std::snprintf(name, sizeof name, "boot ELF with contents at 0x%08X listed first: refused", at);
        check(!boot(real, 52, entry), name);
    }
    // Starting inside memory and running past its end stays refused, with or without contents.
    { Segment e; e.vaddr = ps2::kRamSize - 0x400; e.filesz = 0; e.memsz = 0x800; check(!boot({}, 52, entry, &e), "boot ELF empty segment that straddles the end of memory: refused"); }
    { Segment e; e.vaddr = ps2::kRamSize - 0x400; e.filesz = 0; e.memsz = 0xFFFFFFF0u; check(!boot({}, 52, entry, &e), "boot ELF empty segment from inside memory, size that wraps: refused"); }
    // Wholly outside: nothing is written, whatever the size says.
    { Segment e; e.vaddr = 0xFFFFFF00u; e.filesz = 0; e.memsz = 0x800; check(boot({}, 52, entry, &e), "boot ELF empty segment at the top of the address space: ignored"); }
    { Segment e; e.vaddr = ps2::kRamSize; e.filesz = 0; e.memsz = 0x800; check(boot({}, 52, entry, &e), "boot ELF empty segment right at the end of memory: ignored"); }

    // The static translator and code-window scanner apply the same bounds: ignore empty or out-of-RAM segments
    // (Champions of Norrath's 0-byte entry at 0, PES 6's 0x03000000, Onimusha's 0x03800000, WRC 3's 0x70000000) and
    // bound 16 KiB window stepping by each overlay slot's extent (Yu-Gi-Oh! Duelists of the Roses's 833 overlay headers
    // sharing a 32 KiB slot at 0x01E00000).
    {
        std::vector<std::uint8_t> elf(52 + 56 * 32 + 0x100);
        std::memcpy(elf.data(), "\177ELF\1\1\1", 7);
        put(elf, 24, 0x00100008u); put(elf, 28, 52u); put(elf, 42, std::uint16_t{32}); put(elf, 44, std::uint16_t{56});
        const auto add_ph = [&](std::size_t idx, std::uint32_t off, std::uint32_t vaddr, std::uint32_t filesz, std::uint32_t memsz, std::uint32_t flags) {
            const std::size_t at = 52 + idx * 32;
            put(elf, at + 0, 1u); put(elf, at + 4, off); put(elf, at + 8, vaddr);
            put(elf, at + 16, filesz); put(elf, at + 20, memsz); put(elf, at + 24, flags);
        };
        add_ph(0, 52 + 56 * 32, 0x00100000u, 0x20u, 0x40u, 5u);   // main executable code
        add_ph(1, 0, 0x00000000u, 0u, 0u, 7u);                    // empty executable header at 0 (Champions of Norrath)
        add_ph(2, 0, 0x03000000u, 0u, 0x800u, 7u);                // empty executable header past 32 MiB (PES 6 / Onimusha)
        add_ph(3, 0, 0x70000000u, 0u, 0x1000u, 6u);               // scratchpad BSS header (WRC 3)
        add_ph(4, 0, 0x00200000u, 0u, 0x1000u, 6u);               // overlapping non-executable BSS headers
        add_ph(5, 0, 0x00200000u, 0u, 0x3000u, 6u);
        for (std::size_t i = 0; i < 50; ++i)
            add_ph(6 + i, 0, 0x01E00000u, 0u, 0x8000u, 7u);       // 50 overlay headers sharing one 32 KiB slot (2 x 16 KiB units)

        const auto wins = recomp::code_windows(elf);
        check(wins.size() == 1 && wins[0] == 0x01E00000u,
              "code_windows: ignores 0-size and out-of-RAM headers and deduplicates shared overlay slot");
        const auto img = recomp::Image::load(elf);
        check(img.segments().size() == 2 && img.segments()[0].address == 0x00100000u &&
              img.segments()[1].address == 0x00200000u && img.segments()[1].bytes.size() == 0x3000u,
              "Image::load: skips scratchpad/out-of-RAM headers and merges overlapping zero-file-size BSS segments");
    }
}

void disc_folder_tests() {
    const std::size_t S = disc::kSector;
    auto img = image(20, S);
    std::size_t at = dots(img, 20 * S, 20, 20);
    at = record(img, at, 30, 19, false, "SYSTEM.CNF;1");
    at = record(img, at, 31, 12, false, "WITH SPACE.BIN;1");
    record(img, at, 32, 6, false, "ESCAPED.BIN;1");
    const char *cnf_text = "BOOT2 = cdrom0:\\X;1";
    const char *space_text = "HELLO SPACE!";

    const auto dir = std::filesystem::temp_directory_path() / "ps2-disc-folder-test";
    const auto outside = std::filesystem::temp_directory_path() / "ps2-disc-folder-outside.bin";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove(outside, ec);
    std::filesystem::create_directories(dir / "layer0" / "sub dir", ec);

    {
        std::ofstream meta(dir / "disc_meta.bin", std::ios::binary);
        meta.write(reinterpret_cast<const char *>(img.data() + 16 * S), static_cast<std::streamsize>(5 * S));
    }
    {
        std::ofstream f(dir / "layer0" / "SYSTEM.CNF", std::ios::binary);
        f.write(cnf_text, 19);
    }
    {
        std::ofstream f(dir / "layer0" / "sub dir" / "WITH SPACE.BIN", std::ios::binary);
        f.write(space_text, 12);
    }
    {
        std::ofstream f(outside, std::ios::binary);
        f.write("SECRET", 6);
    }
    // Create 36 distinct files (> 32 LRU cache slots) to exercise cache eviction cleanly
    constexpr int kLruCount = 36;
    for (int i = 0; i < kLruCount; ++i) {
        std::ofstream f(dir / "layer0" / ("lru_" + std::to_string(i) + ".bin"), std::ios::binary);
        const char tag[4] = {'L', 'R', static_cast<char>('A' + (i / 10)), static_cast<char>('0' + (i % 10))};
        f.write(tag, 4);
    }
    {
        std::ofstream mf(dir / "disc_manifest.tsv");
        mf << "# ps2-disc-manifest v1\n"
           << "TOTAL_SECTORS\t128\tLAYER1_START\t0\n"
           << "META\t16\t5\t0\n"
           << "FILE\t0\t30\t19\tSYSTEM.CNF\tlayer0/SYSTEM.CNF\n"
           << "FILE\t0\t31\t12\tWITH SPACE.BIN\tlayer0/sub dir/WITH SPACE.BIN\n"
           << "FILE\t0\t32\t6\tESCAPED.BIN\t../ps2-disc-folder-outside.bin\n";
        for (int i = 0; i < kLruCount; ++i) {
            mf << "FILE\t0\t" << (40 + i) << "\t4\tLRU_" << i << ".BIN\tlayer0/lru_" << i << ".bin\n";
        }
    }

    check(disc::open(dir.string()), "disc_folder: valid extracted directory mounts");
    const auto cnf = disc::find("cdrom0:\\SYSTEM.CNF;1");
    check(cnf && cnf->sector == 30 && cnf->size == 19, "disc_folder: SYSTEM.CNF is indexed from disc_meta.bin");
    const auto data = iop::kernel::read_disc_file("cdrom0:\\SYSTEM.CNF;1");
    check(data.size() == 19 && std::memcmp(data.data(), cnf_text, 19) == 0, "disc_folder: extracted file reads back at its LBA");

    const auto spaced = iop::kernel::read_disc_file("cdrom0:\\WITH SPACE.BIN;1");
    check(spaced.size() == 12 && std::memcmp(spaced.data(), space_text, 12) == 0, "disc_folder: tab-delimited manifest supports spaces in paths");

    const auto escaped = iop::kernel::read_disc_file("cdrom0:\\ESCAPED.BIN;1");
    const char zeros[6] = {};
    check(escaped.size() == 6 && std::memcmp(escaped.data(), zeros, 6) == 0, "disc_folder: path-traversal entry is rejected and reads as zeros");

    bool lru_ok = true;
    for (int pass = 0; pass < 2 && lru_ok; ++pass) {
        for (int i = 0; i < kLruCount; ++i) {
            std::uint8_t sec[disc::kSector]{};
            if (!disc::read(40 + i, 1, sec)) { lru_ok = false; break; }
            if (sec[0] != 'L' || sec[1] != 'R' || sec[2] != static_cast<std::uint8_t>('A' + (i / 10)) ||
                sec[3] != static_cast<std::uint8_t>('0' + (i % 10))) {
                lru_ok = false;
                break;
            }
        }
    }
    check(lru_ok, "disc_folder: 32-slot LRU handle cache evicts and reopens 36+ files cleanly");

    const bool orig_fast = disc::fast_loading();
    disc::set_fast_loading(false);
    check(!disc::fast_loading(), "disc: fast_loading toggles off");
    disc::set_fast_loading(true);
    check(disc::fast_loading(), "disc: fast_loading toggles on");
    disc::set_fast_loading(orig_fast);

    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove(outside, ec);
}

void disc_bundle_tests() {
    const std::size_t S = disc::kSector;
    auto img = image(20, S);
    std::size_t at = dots(img, 20 * S, 20, 20);
    record(img, at, 30, 19, false, "SYSTEM.CNF;1");
    const char *cnf_text = "BOOT2 = cdrom0:\\X;1";
    const char *boot_arg = "cdrom0:\\X;1";

    const auto bundle_path = std::filesystem::temp_directory_path() / "ps2-disc-bundle-test.bin";
    std::error_code ec;
    std::filesystem::remove(bundle_path, ec);

    {
        std::vector<std::uint8_t> blob(128, 0x90);  // synthetic runner prefix
        const auto append_bytes = [&](const void *src, std::size_t len) -> std::uint64_t {
            const std::uint64_t off = blob.size();
            const auto *p = static_cast<const std::uint8_t *>(src);
            blob.insert(blob.end(), p, p + len);
            return off;
        };

        const std::uint64_t bundle_start = blob.size();
        const std::uint64_t boot_off = append_bytes(boot_arg, 11);
        const std::uint64_t meta_off = append_bytes(img.data() + 16 * S, 5 * S);
        const std::uint64_t cnf_off = append_bytes(cnf_text, 19);

        const std::uint64_t toc_offset = blob.size();
        const auto add_toc = [&](std::uint8_t kind, std::uint64_t disk_off, std::uint64_t b_off, std::uint64_t len, const std::string &vpath) {
            disc::Ps2BundleTocEntryHeader hdr{};
            hdr.kind = kind;
            hdr.path_len = static_cast<std::uint32_t>(vpath.size());
            hdr.disk_offset = disk_off;
            hdr.bundle_offset = b_off;
            hdr.byte_length = len;
            append_bytes(&hdr, sizeof(hdr));
            append_bytes(vpath.data(), vpath.size());
        };
        add_toc(0, 0, boot_off, 11, "boot_name.txt");
        add_toc(1, 16 * S, meta_off, 5 * S, "__META__");
        add_toc(1, 30 * S, cnf_off, 19, "SYSTEM.CNF");
        const std::uint64_t toc_size = blob.size() - toc_offset;

        disc::Ps2BundleFooter footer{};
        std::memcpy(footer.magic, "PS2PACK1", 8);
        footer.bundle_start = bundle_start;
        footer.toc_offset = toc_offset;
        footer.toc_size = toc_size;
        footer.total_sectors = kSectors;
        footer.layer1_start = 0;
        footer.entry_count = 3;
        std::strcpy(footer.game_id, "testgame");
        append_bytes(&footer, sizeof(footer));

        std::ofstream out(bundle_path, std::ios::binary);
        out.write(reinterpret_cast<const char *>(blob.data()), static_cast<std::streamsize>(blob.size()));
    }

    disc::SelfBundleInfo info{};
    check(disc::detect_self_bundle(&info, bundle_path.string()), "disc_bundle: PS2PACK1 trailer detected");
    check(info.game_id == "testgame" && info.boot_elf_arg == boot_arg, "disc_bundle: game_id and boot_name.txt parsed");
    std::vector<std::uint8_t> asset;
    check(disc::read_bundle_asset("boot_name.txt", asset) && asset.size() == 11, "disc_bundle: asset reads back");
    check(disc::open(disc::kBundleSentinel), "disc_bundle: @bundle mounts as virtual disc");
    const auto data = iop::kernel::read_disc_file("cdrom0:\\SYSTEM.CNF;1");
    check(data.size() == 19 && std::memcmp(data.data(), cnf_text, 19) == 0, "disc_bundle: virtual disc file reads back from bundle");
    std::filesystem::remove(bundle_path, ec);
}

void dc_pack_v2_mount_tests() {
    const std::size_t S = disc::kSector;
    auto img = image(20, S);
    const char *cnf_text = "BOOT2 = cdrom0:\\SLUS_210.41;1\r\n";
    auto at = dots(img, 20 * S, 20, 20);
    at = record(img, at, 30, static_cast<std::uint32_t>(std::strlen(cnf_text)), false, "SYSTEM.CNF;1");
    record(img, at, 31, 8, false, "FIELD.BIN;1");

    const auto root = std::filesystem::temp_directory_path() / "ps2-dc-pack-v2-test";
    const auto d1 = root / "disc1_files";
    const auto dc_root = root / "dc_pack";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(d1 / "layer0", ec);
    std::filesystem::create_directories(dc_root / "regular", ec);
    std::filesystem::create_directories(dc_root / "undub", ec);

    {
        std::ofstream meta(d1 / "disc_meta.bin", std::ios::binary);
        meta.write(reinterpret_cast<const char *>(img.data() + 16 * S), static_cast<std::streamsize>(5 * S));
    }
    {
        std::ofstream f(d1 / "layer0" / "SYSTEM.CNF", std::ios::binary);
        f.write(cnf_text, static_cast<std::streamsize>(std::strlen(cnf_text)));
    }
    {
        std::ofstream f(d1 / "layer0" / "FIELD.BIN", std::ios::binary);
        f.write("BASE__US", 8);
    }
    {
        std::ofstream mf(d1 / "disc_manifest.tsv");
        mf << "TOTAL_SECTORS\t64\tLAYER1_START\t0\n"
           << "META\t16\t5\t0\n"
           << "FILE\t0\t30\t" << std::strlen(cnf_text) << "\tSYSTEM.CNF\tlayer0/SYSTEM.CNF\n"
           << "FILE\t0\t31\t8\tFIELD.BIN\tlayer0/FIELD.BIN\n";
    }

    // Write non-destructive dc_pack/ shared FIELD_dc.bin + regular + undub manifests
    {
        std::ofstream f(dc_root / "FIELD_dc.bin", std::ios::binary);
        f.write("FIELD_DC", 8);
    }
    for (const char *ed : {"regular", "undub"}) {
        const auto edir = dc_root / ed;
        std::ofstream meta(edir / "disc1_meta.bin", std::ios::binary);
        meta.write(reinterpret_cast<const char *>(img.data() + 16 * S), static_cast<std::streamsize>(5 * S));
        std::ofstream ext(edir / "disc1_extra.bin", std::ios::binary);
        const std::string tag = (std::strcmp(ed, "undub") == 0) ? "UNDUB_DC" : "REG___DC";
        ext.write(tag.data(), 8);
        std::ofstream mf(edir / "disc1_manifest.tsv");
        mf << "TOTAL_SECTORS\t65\tLAYER1_START\t0\n"
           << "META\t16\t5\t0\n"
           << "FILE\t0\t30\t" << std::strlen(cnf_text) << "\tSYSTEM.CNF\tlayer0/SYSTEM.CNF\n"
           << "FILE\t0\t31\t8\tFIELD.BIN\t@dc_pack/FIELD_dc.bin\n"
           << "FILE\t0\t64\t8\t__DC_DISC__\t@dc_pack/" << ed << "/disc1_extra.bin\n";
    }

    auto read_sec_str = [](std::uint32_t lba) -> std::string {
        std::uint8_t sec[disc::kSector]{};
        if (!disc::read(lba, 1, sec)) return {};
        return std::string(reinterpret_cast<const char *>(sec), 8);
    };

    // 1. Active = regular -> mounts dc_pack/regular + FIELD_dc.bin
    {
        std::ofstream jf(root / "dc_upgrade.json");
        jf << R"({"installed": true, "pack_format": "dc_pack_v2", "edition": "regular", "available_editions": ["regular", "undub"]})";
    }
    check(disc::open(d1.string()), "dc_pack_v2: regular mounts cleanly");
    check(read_sec_str(31) == "FIELD_DC" && read_sec_str(64) == "REG___DC",
          "dc_pack_v2: regular reads @dc_pack/FIELD_dc.bin and regular extra");

    // 2. Active = undub -> instant switch with zero edits to disc1_files/
    {
        std::ofstream jf(root / "dc_upgrade.json");
        jf << R"({"installed": true, "pack_format": "dc_pack_v2", "edition": "undub", "available_editions": ["regular", "undub"]})";
    }
    check(disc::open(d1.string()), "dc_pack_v2: undub mounts cleanly");
    check(read_sec_str(31) == "FIELD_DC" && read_sec_str(64) == "UNDUB_DC",
          "dc_pack_v2: undub reads @dc_pack/FIELD_dc.bin and undub extra");

    // 3. Active = off -> falls back to pristine base disc1_files/
    {
        std::ofstream jf(root / "dc_upgrade.json");
        jf << R"({"installed": false, "pack_format": "dc_pack_v2", "edition": "off", "available_editions": ["regular", "undub"]})";
    }
    check(disc::open(d1.string()), "dc_pack_v2: off falls back to base disc1_files");
    check(read_sec_str(31) == "BASE__US", "dc_pack_v2: off preserves pristine BASE__US FIELD.BIN");

    std::filesystem::remove_all(root, ec);
}

void disc_folder_hot_cache_and_gap_tests() {
    const auto dir = std::filesystem::temp_directory_path() / "ps2-disc-hot-cache-test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir / "layer0", ec);

    {
        std::ofstream mf(dir / "disc_meta.bin", std::ios::binary);
        std::vector<char> meta(disc::kSector * 21, 0);
        mf.write(meta.data(), static_cast<std::streamsize>(meta.size()));
    }
    std::vector<std::uint8_t> hot(disc::kSector, 0x5Au);
    std::memcpy(hot.data(), "HOTCACHE", 8);
    {
        std::ofstream f(dir / "layer0" / "HOT.BIN", std::ios::binary);
        f.write(reinterpret_cast<const char *>(hot.data()), static_cast<std::streamsize>(hot.size()));
    }
    {
        std::ofstream f(dir / "layer0" / "SHORT.BIN", std::ios::binary);
        f.write("ABCDE", 5);
    }
    {
        std::ofstream mf(dir / "disc_manifest.tsv");
        mf << "# ps2-disc-manifest v1\n"
           << "TOTAL_SECTORS\t64\tLAYER1_START\t0\n"
           << "META\t16\t5\t0\n"
           << "FILE\t0\t30\t2048\tHOT.BIN\tlayer0/HOT.BIN\n"
           << "FILE\t0\t31\t5\tSHORT.BIN\tlayer0/SHORT.BIN\n";
    }

    check(disc::open(dir.string()), "disc_folder wave4: mounts hot cache test dir");
    std::uint8_t sec[disc::kSector]{};
    check(disc::read(30, 1, sec) && std::memcmp(sec, "HOTCACHE", 8) == 0 && sec[2047] == 0x5Au,
          "disc_folder wave4: initial read of HOT.BIN succeeds");
    // Delete underlying file to prove subsequent reads hit the 128 MiB hot-file RAM cache cleanly!
    std::filesystem::remove(dir / "layer0" / "HOT.BIN", ec);
    std::memset(sec, 0xFF, sizeof(sec));
    check(disc::read(30, 1, sec) && std::memcmp(sec, "HOTCACHE", 8) == 0 && sec[2047] == 0x5Au,
          "disc_folder wave4: cached read survives file removal");

    // Multi-sector read spanning HOT.BIN (LBA 30), SHORT.BIN (LBA 31, 5-byte tail zero-fill), and empty gap (LBA 32)
    std::vector<std::uint8_t> span(disc::kSector * 3, 0xCCu);
    check(disc::read(30, 3, span.data()), "disc_folder wave4: 3-sector span read succeeds");
    check(std::memcmp(span.data(), "HOTCACHE", 8) == 0, "disc_folder wave4: span LBA 30 intact");
    check(std::memcmp(span.data() + disc::kSector, "ABCDE", 5) == 0 && span[disc::kSector + 5] == 0 &&
              span[disc::kSector * 2 - 1] == 0,
          "disc_folder wave4: span LBA 31 short tail zero-filled cleanly");
    bool gap_zero = true;
    for (std::size_t i = disc::kSector * 2; i < span.size(); ++i) {
        if (span[i] != 0) { gap_zero = false; break; }
    }
    check(gap_zero, "disc_folder wave4: uncovered LBA 32 gap zero-filled cleanly");

    open_image(image(1, disc::kSector), "close-vdisc.iso");
    std::filesystem::remove_all(dir, ec);
}

}

// Guarded read patches: applied only when the whole guard is inside the read and matches, never otherwise.
void read_patch_tests() {
    const std::uint8_t guard[] = {1, 2, 3, 4, 5, 6, 7, 8};
    const std::uint8_t repl[] = {0xAA, 0xBB};
    const disc::ReadPatch p[] = {{"test", 4100, guard, sizeof guard, 3, repl, sizeof repl}};
    std::vector<std::uint8_t> buf(2 * disc::kSector, 0);
    std::memcpy(buf.data() + 4, guard, sizeof guard);  // read starts at byte 4096
    auto copy = buf;
    check(disc::apply_read_patches(p, 1, 4096, copy.data(), copy.size()) == 1, "read patch: applies on a match");
    check(copy[4 + 3] == 0xAA && copy[4 + 4] == 0xBB && copy[4 + 2] == 3 && copy[4 + 5] == 6, "read patch: only the named bytes change");
    check(disc::apply_read_patches(p, 1, 4096, copy.data(), copy.size()) == 0, "read patch: a patched read does not match again");
    copy = buf;
    copy[4 + 7] = 9;
    check(disc::apply_read_patches(p, 1, 4096, copy.data(), copy.size()) == 0 && copy[4 + 3] == 4, "read patch: a different byte anywhere in the guard blocks it");
    copy = buf;
    check(disc::apply_read_patches(p, 1, 4096, copy.data(), 10) == 0 && copy[4 + 3] == 4, "read patch: a read that ends inside the guard is left alone");
    check(disc::apply_read_patches(p, 1, 4101, copy.data() + 5, 100) == 0, "read patch: a read that starts inside the guard is left alone");
    check(disc::apply_read_patches(p, 1, 0, buf.data(), 4096) == 0, "read patch: a read before the guard is left alone");
    // The built-in list must leave ordinary data alone, including zeros at the Covenant patch's own place.
    std::vector<std::uint8_t> zeros(disc::kSector, 0);
    check(disc::apply_read_patches(static_cast<std::uint64_t>(89654) * disc::kSector, zeros.data(), zeros.size()) == 0 &&
              std::all_of(zeros.begin(), zeros.end(), [](std::uint8_t b) { return b == 0; }),
          "read patch: built-in list ignores a sector that does not hold the release's bytes");

    // A fill patch: the pattern repeated past the guard, but only when all of it is inside the read.
    const std::uint8_t black[] = {0, 0, 0, 0x80};
    const disc::ReadPatch f[] = {{"fill", 4100, guard, sizeof guard, 4, black, sizeof black, 64}};
    copy = buf;
    check(disc::apply_read_patches(f, 1, 4096, copy.data(), copy.size()) == 1, "fill patch: applies on a match");
    bool filled = copy[4 + 3] == 4;
    for (std::size_t n = 0; n < 64; ++n) filled = filled && copy[4 + 4 + n] == black[n % 4];
    check(filled && copy[4 + 4 + 64] == 0, "fill patch: exactly the fill range changes");
    check(disc::apply_read_patches(f, 1, 4096, copy.data(), copy.size()) == 0, "fill patch: a patched read does not match again");
    copy = buf;
    check(disc::apply_read_patches(f, 1, 4096, copy.data(), 4 + 4 + 63) == 0 && copy[4 + 4] == 5,
          "fill patch: a read that ends inside the fill is left alone");

    // Covenant's insert-disc-2 picture (disc 1 FIELD.PKB): its palette turns black only while two discs are mounted.
    const std::uint8_t dskchg2[] = {
        0x05, 0x05, 0x03, 0x05, 0x0b, 0x0e, 0x05, 0x07, 0x0b, 0x05, 0x0b, 0x0e, 0x0b, 0x08, 0x0e, 0x0e,
        0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x80, 0x01, 0x02, 0x01, 0x80, 0x03, 0x03, 0x03, 0x80,
        0x04, 0x04, 0x04, 0x80, 0x05, 0x05, 0x04, 0x80, 0x05, 0x05, 0x05, 0x80, 0x05, 0x08, 0x06, 0x80,
    };
    const std::uint64_t at = 4237ull * 2048u + 234496ull * 16u + 0x38000u;  // the sector holding the palette
    std::vector<std::uint8_t> pic(disc::kSector, 0x11);
    std::memcpy(pic.data(), dskchg2, sizeof dskchg2);
    auto one = pic;
    disc::set_discs({});
    check(disc::apply_read_patches(at, one.data(), one.size()) == 0 && one == pic, "insert-disc picture: kept with one disc");
    disc::set_discs({"disc1", "disc2"});
    check(disc::apply_read_patches(at, one.data(), one.size()) == 1, "insert-disc picture: patched with two discs");
    bool black_ok = std::memcmp(one.data(), dskchg2, 16) == 0;
    for (std::size_t n = 0; n < 1024; ++n) black_ok = black_ok && one[16 + n] == black[n % 4];
    check(black_ok && one[16 + 1024] == 0x11, "insert-disc picture: the whole palette and nothing else turns opaque black");
    disc::set_discs({});
}

// Covenant's SSHSys::DiskChange: state 3 with a wanted disc mounts that disc at once, whether the game next polls the
// status or reads the PVD; any other state, the disc already in, or another game leaves the discs alone.
void disc_change_tests() {
    const auto dir = std::filesystem::temp_directory_path() / "ps2-disc-change-test";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::vector<std::string> paths;
    for (int i = 0; i < 2; ++i) {
        auto img = image(20, disc::kSector);
        dots(img, 20 * disc::kSector, 20, 20);
        const auto path = dir / (i ? "two.iso" : "one.iso");
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(img.data()), static_cast<std::streamsize>(img.size()));
        paths.push_back(path.string());
    }
    disc::set_discs(paths);
    check(disc::switch_disc(0) && disc::active_disc() == 0, "disc change: disc 1 mounts");
    while (disc::tray_open()) disc::tray_vblank_tick();
    const auto put32 = [](std::uint32_t a, std::uint32_t v) { std::memcpy(ps2::g_ram + a, &v, 4); };
    std::memset(ps2::g_ram + 0x00435000u, 0, 32);
    put32(0x0043FC68u, 3);
    put32(0x0043FC70u, 1);
    check(!iop::kernel::cdvdfsv_follow_disc_change() && disc::active_disc() == 0, "disc change: another game is left alone");
    std::memcpy(ps2::g_ram + 0x00435000u, "##SSHSys::DiskChange", 20);
    put32(0x0043FC68u, 2);
    check(!iop::kernel::cdvdfsv_follow_disc_change() && disc::active_disc() == 0, "disc change: only state 3 swaps");
    put32(0x0043FC68u, 3);
    put32(0x0043FC70u, 2);
    check(!iop::kernel::cdvdfsv_follow_disc_change() && disc::active_disc() == 0, "disc change: a disc that is not there is refused");
    put32(0x0043FC70u, 1);
    check(iop::kernel::cdvdfsv_follow_disc_change() && disc::active_disc() == 1 && disc::tray_open(),
          "disc change: state 3 mounts the wanted disc and opens the tray");
    check(!iop::kernel::cdvdfsv_follow_disc_change() && disc::active_disc() == 1, "disc change: the disc already in is left alone");
    put32(0x0043FC70u, 0);
    check(iop::kernel::cdvdfsv_follow_disc_change() && disc::active_disc() == 0, "disc change: and back to disc 1");
    while (disc::tray_open()) disc::tray_vblank_tick();
    std::memset(ps2::g_ram + 0x00435000u, 0, 32);
    put32(0x0043FC68u, 0);
    put32(0x0043FC70u, 0);
    disc::set_discs({});
    open_image(image(1, disc::kSector), "close-change.iso");
    std::filesystem::remove_all(dir, ec);
}

int main() {
    disc_tests();
    drive_speed_tests();
    disc_folder_tests();
    dc_pack_v2_mount_tests();
    disc_folder_hot_cache_and_gap_tests();
    disc_bundle_tests();
    read_patch_tests();
    disc_change_tests();
    irx_tests();
    elf_tests();
    boot_disc_tests();
    std::printf("disc input: %d failed of %d checks\n", failed, checks);
    return failed ? 1 : 0;
}
