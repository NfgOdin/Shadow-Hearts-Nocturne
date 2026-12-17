// Written by NFG.
#include "psx/cdrom.hpp"
#include "psx/system.hpp"
#include "../host/psx_disc_prompt.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {

int g_failures = 0;

void check_eq(const char *label, std::uint32_t actual, std::uint32_t expected) {
    if (actual != expected) {
        std::fprintf(stderr, "[FAIL] %s: actual=0x%08X, expected=0x%08X\n", label, actual, expected);
        ++g_failures;
    }
}

void test_msf_lba_conversion() {
    // LBA 0 == 00:02:00 BCD
    std::uint8_t m = 0, s = 0, f = 0;
    psx::Cdrom::lba_to_msf(0u, m, s, f);
    check_eq("LBA 0 -> M", m, 0x00u);
    check_eq("LBA 0 -> S", s, 0x02u);
    check_eq("LBA 0 -> F", f, 0x00u);
    check_eq("00:02:00 -> LBA 0", psx::Cdrom::msf_to_lba(0x00u, 0x02u, 0x00u), 0u);

    // LBA 244392 (Disc 1 end) round-trip
    psx::Cdrom::lba_to_msf(244392u, m, s, f);
    check_eq("LBA 244392 MSF round-trip", psx::Cdrom::msf_to_lba(m, s, f), 244392u);
}

