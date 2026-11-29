#include "retroachievements.hpp"

extern "C" {
#include "md5.h"
}

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        std::exit(1); \
    } \
} while (0)

namespace {

std::string raw_md5_hex(const std::string &data) {
    md5_state_t st{};
    md5_init(&st);
    md5_append(&st, reinterpret_cast<const md5_byte_t *>(data.data()), static_cast<int>(data.size()));
    md5_byte_t digest[16]{};
    md5_finish(&st, digest);
    char hex[33]{};
    for (int i = 0; i < 16; ++i) std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    return std::string(hex, 32);
}

void write_bytes(const std::filesystem::path &p, const std::string &bytes) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    CHECK(f.good());
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    CHECK(f.good());
}

void test_mode_parsing() {
    CHECK(ra::parse_mode("both") == ra::AchievementMode::Both);
    CHECK(ra::parse_mode("NOCTURNE") == ra::AchievementMode::Nocturne);
    CHECK(ra::parse_mode("RetroAchievements") == ra::AchievementMode::RetroAchievements);
    CHECK(ra::parse_mode("ra") == ra::AchievementMode::RetroAchievements);
    CHECK(ra::parse_mode("") == ra::AchievementMode::Both);
    CHECK(ra::nocturne_enabled(ra::AchievementMode::Both));
    CHECK(ra::ra_enabled(ra::AchievementMode::Both));
    CHECK(ra::nocturne_enabled(ra::AchievementMode::Nocturne));
    CHECK(!ra::ra_enabled(ra::AchievementMode::Nocturne));
    CHECK(!ra::nocturne_enabled(ra::AchievementMode::RetroAchievements));
    CHECK(ra::ra_enabled(ra::AchievementMode::RetroAchievements));
    std::printf("[PASS] mode_parsing\n");
}

void test_dpapi_roundtrip() {
    const std::string secret = "ra_tok_9876543210_abcdef_XYZ";
    const std::string enc = ra::protect_token(secret);
    CHECK(!enc.empty());
    CHECK(enc != secret);
    CHECK(enc.find(secret) == std::string::npos);
    const std::string dec = ra::unprotect_token(enc);
    CHECK(dec == secret);

    // Reject unencrypted or corrupted strings cleanly
    CHECK(ra::unprotect_token("").empty());
    CHECK(ra::unprotect_token("raw_plaintext_token").empty());
    CHECK(ra::unprotect_token("dpapi:not!valid!base64").empty());
    std::printf("[PASS] dpapi_roundtrip\n");
}

void test_ps1_and_ps2_disc_hashers(const std::filesystem::path &tmp) {
    // 1) PS1 disc with PS-X EXE header + trailing padding bytes that MUST be excluded
    const std::filesystem::path ps1_dir = tmp / "ps1_disc";
    write_bytes(ps1_dir / "system.cnf", "BOOT = cdrom:\\SLUS_010.51;1\r\nTCB = 4\r\nEVENT = 10\r\n");

    std::string psx_exe(2048 + 512 + 128, '\xAA'); // 128 trailing padding bytes beyond header size
    std::memcpy(psx_exe.data(), "PS-X EXE", 8);
    // Header field at offset 28 = 512 (little-endian) => hash_size = 2048 + 512 = 2560
    psx_exe[28] = 0x00;
    psx_exe[29] = 0x02;
    psx_exe[30] = 0x00;
    psx_exe[31] = 0x00;
    write_bytes(ps1_dir / "slus_010.51", psx_exe);

    std::string ps1_hash, ps1_exe_name;
    CHECK(ra::compute_ps1_disc_hash(ps1_dir, ps1_hash, &ps1_exe_name));
    CHECK(ps1_exe_name == "SLUS_010.51");
    const std::string expected_ps1 = raw_md5_hex(std::string("SLUS_010.51") + psx_exe.substr(0, 2048 + 512));
    CHECK(ps1_hash == expected_ps1);

    // 2) PS2 disc with BOOT2 = cdrom0:\SLUS_210.41;1
    const std::filesystem::path ps2_dir = tmp / "ps2_disc";
    write_bytes(ps2_dir / "SYSTEM.CNF", "BOOT2 = cdrom0:\\SLUS_210.41;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n");
    std::string ps2_elf = std::string("\x7f""ELF", 4) + std::string(4096, '\x5A');
    write_bytes(ps2_dir / "SLUS_210.41", ps2_elf);

    std::string ps2_hash, ps2_exe_name;
    CHECK(ra::compute_ps2_disc_hash(ps2_dir, ps2_hash, &ps2_exe_name));
    CHECK(ps2_exe_name == "SLUS_210.41");
    const std::string expected_ps2 = raw_md5_hex(std::string("SLUS_210.41") + ps2_elf);
    CHECK(ps2_hash == expected_ps2);

    // 3) Missing SYSTEM.CNF returns false cleanly
    std::string bad_hash;
    CHECK(!ra::compute_ps2_disc_hash(tmp / "nonexistent", bad_hash));
    std::printf("[PASS] ps1_and_ps2_disc_hashers\n");
}

void test_stored_config(const std::filesystem::path &tmp) {
    const std::filesystem::path root = tmp / "root_cfg";
    const std::string tok = ra::protect_token("tok_secret_42");
    write_bytes(root / "launcher.ini",
                "chimes = 1\n"
                "achievement_mode = retroachievements\n"
                "ra_username = YuriHyuga\n"
                "ra_token = " + tok + "\n");
    const ra::StoredConfig cfg = ra::load_stored_config(root);
    CHECK(cfg.username == "YuriHyuga");
    CHECK(cfg.token == "tok_secret_42");
    CHECK(cfg.mode == ra::AchievementMode::RetroAchievements);
    std::printf("[PASS] stored_config\n");
}

void test_client_lifecycle(const std::filesystem::path &tmp) {
    ra::Client client;
    std::vector<std::uint8_t> fake_ram(65536, 0x33);
    const bool ok = client.init([&](std::uint32_t addr, std::uint8_t *buf, std::uint32_t n) -> std::uint32_t {
        if (addr >= fake_ram.size()) return 0;
        const std::uint32_t avail = static_cast<std::uint32_t>(fake_ram.size() - addr);
        const std::uint32_t take = n < avail ? n : avail;
        std::memcpy(buf, fake_ram.data() + addr, take);
        return take;
    }, tmp / "badges");
    CHECK(ok);

    auto snap = client.snapshot();
    CHECK(snap.initialized);
    CHECK(!snap.logged_in);
    CHECK(!snap.game_loaded);

    client.do_frame();
    client.idle();
    client.reset();
    client.load_state_sidecar(tmp / "missing.state");
    CHECK(!client.save_state_sidecar(tmp / "nogame.state"));
    client.shutdown();
    std::printf("[PASS] client_lifecycle\n");
}

} // namespace

int main() {
    std::error_code ec;
    const std::filesystem::path tmp = std::filesystem::temp_directory_path(ec) / "nocturne_ra_test";
    std::filesystem::remove_all(tmp, ec);

    test_mode_parsing();
    test_dpapi_roundtrip();
    test_ps1_and_ps2_disc_hashers(tmp);
    test_stored_config(tmp);
    test_client_lifecycle(tmp);

    std::filesystem::remove_all(tmp, ec);
    std::printf("ALL RA TESTS PASSED\n");
    return 0;
}