void test_4disc_manifest_commands_and_autoswap() {
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "psx_disc_test_tmp";
    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
    fs::create_directories(tmp_dir / "shared", ec);
    fs::create_directories(tmp_dir / "disc1", ec);

    // Write a synthetic shared FORM1 file (2048 bytes)
    {
        std::vector<std::uint8_t> form1(2048, 0x5Au);
        form1[0] = 'K'; form1[1] = 'D'; form1[2] = 'L'; form1[3] = 'K';
        std::ofstream ofs(tmp_dir / "shared" / "test_form1.bin", std::ios::binary);
        ofs.write(reinterpret_cast<const char *>(form1.data()), 2048);
    }

    // Write a synthetic RAW2352 XA/STR audio sector (Mode 2 Form 2 RealTime Audio: file=1, ch=2, submode=0x64)
    {
        std::vector<std::uint8_t> raw(2352, 0);
        raw[15] = 0x02u;
        raw[16] = 0x01u;  // file 1
        raw[17] = 0x02u;  // channel 2
        raw[18] = 0x64u;  // Form 2 + RealTime + Audio
        raw[19] = 0x01u;
        std::memcpy(raw.data() + 20, raw.data() + 16, 4);
        raw[24] = 0x99u;
        std::ofstream ofs(tmp_dir / "disc1" / "test_str.raw2352", std::ios::binary);
        ofs.write(reinterpret_cast<const char *>(raw.data()), 2352);
    }

    // Write synthetic 4-disc disc_manifest.tsv using both koudelka_prepare.py FILE lines and synthetic lines
    {
        std::ofstream mf(tmp_dir / "disc_manifest.tsv");
        mf << "# Synthetic Koudelka 4-disc manifest\n";
        mf << "DISC\t1\tSLUS_01051\tSLUS_010.51\t1000\t0\t\n";
        mf << "DISC\t2\tSLUS_01100\tSLUS_011.00\t1000\t0\t\n";
        mf << "DISC\t3\tSLUS_01101\tSLUS_011.01\t1000\t0\t\n";
        mf << "DISC\t4\tSLUS_01102\tSLUS_011.02\t1000\t0\t\n";
        mf << "FILE\t1\t20\t1\t2048\tF1\tSLUS_010.51\tshared/test_form1.bin\t00\n";
        mf << "FILE\t1\t30\t1\t2352\tRAW2352\tMOVIE.STR\tdisc1/test_str.raw2352\t00\n";
        mf << "FILE\t1\t40\t1\t2048\tF1\tDISK/DISK3.TX8\tshared/test_form1.bin\t00\n";
        mf << "FILE\t2\t20\t5\t10240\tFILL:FF\tDUMMY.DAT\t-\t00\n";
    }

    psx::System sys;
    std::string err;
    if (!sys.cdrom.load_manifest(tmp_dir.string(), &err)) {
        std::fprintf(stderr, "[FAIL] load_manifest failed: %s\n", err.c_str());
        ++g_failures;
        return;
    }

    check_eq("Disc count == 4", static_cast<std::uint32_t>(sys.cdrom.disc_count()), 4u);
    check_eq("Active disc == 1", static_cast<std::uint32_t>(sys.cdrom.active_disc()), 1u);

    // Verify direct sector read of FORM1 (LBA 20 on Disc 1)
    std::uint8_t user[2048] = {};
    check_eq("Read Disc 1 LBA 20 ok", sys.cdrom.read_sector_user2048(1, 20u, user) ? 1u : 0u, 1u);
    check_eq("Disc 1 LBA 20 magic[0]", user[0], 'K');
    check_eq("Disc 1 LBA 20 magic[3]", user[3], 'K');

    // Verify CD-ROM register protocol: Test(0x20) -> 95/05/16 C1
    sys.cdrom.write_reg(sys, 0, 0);       // Index 0
    sys.cdrom.write_reg(sys, 2, 0x20u);   // Param = 0x20
    sys.cdrom.write_reg(sys, 1, 0x19u);   // Cmd = Test
    sys.cdrom.tick(sys, 20000u);
    check_eq("Test(0x20) byte 0", sys.cdrom.read_reg(1), 0x95u);
    check_eq("Test(0x20) byte 1", sys.cdrom.read_reg(1), 0x05u);
    check_eq("Test(0x20) byte 2", sys.cdrom.read_reg(1), 0x16u);
    check_eq("Test(0x20) byte 3", sys.cdrom.read_reg(1), 0xC1u);
    // Ack IRQ
    sys.cdrom.write_reg(sys, 0, 1);
    sys.cdrom.write_reg(sys, 3, 0x1Fu);

    // Verify XA-ADPCM routing on LBA 30 when Setmode(0x48) + Setfilter(1, 2) are active
    int xa_hits = 0;
    sys.cdrom.set_xa_callback([&](const std::uint8_t *raw2352, std::uint8_t file, std::uint8_t ch) {
        if (file == 1u && ch == 2u && raw2352[24] == 0x99u) ++xa_hits;
    });

    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 2, 0x48u);   // XA-ADPCM + XA-Filter
    sys.cdrom.write_reg(sys, 1, 0x0Eu);   // Setmode
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);

    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 2, 0x01u);
    sys.cdrom.write_reg(sys, 2, 0x02u);
    sys.cdrom.write_reg(sys, 1, 0x0Du);   // Setfilter(1, 2)
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);

    std::uint8_t m = 0, s = 0, f = 0;
    psx::Cdrom::lba_to_msf(30u, m, s, f);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 2, m);
    sys.cdrom.write_reg(sys, 2, s);
    sys.cdrom.write_reg(sys, 2, f);
    sys.cdrom.write_reg(sys, 1, 0x02u);   // Setloc(LBA 30)
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);

    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x1Bu);   // ReadS
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.tick(sys, 500000u);         // Deliver LBA 30 to XA callback (1x = 451,584 cyc)
    check_eq("XA audio sector routed to callback", static_cast<std::uint32_t>(xa_hits), 1u);

    // Verify 4-disc swap (Disc 1 -> Disc 2)
    check_eq("Swap to Disc 2 initiated", sys.cdrom.swap_disc(2) ? 1u : 0u, 1u);
    check_eq("Lid open during swap", sys.cdrom.lid_open() ? 1u : 0u, 1u);
    sys.cdrom.tick(sys, 1500000u);
    check_eq("Lid closed after swap duration", sys.cdrom.lid_open() ? 1u : 0u, 0u);
    check_eq("Active disc is now Disc 2", static_cast<std::uint32_t>(sys.cdrom.active_disc()), 2u);

    // Verify Disc 2 FILL sector read (LBA 22 filled with 0xFF)
    check_eq("Read Disc 2 FILL sector", sys.cdrom.read_sector_user2048(2, 22u, user) ? 1u : 0u, 1u);
    check_eq("Disc 2 FILL byte == 0xFF", user[100], 0xFFu);

    // Regression: spinning past an earlier file into DISK/DISK3.TX8 (LBA 39 -> 40) must NOT trigger a false swap!
    sys.cdrom.set_active_disc_immediate(1);
    psx::Cdrom::lba_to_msf(39u, m, s, f);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 2, m);
    sys.cdrom.write_reg(sys, 2, s);
    sys.cdrom.write_reg(sys, 2, f);
    sys.cdrom.write_reg(sys, 1, 0x02u);   // Setloc(LBA 39, before DISK3.TX8)
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x06u);   // ReadN
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.tick(sys, 500000u);         // LBA 39
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.tick(sys, 500000u);         // Spins into LBA 40 (DISK/DISK3.TX8)
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x09u);   // Pause
    sys.cdrom.tick(sys, 1500000u);
    check_eq("No false disc-swap when spinning past earlier LBA", static_cast<std::uint32_t>(sys.cdrom.active_disc()), 1u);

    // Switch back to Disc 1 and test automatic disc swap when explicitly seeking to DISK/DISK3.TX8 (LBA 40) + Pause
    sys.cdrom.set_active_disc_immediate(1);
    psx::Cdrom::lba_to_msf(40u, m, s, f);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 2, m);
    sys.cdrom.write_reg(sys, 2, s);
    sys.cdrom.write_reg(sys, 2, f);
    sys.cdrom.write_reg(sys, 1, 0x02u);   // Setloc(LBA 40)
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);

    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x06u);   // ReadN
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.tick(sys, 500000u);         // Deliver LBA 40 (DISK/DISK3.TX8) (1x = 451,584 cyc)
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);

    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x09u);   // Pause -> triggers queued swap to Disc 3!
    sys.cdrom.tick(sys, 1500000u);
    check_eq("Auto-swapped to Disc 3 after reading DISK/DISK3.TX8", static_cast<std::uint32_t>(sys.cdrom.active_disc()), 3u);

    // The US game ends that read with Stop, not Pause (measured 2026-12-08 at the disc 1 to 2 break): same swap.
    sys.cdrom.set_active_disc_immediate(1);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 2, m);
    sys.cdrom.write_reg(sys, 2, s);
    sys.cdrom.write_reg(sys, 2, f);
    sys.cdrom.write_reg(sys, 1, 0x02u);   // Setloc(LBA 40)
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x06u);   // ReadN
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.tick(sys, 500000u);         // Deliver LBA 40 (DISK/DISK3.TX8)
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x08u);   // Stop -> the queued swap still happens
    check_eq("Lid opens on Stop after DISK/DISK3.TX8", sys.cdrom.lid_open() ? 1u : 0u, 1u);
    sys.cdrom.tick(sys, 1500000u);
    check_eq("Auto-swapped to Disc 3 after DISK/DISK3.TX8 + Stop", static_cast<std::uint32_t>(sys.cdrom.active_disc()), 3u);

    // Init sets mode 20h (psx-spx "Init - Command 0Ah"), whatever Setmode said before.
    const auto command = [&](std::uint8_t cmd, std::initializer_list<std::uint8_t> params) {
        std::vector<std::vector<std::uint8_t>> replies;
        sys.cdrom.write_reg(sys, 0, 0);
        for (std::uint8_t p : params) sys.cdrom.write_reg(sys, 2, p);
        sys.cdrom.write_reg(sys, 1, cmd);
        for (int step = 0; step < 20; ++step) {
            sys.cdrom.tick(sys, 10000u);
            std::vector<std::uint8_t> r;
            sys.cdrom.write_reg(sys, 0, 0);
            while (sys.cdrom.read_reg(0) & 0x20u) r.push_back(sys.cdrom.read_reg(1));
            if (!r.empty()) replies.push_back(r);
            sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
        }
        return replies;
    };
    (void)command(0x0Eu, {0xA0u});        // Setmode(A0h)
    (void)command(0x0Au, {});             // Init
    const auto gp = command(0x0Fu, {});   // Getparam: stat, mode, 0, file, channel
    check_eq("Getparam replies once after Init", static_cast<std::uint32_t>(gp.size()), 1u);
    check_eq("Init sets mode 20h", gp.empty() || gp[0].size() < 2 ? 0xFFu : gp[0][1], 0x20u);

    fs::remove_all(tmp_dir, ec);
}

void test_getid_region_by_boot_exe() {
    auto query_getid_region = [](const std::string &boot_exe) -> char {
        psx::System sys;
        psx::Cdrom::DiscImage d;
        d.disc_num = 1;
        d.disc_id = "KOUDELKA_D1";
        d.boot_exe = boot_exe;
        d.total_sectors = 1000u;
        sys.cdrom.add_disc(std::move(d));
        sys.cdrom.set_active_disc_immediate(1);

        // Send GetID (0x1A): IRQ3 ack, then IRQ2 8-byte response ending in "SCEA"/"SCEE"/"SCEI"
        sys.cdrom.write_reg(sys, 0, 0);
        sys.cdrom.write_reg(sys, 1, 0x1Au);
        sys.cdrom.tick(sys, 20000u);
        (void)sys.cdrom.read_reg(1);  // consume IRQ3 status byte
        sys.cdrom.write_reg(sys, 0, 1);
        sys.cdrom.write_reg(sys, 3, 0x1Fu);  // ack IRQ3
        sys.cdrom.tick(sys, 200000u);        // wait for IRQ2
        std::uint8_t resp[8]{};
        for (int i = 0; i < 8; ++i) resp[i] = sys.cdrom.read_reg(1);
        check_eq("GetID prefix S", resp[4], static_cast<std::uint32_t>('S'));
        check_eq("GetID prefix C", resp[5], static_cast<std::uint32_t>('C'));
        check_eq("GetID prefix E", resp[6], static_cast<std::uint32_t>('E'));
        return static_cast<char>(resp[7]);
    };

    check_eq("GetID NTSC-U SLUS_010.51 -> SCEA", static_cast<std::uint32_t>(query_getid_region("SLUS_010.51")), static_cast<std::uint32_t>('A'));
    check_eq("GetID PAL-DE SLES_028.99 -> SCEE", static_cast<std::uint32_t>(query_getid_region("SLES_028.99")), static_cast<std::uint32_t>('E'));
    check_eq("GetID NTSC-J SLPS_024.60 -> SCEI", static_cast<std::uint32_t>(query_getid_region("SLPS_024.60")), static_cast<std::uint32_t>('I'));
    check_eq("GetID empty fallback -> SCEA", static_cast<std::uint32_t>(query_getid_region("")), static_cast<std::uint32_t>('A'));
}

void test_mod_override_raw2352_msf_restamp_and_str_tracking() {
    namespace fs = std::filesystem;
    const fs::path tmp_root = fs::temp_directory_path() / "psx_disc_mod_test_tmp";
    const fs::path disc_dir = tmp_root / "disc_files";
    const fs::path mod_files = tmp_root / "mods" / "BetaFmvMod" / "files" / "disc1";
    std::error_code ec;
    fs::remove_all(tmp_root, ec);
    fs::create_directories(disc_dir / "disc1", ec);
    fs::create_directories(disc_dir / "shared", ec);
    fs::create_directories(mod_files, ec);

    // Non-overridden Form1 file at LBA 20
    {
        std::vector<std::uint8_t> f1(2048, 0x33u);
        std::ofstream ofs(disc_dir / "shared" / "room.bin", std::ios::binary);
        ofs.write(reinterpret_cast<const char *>(f1.data()), 2048);
    }
    // Retail RAW2352 STR (2 sectors at LBA 30..31)
    {
        std::vector<std::uint8_t> raw(2352 * 2, 0);
        raw[24] = 0x11u;
        raw[2352 + 24] = 0x22u;
        std::ofstream ofs(disc_dir / "disc1" / "test_str.raw2352", std::ios::binary);
        ofs.write(reinterpret_cast<const char *>(raw.data()), static_cast<std::streamsize>(raw.size()));
    }
    // Non-overridden RAW2352 at LBA 50 with custom MSF header that must remain untouched
    {
        std::vector<std::uint8_t> raw(2352, 0);
        raw[12] = 0x12u; raw[13] = 0x34u; raw[14] = 0x56u; raw[15] = 0x02u;
        raw[24] = 0x77u;
        std::ofstream ofs(disc_dir / "disc1" / "retail_xa.raw2352", std::ios::binary);
        ofs.write(reinterpret_cast<const char *>(raw.data()), 2352);
    }
    // Mod override for disc1/test_str.raw2352 with bogus source MSF (0x99, 0x55, 0x11)
    {
        std::vector<std::uint8_t> mod_raw(2352 * 2, 0);
        for (int s = 0; s < 2; ++s) {
            std::uint8_t *sec = mod_raw.data() + s * 2352;
            sec[12] = 0x99u; sec[13] = 0x55u; sec[14] = 0x11u; sec[15] = 0x02u;
            sec[18] = 0x08u; // data sector
            sec[24] = static_cast<std::uint8_t>(0xABu + s);
        }
        std::ofstream ofs(mod_files / "test_str.raw2352", std::ios::binary);
        ofs.write(reinterpret_cast<const char *>(mod_raw.data()), static_cast<std::streamsize>(mod_raw.size()));
    }
    {
        std::ofstream kf(tmp_root / "keys.ini");
        kf << "active_mods = BetaFmvMod\n";
    }
    {
        std::ofstream mf(disc_dir / "disc_manifest.tsv");
        mf << "DISC\t1\tSLUS_01051\tSLUS_010.51\t1000\t0\t\n";
        mf << "FILE\t1\t20\t1\t2048\tF1\tDATA/ROOM.BIN\tshared/room.bin\t00\n";
        mf << "FILE\t1\t30\t2\t4704\tRAW2352\tMOVIE/TEST.STR\tdisc1/test_str.raw2352\t00\n";
        mf << "FILE\t1\t50\t1\t2352\tRAW2352\tVOICE/RETAIL.XA\tdisc1/retail_xa.raw2352\t00\n";
    }

    psx::System sys;
    std::string err;
    if (!sys.cdrom.load_manifest(disc_dir.string(), &err)) {
        std::fprintf(stderr, "[FAIL] load_manifest (mod override) failed: %s\n", err.c_str());
        ++g_failures;
        fs::remove_all(tmp_root, ec);
        return;
    }

    std::uint8_t raw[2352] = {};
    check_eq("Read overridden RAW2352 LBA 30 ok", sys.cdrom.read_sector_raw2352(1, 30u, raw) ? 1u : 0u, 1u);
    check_eq("Overridden RAW2352 payload byte", raw[24], 0xABu);
    std::uint8_t em = 0, es = 0, ef = 0;
    psx::Cdrom::lba_to_msf(30u, em, es, ef);
    check_eq("Overridden RAW2352 MSF M re-stamped", raw[12], em);
    check_eq("Overridden RAW2352 MSF S re-stamped", raw[13], es);
    check_eq("Overridden RAW2352 MSF F re-stamped", raw[14], ef);

    check_eq("Read non-overridden RAW2352 LBA 50 ok", sys.cdrom.read_sector_raw2352(1, 50u, raw) ? 1u : 0u, 1u);
    check_eq("Non-overridden RAW2352 MSF M preserved", raw[12], 0x12u);
    check_eq("Non-overridden RAW2352 MSF S preserved", raw[13], 0x34u);
    check_eq("Non-overridden RAW2352 MSF F preserved", raw[14], 0x56u);

    // Stream LBA 30 and check GetlocL + active_str_stream tracking
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 2, em);
    sys.cdrom.write_reg(sys, 2, es);
    sys.cdrom.write_reg(sys, 2, ef);
    sys.cdrom.write_reg(sys, 1, 0x02u);  // Setloc(LBA 30)
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);

    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x1Bu);  // ReadS
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.tick(sys, 500000u);        // Deliver LBA 30
    (void)sys.cdrom.read_reg(1);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);

    check_eq("Active .STR stream detected", sys.cdrom.active_str_stream().active ? 1u : 0u, 1u);
    check_eq("Active .STR disc == 1", static_cast<std::uint32_t>(sys.cdrom.active_str_stream().disc_num), 1u);
    check_eq("Active .STR iso_path matches", sys.cdrom.active_str_stream().iso_path == "MOVIE/TEST.STR" ? 1u : 0u, 1u);
    check_eq("Active .STR start_lba == 30", sys.cdrom.active_str_stream().start_lba, 30u);

    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x10u);  // GetlocL
    sys.cdrom.tick(sys, 20000u);
    check_eq("GetlocL M matches target LBA", sys.cdrom.read_reg(1), em);
    check_eq("GetlocL S matches target LBA", sys.cdrom.read_reg(1), es);
    check_eq("GetlocL F matches target LBA", sys.cdrom.read_reg(1), ef);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);

    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x09u);  // Pause
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);

    // Reading a non-.STR Form1 file at LBA 20 clears active_str_stream
    psx::Cdrom::lba_to_msf(20u, em, es, ef);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 2, em);
    sys.cdrom.write_reg(sys, 2, es);
    sys.cdrom.write_reg(sys, 2, ef);
    sys.cdrom.write_reg(sys, 1, 0x02u);
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x06u);  // ReadN
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.tick(sys, 500000u);
    check_eq("Non-.STR delivery clears active_str_stream", sys.cdrom.active_str_stream().active ? 1u : 0u, 0u);

    fs::remove_all(tmp_root, ec);
}

void test_wave4_hot_cache_and_fast_load_div() {
    namespace fs = std::filesystem;
    const fs::path tmp_root = fs::temp_directory_path() / "nfg_psxdisc_wave4_test";
    std::error_code ec;
    fs::remove_all(tmp_root, ec);
    fs::create_directories(tmp_root / "disc" / "shared", ec);
    fs::create_directories(tmp_root / "disc" / "disc1", ec);

    {
        std::vector<std::uint8_t> room(2048, 0x42u);
        std::ofstream ofs(tmp_root / "disc" / "shared" / "room.bin", std::ios::binary);
        ofs.write(reinterpret_cast<const char *>(room.data()), static_cast<std::streamsize>(room.size()));
    }
    {
        std::vector<std::uint8_t> str_raw(2352 * 2, 0x00u);
        str_raw[15] = 0x02u;
        str_raw[24] = 0x5Au;
        std::ofstream ofs(tmp_root / "disc" / "disc1" / "movie.str", std::ios::binary);
        ofs.write(reinterpret_cast<const char *>(str_raw.data()), static_cast<std::streamsize>(str_raw.size()));
    }
    {
        std::ofstream mf(tmp_root / "disc" / "disc_manifest.tsv");
        mf << "DISC\t1\tSLUS_01051\tSLUS_010.51\t1000\t0\t\n";
        mf << "FILE\t1\t20\t1\t2048\tF1\tDATA/ROOM.BIN\tshared/room.bin\t00\n";
        mf << "FILE\t1\t30\t2\t4704\tRAW2352\tMOVIE/MOVIE.STR\tdisc1/movie.str\t00\n";
    }

    psx::System sys;
    std::string err;
    if (!sys.cdrom.load_manifest((tmp_root / "disc").string(), &err)) {
        std::fprintf(stderr, "[FAIL] wave4 load_manifest failed: %s\n", err.c_str());
        ++g_failures;
        fs::remove_all(tmp_root, ec);
        return;
    }

    // 1) Hot-file RAM cache: first read loads into RAM cache, second read succeeds even if file is deleted from disk!
    std::uint8_t sec[2048] = {};
    check_eq("First hot read of ROOM.BIN succeeds", sys.cdrom.read_sector_user2048(1, 20u, sec) ? 1u : 0u, 1u);
    check_eq("First hot read byte payload", sec[0], 0x42u);
    check_eq("Hot cache now holds 1 entry", static_cast<std::uint32_t>(sys.cdrom.hot_cache_entries()), 1u);
    check_eq("Hot cache byte usage matches file size", static_cast<std::uint32_t>(sys.cdrom.hot_cache_bytes()), 2048u);

    fs::remove(tmp_root / "disc" / "shared" / "room.bin", ec);
    std::memset(sec, 0, sizeof(sec));
    check_eq("Second read hits hot RAM cache after file deletion", sys.cdrom.read_sector_user2048(1, 20u, sec) ? 1u : 0u, 1u);
    check_eq("Hot RAM cache byte payload matches", sec[1024], 0x42u);

    // 2) Default fast_load_divisor is 12 (24x) and setter clamps cleanly to [1..24]
    check_eq("fast_load_divisor defaults to 12", sys.cdrom.fast_load_divisor(), 12u);
    sys.cdrom.set_fast_load_divisor(12u);
    check_eq("fast_load_divisor stores 12", sys.cdrom.fast_load_divisor(), 12u);
    sys.cdrom.set_fast_load_divisor(99u);
    check_eq("fast_load_divisor clamps upper bound to 24", sys.cdrom.fast_load_divisor(), 24u);
    sys.cdrom.set_fast_load_divisor(0u);
    check_eq("fast_load_divisor clamps lower bound to 1", sys.cdrom.fast_load_divisor(), 1u);
    sys.cdrom.set_fast_load_divisor(12u);

    // 3) is_realtime_stream_active() tracks active .STR streaming and clears on Pause;
    //    form1_sectors_delivered() counts Form1 sectors ONLY (never .STR), and 24x fast_loading
    //    never accelerates .STR sector cadence.
    sys.cdrom.set_fast_loading(true);
    const std::uint64_t f1_before_str = sys.cdrom.form1_sectors_delivered();
    check_eq("Realtime stream initially inactive", sys.cdrom.is_realtime_stream_active() ? 1u : 0u, 0u);
    std::uint8_t m = 0, s = 0, f = 0;
    psx::Cdrom::lba_to_msf(30u, m, s, f);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 2, m);
    sys.cdrom.write_reg(sys, 2, s);
    sys.cdrom.write_reg(sys, 2, f);
    sys.cdrom.write_reg(sys, 1, 0x02u);  // Setloc(30)
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x1Bu);  // ReadS
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.tick(sys, 500000u);
    (void)sys.cdrom.read_reg(1);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    check_eq("Realtime stream active during .STR", sys.cdrom.is_realtime_stream_active() ? 1u : 0u, 1u);
    check_eq("form1_sectors_delivered unchanged during .STR",
             static_cast<std::uint32_t>(sys.cdrom.form1_sectors_delivered() - f1_before_str), 0u);

    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x09u);  // Pause
    sys.cdrom.tick(sys, 20000u);
    (void)sys.cdrom.read_reg(1);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);  // Ack Pause IRQ3
    sys.cdrom.tick(sys, 40000u);
    (void)sys.cdrom.read_reg(1);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);  // Ack Pause IRQ2
    check_eq("Realtime stream inactive after Pause", sys.cdrom.is_realtime_stream_active() ? 1u : 0u, 0u);

    // Reading non-AV Form1 LBA 20 increments form1_sectors_delivered() rapidly under fast_loading
    const std::uint64_t f1_before = sys.cdrom.form1_sectors_delivered();
    psx::Cdrom::lba_to_msf(20u, m, s, f);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 2, m);
    sys.cdrom.write_reg(sys, 2, s);
    sys.cdrom.write_reg(sys, 2, f);
    sys.cdrom.write_reg(sys, 1, 0x02u);  // Setloc(20)
    sys.cdrom.tick(sys, 5000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x06u);  // ReadN
    sys.cdrom.tick(sys, 5000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    check_eq("is_fast_data_reading active on Form1", sys.cdrom.is_fast_data_reading() ? 1u : 0u, 1u);
    sys.cdrom.tick(sys, 40000u);         // 24x Form1 = 37,632 cyc < 40,000 cyc (stock is 451,584 cyc)
    check_eq("form1_sectors_delivered incremented at 24x",
             static_cast<std::uint32_t>(sys.cdrom.form1_sectors_delivered() - f1_before), 1u);

    fs::remove_all(tmp_root, ec);
}

// A long seek costs head travel time before the first sector, even with Fast Disc on.
// Koudelka's Charlotte battle crashed when BATTLE.BIN arrived the moment it was asked for.
void test_long_seek_takes_head_travel_time() {
    namespace fs = std::filesystem;
    const fs::path tmp_root = fs::temp_directory_path() / "nfg_psxdisc_seek_test";
    std::error_code ec;
    fs::remove_all(tmp_root, ec);
    fs::create_directories(tmp_root / "disc" / "shared", ec);
    for (const char *name : {"near.bin", "far.bin"}) {
        std::vector<std::uint8_t> data(2048, 0x11u);
        std::ofstream ofs(tmp_root / "disc" / "shared" / name, std::ios::binary);
        ofs.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    {
        std::ofstream mf(tmp_root / "disc" / "disc_manifest.tsv");
        mf << "DISC\t1\tSLUS_01051\tSLUS_010.51\t200000\t0\t\n";
        mf << "FILE\t1\t20\t1\t2048\tF1\tDATA/NEAR.BIN\tshared/near.bin\t00\n";
        mf << "FILE\t1\t100000\t1\t2048\tF1\tDATA/FAR.BIN\tshared/far.bin\t00\n";
    }

    auto read_at = [](psx::System &sys, std::uint32_t lba) {
        std::uint8_t m = 0, s = 0, f = 0;
        psx::Cdrom::lba_to_msf(lba, m, s, f);
        sys.cdrom.write_reg(sys, 0, 0);
        sys.cdrom.write_reg(sys, 2, m);
        sys.cdrom.write_reg(sys, 2, s);
        sys.cdrom.write_reg(sys, 2, f);
        sys.cdrom.write_reg(sys, 1, 0x02u);  // Setloc
        sys.cdrom.tick(sys, 5000u);
        sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
        sys.cdrom.write_reg(sys, 0, 0);
        sys.cdrom.write_reg(sys, 1, 0x06u);  // ReadN
        sys.cdrom.tick(sys, 5000u);
        sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    };

    for (const std::uint32_t target : {20u, 100000u}) {
        psx::System sys;
        std::string err;
        if (!sys.cdrom.load_manifest((tmp_root / "disc").string(), &err)) {
            std::fprintf(stderr, "[FAIL] seek test load_manifest failed: %s\n", err.c_str());
            ++g_failures;
            break;
        }
        sys.cdrom.set_fast_loading(true);
        sys.cdrom.set_fast_load_divisor(24u);
        const std::uint64_t before = sys.cdrom.form1_sectors_delivered();
        read_at(sys, target);
        sys.cdrom.tick(sys, 1000000u);  // well past a 24x sector, short of the 3 frame seek floor
        const std::uint32_t early = static_cast<std::uint32_t>(sys.cdrom.form1_sectors_delivered() - before);
        if (target == 20u) {
            check_eq("Short seek delivers its first sector at Fast Disc speed", early >= 1u ? 1u : 0u, 1u);
        } else {
            check_eq("Long seek holds the first sector for head travel", early, 0u);
            sys.cdrom.tick(sys, 800000u);
            check_eq("Long seek delivers once the head arrives",
                     static_cast<std::uint32_t>(sys.cdrom.form1_sectors_delivered() - before) >= 1u ? 1u : 0u, 1u);
        }
    }
    fs::remove_all(tmp_root, ec);
}

// A movie override longer than its slot (the prototype Ogden cut) must not run into the
// next file: it is placed past the disc end, and a Setloc into the old slot lands there.
void test_grown_override_is_moved_past_disc_end() {
    namespace fs = std::filesystem;
    const fs::path tmp_root = fs::temp_directory_path() / "nfg_psxdisc_grown_test";
    std::error_code ec;
    fs::remove_all(tmp_root, ec);
    fs::create_directories(tmp_root / "disc" / "shared", ec);
    fs::create_directories(tmp_root / "mods" / "LongCut" / "files" / "MOVIE", ec);
    auto raw_file = [](const fs::path &p, int sectors, std::uint8_t tag) {
        std::vector<std::uint8_t> raw(static_cast<std::size_t>(2352 * sectors), 0);
        for (int s = 0; s < sectors; ++s) {
            std::uint8_t *sec = raw.data() + s * 2352;
            sec[15] = 0x02u;
            sec[18] = 0x08u;
            sec[24] = static_cast<std::uint8_t>(tag + s);
        }
        std::ofstream ofs(p, std::ios::binary);
        ofs.write(reinterpret_cast<const char *>(raw.data()), static_cast<std::streamsize>(raw.size()));
    };
    raw_file(tmp_root / "disc" / "shared" / "movie.raw2352", 2, 0x10u);
    raw_file(tmp_root / "mods" / "LongCut" / "files" / "MOVIE" / "LONG.STR", 4, 0xC0u);
    {
        std::vector<std::uint8_t> f1(2048, 0x5Au);
        std::ofstream ofs(tmp_root / "disc" / "shared" / "next.bin", std::ios::binary);
        ofs.write(reinterpret_cast<const char *>(f1.data()), 2048);
    }
    {
        std::ofstream kf(tmp_root / "keys.ini");
        kf << "active_mods = LongCut\n";
    }
    {
        std::ofstream mf(tmp_root / "disc" / "disc_manifest.tsv");
        mf << "DISC\t1\tSLUS_01051\tSLUS_010.51\t1000\t0\t\n";
        mf << "FILE\t1\t30\t2\t4704\tRAW2352\tMOVIE/LONG.STR\tshared/movie.raw2352\t00\n";
        mf << "FILE\t1\t32\t1\t2048\tF1\tDATA/NEXT.BIN\tshared/next.bin\t00\n";
    }

    psx::System sys;
    std::string err;
    if (!sys.cdrom.load_manifest((tmp_root / "disc").string(), &err)) {
        std::fprintf(stderr, "[FAIL] grown override load_manifest failed: %s\n", err.c_str());
        ++g_failures;
        fs::remove_all(tmp_root, ec);
        return;
    }

    std::uint8_t sector[2352] = {};
    check_eq("Next file after a grown slot keeps its own data",
             sys.cdrom.read_sector_user2048(1, 32u, sector) ? static_cast<std::uint32_t>(sector[0]) : 0u, 0x5Au);

    std::uint8_t m = 0, s = 0, f = 0;
    psx::Cdrom::lba_to_msf(31u, m, s, f);  // second sector of the old slot
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 2, m);
    sys.cdrom.write_reg(sys, 2, s);
    sys.cdrom.write_reg(sys, 2, f);
    sys.cdrom.write_reg(sys, 1, 0x02u);  // Setloc
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x1Bu);  // ReadS
    sys.cdrom.tick(sys, 20000u);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);
    sys.cdrom.tick(sys, 2000000u);
    (void)sys.cdrom.read_reg(1);
    sys.cdrom.write_reg(sys, 0, 1); sys.cdrom.write_reg(sys, 3, 0x1Fu);

    sys.cdrom.write_reg(sys, 0, 0);
    sys.cdrom.write_reg(sys, 1, 0x10u);  // GetlocL: header of the sector just read
    sys.cdrom.tick(sys, 20000u);
    const std::uint8_t gm = sys.cdrom.read_reg(1);
    const std::uint8_t gs = sys.cdrom.read_reg(1);
    const std::uint8_t gf = sys.cdrom.read_reg(1);
    const std::uint32_t at = psx::Cdrom::msf_to_lba(gm, gs, gf);
    check_eq("Setloc into a grown slot reads past the disc end", at >= 1000u ? 1u : 0u, 1u);
    check_eq("Relocated stream starts at the same offset into the new cut",
             sys.cdrom.read_sector_raw2352(1, at, sector) ? static_cast<std::uint32_t>(sector[24]) : 0u, 0xC1u);
    std::uint32_t first = 0;
    for (std::uint32_t lba = 1000u; lba < 1400u; ++lba) {
        if (sys.cdrom.read_sector_raw2352(1, lba, sector) && sector[24] == 0xC0u) { first = lba; break; }
    }
    check_eq("Whole cut is served, tail included",
             first != 0u && sys.cdrom.read_sector_raw2352(1, first + 3u, sector) ? static_cast<std::uint32_t>(sector[24]) : 0u,
             0xC3u);
    std::uint8_t em = 0, es = 0, ef = 0;
    psx::Cdrom::lba_to_msf(first + 3u, em, es, ef);
    check_eq("Relocated sector header carries its new address", sector[12] == em && sector[13] == es && sector[14] == ef ? 1u : 0u, 1u);
    fs::remove_all(tmp_root, ec);
}

// A state saved or loaded on the insert-disc screen has no queued swap (the drive does not save it). The host then
// reads the game's own wait flags and puts the wanted disc in (measured on the player's states 2026-12-11).
void test_insert_disc_screen_without_queued_swap() {
    auto make_sys = [](psx::System &sys, const char *boot_exe) {
        for (int n = 1; n <= 4; ++n) {
            psx::Cdrom::DiscImage d;
            d.disc_num = n;
            d.disc_id = "KOUDELKA_D" + std::to_string(n);
            d.boot_exe = boot_exe;
            d.total_sectors = 1000u;
            sys.cdrom.add_disc(std::move(d));
        }
        sys.cdrom.set_active_disc_immediate(3);
    };
    auto set_wait = [](psx::System &sys, std::uint32_t state, std::uint32_t want) {
        std::memcpy(sys.mem.ram + psx_host::KoudelkaDiscPrompt::kWaitStateAddr, &state, 4);
        std::memcpy(sys.mem.ram + psx_host::KoudelkaDiscPrompt::kWantedDiscAddr, &want, 4);
    };
    auto step = [](psx::System &sys, psx_host::KoudelkaDiscPrompt &dp, int frames) {
        int put_in = 0;
        for (int i = 0; i < frames; ++i) {
            ++sys.frame_count;
            if (const int d = dp.on_frame(sys)) put_in = d;
            sys.cdrom.tick(sys, 564480u);
        }
        return put_in;
    };

    {
        psx::System sys;
        make_sys(sys, "SLUS_011.01");
        psx_host::KoudelkaDiscPrompt dp;
        set_wait(sys, 6u, 4u);
        check_eq("Insert-disc screen: waits before acting",
                 static_cast<std::uint32_t>(step(sys, dp, psx_host::KoudelkaDiscPrompt::kSettleFrames - 1)), 0u);
        check_eq("Insert-disc screen: puts disc 4 in", static_cast<std::uint32_t>(step(sys, dp, 1)), 4u);
        step(sys, dp, 4);
        check_eq("Insert-disc screen: disc 4 is in", static_cast<std::uint32_t>(sys.cdrom.active_disc()), 4u);
        check_eq("Insert-disc screen: nothing more once the right disc is in",
                 static_cast<std::uint32_t>(step(sys, dp, 120)), 0u);
    }
    {
        psx::System sys;
        make_sys(sys, "SLUS_011.01");
        psx_host::KoudelkaDiscPrompt dp;
        set_wait(sys, 0u, 4u);
        check_eq("No wait flag: no swap", static_cast<std::uint32_t>(step(sys, dp, 300)), 0u);
        set_wait(sys, 6u, 3u);
        check_eq("Wanted disc already in: no swap", static_cast<std::uint32_t>(step(sys, dp, 300)), 0u);
        set_wait(sys, 6u, 7u);
        check_eq("Wanted disc out of range: no swap", static_cast<std::uint32_t>(step(sys, dp, 300)), 0u);
        check_eq("Disc 3 still in", static_cast<std::uint32_t>(sys.cdrom.active_disc()), 3u);
    }
    {
        // Other games and regions keep different things at those addresses.
        psx::System sys;
        make_sys(sys, "SLES_028.99");
        psx_host::KoudelkaDiscPrompt dp;
        set_wait(sys, 6u, 4u);
        check_eq("Not NTSC-U Koudelka: no swap", static_cast<std::uint32_t>(step(sys, dp, 300)), 0u);
    }
}

}  // namespace

int main() {
    test_msf_lba_conversion();
    test_4disc_manifest_commands_and_autoswap();
    test_getid_region_by_boot_exe();
    test_mod_override_raw2352_msf_restamp_and_str_tracking();
    test_wave4_hot_cache_and_fast_load_div();
    test_long_seek_takes_head_travel_time();
    test_grown_override_is_moved_past_disc_end();
    test_insert_disc_screen_without_queued_swap();

    if (g_failures != 0) {
        std::fprintf(stderr, "nfg_psxdisc_test FAILED (%d failure(s))\n", g_failures);
        return 1;
    }
    std::printf("nfg_psxdisc_test PASSED (MSF/LBA, 4-disc manifest, FORM1/RAW2352/FILL, XA filter routing, auto disc-swap verified)\n");
    return 0;
}
