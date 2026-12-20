// Written by NFG.
#include "build_stamp.hpp"
#include "card_text.hpp"
#include "i18n.hpp"
#include "launcher_app.hpp"
#include "launcher_bugreport.hpp"
#include "launcher_data.hpp"
#include "launcher_gpu_probe.hpp"
#include "launcher_setup_scan.hpp"
#include "mod_engine.hpp"
#include "nfg_card_packs.hpp"
#include "achievements.hpp"
#include "psx_game_state.hpp"
#include "ring_detect.hpp"
#include "turbo_load.hpp"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

int g_fails = 0;

void check(bool cond, const char *msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_fails;
    }
}

void test_catalog_and_settings_roundtrip() {
    // The type tabs follow RetroAchievements' types: All, Progression, Win Condition, Missable, then the rest.
    {
        static constexpr int kExp[5] = {-1, 1, 2, 3, 0};
        for (int i = 0; i < 5; ++i) {
            check(achievements::kGalleryTierTabs[static_cast<std::size_t>(i)].tier_filter == kExp[i],
                  "kGalleryTierTabs follows RA's achievement types");
        }
    }

    // Comment-preserving keys.ini round-trip test
    const std::filesystem::path tmp_ini = std::filesystem::temp_directory_path() / "sh2_launcher_test_keys.ini";
    {
        std::ofstream out(tmp_ini, std::ios::binary);
        out << "# Custom Header Comment\n"
               "settings_schema = 2\n"
               "dpad_up = Up\n"
               "cross = X\n"
               "scale = 2\n"
               "gpu_api = dx12\n"
               "# Trailing comment\n";
    }
    auto s = launcher::load_settings(tmp_ini);
    check(s.scale == 2 && s.gpu_api == "dx12", "initial keys.ini parsed accurately");

    s.scale = 6;
    s.gpu_api = "vulkan";
    s.aspect = 1;
    s.ssao = 45;
    s.bloom = 30;
    s.filmic = true;
    s.toast_theme = 2;
    s.launcher_hide_on_play = false;
    s.launcher_fullscreen = true;
    check(launcher::save_settings(tmp_ini, s), "save_settings wrote keys.ini cleanly");

    std::ifstream in(tmp_ini, std::ios::binary);
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    check(raw.find("# Custom Header Comment") != std::string::npos, "keys.ini top comment preserved");
    check(raw.find("cross = X") != std::string::npos, "keys.ini keybindings preserved");
    check(raw.find("# Trailing comment") != std::string::npos, "keys.ini trailing comment preserved");

    auto s2 = launcher::load_settings(tmp_ini);
    check(s2.scale == 6 && s2.gpu_api == "vulkan" && s2.ssao == 45 && s2.bloom == 30 &&
          s2.filmic && s2.toast_theme == 2 && !s2.launcher_hide_on_play && s2.launcher_fullscreen,
          "all modified launcher & graphics settings round-tripped verbatim");

    std::error_code ec;
    std::filesystem::remove(tmp_ini, ec);

    // First-run keys.ini creation preserves default keybindings & high scale (12x),
    // and normalizes any legacy high FPS cap back to locked native 60 FPS.
    const std::filesystem::path fresh_ini = std::filesystem::temp_directory_path() / "sh2_launcher_fresh_keys.ini";
    std::filesystem::remove(fresh_ini, ec);
    launcher::Settings fs_set;
    fs_set.scale = 12;
    fs_set.fps_cap = "240";
    check(launcher::save_settings(fresh_ini, fs_set), "first-run save_settings creates fresh keys.ini");
    {
        std::ifstream fin(fresh_ini, std::ios::binary);
        std::string fraw((std::istreambuf_iterator<char>(fin)), std::istreambuf_iterator<char>());
        check(fraw.find("cross       = X") != std::string::npos && fraw.find("dpad_up     = Up") != std::string::npos,
              "first-run save_settings seeds default keybindings & comments");
    }
    const auto fs_reloaded = launcher::load_settings(fresh_ini);
    check(fs_reloaded.scale == 12 && fs_reloaded.fps_cap == "60",
          "scale=12 round-trips cleanly and legacy fps_cap normalizes to locked 60");
    std::filesystem::remove(fresh_ini, ec);
}

void test_slots_backup_and_launch_cmd() {
    const std::filesystem::path tmp_root = std::filesystem::temp_directory_path() / "sh2_launcher_mock_root";
    std::error_code ec;
    std::filesystem::remove_all(tmp_root, ec);
    const std::filesystem::path gdir = tmp_root / "games" / "sh2-covenant";
    std::filesystem::create_directories(gdir / "states", ec);
    std::filesystem::create_directories(gdir / "disc1_files", ec);
    std::filesystem::create_directories(gdir / "disc2_files", ec);
    {
        std::ofstream(gdir / "SH2C.exe") << "exe";
        std::ofstream(gdir / "disc1_files" / "disc_manifest.tsv") << "m1";
        std::ofstream(gdir / "disc2_files" / "disc_manifest.tsv") << "m2";
        std::ofstream(gdir / "memcard.ps2", std::ios::binary) << "PS2MEMCARD_TEST_PAYLOAD";
        std::ofstream(gdir / "states" / "slot_0.state", std::ios::binary) << "STATE_DATA_1234";
        std::ofstream(gdir / "states" / "slot_0.meta")
            << "timestamp=2026-11-20 00:30:00\ndisc=2\narea=Yokohama\nlevel=48\nplaytime=7560\n";
        // Write synthetic 16x12 PS2THB1 RGB24 thumbnail
        std::ofstream tf(gdir / "states" / "slot_0.thumb", std::ios::binary);
        static constexpr char kMagic[8] = {'P', 'S', '2', 'T', 'H', 'B', '1', 0};
        const std::uint32_t w = 16, h = 12;
        tf.write(kMagic, 8);
        tf.write(reinterpret_cast<const char *>(&w), 4);
        tf.write(reinterpret_cast<const char *>(&h), 4);
        std::vector<std::uint8_t> rgb(w * h * 3, 0x80u);
        tf.write(reinterpret_cast<const char *>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
    }

    launcher::LauncherState st;
    st.game_id = launcher::GameId::Covenant;
    st.paths.root_dir = tmp_root;
    launcher::refresh_all(st);

    check(st.ready_to_play && st.exe_present, "mock Covenant installation detected as ready to play via games/sh2-covenant/SH2C.exe");
    check(st.occupied_slots == 1 && st.latest_slot == 0, "Slot 0 detected as occupied & latest");
    check(st.slots[0].area == "Yokohama" && st.slots[0].max_level == 48 && st.slots[0].disc == 2,
          "Slot 0 metadata parsed accurately");
    check(st.slots[0].has_thumb && st.slots[0].thumb_w == 16 && st.slots[0].thumb_h == 12 &&
          st.slots[0].thumb_bgra.size() == 192u, "Slot 0 PS2THB1 thumbnail decoded to BGRA");

    // Verify Trilogy summaries: Covenant ready; no game has an RA list until it has been played with RA on
    {
        const auto sums = launcher::load_trilogy_summaries(tmp_root);
        check(!sums[0].exe_present && !sums[0].ready_to_play && sums[0].trophies_total == 0, "SH1 summary has no RA list yet");
        check(sums[1].exe_present && sums[1].ready_to_play && sums[1].trophies_total == 0 && sums[1].occupied_slots == 1,
              "Covenant summary reports ready to play with 1 save slot and no RA list yet");
        check(!sums[2].exe_present && !sums[2].ready_to_play && sums[2].trophies_total == 0, "FTNW summary has no RA list yet");
    }

    // Verify global launcher.ini round-trip
    {
        launcher::GlobalLauncherConfig gcfg;
        gcfg.chimes = false;
        gcfg.auto_enter_last_game = true;
        gcfg.last_game = launcher::GameId::ShadowHearts1;
        check(launcher::save_global_config(tmp_root, gcfg), "save_global_config writes launcher.ini cleanly");
        const auto g2 = launcher::load_global_config(tmp_root);
        check(!g2.chimes && g2.auto_enter_last_game && g2.last_game == launcher::GameId::ShadowHearts1,
              "global launcher.ini round-trips chimes, auto_enter_last_game, and last_game");
    }

    // Verify launch command targets games/sh2-covenant/SH2C.exe with both discs and optional --load-slot
    const std::wstring cmd_win = launcher::build_launch_command(st.paths, false);
    const std::wstring cmd_fs = launcher::build_launch_command(st.paths, true);
    const std::wstring cmd_slot = launcher::build_launch_command(st.paths, false, 3);
    const std::wstring cmd_auto = launcher::build_launch_command(st.paths, false, 10);
    check(cmd_win.find(L"SH2C.exe") != std::wstring::npos, "launch command targets games/sh2-covenant/SH2C.exe");
    check(cmd_win.find(L"--disc ") != std::wstring::npos && cmd_win.find(L"--disc2 ") != std::wstring::npos,
          "launch command passes Disc 1 and Disc 2");
    check(cmd_win.find(L"--window") != std::wstring::npos && cmd_fs.find(L"--fullscreen") != std::wstring::npos,
          "launch command toggles --window and --fullscreen accurately");
    check(cmd_win.find(L"--load-slot") == std::wstring::npos && cmd_slot.find(L"--load-slot 3") != std::wstring::npos &&
          cmd_auto.find(L"--load-slot auto") != std::wstring::npos,
          "launch command appends --load-slot N and --load-slot auto accurately");

    // Verify dedicated autosave.state discovery and deletion
    {
        std::ofstream(gdir / "states" / "autosave.state", std::ios::binary) << "AUTOSTATE";
        std::ofstream(gdir / "states" / "autosave.meta") << "area=Paris\nlevel=32\ndisc=1\nplaytime=7200\n";
        launcher::load_save_slots(st);
        check(st.autosave_slot.exists && st.autosave_slot.area == "Paris" && st.autosave_slot.max_level == 32,
              "load_save_slots discovers autosave.state and metadata");
        check(launcher::delete_save_slot(st.paths, 10) && !std::filesystem::exists(gdir / "states" / "autosave.state", ec),
              "delete_save_slot(10) removes autosave.state cleanly");
    }

    // Verify VU1 microprogram cache scanner detects baked vs unbaked recordings
    std::filesystem::create_directories(tmp_root / "generated" / "sh2-covenant", ec);
    std::filesystem::create_directories(gdir / "vu1", ec);
    std::ofstream(tmp_root / "generated" / "sh2-covenant" / "vu1_table.cpp")
        << "const ps2::vu::Program kVuPrograms[] = {\n"
        << "    {0x0123456789abcdefull, vu1_0123456789ABCDEF, 1},\n"
        << "};\n";
    std::ofstream(gdir / "vu1" / "0123456789ABCDEF_0100.bin") << "baked";
    std::ofstream(gdir / "vu1" / "FEDCBA9876543210_0200.bin") << "new";
    launcher::evaluate_health(st);
    check(st.vu1_cache.baked_programs == 1 && st.vu1_cache.captured_unique == 2 && st.vu1_cache.unbaked_count == 1,
          "VU1 health scan detects baked vs newly captured unbaked microprograms");

    // Verify timestamped memcard backup
    std::filesystem::path bkp;
    std::string bmsg;
    check(launcher::backup_memcard(st.paths, &bkp, &bmsg) && std::filesystem::is_regular_file(bkp, ec),
          "backup_memcard creates timestamped .ps2 backup");

    // Verify per-game HD Texture Pack discovery, enable/disable, priority reordering & keys.ini persistence
    std::filesystem::create_directories(gdir / "mods" / "textures" / "HD_UI", ec);
    std::filesystem::create_directories(gdir / "mods" / "textures" / "HD_World", ec);
    std::filesystem::create_directories(gdir / "mods" / "fmv", ec);
    {
        std::ofstream(gdir / "mods" / "textures" / "HD_UI" / "0123456789abcdef.png") << "png1";
        std::ofstream(gdir / "mods" / "textures" / "HD_World" / "fedcba9876543210.png") << "png2";
        std::ofstream(gdir / "mods" / "fmv" / "0011223344556677.mp4") << "mp4data";
    }
    launcher::refresh_all(st);
    check(st.texture_packs.size() == 2 && st.fmv_mods.mp4_count == 1, "discovers 2 texture packs and 1 FMV .mp4");
    check(launcher::move_texture_pack(st, 1, -1) && st.texture_packs[0].name == "HD_World", "move_texture_pack reorders priority");
    check(launcher::toggle_texture_pack(st, 1) && !st.texture_packs[1].enabled, "toggle_texture_pack disables pack");
    st.settings.tex_dump = true;
    st.settings.fmv_dump = true;
    st.settings.true_widescreen = false;
    st.settings.autosave = false;
    check(launcher::save_settings(st.paths.keys_ini, st.settings), "save_settings writes HD mod & Wave 3 settings");
    const auto reloaded = launcher::load_settings(st.paths.keys_ini);
    check(reloaded.tex_dump && reloaded.fmv_dump && reloaded.texture_packs == "HD_World,!HD_UI" &&
          !reloaded.true_widescreen && !reloaded.autosave && reloaded.cover_mode == "crest",
          "HD texture pack order, true_widescreen, autosave, and default cover_mode=crest round-trip through keys.ini");
    {
        auto auto_cov = reloaded;
        auto_cov.cover_mode = "auto";
        check(launcher::save_settings(st.paths.keys_ini, auto_cov) &&
              launcher::load_settings(st.paths.keys_ini).cover_mode == "auto",
              "cover_mode=auto round-trips through keys.ini");
    }

    // Verify clear_live_caches removes both files and work subdirectories (ee-live/work-*, vu1-live/*)
    std::filesystem::create_directories(gdir / "ee-live" / "work-001", ec);
    std::filesystem::create_directories(gdir / "vu1-live" / "sub-002", ec);
    std::ofstream(gdir / "ee-live" / "work-001" / "gen.cpp") << "x";
    std::ofstream(gdir / "vu1-live" / "sub-002" / "vu.dll") << "y";
    std::ofstream(gdir / "vu1-live" / "cached.dll") << "z";
    const int cleared = launcher::clear_live_caches(st.paths);
    check(cleared >= 3 && !std::filesystem::exists(gdir / "ee-live" / "work-001", ec) &&
          !std::filesystem::exists(gdir / "vu1-live" / "sub-002", ec),
          "clear_live_caches removes ee-live/work-* and vu1-live/* subdirectories");

    // Verify Koudelka save-state parity: legacy root slot_N.state auto-migration, .meta + PS2THB1 .thumb, and Koudelka_*.png screenshots
    {
        const std::filesystem::path kdir = tmp_root / "games" / "koudelka";
        const std::filesystem::path kstates = kdir / "states";
        const std::filesystem::path kshots = tmp_root / "koudelka_shots";
        std::filesystem::create_directories(kdir, ec);
        std::filesystem::create_directories(kshots, ec);
        std::ofstream(kdir / "slot_0.state", std::ios::binary) << "PSXSTAT2_LEGACY";
        std::filesystem::create_directories(kstates, ec);
        std::ofstream(kstates / "slot_2.state", std::ios::binary) << "PSXSTAT2_SLOT2";
        std::ofstream(kstates / "slot_2.meta") << "timestamp=2026-11-21 20:00:00\nframe=1200\ndisc=2\narea=Nemeton Monastery (Disc 2)\nplaytime=20.00\n";
        {
            std::ofstream tf(kstates / "slot_2.thumb", std::ios::binary);
            static constexpr char kMagic[8] = {'P', 'S', '2', 'T', 'H', 'B', '1', 0};
            const std::uint32_t tw = 160u, th = 112u;
            tf.write(kMagic, 8);
            tf.write(reinterpret_cast<const char *>(&tw), 4);
            tf.write(reinterpret_cast<const char *>(&th), 4);
            std::vector<char> rgb(160u * 112u * 3u, 0x40);
            tf.write(rgb.data(), static_cast<std::streamsize>(rgb.size()));
        }
        std::ofstream(kshots / "Koudelka_2026-11-21_20-00-00.png", std::ios::binary) << "PNG";

        launcher::LauncherState kst;
        kst.game_id = launcher::GameId::Koudelka;
        kst.paths = launcher::resolve_paths(tmp_root, launcher::GameId::Koudelka);
        kst.paths.screenshots_dir = kshots;
        launcher::load_save_slots(kst);
        launcher::load_screenshots(kst);
        check(kst.occupied_slots == 2 && kst.slots[0].exists &&
                  std::filesystem::is_regular_file(kstates / "slot_0.state", ec) &&
                  !std::filesystem::exists(kdir / "slot_0.state", ec),
              "Koudelka legacy root slot_0.state auto-migrated to states/slot_0.state");
        check(kst.slots[2].exists && kst.slots[2].disc == 2 && kst.slots[2].has_thumb &&
                  kst.slots[2].thumb_w == 160 && kst.slots[2].thumb_h == 112 &&
                  kst.slots[2].area == "Nemeton Monastery (Disc 2)",
              "Koudelka slot_2 loads .meta and 160x112 PS2THB1 .thumb cleanly");
        check(kst.screenshots.size() == 1 && kst.screenshots[0].filename == "Koudelka_2026-11-21_20-00-00.png",
              "Koudelka_ prefixed screenshots discovered by Launcher");
        check(launcher::delete_save_slot(kst.paths, 2) && !std::filesystem::exists(kstates / "slot_2.state", ec) &&
                  !std::filesystem::exists(kstates / "slot_2.thumb", ec),
              "Koudelka delete_save_slot removes .state, .meta, and .thumb");
    }

    // Verify Update Channel persistence in launcher.ini + update check JSON parser
    {
        launcher::GlobalLauncherConfig gcfg;
        gcfg.update_channel = "nightly";
        check(launcher::save_global_config(tmp_root, gcfg), "save_global_config writes update_channel");
        const auto gread = launcher::load_global_config(tmp_root);
        check(gread.update_channel == "nightly", "load_global_config reads update_channel=nightly");
        check(!gread.auto_update, "Auto Update is off by default");
        gcfg.auto_update = true;
        check(launcher::save_global_config(tmp_root, gcfg), "save_global_config writes auto_update");
        check(launcher::load_global_config(tmp_root).auto_update, "load_global_config reads auto_update=on");
        gcfg.auto_update = false;
        check(launcher::save_global_config(tmp_root, gcfg) && !launcher::load_global_config(tmp_root).auto_update,
              "auto_update=off round-trips");

        const auto parsed = launcher::parse_update_check_json(
            R"({"ok": true, "channel": "nightly", "local_short": "78421ca", "local_date": "2026-11-21", "remote_short": "d53129e", "remote_date": "2026-11-21", "remote_subject": "Add standalone installer", "update_available": true})");
        check(parsed.ok && parsed.update_available && parsed.channel == "nightly" &&
                  parsed.local_short == "78421ca" && parsed.remote_short == "d53129e" &&
                  parsed.remote_subject == "Add standalone installer",
              "parse_update_check_json parses GitHub check payload cleanly");
        check(parsed.changes.empty() && parsed.changes_total == 0,
              "parse_update_check_json: an older updater without a change list gives none");

        const auto withlist = launcher::parse_update_check_json(
            R"J({"ok": true, "channel": "nightly", "remote_subject": "\u00c9migr\u00e9 \ud83d\udd77 fix", "update_available": true, )J"
            R"J("changes": ["Newest \"quoted\" change (b519dc2)", "docs: \u00c9migr\u00e9 Collection (cfba580)", "a\\b \ud83d\udd77 (c035a19)"], "changes_total": 13})J");
        check(withlist.ok && withlist.remote_subject == "\xC3\x89migr\xC3\xA9 \xF0\x9F\x95\xB7 fix",
              "parse_update_check_json decodes \\u escapes and surrogate pairs to UTF-8");
        check(withlist.changes.size() == 3 && withlist.changes[0] == "Newest \"quoted\" change (b519dc2)" &&
                  withlist.changes[1] == "docs: \xC3\x89migr\xC3\xA9 Collection (cfba580)" &&
                  withlist.changes[2] == "a\\b \xF0\x9F\x95\xB7 (c035a19)" && withlist.changes_total == 13,
              "parse_update_check_json reads the change list and its total");
        check(withlist.change_notes.size() == 3 && withlist.change_notes[0].empty() && withlist.change_notes[2].empty(),
              "parse_update_check_json: no change_notes (older updater) gives one empty note per change");

        const auto withnotes = launcher::parse_update_check_json(
            R"J({"ok": true, "update_available": true, "changes": ["A (1111111)", "B (2222222)", "C (3333333)"], )J"
            R"J("change_notes": ["", "Changing resolution now applies right away.", ""], "changes_total": 3})J");
        check(withnotes.changes.size() == 3 && withnotes.change_notes.size() == 3 && withnotes.change_notes[0].empty() &&
                  withnotes.change_notes[1] == "Changing resolution now applies right away." && withnotes.change_notes[2].empty(),
              "parse_update_check_json keeps change_notes lined up with changes, empty ones included");

        // Verify standalone install folder resolves scripts_root & build_cmd from launcher.ini source_repo
        const std::filesystem::path fake_repo = tmp_root / "fake_source_repo";
        const std::filesystem::path fake_inst = tmp_root / "standalone_install";
        std::filesystem::create_directories(fake_repo / "scripts", ec);
        std::filesystem::create_directories(fake_inst / "games" / "koudelka", ec);
        std::ofstream(fake_repo / "Shadow Hearts Nocturne Setup.cmd") << "@echo off\n";
        std::ofstream(fake_repo / "scripts" / "nocturne_update.py") << "# ok\n";
        launcher::GlobalLauncherConfig scfg;
        scfg.source_repo = fake_repo.string();
        scfg.update_channel = "nightly";
        check(launcher::save_global_config(fake_inst, scfg), "save_global_config writes source_repo");
        const auto spaths = launcher::resolve_paths(fake_inst, launcher::GameId::Koudelka);
        check(spaths.root_dir == std::filesystem::absolute(fake_inst, ec).lexically_normal() &&
                  spaths.scripts_root == fake_repo.lexically_normal() &&
                  spaths.build_cmd == (fake_repo / "Shadow Hearts Nocturne Setup.cmd").lexically_normal() &&
                  spaths.update_script == (fake_repo / "scripts" / "nocturne_update.py").lexically_normal(),
              "standalone custom install resolves scripts_root, Setup.cmd, and nocturne_update.py via source_repo");

        // Verify migrate_legacy_engine_binaries renames pre-rebrand EXEs or prunes duplicates cleanly
        const std::filesystem::path mig_root = tmp_root / "migrate_legacy_eng";
        std::filesystem::create_directories(mig_root / "engine", ec);
        std::ofstream(mig_root / "engine" / "nocturne_ps2.exe", std::ios::binary) << "LEGACY_PS2_BIN";
        std::ofstream(mig_root / "engine" / "nocturne_psx.exe", std::ios::binary) << "LEGACY_PSX_BIN";
        std::ofstream(mig_root / "engine" / "nfg_psx.exe", std::ios::binary) << "NEW_PSX_BIN";
        launcher::migrate_legacy_engine_binaries(mig_root);
        std::string renamed_ps2, kept_psx;
        {
            std::ifstream f1(mig_root / "engine" / "nfg_ps2.exe", std::ios::binary);
            std::getline(f1, renamed_ps2);
            std::ifstream f2(mig_root / "engine" / "nfg_psx.exe", std::ios::binary);
            std::getline(f2, kept_psx);
        }
        check(renamed_ps2 == "LEGACY_PS2_BIN" &&
                  !std::filesystem::exists(mig_root / "engine" / "nocturne_ps2.exe", ec) &&
                  kept_psx == "NEW_PSX_BIN" &&
                  !std::filesystem::exists(mig_root / "engine" / "nocturne_psx.exe", ec),
              "migrate_legacy_engine_binaries renames legacy EXEs and prunes duplicates");
    }

    std::filesystem::remove_all(tmp_root, ec);
}

void test_wave_c_packs_mods_playtime_and_save_bundle() {
    std::error_code ec;
    const std::filesystem::path tmp_root = std::filesystem::temp_directory_path() / "sh2_wave_c_test";
    std::filesystem::remove_all(tmp_root, ec);

    const std::filesystem::path gdir = tmp_root / "games" / "sh2-covenant";
    std::filesystem::create_directories(gdir / "texture_packs" / "SH2_4K_Portraits", ec);
    std::filesystem::create_directories(gdir / "video_packs" / "SH2_4K_Cutscenes", ec);
    std::filesystem::create_directories(gdir / "mods" / "hardcore_ring" / "files" / "DATA", ec);
    std::filesystem::create_directories(gdir / "mods" / "hardcore_ring" / "patches", ec);
    std::filesystem::create_directories(gdir / "mods" / "hardcore_ring" / "scripts", ec);
    std::filesystem::create_directories(gdir / "mods" / "alt_rebalance" / "files" / "DATA", ec);
    std::filesystem::create_directories(gdir / "states", ec);

    std::ofstream(gdir / "texture_packs" / "SH2_4K_Portraits" / "0123456789abcdef_0000000000000000_256x256.png", std::ios::binary) << "PNGDATA";
    std::ofstream(gdir / "video_packs" / "SH2_4K_Cutscenes" / "fedcba9876543210_intro.mp4", std::ios::binary) << "MP4DATA12345";

    std::ofstream(gdir / "mods" / "hardcore_ring" / "mod.json")
        << R"({"id":"hardcore_ring","name":"Hardcore Judgment Ring","author":"Odin","version":"2.1","description":"Tighter strike zones","priority":150})";
    std::ofstream(gdir / "mods" / "hardcore_ring" / "files" / "DATA" / "BTL_PARAM.BIN") << "MOD_BTL_1";
    std::ofstream(gdir / "mods" / "hardcore_ring" / "patches" / "ring.pnach")
        << "patch=1,EE,20100100,extended,000003E7\n";
    std::ofstream(gdir / "mods" / "hardcore_ring" / "scripts" / "hooks.lua")
        << "function on_boot()\n  write_u16(0x00100200, 0x1234)\nend\n"
        << "function on_frame()\n  write_u8(0x00100204, 0x7F)\nend\n";

    std::ofstream(gdir / "mods" / "alt_rebalance" / "mod.json")
        << R"({"id":"alt_rebalance","name":"Alt Enemy Rebalance","author":"Yuri","version":"1.0","priority":90})";
    std::ofstream(gdir / "mods" / "alt_rebalance" / "files" / "DATA" / "BTL_PARAM.BIN") << "MOD_BTL_2";

    // 1. Verify separated texture_packs/, video_packs/, and mods/ discovery + conflict detection
    launcher::LauncherState st;
    st.game_id = launcher::GameId::Covenant;
    st.paths = launcher::resolve_paths(tmp_root, launcher::GameId::Covenant);
    launcher::load_texture_packs(st);

    check(st.texture_packs.size() == 1 && st.texture_packs[0].name == "SH2_4K_Portraits" && st.texture_packs[0].png_count == 1,
          "Dedicated texture_packs/ directory discovered cleanly");
    check(st.video_packs.size() == 1 && st.video_packs[0].name == "SH2_4K_Cutscenes" && st.video_packs[0].mp4_count == 1 &&
              st.fmv_mods.mp4_count == 1,
          "Dedicated video_packs/ directory discovered cleanly");
    check(st.mods.size() == 2 && st.mods[0].name == "Hardcore Judgment Ring" &&
              st.mods[0].file_override_count == 1 && st.mods[0].pnach_patch_count == 1 && st.mods[0].lua_hook_count == 1,
          "Real mod.json + Layer 1/2/3 counts discovered cleanly from mods/");
    check(!st.mods[0].conflicts_with.empty() && !st.mods[1].conflicts_with.empty(),
          "Mod conflict detector flags two enabled mods overriding DATA/BTL_PARAM.BIN");

    check(launcher::toggle_mod(st, 1) && !st.mods[1].enabled && st.mods[0].conflicts_with.empty(),
          "Disabling conflicting mod clears conflict warning immediately");
    check(!st.mods[0].from_other_disc && !st.mods[1].from_other_disc,
          "Ordinary mods are not listed as extras from other discs");
    check(launcher::serialize_mods(st.mods) == "hardcore_ring,!alt_rebalance",
          "Disabled mods serialize as !Folder, the form the PS1 CD layer reads from keys.ini");
    {
        // Extras imported from other Koudelka discs carry nocturne_extra.json and get their own On/Off rows.
        launcher::LauncherState kst;
        kst.game_id = launcher::GameId::Koudelka;
        kst.paths = launcher::resolve_paths(tmp_root, launcher::GameId::Koudelka);
        const auto extra = kst.paths.mods_dir / "KoudelkaTestExtra";
        std::filesystem::create_directories(extra / "files", ec);
        std::ofstream(extra / "mod.json") << R"({"id":"kdl_extra_test","name":"Test Extra","default_enabled":true})";
        std::ofstream(extra / "nocturne_extra.json") << "{}";
        std::ofstream(extra / "files" / "MOVIE.STR") << "X";
        std::filesystem::create_directories(kst.paths.mods_dir / "PlainMod", ec);
        launcher::load_mods(kst);
        std::size_t extras = 0, idx = 0;
        for (std::size_t i = 0; i < kst.mods.size(); ++i) {
            if (kst.mods[i].from_other_disc) { ++extras; idx = i; }
        }
        check(extras == 1 && kst.mods[idx].name == "Test Extra" && kst.mods[idx].enabled,
              "Koudelka extra from another disc is tagged and starts on");
        check(!kst.paths.kdl_versions_script.empty() && kst.paths.kdl_versions_script.filename() == "koudelka_versions.py",
              "Koudelka paths point at scripts/koudelka_versions.py");
        check(launcher::toggle_mod(kst, idx) &&
                  kst.settings.active_mods.find("!KoudelkaTestExtra") != std::string::npos,
              "Turning a Koudelka extra off writes !Folder into active_mods");
    }

    // 2. Verify mod_engine::Engine runtime execution (Layer 1 file override, Layer 2 .pnach, Layer 3 Lua, Layer 4 C-API)
    mod_engine::Engine eng;
    eng.load_from_game_dir(gdir, "hardcore_ring,!alt_rebalance", true);
    check(eng.active_mod_count() == 1 && eng.file_override_count() == 1 && eng.patch_count() == 1 && eng.script_op_count() == 2,
          "mod_engine::Engine loads active mod layers and skips !disabled mods");
    check(!eng.resolve_file_override("DATA/BTL_PARAM.BIN").empty(),
          "mod_engine::Engine resolves Layer 1 virtual disc file override");
    check(eng.achievements_paused() && eng.achievements_paused_by().find(": .pnach") != std::string::npos,
          "A mod with .pnach patches pauses achievements and says why");

    // 2b. Achievements follow what a mod does, not what its mod.json says. A video swap stays cosmetic even when its manifest
    // asks to pause; a script pauses them the first time it changes the game, and the pause holds across a reload while the
    // mod stays on.
    std::filesystem::create_directories(gdir / "mods" / "video_swap_test" / "video", ec);
    std::filesystem::create_directories(gdir / "mods" / "video_swap_test" / "files", ec);
    std::ofstream(gdir / "mods" / "video_swap_test" / "mod.json")
        << R"({"id":"video_swap_test","name":"Video Swap","version":"1.0.0","coop_safe":false,"pauses_achievements":true})";
    std::ofstream(gdir / "mods" / "video_swap_test" / "video" / "fedcba9876543210_scene.mp4", std::ios::binary) << "MP4";
    std::ofstream(gdir / "mods" / "video_swap_test" / "files" / "MOVIE.STR", std::ios::binary) << "STR";
    std::filesystem::create_directories(gdir / "mods" / "hud_test" / "scripts", ec);
    std::ofstream(gdir / "mods" / "hud_test" / "mod.json") << R"({"id":"hud_test","name":"HUD Only","version":"1.0.0"})";
    std::ofstream(gdir / "mods" / "hud_test" / "scripts" / "hud.lua")
        << "function on_frame()\n  local v = read_u8(0x00100204)\n  hud_set(\"v\", \"Value\", tostring(v))\nend\n";
    std::filesystem::create_directories(gdir / "mods" / "cash_test" / "scripts", ec);
    std::ofstream(gdir / "mods" / "cash_test" / "mod.json") << R"({"id":"cash_test","name":"Cash Writer","version":"1.0.0"})";
    std::ofstream(gdir / "mods" / "cash_test" / "scripts" / "cash.lua")
        << "n = 0\nfunction on_frame()\n  n = n + 1\n  if n >= 3 then write_u32(0x00100400, 5000) end\nend\n";
    {
        std::vector<std::uint8_t> ram(0x200000u, 0u);
        const std::string off = ",!hardcore_ring,!alt_rebalance";
        mod_engine::Engine eng_ach;
        eng_ach.load_from_game_dir(gdir, "video_swap_test,hud_test,!cash_test" + off, true);
        eng_ach.on_boot(ram.data(), ram.size());
        for (int f = 0; f < 5; ++f) eng_ach.on_frame(ram.data(), ram.size());
        check(!eng_ach.achievements_paused(),
              "A video swap (even with pauses_achievements in mod.json) and a HUD script keep achievements on");

        eng_ach.load_from_game_dir(gdir, "video_swap_test,hud_test,cash_test" + off, true);
        eng_ach.on_boot(ram.data(), ram.size());
        eng_ach.on_frame(ram.data(), ram.size());
        check(!eng_ach.achievements_paused(), "A script that has not changed anything yet keeps achievements on");
        for (int f = 0; f < 4; ++f) eng_ach.on_frame(ram.data(), ram.size());
        check(eng_ach.achievements_paused() && eng_ach.achievements_paused_by().find("Cash Writer: write_u32") != std::string::npos &&
                  eng_ach.achievements_paused_by().find("Video Swap") == std::string::npos,
              "A script's first RAM write pauses achievements and names the mod and the call");
        eng_ach.set_coop_gameplay_paused(true);
        check(!eng_ach.achievements_paused(), "Suspending gameplay mods in Co-op also releases achievement pause");
        eng_ach.set_coop_gameplay_paused(false);

        eng_ach.load_from_game_dir(gdir, "video_swap_test,hud_test,cash_test" + off, true);
        check(eng_ach.achievements_paused(), "The pause holds across a mod reload while the mod stays on");
        eng_ach.load_from_game_dir(gdir, "video_swap_test,hud_test,!cash_test" + off, true);
        check(!eng_ach.achievements_paused(), "Turning the mod off releases the pause");
    }
    std::filesystem::remove_all(gdir / "mods" / "video_swap_test", ec);
    std::filesystem::remove_all(gdir / "mods" / "hud_test", ec);
    std::filesystem::remove_all(gdir / "mods" / "cash_test", ec);

    std::vector<std::uint8_t> fake_ram(0x200000u, 0u);
    eng.on_boot(fake_ram.data(), fake_ram.size());
    eng.on_frame(fake_ram.data(), fake_ram.size());
    std::uint32_t patched32 = 0;
    std::uint16_t lua16 = 0;
    std::memcpy(&patched32, fake_ram.data() + 0x00100100u, 4);
    std::memcpy(&lua16, fake_ram.data() + 0x00100200u, 2);
    check(patched32 == 999u && lua16 == 0x1234u && fake_ram[0x00100204u] == 0x7Fu,
          "mod_engine::Engine applies Layer 2 .pnach and Layer 3 Lua on_boot/on_frame writes accurately");

    NocturneModApiV1 capi = mod_engine::Engine::make_c_api("sh2-covenant", fake_ram.data(), static_cast<std::uint32_t>(fake_ram.size()));
    capi.write_u32(capi.guest_ram, capi.guest_ram_size, 0x00100300u, 0xDEADBEEFu);
    check(capi.read_u32(capi.guest_ram, capi.guest_ram_size, 0x00100300u) == 0xDEADBEEFu,
          "Layer 4 NocturneModApiV1 C-API reads and writes guest RAM accurately");

    // 3. Verify Playtime Tracker recording & save-slot playtime reconciliation
    check(launcher::record_playtime_session(st.paths, 5400.0, false), "record_playtime_session writes solo session");
    check(launcher::record_playtime_session(st.paths, 1800.0, true), "record_playtime_session writes coop session");
    launcher::load_playtime(st);
    check(st.playtime.sessions_count == 2 && st.playtime.solo_seconds >= 5399.0 &&
              st.playtime.coop_seconds >= 1799.0 && st.playtime.effective_total_seconds >= 7198.0,
          "load_playtime aggregates solo + coop sessions and effective_total_seconds");

    // 4. Verify .nocturne-save.zip Save & State Bundle Export & Import round-trip
    std::ofstream(st.paths.memcard_path, std::ios::binary) << "MEMCARD_PS2_PAYLOAD";
    std::ofstream(st.paths.achievements_json, std::ios::binary) << R"({"unlocked":{"first_blood":"2026-11-22"}})";
    std::ofstream(st.paths.states_dir / "slot_0.state", std::ios::binary) << "SLOT0_STATE_BYTES";
    std::ofstream(st.paths.states_dir / "slot_0.meta", std::ios::binary) << "area=Domremy Church\ndisc=1\n";

    std::filesystem::path bundle_path;
    std::string export_msg;
    check(launcher::export_save_bundle(st.paths, &bundle_path, &export_msg) &&
              std::filesystem::is_regular_file(bundle_path, ec) &&
              std::filesystem::file_size(bundle_path, ec) > 120u,
          "export_save_bundle creates valid .nocturne-save.zip archive");

    // Delete original files and restore from .nocturne-save.zip
    std::filesystem::remove(st.paths.memcard_path, ec);
    std::filesystem::remove(st.paths.states_dir / "slot_0.state", ec);
    std::string import_msg;
    check(launcher::import_save_bundle(st.paths, bundle_path, &import_msg) &&
              std::filesystem::is_regular_file(st.paths.memcard_path, ec) &&
              std::filesystem::is_regular_file(st.paths.states_dir / "slot_0.state", ec),
          "import_save_bundle verifies CRC-32 and restores memcard + save states from .nocturne-save.zip");

    std::filesystem::remove_all(tmp_root, ec);
}

void test_ra_list_and_koudelka_ram() {
    // Build synthetic 2 MiB PS1 RAM matching verified SLUS_010.51 layout
    std::vector<std::uint8_t> ram(0x200000u, 0u);
    auto wr_str = [&](std::uint32_t va, const char *s) {
        std::memcpy(ram.data() + (va - 0x80000000u), s, std::strlen(s) + 1);
    };
    auto wr8 = [&](std::uint32_t va, std::uint8_t v) { ram[va - 0x80000000u] = v; };
    auto wr16 = [&](std::uint32_t va, std::uint16_t v) { std::memcpy(ram.data() + (va - 0x80000000u), &v, 2); };
    auto wr32 = [&](std::uint32_t va, std::uint32_t v) { std::memcpy(ram.data() + (va - 0x80000000u), &v, 4); };

    wr_str(0x8001231Cu, "KoudelkaDiscNo");
    wr_str(0x8001705Cu, "Koudelka");

    const std::uint32_t root = 0x801A1E4Cu;
    const std::uint32_t p_kdl = 0x80190000u;
    const std::uint32_t p_edw = 0x80191000u;
    const std::uint32_t p_jam = 0x80192000u;
    wr32(0x800B4100u, root);
    wr32(root - 0x54u, p_kdl);
    wr32(root - 0x50u, p_edw);
    wr32(root - 0x4Cu, p_jam);

    auto init_actor = [&](std::uint32_t base, const char *name, std::uint8_t id,
                          std::uint32_t lv, std::uint32_t exp, std::uint16_t hpc, std::uint16_t hpm,
                          std::uint16_t mpc, std::uint16_t mpm, bool joined, bool active) {
        wr_str(base + 0x146u, name);
        wr8(base + 0x477u, static_cast<std::uint8_t>(lv));
        wr32(base + 0x2DCu, exp);
        wr16(base + 0x410u, hpc);
        wr16(base + 0x412u, hpm);
        wr16(base + 0x420u, mpc);
        wr16(base + 0x422u, mpm);
        for (int s = 0; s < 8; ++s) {
            wr8(base + 0x424u + static_cast<std::uint32_t>(s), 10u);
            wr8(base + 0x43Cu + static_cast<std::uint32_t>(s), 14u);
        }
        wr8(base + 0x4BAu, joined ? 1u : 0u);
        wr8(base + 0x4BBu, active ? 1u : 0u);
        wr8(base + 0x4BCu, id);
    };

    init_actor(p_kdl, "Koudelka", 0u, 1u, 0u, 169u, 169u, 22u, 22u, true, true);
    init_actor(p_edw, "Edward", 1u, 1u, 0u, 256u, 256u, 8u, 8u, false, false);
    init_actor(p_jam, "James", 2u, 1u, 0u, 225u, 225u, 40u, 40u, false, false);
    wr32(0x800B6B08u, 0x22u);
    wr32(0x800B42E8u, 600u);  // 10s playtime

    // The card drops and the co-op check still read Koudelka's party from RAM (host/psx_game_state.hpp).
    const auto snap = psx_state::inspect_ram(ram.data());
    check(snap.valid && snap.max_level == 1 && snap.joined_count == 1 &&
          snap.room_id == 0x22u && snap.playtime_frames == 600u,
          "psx_state::inspect_ram decodes synthetic SLUS_010.51 party snapshot cleanly");

    // Disc 4 layout seen on the player's saves: the old root holds junk, the GameManager party table has the actors.
    {
        const std::uint32_t gm = 0x801F1590u;
        const std::uint32_t table = 0x8015F070u;
        wr32(0x800AF470u, gm);
        wr32(gm + 0xB0u, table);
        wr32(table + 4u, p_kdl);
        wr32(table + 8u, p_edw);
        wr32(table + 0xCu, p_jam);
        wr32(root - 0x54u, 0u);
        wr32(root - 0x50u, 0u);
        wr32(root - 0x4Cu, 0x08E0000Fu);
        init_actor(p_kdl, "Koudelka", 0u, 41u, 0u, 900u, 900u, 476u, 476u, true, true);
        const auto d4 = psx_state::inspect_ram(ram.data());
        check(d4.valid && d4.max_level == 41 && d4.level[0] == 41 && d4.joined_count == 1,
              "psx_state::inspect_ram finds the party through the GameManager table when the old root is junk");
        wr32(0x800AF470u, 0u);
        wr32(root - 0x54u, p_kdl);
        wr32(root - 0x50u, p_edw);
        wr32(root - 0x4Cu, p_jam);
    }

    // Item glow runs only here: rooms yes; battles, scripted scenes, movies and a missing GameManager no.
    const auto in_room = [&](std::uint32_t overlay, std::uint32_t mode, std::uint32_t manager) {
        wr32(0x800B6DF0u, overlay);
        wr32(0x801F1590u + 0x378u, mode);
        wr32(0x800AF470u, manager);
        return psx_state::walking_in_room(ram.data());
    };
    check(in_room(4u, 1u, 0x801F1590u) && !in_room(5u, 2u, 0x801F1590u) && !in_room(4u, 2u, 0x801F1590u) &&
              !in_room(7u, 4u, 0x801F1590u) && !in_room(6u, 3u, 0x801F1590u) && !in_room(4u, 1u, 0u),
          "psx_state::walking_in_room is true only while exploring a room");

    // The launcher shows the RetroAchievements list the engine saved (metadata only).
    const std::filesystem::path tmp_root = std::filesystem::temp_directory_path() / "sh2_kdl_ra_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp_root, ec);
    launcher::LauncherState lst;
    lst.game_id = launcher::GameId::Koudelka;
    lst.paths = launcher::resolve_paths(tmp_root, launcher::GameId::Koudelka);
    launcher::load_trophies(lst);
    check(lst.trophies.empty() && lst.ra_game_title.empty(), "no saved RA list: the launcher shows the log-in / play-once state");

    std::vector<achievements::Entry> list(3);
    list[0].id = "1";
    list[0].title = "First";
    list[0].points = 5;
    list[0].unlocked = true;
    list[0].unlocked_at = "2026-12-10 18:00:00";
    list[1].id = "2";
    list[1].title = "Second";
    list[1].points = 10;
    list[1].tier = achievements::Tier::Progression;
    list[2].id = "3";
    list[2].title = "Third";
    list[2].points = 25;
    list[2].tier = achievements::Tier::WinCondition;
    list[2].unlocked = true;
    list[2].unlocked_at = "2026-12-10 19:00:00";
    std::filesystem::create_directories(lst.paths.root_dir / "user" / "ra", ec);
    {
        std::ofstream f(lst.paths.root_dir / "user" / "ra" / "koudelka.json", std::ios::binary);
        f << achievements::build_cached_list("Koudelka", "Tester", list);
    }
    launcher::load_trophies(lst);
    check(lst.trophies.size() == 3u && lst.trophies_unlocked == 2 && lst.ra_points_unlocked == 30u &&
              lst.ra_points_total == 40u && lst.ra_game_title == "Koudelka" && lst.ra_list_user == "Tester",
          "load_trophies reads the saved RA list: unlocks, points, game and user");
    check(lst.tier_total[static_cast<int>(achievements::Tier::Progression)] == 1 &&
              lst.tier_unlocked[static_cast<int>(achievements::Tier::WinCondition)] == 1,
          "load_trophies counts RA achievement types");

    std::filesystem::remove_all(tmp_root, ec);
}

void test_headless_d2d_renders(const std::string &dump_dir) {
    const std::filesystem::path root = std::filesystem::current_path();
    launcher::LauncherApp app(root);

    const std::filesystem::path out_dir = dump_dir.empty() ? std::filesystem::temp_directory_path() : std::filesystem::path(dump_dir);
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);

    // 1. Verify default startup lands on the 3-panel Gothic Trilogy Triptych
    check(app.current_page() == launcher::Page::Trilogy, "Launcher opens on Trilogy Triptych by default");
    {
        const std::filesystem::path p = out_dir / "launcher_trilogy.png";
        check(app.render_to_png(p, 1220, 740) && std::filesystem::is_regular_file(p, ec) && std::filesystem::file_size(p, ec) > 8000u,
              "Direct2D headless Trilogy Triptych render succeeded");
        if (dump_dir.empty()) std::filesystem::remove(p, ec);
    }
    {
        app.set_gamepad_nav_preview(true, "trilogy_card_1", true);
        const std::filesystem::path p = out_dir / "launcher_trilogy_gamepad.png";
        check(app.render_to_png(p, 1220, 740), "Direct2D Trilogy Triptych with gamepad focus ring succeeded");
        app.gamepad_navigate(0, -1);
        check(app.focused_id() == "trilogy_card_0", "Gamepad Up on vertical Animus timeline moves focus from Covenant -> Shadow Hearts 1");
        app.gamepad_navigate(0, -1);
        check(app.focused_id() == "trilogy_card_3", "Gamepad Up from Shadow Hearts 1 focuses Koudelka (1898)");
        app.gamepad_navigate(0, 1);
        check(app.focused_id() == "trilogy_card_0", "Gamepad Down from Koudelka returns to Shadow Hearts 1");
        app.gamepad_navigate(1, 0);
        check(app.focused_id() == "animus_play_now", "Gamepad Right from vertical timeline jumps to Play/Continue CTA");
        app.set_gamepad_nav_preview(false, "", false);
        if (dump_dir.empty()) std::filesystem::remove(p, ec);
    }

    // 2. Render Koudelka prequel, Shadow Hearts 1 (blood-moon) & From the New World (1929 Art-Deco) hubs
    {
        app.select_game(launcher::GameId::Koudelka, true);
        check(app.active_game() == launcher::GameId::Koudelka && app.current_page() == launcher::Page::Home,
              "Selecting Koudelka opens its dedicated Home hub");
        const std::filesystem::path kdl_home = out_dir / "launcher_koudelka_home.png";
        check(app.render_to_png(kdl_home, 1220, 740), "Direct2D Koudelka Home hub render succeeded");
        app.set_page(launcher::Page::Trophies);
        const std::filesystem::path kdl_tr = out_dir / "launcher_koudelka_trophies.png";
        check(app.render_to_png(kdl_tr, 1220, 740), "Direct2D Koudelka 50-Trophy Gallery page render succeeded");

        // The hats card (Beta), off and on
        {
            const bool beta_before = app.global_config().experimental_beta;
            app.global_config().experimental_beta = true;
            const launcher::Settings before = app.state().settings;
            app.set_page(launcher::Page::Settings);
            app.set_settings_subtab(2);
            for (const bool on : {false, true}) {
                app.state().settings.kdl_hats.on = on;
                app.state().settings.kdl_hats.size = {100, 70, 130};
                app.state().settings.kdl_hats.height = {0, -10, 25};
                const std::filesystem::path png = out_dir / (on ? "launcher_koudelka_hats_on.png" : "launcher_koudelka_hats_off.png");
                check(app.render_to_png(png, 1220, 1100), "Koudelka hats card render succeeded");
                if (dump_dir.empty()) std::filesystem::remove(png, ec);
            }
            app.state().settings = before;
            app.global_config().experimental_beta = beta_before;
        }

        // The message before subtitles are made (Beta). It closes by itself when Beta goes off.
        const bool beta_was = app.global_config().experimental_beta;
        app.global_config().experimental_beta = true;
        app.set_page(launcher::Page::Tools);
        app.open_kdl_subtitles_modal();
        const std::filesystem::path kdl_subs = out_dir / "launcher_koudelka_subtitles.png";
        check(app.render_to_png(kdl_subs, 1220, 740) && app.any_modal_open(), "Koudelka subtitle message render succeeded");
        if (dump_dir.empty()) std::filesystem::remove(kdl_subs, ec);
        const std::string lang_was = nocturne::i18n::active_code();
        for (const char *lang : {"de", "ru", "ja"}) {
            nocturne::i18n::set_language(lang);
            const std::filesystem::path p = out_dir / (std::string("launcher_koudelka_subtitles_") + lang + ".png");
            check(app.render_to_png(p, 1220, 740), "Koudelka subtitle message renders in a longer language");
            if (dump_dir.empty()) std::filesystem::remove(p, ec);
        }
        nocturne::i18n::set_language(lang_was);
        app.global_config().experimental_beta = false;
        const std::filesystem::path kdl_off = out_dir / "launcher_koudelka_subtitles_off.png";
        check(app.render_to_png(kdl_off, 1220, 740) && !app.any_modal_open(), "The subtitle message closes when Beta is off");
        std::filesystem::remove(kdl_off, ec);
        app.global_config().experimental_beta = beta_was;

        app.select_game(launcher::GameId::ShadowHearts1, true);
        check(app.active_game() == launcher::GameId::ShadowHearts1 && app.current_page() == launcher::Page::Home,
              "Selecting Shadow Hearts 1 opens its dedicated Home hub");
        const std::filesystem::path sh1_home = out_dir / "launcher_sh1_home.png";
        check(app.render_to_png(sh1_home, 1220, 740), "Direct2D Shadow Hearts 1 Home hub render succeeded");
        app.set_page(launcher::Page::Trophies);
        const std::filesystem::path sh1_tr = out_dir / "launcher_sh1_trophies.png";
        check(app.render_to_png(sh1_tr, 1220, 740), "Direct2D Shadow Hearts 1 Chronicle-In-Progress Trophy page succeeded");

        app.select_game(launcher::GameId::FromTheNewWorld, true);
        const std::filesystem::path sh3_home = out_dir / "launcher_sh3_home.png";
        check(app.render_to_png(sh3_home, 1220, 740), "Direct2D From the New World Home hub render succeeded");
        app.set_page(launcher::Page::Trophies);
        const std::filesystem::path sh3_tr = out_dir / "launcher_sh3_trophies.png";
        check(app.render_to_png(sh3_tr, 1220, 740), "Direct2D From the New World 75-Trophy Gallery page render succeeded");
        if (dump_dir.empty()) {
            std::filesystem::remove(kdl_home, ec);
            std::filesystem::remove(kdl_tr, ec);
            std::filesystem::remove(sh1_home, ec);
            std::filesystem::remove(sh1_tr, ec);
            std::filesystem::remove(sh3_home, ec);
            std::filesystem::remove(sh3_tr, ec);
        }
    }

    // 3. Enter Covenant hub and verify all 5 pages + reordered far-right Covenant trophy tab
    app.select_game(launcher::GameId::Covenant, true);
    auto &st = app.state();
    // A filled RA list, as the engine would have saved it, so the RetroAchievements page draws its list view.
    st.trophies.clear();
    for (int i = 0; i < 24; ++i) {
        launcher::TrophyEntry t;
        t.id = std::to_string(1000 + i);
        t.title = "Achievement " + std::to_string(i);
        t.description = "Description " + std::to_string(i);
        t.points = static_cast<unsigned>(5 + i);
        t.tier = static_cast<achievements::Tier>(i % static_cast<int>(achievements::Tier::Count));
        t.unlocked = (i % 3) == 0;
        if (t.unlocked) {
            t.unlocked_at = "2026-11-20 00:45:00";
            ++st.trophies_unlocked;
            ++st.tier_unlocked[static_cast<int>(t.tier)];
        }
        ++st.tier_total[static_cast<int>(t.tier)];
        st.trophies.push_back(std::move(t));
    }

    struct RenderJob { launcher::Page page; const char *file; };
    const RenderJob jobs[5] = {
        {launcher::Page::Home, "launcher_home.png"},
        {launcher::Page::Settings, "launcher_settings.png"},
        {launcher::Page::Trophies, "launcher_trophies.png"},
        {launcher::Page::SavesMedia, "launcher_saves.png"},
        {launcher::Page::Tools, "launcher_tools.png"},
    };
    for (const auto &j : jobs) {
        app.set_page(j.page);
        if (j.page == launcher::Page::Trophies) {
            app.set_trophy_tier(-1);
        }
        const std::filesystem::path p = out_dir / j.file;
        const bool ok = app.render_to_png(p, 1220, 740);
        check(ok && std::filesystem::is_regular_file(p, ec) && std::filesystem::file_size(p, ec) > 8000u,
              "Direct2D headless page render succeeded");
        if (dump_dir.empty()) std::filesystem::remove(p, ec);
    }
    // With Beta on, the PS2 Graphics page gets a fifth one-click preset (NFG Hardware) in the same row.
    {
        const bool beta_was = app.global_config().experimental_beta;
        app.global_config().experimental_beta = true;
        app.set_page(launcher::Page::Settings);
        const std::filesystem::path p = out_dir / "launcher_settings_beta.png";
        check(app.render_to_png(p, 1220, 740) && std::filesystem::file_size(p, ec) > 8000u,
              "Settings render with Beta on (NFG Hardware preset row) succeeded");
        if (dump_dir.empty()) std::filesystem::remove(p, ec);
        app.set_settings_subtab(2);
        const std::filesystem::path gp = out_dir / "launcher_settings_gameplay_beta.png";
        check(app.render_to_png(gp, 1220, 740) && std::filesystem::file_size(gp, ec) > 8000u,
              "Gameplay settings render with Beta on (Button Icons row) succeeded");
        if (dump_dir.empty()) std::filesystem::remove(gp, ec);
        app.set_settings_subtab(0);
        app.global_config().experimental_beta = beta_was;
    }
    // Verify scrolled Settings NEVER registers HitRegions overlapping the titlebar (y < 46)
    app.set_page(launcher::Page::Settings);
    app.set_settings_scroll(200.0f);
    {
        const std::filesystem::path p = out_dir / "launcher_settings_scrolled_tmp.png";
        check(app.render_to_png(p, 1220, 740), "Scrolled Settings render succeeded");
        check(!app.any_non_titlebar_hit_in_y_band(0.0f, 46.0f),
              "Scrolled Settings does NOT register HitRegions overlapping the titlebar (y < 46)");
        std::filesystem::remove(p, ec);
    }
    app.set_settings_scroll(0.0f);

    // Verify > 10 HD texture packs scroll cleanly without leaking HitRegions above list viewport
    app.set_page(launcher::Page::Tools);
    app.set_tools_subtab(1);
    {
        const auto saved_packs = app.state().texture_packs;
        app.state().texture_packs.clear();
        for (int i = 0; i < 12; ++i) {
            launcher::TexturePackInfo pk;
            pk.name = "Community_HD_Pack_" + std::to_string(i + 1);
            pk.png_count = static_cast<std::size_t>(100 + i * 25);
            pk.bytes = static_cast<std::uint64_t>(16ull + i) * 1024ull * 1024ull;
            pk.enabled = (i % 3 != 2);
            app.state().texture_packs.push_back(std::move(pk));
        }
        app.set_tools_mods_scroll(180.0f);
        const std::filesystem::path p = out_dir / "launcher_mods_scroll_tmp.png";
        check(app.render_to_png(p, 1220, 740), "Scrolled >10 HD texture packs render succeeded");
        check(!app.any_non_titlebar_hit_in_y_band(0.0f, 46.0f),
              "Scrolled HD texture pack list does NOT leak HitRegions into titlebar");
        std::filesystem::remove(p, ec);
        app.set_tools_mods_scroll(0.0f);
        app.state().texture_packs = saved_packs;
    }
    {
        const std::filesystem::path p = out_dir / "launcher_mods.png";
        const bool ok = app.render_to_png(p, 1220, 740);
        check(ok && std::filesystem::is_regular_file(p, ec) && std::filesystem::file_size(p, ec) > 8000u,
              "Direct2D headless Tools > HD Packs & Mods render succeeded");
        if (dump_dir.empty()) std::filesystem::remove(p, ec);

        // Verify Video Packs tab (mode 1) and Gameplay Mods tab (mode 2) Direct2D rendering
        app.set_packs_view_mode(1);
        const std::filesystem::path p_vid = out_dir / "launcher_video_packs.png";
        check(app.render_to_png(p_vid, 1220, 740), "Direct2D Tools > Video Packs tab render succeeded");
        if (dump_dir.empty()) std::filesystem::remove(p_vid, ec);

        app.set_packs_view_mode(2);
        const std::filesystem::path p_gmod = out_dir / "launcher_gameplay_mods.png";
        check(app.render_to_png(p_gmod, 1220, 740), "Direct2D Tools > Gameplay Mods tab render succeeded");
        if (dump_dir.empty()) std::filesystem::remove(p_gmod, ec);
        app.set_packs_view_mode(0);
    }
    app.set_tools_subtab(0);

    // Verify Gamepad spatial navigation, page cycling, slider adjustment, and antique-gold focus ring rendering
    {
        app.set_page(launcher::Page::Home);
        app.set_gamepad_nav_preview(true, "home_play", true);
        const std::filesystem::path gp_png = out_dir / "launcher_home_gamepad.png";
        check(app.render_to_png(gp_png, 1220, 740), "Home render with gamepad focus ring & PlayStation legend succeeded");
        app.gamepad_navigate(+1, 0);
        check(app.focused_id() != "home_play" && !app.focused_id().empty(),
              ("Gamepad D-pad Right moves focus spatially off home_play (" + app.focused_id() + ")").c_str());
        app.gamepad_switch_page(+1);
        check(app.current_page() == launcher::Page::Settings, "Gamepad RB switches Home -> Settings");
        app.gamepad_back();
        check(app.current_page() == launcher::Page::Home, "Gamepad B returns from Settings -> Home");
        app.gamepad_back();
        check(app.current_page() == launcher::Page::Trilogy, "Gamepad B on Home returns cleanly to Trilogy Triptych");
        app.select_game(launcher::GameId::Covenant, true);
        app.set_gamepad_nav_preview(false, "", false);
        if (dump_dir.empty()) std::filesystem::remove(gp_png, ec);
    }

    // Wave E & F: Verify Direct2D headless rendering of Co-op Lobby & Judgment Ring Dojo pages
    {
        app.set_page(launcher::Page::Coop);
        const std::filesystem::path coop_png = out_dir / "launcher_coop_lobby.png";
        check(app.render_to_png(coop_png, 1220, 740) && std::filesystem::file_size(coop_png, ec) > 8000u,
              "Direct2D Co-op Lobby page render succeeded");
        if (dump_dir.empty()) std::filesystem::remove(coop_png, ec);

        app.set_page(launcher::Page::RingDojo);
        const std::filesystem::path dojo_png = out_dir / "launcher_ring_dojo.png";
        check(app.render_to_png(dojo_png, 1220, 740) && std::filesystem::file_size(dojo_png, ec) > 8000u,
              "Direct2D Judgment Ring Dojo page render succeeded");
        if (dump_dir.empty()) std::filesystem::remove(dojo_png, ec);
    }

    // Regression test: sustain 800 Home frames (~13s @ 60fps) then switch to Trophy Gallery
    // (which calls draw_text(..., ellipsis = false) -> SetTrimming(nullptr)) + cycle all tiers & tear down.
    // Previously caused a 0xc00000fd / 0xc000041d stack overflow from chained CreateEllipsisTrimmingSign calls.
    check(app.render_stress_frames(800, 120, 1220, 740),
          "Sustained 800 Home + 120 Trophy Gallery frames succeeded without trimming-sign stack overflow");
}

void test_wave_f_dojo_and_archive_installer() {
    // 1. Judgment Ring Dojo timing, grades, Blind fade, and Relay Combo escalation
    launcher::RingDojo dojo;
    dojo.set_mode(launcher::DojoMode::Standard);
    dojo.start_sweep();
    check(dojo.sweeping() && dojo.zones().size() == 3u, "RingDojo Standard mode starts with 3 attack zones");

    // Advance needle into zone 0 strike edge (109..118 deg at 225 deg/s -> ~0.50s)
    for (int i = 0; i < 50; ++i) dojo.update(0.01f); // 112.5 deg
    check(dojo.trigger_press() == launcher::DojoGrade::Perfect,
          "RingDojo awards Perfect Strike when pressed inside crimson strike edge");
    check(dojo.perfects() == 1 && dojo.streak() == 1 && dojo.best_streak() == 1,
          "RingDojo updates Perfect count and streak accurately");

    // Advance into zone 1 green hit area (176..205 deg -> ~0.35s more -> ~191 deg)
    for (int i = 0; i < 35; ++i) dojo.update(0.01f);
    check(dojo.trigger_press() == launcher::DojoGrade::Hit,
          "RingDojo awards Hit when pressed in green area before strike edge");

    // Blind mode alpha fade check (fades out between 30..70 deg before Zone 1)
    dojo.set_mode(launcher::DojoMode::Blind);
    dojo.start_sweep();
    check(dojo.zone_alpha() > 0.99f, "RingDojo Blind mode starts visible before 30 deg");
    for (int i = 0; i < 32; ++i) dojo.update(0.01f); // ~73.6 deg
    check(dojo.zone_alpha() <= 0.01f, "RingDojo Blind mode fades zones invisible after 70 deg");

    // 2. .nocturne-mod / .zip auto-classifier, Stored ZIP extraction, path-traversal guard & Mod Scaffold
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "sh2_wave_f_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    const launcher::LauncherPaths paths = launcher::resolve_paths(tmp, launcher::GameId::Covenant);
    std::filesystem::create_directories(paths.mods_dir, ec);
    std::filesystem::create_directories(paths.texture_packs_dir, ec);
    std::filesystem::create_directories(paths.video_packs_dir, ec);

    // Test Mod Scaffold creation
    std::string msg;
    check(launcher::create_mod_scaffold(paths, "Hardcore Test", &msg) &&
          std::filesystem::is_regular_file(paths.mods_dir / "Hardcore_Test" / "mod.json", ec) &&
          std::filesystem::is_regular_file(paths.mods_dir / "Hardcore_Test" / "patches" / "custom.pnach", ec) &&
          std::filesystem::is_regular_file(paths.mods_dir / "Hardcore_Test" / "scripts" / "hooks.lua", ec),
          "create_mod_scaffold generates mod.json, .pnach, and .lua template cleanly");

    // Helper to build a minimal Stored PKZIP file
    auto make_stored_zip = [](const std::filesystem::path &zip_out, const std::string &entry_name, const std::string &payload) {
        auto crc32_calc = [](const std::uint8_t *d, std::size_t n) {
            std::uint32_t c = 0xFFFFFFFFu;
            for (std::size_t i = 0; i < n; ++i) {
                c ^= d[i];
                for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            return c ^ 0xFFFFFFFFu;
        };
        std::vector<std::uint8_t> b;
        auto w16 = [&](std::uint16_t v) { b.push_back(v & 0xFF); b.push_back((v >> 8) & 0xFF); };
        auto w32 = [&](std::uint32_t v) { w16(v & 0xFFFF); w16((v >> 16) & 0xFFFF); };
        const std::uint32_t crc = crc32_calc(reinterpret_cast<const std::uint8_t *>(payload.data()), payload.size());
        w32(0x04034B50u); w16(20); w16(0); w16(0); w16(0); w16(0);
        w32(crc); w32(static_cast<std::uint32_t>(payload.size())); w32(static_cast<std::uint32_t>(payload.size()));
        w16(static_cast<std::uint16_t>(entry_name.size())); w16(0);
        b.insert(b.end(), entry_name.begin(), entry_name.end());
        b.insert(b.end(), payload.begin(), payload.end());
        std::ofstream ofs(zip_out, std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size()));
    };

    const std::filesystem::path mod_zip = tmp / "BalancePack.nocturne-mod.zip";
    make_stored_zip(mod_zip, "patches/balance.pnach", "patch=1,EE,00200000,word,00000002\n");
    launcher::ArchivePackKind kind = launcher::ArchivePackKind::Unknown;
    check(launcher::import_mod_or_pack_archive(paths, mod_zip, &kind, &msg) &&
          kind == launcher::ArchivePackKind::GameplayMod &&
          std::filesystem::is_regular_file(paths.mods_dir / "BalancePack" / "patches" / "balance.pnach", ec),
          "import_mod_or_pack_archive auto-classifies and installs Gameplay Mod ZIP");

    const std::filesystem::path tex_zip = tmp / "CrispUI.zip";
    make_stored_zip(tex_zip, "12345678.png", "PNGDATA");
    check(launcher::import_mod_or_pack_archive(paths, tex_zip, &kind, &msg) &&
          kind == launcher::ArchivePackKind::TexturePack &&
          std::filesystem::is_regular_file(paths.texture_packs_dir / "CrispUI" / "12345678.png", ec),
          "import_mod_or_pack_archive auto-classifies and installs Texture Pack ZIP");

    const std::filesystem::path evil_zip = tmp / "Evil.zip";
    make_stored_zip(evil_zip, "../escape.txt", "BAD");
    check(!launcher::import_mod_or_pack_archive(paths, evil_zip, &kind, &msg),
          "import_mod_or_pack_archive rejects ../ path traversal");

    // 3. Wave D/F/G Settings keys.ini + launcher.ini persistence round-trip
    launcher::Settings s = launcher::load_settings(paths.keys_ini);
    s.hud_anchor = 1;
    s.anisotropy = 8;
    s.ring_hud = true;
    s.strict_ring_challenge = true;
    s.fsr_upscale = 2;
    s.cas_sharpen = 45;
    s.aa_mode = 2;
    s.lod_bias = -8;
    s.color_temp = -25;
    s.film_grain = 20;
    s.crt_mask = 1;
    s.brightness = 15;
    s.contrast = 95;
    s.gamma = 115;
    s.gpu_submit_thread = false;
    s.title_perf = true;
    s.renderer = 0;
    s.pgxp = false;
    s.filter_3d = 2;
    s.vram_budget = 2048;
    s.vram_guard = false;
    s.hw_rasterizer = false;
    s.dual_source_blend = false;
    s.tex_hot_reload = true;
    check(launcher::save_settings(paths.keys_ini, s), "save_settings writes Wave D/F/G settings");
    const launcher::Settings s2 = launcher::load_settings(paths.keys_ini);
    check(s2.hud_anchor == 1 && s2.anisotropy == 8 && s2.ring_hud && s2.strict_ring_challenge &&
          s2.fsr_upscale == 2 && s2.cas_sharpen == 45 && s2.aa_mode == 2 &&
          s2.lod_bias == -8 &&
          s2.color_temp == -25 && s2.film_grain == 20 && s2.crt_mask == 1 &&
          s2.brightness == 15 && s2.contrast == 95 && s2.gamma == 115 &&
          !s2.gpu_submit_thread && s2.title_perf &&
          s2.renderer == 0 && !s2.pgxp && s2.filter_3d == 2 &&
          s2.vram_budget == 2048 && !s2.vram_guard && !s2.hw_rasterizer &&
          !s2.dual_source_blend && s2.tex_hot_reload,
          "load_settings round-trips all Wave D/F/G graphics, shader, Koudelka, and expert engine settings");

    launcher::GlobalLauncherConfig gc = launcher::load_global_config(tmp);
    gc.dojo_best_streak = 42;
    gc.dojo_best_perfect = 19;
    check(launcher::save_global_config(tmp, gc), "save_global_config writes Ring Dojo personal bests");
    const launcher::GlobalLauncherConfig gc2 = launcher::load_global_config(tmp);
    check(gc2.dojo_best_streak == 42 && gc2.dojo_best_perfect == 19,
          "load_global_config round-trips Ring Dojo personal bests");

    // 4. One-time settings_schema = 2 migration to Pure Stock 1x (preserves audio/mods, never resets twice)
    {
        const std::filesystem::path legacy_ini = tmp / "legacy_keys.ini";
        {
            std::ofstream ofs(legacy_ini);
            ofs << "scale = 4\naspect = 16:9\ngpu_api = vulkan\nssao = 50\nmaster_volume = 70\nactive_mods = CrimsonFlow\n";
        }
        launcher::Settings migrated = launcher::load_settings(legacy_ini);
        check(migrated.scale == 1 && migrated.aspect == 0 && migrated.gpu_api == "auto" && migrated.ssao == 0 &&
              migrated.master_volume == 70 && migrated.active_mods == "CrimsonFlow",
              "One-time settings_schema=2 migration resets graphics to Pure Stock 1x while preserving audio & mods");
        migrated.scale = 2;
        migrated.aspect = 1;
        check(launcher::save_settings(legacy_ini, migrated), "save_settings persists user choices after migration");
        const launcher::Settings after = launcher::load_settings(legacy_ini);
        check(after.scale == 2 && after.aspect == 1,
              "Post-migration user settings (2x / 16:9) are remembered and never reset again");
    }

    // 5. settings_schema = 3: Koudelka's Quick Map turns on once for a file saved before it was on by default,
    //    keeps the rest of the file, and a later "off" sticks.
    {
        const std::filesystem::path qm_ini = tmp / "quick_map_keys.ini";
        {
            std::ofstream ofs(qm_ini);
            ofs << "settings_schema = 2\nscale = 3\nkdl_quick_map = off\nr3 = H\n";
        }
        launcher::Settings qm = launcher::load_settings(qm_ini);
        check(qm.kdl_quick_map && qm.scale == 3, "settings_schema 3 turns the Quick Map on once and keeps the scale");
        std::ifstream qin(qm_ini, std::ios::binary);
        const std::string qraw((std::istreambuf_iterator<char>(qin)), std::istreambuf_iterator<char>());
        qin.close();
        check(qraw.find("settings_schema = 3") != std::string::npos && qraw.find("kdl_quick_map = on") != std::string::npos &&
                  qraw.find("r3 = H") != std::string::npos,
              "the Quick Map step is written back to keys.ini with the key lines kept");
        qm.kdl_quick_map = false;
        check(launcher::save_settings(qm_ini, qm), "save_settings writes the Quick Map off");
        check(!launcher::load_settings(qm_ini).kdl_quick_map, "a Quick Map turned off after the step stays off");
        check(launcher::Settings{}.kdl_quick_map, "the Quick Map is on by default");
    }

    std::filesystem::remove_all(tmp, ec);
}

void test_layer3_lua_and_mod_manager() {
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "sh2_layer3_mod_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp / "games" / "sh1" / "mods", ec);

    launcher::LauncherState st;
    st.game_id = launcher::GameId::ShadowHearts1;
    st.paths = launcher::resolve_paths(tmp, launcher::GameId::ShadowHearts1);
    {
        std::filesystem::path probe = std::filesystem::current_path();
        st.paths.scripts_root = probe;
        for (int depth = 0; depth < 5; ++depth) {
            if (std::filesystem::is_directory(probe / "assets" / "mods", ec)) {
                st.paths.scripts_root = probe;
                break;
            }
            if (!probe.has_parent_path() || probe.parent_path() == probe) break;
            probe = probe.parent_path();
        }
    }

    // 1. Install flagship SH1 Layer 3 mod: Chronicle Unleashed
    std::string msg;
    check(launcher::install_flagship_sh1_mod(st, &msg), "install_flagship_sh1_mod succeeded");
    check(st.mods.size() == 1u && st.mods[0].enabled && st.mods[0].lua_hook_count >= 1u,
          "Chronicle Unleashed appears enabled with Layer 3 Lua script");

    // 2. Duplicate & Delete mod in Launcher
    check(launcher::duplicate_mod(st, 0, &msg), "duplicate_mod copies Chronicle Unleashed");
    check(st.mods.size() == 2u && !st.mods[1].enabled, "duplicated mod is inserted disabled");
    check(launcher::delete_mod(st, 1, &msg), "delete_mod removes duplicated copy cleanly");
    check(st.mods.size() == 1u, "only original Chronicle Unleashed remains after delete");

    // 3. Execute Chronicle Unleashed Layer 3 Lua script against synthetic SH1 EE RAM
    mod_engine::Engine eng;
    eng.set_game_slug("sh1");
    eng.load_from_game_dir(st.paths.game_dir, st.settings.active_mods, true);
    check(eng.active_mod_count() == 1u && eng.script_op_count() >= 2u,
          "mod_engine loaded Chronicle Unleashed Lua script");

    std::vector<std::uint8_t> ram(8u * 1024u * 1024u, 0u);  // 8 MiB synthetic SH1 RAM
    auto wr32 = [&](std::uint32_t addr, std::uint32_t v) { std::memcpy(ram.data() + addr, &v, 4); };
    auto rd32 = [&](std::uint32_t addr) { std::uint32_t v = 0; std::memcpy(&v, ram.data() + addr, 4); return v; };
    std::memcpy(ram.data() + 0x004CAE40u, "Changchun", 9);
    wr32(0x0010000Cu, 5000u);       // 5s playtime
    ram[0x00100280u] = 0x40u;       // Yuri joined
    ram[0x00100280u + 0x03u] = 7u;  // Yuri Lv 7
    wr32(0x00100280u + 0x04u, 1200u); // Yuri EXP 1200
    wr32(0x001014A4u, 3u);          // 3 battles won

    eng.on_boot(ram.data(), ram.size());
    for (int f = 0; f < 15; ++f) eng.on_frame(ram.data(), ram.size());

    // All 5 remaining heroes (i=1..5) must now be unlocked at Lv 7, EXP 1200
    bool all_unlocked = true;
    for (int i = 1; i <= 5; ++i) {
        const std::uint32_t base = 0x00100280u + static_cast<std::uint32_t>(i) * 0x50u;
        if ((ram[base] & 0x40u) == 0u || ram[base + 0x03u] != 7u || rd32(base + 0x04u) != 1200u) {
            all_unlocked = false;
        }
    }
    check(all_unlocked, "Chronicle Unleashed Lua script unlocked all 6 SH1 heroes at Yuri's Lv/EXP");
    const auto toasts1 = eng.take_toasts();
    check(!toasts1.empty() && toasts1[0].find("All 6 Heroes Unlocked") != std::string::npos,
          "Chronicle Unleashed emitted live Gothic HUD unlock toast");

    // Simulate winning battle #4 where Yuri levels to Lv 8, EXP 1950 while bench stays at EXP 1200
    ram[0x00100280u + 0x03u] = 8u;
    wr32(0x00100280u + 0x04u, 1950u);
    wr32(0x001014A4u, 4u);
    for (int f = 0; f < 15; ++f) eng.on_frame(ram.data(), ram.size());

    bool bench_synced = true;
    for (int i = 1; i <= 5; ++i) {
        const std::uint32_t base = 0x00100280u + static_cast<std::uint32_t>(i) * 0x50u;
        if (ram[base + 0x03u] != 8u || rd32(base + 0x04u) != 1950u) bench_synced = false;
    }
    check(bench_synced, "Chronicle Unleashed Bench EXP Share synced all benched heroes after battle win");
    const auto toasts2 = eng.take_toasts();
    check(!toasts2.empty() && toasts2[0].find("Bench EXP Share") != std::string::npos,
          "Chronicle Unleashed emitted Bench EXP Share toast");

    // 4. Install & test Crimson Flow (Judgment Ring Momentum) across SH1, SH2: Covenant & SH3: FTNW
    check(launcher::install_crimson_flow_mod(st, &msg), "install_crimson_flow_mod succeeded");
    mod_engine::Engine cf_eng;
    cf_eng.load_from_game_dir(st.paths.game_dir, "CrimsonFlow,!ChronicleUnleashed", true);
    check(cf_eng.active_mod_count() == 1u && cf_eng.script_op_count() >= 5u,
          "mod_engine loaded Crimson Flow Lua script");

    // SH1 Perfect Strike streak -> Cash + Bonus EXP + Miss Shatter
    wr32(0x00100008u, 1000u);  // SH1 Cash = 1000
    wr32(0x001014ACu, 10u);    // ring_attempts
    wr32(0x001014B0u, 10u);    // ring_successes
    wr32(0x001014B4u, 5u);     // ring_perfects
    cf_eng.on_boot(ram.data(), ram.size());
    for (int f = 0; f < 6; ++f) cf_eng.on_frame(ram.data(), ram.size());
    (void)cf_eng.take_toasts();  // initial active toast

    // Chain 3 consecutive Perfect Strikes
    for (int s = 1; s <= 3; ++s) {
        wr32(0x001014ACu, 10u + static_cast<std::uint32_t>(s));
        wr32(0x001014B0u, 10u + static_cast<std::uint32_t>(s));
        wr32(0x001014B4u, 5u + static_cast<std::uint32_t>(s));
        for (int f = 0; f < 6; ++f) cf_eng.on_frame(ram.data(), ram.size());
    }
    // Rewards: x1 (+100), x2 (+200), x3 (+750) = +1050 Cash -> 2050
    check(rd32(0x00100008u) == 2050u, "Crimson Flow SH1 awarded escalating Cash (+1050) across 3 Perfects");
    const auto cf_toasts = cf_eng.take_toasts();
    check(cf_toasts.size() >= 3u && cf_toasts.back().find("CRIMSON FLOW x3!") != std::string::npos,
          "Crimson Flow SH1 emitted CRIMSON FLOW x3! callout");

    // Miss on attempt #14 -> shatters streak!
    wr32(0x001014ACu, 14u);
    for (int f = 0; f < 6; ++f) cf_eng.on_frame(ram.data(), ram.size());
    const auto shatter_t = cf_eng.take_toasts();
    check(!shatter_t.empty() && shatter_t[0].find("SHATTERED") != std::string::npos,
          "Crimson Flow SH1 emitted SHATTERED toast on Ring miss");

    // SH2: Covenant detection + Cash + Party HP Surge
    std::fill(ram.begin(), ram.end(), 0u);
    std::memcpy(ram.data() + 0x00100000u, "SSH_SAVE", 8);
    const float sh2_pt = 120.0f;
    std::memcpy(ram.data() + 0x00102300u, &sh2_pt, 4);
    ram[0x00100132u] = 0u;     // wallet 0
    wr32(0x00102D30u, 500u);   // SH2 active gold = 500
    ram[0x00100250u + 0x16u] = 'Y';
    std::uint16_t hm = 200u, hc = 100u;
    std::memcpy(ram.data() + 0x00100250u + 0x28u, &hm, 2);
    std::memcpy(ram.data() + 0x00100250u + 0x2Au, &hc, 2);
    cf_eng.on_boot(ram.data(), ram.size());
    for (int f = 0; f < 6; ++f) cf_eng.on_frame(ram.data(), ram.size());
    (void)cf_eng.take_toasts();
    wr32(0x001017C8u, 1u); wr32(0x001017CCu, 1u); wr32(0x001017D0u, 1u);
    for (int f = 0; f < 6; ++f) cf_eng.on_frame(ram.data(), ram.size());
    std::uint16_t hc_after = 0;
    std::memcpy(&hc_after, ram.data() + 0x00100250u + 0x2Au, 2);
    check(rd32(0x00102D30u) == 600u && hc_after == 110u,
          "Crimson Flow SH2: Covenant granted +100 Cash & +5% HP Surge on Perfect Strike");

    // 5. Semantic Layer 3 Lua API & Auto-Event Hooks (zero hex addresses required!)
    {
        const std::filesystem::path sem_dir = tmp / "games" / "sh2" / "mods" / "SemanticStudioMod";
        std::filesystem::create_directories(sem_dir / "scripts", ec);
        {
            std::ofstream mf(sem_dir / "mod.json");
            mf << "{\"name\":\"Semantic Studio Mod\",\"author\":\"Tester\",\"version\":\"1.0\"}\n";
        }
        {
            std::ofstream lf(sem_dir / "scripts" / "mod.lua");
            lf << "function on_game_ready()\n"
               << "  add_cash(250)\n"
               << "  toast(\"SEM_READY:\" .. get_cash())\n"
               << "end\n"
               << "function on_battle_win(total)\n"
               << "  add_cash(100)\n"
               << "  heal_party(10)\n"
               << "  toast(\"SEM_WIN:\" .. total)\n"
               << "end\n"
               << "function on_ring_perfect(streak)\n"
               << "  add_cash(50 * streak)\n"
               << "  toast(\"SEM_PERF:\" .. streak)\n"
               << "end\n"
               << "function on_ring_miss(prev_streak)\n"
               << "  toast(\"SEM_MISS:\" .. prev_streak)\n"
               << "end\n";
        }
        mod_engine::Engine sem_eng;
        sem_eng.set_game_slug("sh2");
        sem_eng.load_from_game_dir(tmp / "games" / "sh2", "SemanticStudioMod,!CrimsonFlow", true);
        check(sem_eng.active_mod_count() == 1u && sem_eng.script_op_count() == 4u,
              "Semantic Studio Mod loaded 4 auto-event hooks");

        // Reset SH2 RAM: cash=500, battles=2, rings=0/0/0, party[0] HP=100/200
        wr32(0x00102D30u, 500u);
        wr32(0x001016E4u, 2u);
        wr32(0x001017C8u, 0u); wr32(0x001017CCu, 0u); wr32(0x001017D0u, 0u);
        hm = 200u; hc = 100u;
        std::memcpy(ram.data() + 0x00100250u + 0x28u, &hm, 2);
        std::memcpy(ram.data() + 0x00100250u + 0x2Au, &hc, 2);

        sem_eng.on_boot(ram.data(), ram.size());
        for (int f = 0; f < 6; ++f) sem_eng.on_frame(ram.data(), ram.size());
        auto st1 = sem_eng.take_toasts();
        check(rd32(0x00102D30u) == 750u && !st1.empty() && st1[0] == "SEM_READY:750",
              "Semantic on_game_ready fired once and add_cash(250) updated SH2 wallet");

        // Trigger battle win (2 -> 3)
        wr32(0x001016E4u, 3u);
        for (int f = 0; f < 6; ++f) sem_eng.on_frame(ram.data(), ram.size());
        auto st2 = sem_eng.take_toasts();
        std::uint16_t hc_sem = 0;
        std::memcpy(&hc_sem, ram.data() + 0x00100250u + 0x2Au, 2);
        check(rd32(0x00102D30u) == 850u && hc_sem == 120u && !st2.empty() && st2[0] == "SEM_WIN:3",
              "Semantic on_battle_win fired with total=3, +100 cash & +10% party heal");

        // Trigger 2 Perfect Strikes then 1 Miss
        wr32(0x001017C8u, 1u); wr32(0x001017CCu, 1u); wr32(0x001017D0u, 1u);
        for (int f = 0; f < 6; ++f) sem_eng.on_frame(ram.data(), ram.size());
        wr32(0x001017C8u, 2u); wr32(0x001017CCu, 2u); wr32(0x001017D0u, 2u);
        for (int f = 0; f < 6; ++f) sem_eng.on_frame(ram.data(), ram.size());
        wr32(0x001017C8u, 3u);  // miss
        for (int f = 0; f < 6; ++f) sem_eng.on_frame(ram.data(), ram.size());
        auto st3 = sem_eng.take_toasts();
        check(rd32(0x00102D30u) == 1000u && st3.size() == 3u &&
              st3[0] == "SEM_PERF:1" && st3[1] == "SEM_PERF:2" && st3[2] == "SEM_MISS:2",
              "Semantic on_ring_perfect & on_ring_miss dispatched exact streak & cash math");
    }

    // 6. All-in-One Mod Engine v2: Persistent Save, Settings, Hotkeys, Per-Hero API, HUD Widgets, Conflicts & Inspector
    {
        const std::filesystem::path m1 = tmp / "games" / "sh2" / "mods" / "ModAlpha";
        const std::filesystem::path m2 = tmp / "games" / "sh2" / "mods" / "ModBeta";
        std::filesystem::create_directories(m1 / "scripts", ec);
        std::filesystem::create_directories(m1 / "textures", ec);
        std::filesystem::create_directories(m1 / "patches", ec);
        std::filesystem::create_directories(m2 / "textures", ec);
        std::filesystem::create_directories(m2 / "patches", ec);
        {
            std::ofstream f(m1 / "mod.json");
            f << "{\"name\":\"Mod Alpha\",\"settings\":[{\"key\":\"heal_val\",\"label\":\"Heal\",\"type\":\"int\",\"default\":180,\"min\":10,\"max\":500}]}\n";
        }
        {
            std::ofstream f(m1 / "textures" / "hero.png"); f << "PNG1";
            std::ofstream f2(m2 / "textures" / "hero.png"); f2 << "PNG2";
            std::ofstream p1(m1 / "patches" / "a.pnach"); p1 << "patch=0,EE,00102D30,word,000003E8\n";
            std::ofstream p2(m2 / "patches" / "b.pnach"); p2 << "patch=0,EE,00102D30,word,000007D0\n";
        }
        {
            std::ofstream lf(m1 / "scripts" / "alpha.lua");
            lf << "function on_hotkey(key)\n"
               << "  if key == \"F5\" then\n"
               << "    local target_hp = get_setting(\"heal_val\", 150)\n"
               << "    set_hero_hp(0, target_hp)\n"
               << "    local uses = save_get(\"f5_uses\", 0) + 1\n"
               << "    save_set(\"f5_uses\", uses)\n"
               << "    hud_set(\"counter\", \"HEALS\", tostring(uses), \"#7CD992\")\n"
               << "    log(\"F5_USED:\" .. uses .. \":\" .. get_hero_hp(0))\n"
               << "  end\n"
               << "end\n";
        }

        mod_engine::Engine v2;
        v2.set_game_slug("sh2-covenant");
        v2.set_dev_mode(true);
        v2.load_from_game_dir(tmp / "games" / "sh2", "ModAlpha,ModBeta,!SemanticStudioMod", true);
        check(v2.texture_override_count() == 1u && v2.conflicts().size() == 2u,
              "Engine v2 detects texture & .pnach conflicts across load order");

        // Trigger F5 hotkey -> sets hero 0 HP to setting default (180), saves f5_uses=1, pins HUD widget, logs
        v2.on_boot(ram.data(), ram.size());
        v2.set_input_state(mod_engine::mod_input::kKeyF5, 0u);
        v2.on_frame(ram.data(), ram.size());
        v2.set_input_state(0u, 0u);
        v2.on_frame(ram.data(), ram.size());

        std::uint16_t hp0 = 0;
        std::memcpy(&hp0, ram.data() + 0x00100250u + 0x2Au, 2);
        check(hp0 == 180u, "Per-hero set_hero_hp + get_setting applied setting default (180)");
        check(v2.hud_widgets().size() == 1u && v2.hud_widgets()[0].value == "1",
              "hud_set pinned Gothic HUD widget with live counter");
        check(!v2.recent_logs().empty() && v2.recent_logs().back().find("F5_USED:1:180") != std::string::npos,
              "Structured Lua log() captured in dev inspector ring buffer");

        // Reload engine -> verify mod_state.ini persisted f5_uses=1 -> next F5 produces f5_uses=2!
        v2.manual_reload(ram.data(), ram.size(), false);
        v2.set_input_state(mod_engine::mod_input::kKeyF5, 0u);
        v2.on_frame(ram.data(), ram.size());
        check(v2.hud_widgets().size() == 1u && v2.hud_widgets()[0].value == "2",
              "save_get/save_set persisted mod state across manual_reload");

        const auto snap = v2.capture_inspector_snapshot(ram.data(), ram.size());
        check(snap.in_game && snap.detected_game == 2 && !snap.heroes.empty() && snap.heroes[0].hp == 180,
              "capture_inspector_snapshot reports live SH2 party RAM accurately");
    }

    // 7. Verify Per-Mod Configurable Settings (bool, int, float, choice, hotkey),
    //    mod_config.ini round-trip, get_setting / get_setting_str, live in-place update
    //    preserving Lua globals + on_setting_changed(key, val), and Reset to Defaults.
    {
        const std::filesystem::path gdir = tmp / "games" / "sh2-covenant";
        const std::filesystem::path mdir = gdir / "mods" / "lantern_cfg";
        std::filesystem::create_directories(mdir / "scripts", ec);
        std::ofstream(mdir / "mod.json") << R"({
            "id": "lantern_cfg",
            "name": "Nemeton Lantern",
            "version": "1.2",
            "author": "Odin",
            "description": "Configurable item glow",
            "settings": [
                {"key": "enabled", "label": "Glow Enabled", "description": "Master switch", "type": "bool", "default": 1},
                {"key": "strength", "label": "Glow Strength", "type": "float", "default": 0.75, "min": 0.25, "max": 1.5, "step": 0.25},
                {"key": "palette", "label": "Glow Color", "type": "choice", "options": ["Gold", "Cyan", "Crimson"], "default": "Cyan"},
                {"key": "toggle_key", "label": "Toggle Key", "type": "hotkey", "default": "*"}
            ]
        })";
        std::ofstream(mdir / "scripts" / "lantern.lua") <<
            "local counter = 0\n"
            "function on_boot()\n"
            "  counter = 42\n"
            "  hud_set('cfg', 'CFG', get_setting_str('palette', '') .. ':' .. get_setting_str('toggle_key', ''), '#E6C88A')\n"
            "end\n"
            "function on_setting_changed(k, v)\n"
            "  counter = counter + 1\n"
            "  hud_set('chg', k, tostring(v) .. ':' .. tostring(counter), '#7CD992')\n"
            "end\n";

        auto scanned = mod_engine::Engine::scan_installed_mods(gdir, "lantern_cfg");
        std::size_t idx = scanned.size();
        for (std::size_t i = 0; i < scanned.size(); ++i) {
            if (scanned[i].folder == "lantern_cfg") { idx = i; break; }
        }
        check(idx < scanned.size() && scanned[idx].settings.size() == 4u,
              "scan_installed_mods parses all 4 setting types (bool, float, choice, hotkey)");
        if (idx < scanned.size() && scanned[idx].settings.size() == 4u) {
            auto &sets = scanned[idx].settings;
            check(mod_engine::format_mod_setting_value(sets[0]) == "ON" &&
                  mod_engine::format_mod_setting_value(sets[1]) == "0.75" &&
                  mod_engine::format_mod_setting_value(sets[2]) == "Cyan" &&
                  mod_engine::format_mod_setting_value(sets[3]) == "*",
                  "Default values format accurately across bool/float/choice/hotkey");

            mod_engine::Engine eng;
            eng.load_from_game_dir(gdir, "lantern_cfg", true);
            std::vector<std::uint8_t> ram(0x10000u, 0u);
            eng.on_boot(ram.data(), ram.size());
            check(!eng.hud_widgets().empty() && eng.hud_widgets()[0].value == "Cyan:*",
                  "Lua get_setting_str() reads choice label and hotkey default");

            // Step choice (Cyan -> Crimson) and hotkey (* -> F5) and apply live without resetting counter=42
            mod_engine::step_mod_setting(sets[2], 1);
            mod_engine::step_mod_setting(sets[3], 1);
            check(mod_engine::format_mod_setting_value(sets[2]) == "Crimson" &&
                  mod_engine::format_mod_setting_value(sets[3]) == "F5",
                  "step_mod_setting advances choice and hotkey cleanly");
            check(eng.apply_mod_settings_live("lantern_cfg", sets, ram.data(), ram.size()),
                  "apply_mod_settings_live updates running script in-place");

            // counter was 42; 2 settings changed -> counter should be 44 (not reset!)
            bool saw_live_hook = false;
            for (const auto &w : eng.hud_widgets()) {
                if (w.label == "toggle_key" && w.value == "F5:44") saw_live_hook = true;
            }
            check(saw_live_hook,
                  "on_setting_changed(key, val) fired live while preserving Lua runtime globals");

            // Re-scan from disk to verify mod_config.ini persistence
            auto rescanned = mod_engine::Engine::scan_installed_mods(gdir, "lantern_cfg");
            bool persisted = false;
            for (const auto &rm : rescanned) {
                if (rm.folder == "lantern_cfg" && rm.settings.size() == 4u) {
                    persisted = (mod_engine::format_mod_setting_value(rm.settings[2]) == "Crimson" &&
                                 mod_engine::format_mod_setting_value(rm.settings[3]) == "F5");
                }
            }
            check(persisted, "mod_config.ini persists choice and hotkey overrides across restarts");

            // Reset to defaults
            mod_engine::reset_mod_settings(sets);
            check(mod_engine::format_mod_setting_value(sets[2]) == "Cyan" &&
                  mod_engine::format_mod_setting_value(sets[3]) == "*",
                  "reset_mod_settings restores all defaults cleanly");
        }
        check(mod_engine::mod_input::key_mask_from_name("*") == mod_engine::mod_input::kKeyAsterisk &&
              mod_engine::mod_input::key_mask_from_name("KP_MULTIPLY") == mod_engine::mod_input::kKeyAsterisk,
              "mod_input maps * and KP_MULTIPLY to kKeyAsterisk");
    }

    // 8. Verify Archives & Lore Library (per-game manuals, manga, custom import, progress, natural sort)
    {
        launcher::LauncherState lst;
        lst.game_id = launcher::GameId::Koudelka;
        lst.paths = launcher::resolve_paths(tmp, launcher::GameId::Koudelka);
        launcher::load_library(lst);
        check(lst.library.size() == 14u, "Default Archives catalog loads 4 game manuals + 4 strategy guides + 6 manga/novel/lore books");
        const auto *kman = launcher::find_game_manual(lst, launcher::GameId::Koudelka);
        check(kman != nullptr && kman->file_path.empty(), "Koudelka manual starts unimported");

        // Import a mock PDF for Koudelka's manual and a mock CBZ for Manga Vol 1
        const std::filesystem::path src_pdf = tmp / "Koudelka_Manual.pdf";
        const std::filesystem::path src_cbz = tmp / "Koudelka_Vol1.cbz";
        std::ofstream(src_pdf, std::ios::binary) << "%PDF-1.4 mock manual";
        std::ofstream(src_cbz, std::ios::binary) << "PK\x03\x04 mock cbz";
        std::string msg;
        check(launcher::import_library_file(lst, "manual_koudelka", src_pdf, &msg),
              "import_library_file imports Koudelka manual PDF into library/manuals/");
        check(launcher::import_library_file(lst, "koudelka_manga_v1", src_cbz, &msg),
              "import_library_file imports Koudelka Manga Vol 1 CBZ into library/books/");

        kman = launcher::find_game_manual(lst, launcher::GameId::Koudelka);
        check(kman != nullptr && !kman->file_path.empty() && kman->bytes > 0,
              "find_game_manual locates imported Koudelka booklet");

        // Save & reload bookmark progress
        check(launcher::save_library_progress(lst.paths.library_dir, "koudelka_manga_v1", 12, 180, true, true),
              "save_library_progress writes bookmark to library/progress.ini");
        launcher::load_library(lst);
        bool prog_ok = false;
        for (const auto &it : lst.library) {
            if (it.id == "koudelka_manga_v1" && it.last_page == 12 && it.total_pages == 180 && it.saved_spread && it.saved_rtl) {
                prog_ok = true;
            }
        }
        check(prog_ok, "load_library restores saved page, total_pages, spread, and RTL state");

        // Natural alphanumeric page sort (page_2.jpg before page_10.jpg)
        check(launcher::natural_less("page_2.jpg", "page_10.jpg") && !launcher::natural_less("page_10.jpg", "page_2.jpg"),
              "natural_less orders manga pages numerically (page_2 < page_10)");

        // Ignore macOS __MACOSX/ and AppleDouble ._* metadata entries in CBZ caches
        check(launcher::is_ignored_archive_path("__MACOSX/._a000.jpg.jpg"),
              "is_ignored_archive_path rejects __MACOSX AppleDouble entries");
        check(launcher::is_ignored_archive_path("._cover.jpg") && launcher::is_ignored_archive_path(".DS_Store"),
              "is_ignored_archive_path rejects dot-prefixed metadata files");
        check(!launcher::is_ignored_archive_path("a000.jpg.jpg") && !launcher::is_ignored_archive_path("ch01/page_001.png"),
              "is_ignored_archive_path accepts normal manga page paths");
        {
            const std::filesystem::path mock_cache = lst.paths.library_dir / ".cache" / "koudelka_manga_v1";
            std::error_code ec;
            std::filesystem::create_directories(mock_cache / "__MACOSX", ec);
            std::ofstream(mock_cache / "__MACOSX" / "._a000.jpg.jpg", std::ios::binary) << "\x00\x05\x16\x07Mac";
            std::ofstream(mock_cache / "a000.jpg.jpg", std::ios::binary) << "\xFF\xD8\xFF\xE0";
            std::ofstream(mock_cache / "a001.jpg.jpg", std::ios::binary) << "\xFF\xD8\xFF\xE0";
            std::ofstream(mock_cache / "_cbz_ready.txt", std::ios::binary) << "ok";
            const auto cover = launcher::find_cached_cover_page(lst.paths.library_dir, "koudelka_manga_v1");
            check(cover.filename() == "a000.jpg.jpg",
                  "find_cached_cover_page skips __MACOSX/._* and picks real cover page");
            launcher::LibraryReader rdr;
            rdr.open("koudelka_manga_v1", src_cbz, lst.paths.library_dir / ".cache", 0);
            for (int w = 0; w < 200 && rdr.is_busy(); ++w) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            check(rdr.page_count() == 2 && rdr.page_image_path(0).filename() == "a000.jpg.jpg" &&
                      rdr.page_image_path(1).filename() == "a001.jpg.jpg",
                  "LibraryReader filters __MACOSX/._* and indexes only real manga pages");
            rdr.close();
        }

        // Remove imported manual cleanly
        check(launcher::remove_library_file(lst, "manual_koudelka", &msg) &&
              launcher::find_game_manual(lst, launcher::GameId::Koudelka)->file_path.empty(),
              "remove_library_file deletes local copy cleanly");
    }

    // 9. Verify Phase 1 Total-Control Mod Engine APIs (2D Canvas, AOB scan_bytes, read/write_str,
    //    pad_press/pad_block, Koudelka lifecycle hooks, and 1-click .nocturne-mod export)
    {
        const std::filesystem::path gdir = tmp / "games" / "koudelka_tc";
        const std::filesystem::path mdir = gdir / "mods" / "total_ctrl";
        std::filesystem::create_directories(mdir / "scripts", ec);
        std::ofstream(mdir / "mod.json") << R"({"id":"total_ctrl","name":"Total Control Test","version":"1.0","author":"Odin"})";
        std::ofstream(mdir / "scripts" / "tc.lua") <<
            "function on_boot()\n"
            "  write_str(0x001000, 'Koudelka')\n"
            "  local pos = scan_bytes('4B 6F ?? 64 65 6C 6B 61', 0x000F00, 0x001200)\n"
            "  hud_set('aob', 'AOB', read_str(pos, 16) .. '@' .. tostring(pos), '#E6C88A')\n"
            "end\n"
            "function on_frame()\n"
            "  draw_rect(20, 20, 200, 40, '#121018', 200)\n"
            "  draw_bar(24, 28, 192, 20, 0.75, '#D84848', '#16121C', 'BOSS HP')\n"
            "  draw_text(24, 52, 'TURN READY', 14, '#FFE080')\n"
            "  pad_press('CROSS')\n"
            "  pad_block('START')\n"
            "end\n"
            "function on_area_load(r) hud_set('area', 'ROOM', tostring(r), '#7CD992') end\n"
            "function on_battle_start() hud_set('btl', 'BTL', 'START', '#FF6666') end\n"
            "function on_turn_begin(c) hud_set('trn', 'TURN', tostring(c), '#FFCC44') end\n";

        mod_engine::Engine tc;
        tc.load_from_game_dir(gdir, "total_ctrl", true);
        std::vector<std::uint8_t> psx_ram(0x200000u, 0u);
        auto wr32 = [&](std::uint32_t off, std::uint32_t v) { std::memcpy(psx_ram.data() + off, &v, 4); };
        // Prime Koudelka RAM signature for semantic lifecycle hooks
        wr32(0x000B59A0u, 0x80100100u);
        wr32(0x00100100u - 0x44u, 0x80100200u);
        psx_ram[0x00100200u + 0x146u] = 'K';
        wr32(0x000AF470u, 0x801F1590u);
        wr32(0x000B6B08u, 34u);

        tc.on_boot(psx_ram.data(), psx_ram.size());
        bool aob_ok = false;
        for (const auto &w : tc.hud_widgets()) {
            if (w.label == "AOB" && w.value == "Koudelka@4096") aob_ok = true;
        }
        check(aob_ok, "Lua write_str + scan_bytes(wildcard) + read_str work accurately");

        for (int f = 0; f < 6; ++f) tc.on_frame(psx_ram.data(), psx_ram.size());
        check(tc.canvas_cmds().size() == 3u &&
              (tc.pad_inject_mask() & mod_engine::mod_input::kPadCross) != 0u &&
              (tc.pad_block_mask() & mod_engine::mod_input::kPadStart) != 0u,
              "Lua 2D canvas (draw_rect/draw_bar/draw_text) and pad_press/pad_block work accurately");

        // Trigger room change + battle start + Edward's turn (char 1)
        wr32(0x000B6B08u, 42u);
        wr32(0x001F1590u + 0x36Cu, 1u);
        wr32(0x000B4D5Cu, 1u);
        for (int f = 0; f < 6; ++f) tc.on_frame(psx_ram.data(), psx_ram.size());
        bool saw_area = false, saw_btl = false, saw_trn = false;
        for (const auto &w : tc.hud_widgets()) {
            if (w.label == "ROOM" && w.value == "42") saw_area = true;
            if (w.label == "BTL" && w.value == "START") saw_btl = true;
            if (w.label == "TURN" && w.value == "1") saw_trn = true;
        }
        check(saw_area && saw_btl && saw_trn,
              "Koudelka lifecycle hooks on_area_load, on_battle_start, and on_turn_begin fire accurately");

        // Verify 1-click .nocturne-mod export package
        launcher::LauncherState est;
        est.paths.backups_dir = tmp / "exports";
        launcher::ModInfo emi{};
        emi.name = "Total Control Test";
        emi.path = mdir;
        est.mods.push_back(emi);
        std::filesystem::path pkg_out;
        std::string emsg;
        check(launcher::export_mod_package(est, 0, &pkg_out, &emsg) &&
              std::filesystem::is_regular_file(pkg_out, ec) &&
              std::filesystem::file_size(pkg_out, ec) > 100u,
              "export_mod_package creates valid shareable .nocturne-mod archive");

        // Verify Director's Cut upgrade marker parsing (games/sh2-covenant/dc_upgrade.json)
        const std::filesystem::path dc_gdir = tmp / "games" / "sh2-covenant";
        std::filesystem::create_directories(dc_gdir, ec);
        bool dc_up = true;
        std::string dc_ed = "bad";
        launcher::load_dc_upgrade_status(dc_gdir, dc_up, dc_ed);
        check(!dc_up && dc_ed.empty(), "load_dc_upgrade_status returns false when dc_upgrade.json absent");
        std::ofstream(dc_gdir / "dc_upgrade.json") << "{\n  \"installed\": true,\n  \"edition\": \"undub\"\n}\n";
        launcher::load_dc_upgrade_status(dc_gdir, dc_up, dc_ed);
        check(dc_up && dc_ed == "undub", "load_dc_upgrade_status reads installed=true and edition=undub");
    }

    std::filesystem::remove_all(tmp, ec);
}

void test_card_binder_and_judgment_ring_duel() {
    std::error_code ec;
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "sh2_card_duel_test";
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);

    // 1. Verify full 4-game catalog with fixed per-card rarities + 12 Crest Spells
    const auto &cat = cards::catalog();
    check(cat.size() >= 110u, "Card catalog has full 4-game anthology roster + 12 Crest Spells (>=110 cards)");
    int per_game[4] = {0, 0, 0, 0};
    int spell_count = 0;
    bool all_have_hints_and_stats = true;
    for (const auto &c : cat) {
        const int gi = static_cast<int>(c.game);
        if (gi >= 0 && gi < 4) ++per_game[gi];
        if (c.is_spell()) {
            ++spell_count;
            if (c.obtain_hint.empty() || c.cost < 1 || c.cost > 6) all_have_hints_and_stats = false;
        } else if (c.obtain_hint.empty() || c.cost < 1 || c.cost > 6 || c.power < 1 || c.power > 10) {
            all_have_hints_and_stats = false;
        }
    }
    check(spell_count == 12, "Catalog includes all 12 Shadow Hearts Crest Spells");
    check(per_game[0] >= 20 && per_game[1] >= 20 && per_game[2] >= 20 && per_game[3] >= 20,
          "All 4 Shadow Hearts chronicles have >=20 cards each");
    check(all_have_hints_and_stats, "Every card has obtain hint and valid Judgment Ring Duel stats");

    // 2. Verify fixed rarity invariant + legacy v1 JSON migration
    const std::filesystem::path col_path = tmp / "cards_collection.json";
    {
        std::ofstream ofs(col_path, std::ios::binary);
        ofs << R"({"version":1,"essence":250,"owned":[{"id":"kdl_elaine_final","counts":[1,2,0,0,0,0,0,0,0,0,1],"first_acquired":"2026-11-20","last_source":"Boss"}]})";
    }
    cards::Collection col;
    check(col.load(col_path), "Collection loads legacy v1 JSON cleanly");
    const auto *oc = col.find_owned("kdl_elaine_final");
    check(oc && oc->counts[0] == 1 && oc->counts[1] == 2 && oc->counts[2] == 1,
          "Legacy 11-variant counts migrate losslessly into [Standard, Foil, Animated]");

    // Rolling a card always preserves its fixed rarity
    const auto drop = col.roll_single_card(cards::SeriesGame::Koudelka, 0, "Test Drop", "kdl_elaine_final");
    check(drop.rarity == cards::Rarity::Legendary,
          "Fixed rarity invariant: Elaine Final Form is always Legendary even on luck_tier=0");

    // 3. Verify 20-card Deck Validation & Rarity Caps
    const auto trial = card_game::trial_deck_ids();
    const auto tv = card_game::validate_deck(trial, nullptr);
    check(tv.valid && tv.count == 20, "Built-in Trial Deck passes 20-card validation");

    std::vector<std::string> too_many_leg = trial;
    too_many_leg[0] = "kdl_elaine_final";
    too_many_leg[1] = "sh1_meta_god";
    too_many_leg[2] = "sh2_astaroth";
    const auto lv = card_game::validate_deck(too_many_leg, nullptr);
    check(!lv.valid, "Deck validator enforces max 2 Legendary cap");

    // 4. Verify Judgment Ring Duel v2 Mechanics:
    //    Elemental Advantage, Ring Harmony, Channel Card, Alternating Initiative, Combo Chain, Berserk
    check(card_game::element_beats(cards::Element::Fire, cards::Element::Wind) &&
          card_game::element_beats(cards::Element::Wind, cards::Element::Earth) &&
          card_game::element_beats(cards::Element::Earth, cards::Element::Water) &&
          card_game::element_beats(cards::Element::Water, cards::Element::Fire) &&
          card_game::element_volatile(cards::Element::Light, cards::Element::Dark),
          "Elemental counter cycle & Light/Dark volatile clash rules work accurately");

    card_game::DuelMatch match;
    match.start(trial, 0, true, false, 424242u);
    check(match.phase == card_game::DuelPhase::Mulligan &&
          match.players[0].hand.size() == static_cast<std::size_t>(card_game::kStartingHandSize),
          "Judgment Ring Duel opens in Opening Mulligan phase with full starting hand");
    match.toggle_mulligan_mark(0);
    match.toggle_mulligan_mark(1);
    check(match.mulligan_mark_count() == 2, "Mulligan marks 2 cards for swap");
    match.confirm_mulligan();
    check(match.phase == card_game::DuelPhase::PlayerDeploy &&
          match.players[0].hand.size() == static_cast<std::size_t>(card_game::kStartingHandSize) &&
          match.players[0].sanity == 20 && match.players[0].soul_energy == 1 && match.ai_deployed_first,
          "Confirming Mulligan keeps starting hand size and begins Round 1 AI-first counter-deploy initiative");

    // Verify Channel Card (+1 Soul Energy, once per round)
    check(match.channel_card(0, 0) && match.players[0].soul_energy == 2 && !match.can_channel_card(0, 0),
          "Channel Card grants +1 Soul Energy once per round to prevent bricked hands");

    // Play a card if available, then resolve sweep
    for (int h = 0; h < static_cast<int>(match.players[0].hand.size()); ++h) {
        if (match.can_play_card(0, h, 0)) {
            check(match.play_card(0, h, 0), "Player deploys opening card onto Altar Node 1");
            break;
        }
    }
    match.resolve_full_sweep();
    check(match.round_num == 2 || match.phase == card_game::DuelPhase::Finished,
          "Clockwise Judgment Hand sweep resolves all 5 Nodes and advances round");
    if (match.round_num == 2) {
        check(!match.ai_deployed_first, "Round 2 alternates initiative so Player leads first");
    }

    // Verify Berserk Surge (+1 Power at <= 6 Sanity)
    match.players[0].sanity = 5;
    check(match.players[0].is_berserk(), "Berserk Surge activates at <= 6 Sanity");

    // Simulate up to 16 rounds to guarantee match terminates cleanly
    for (int r = 0; r < 16 && match.phase != card_game::DuelPhase::Finished; ++r) {
        for (int h = 0; h < static_cast<int>(match.players[0].hand.size()); ++h) {
            for (int n = 0; n < card_game::kNodeCount; ++n) {
                if (match.can_play_card(0, h, n)) {
                    match.play_card(0, h, n);
                    break;
                }
            }
        }
        match.resolve_full_sweep();
    }
    check(match.phase == card_game::DuelPhase::Finished && match.winner >= 0,
          "Full Judgment Ring Duel match finishes cleanly with a winner");

    // Verify Crest Spell casting (Soul Surge, Counter-Clockwise Ring Reversal, Graveyard Resurrection)
    {
        card_game::DuelMatch sm;
        sm.start(trial, 0, true, false, 999u, true);
        sm.players[0].soul_energy = 6;
        sm.players[0].hand = {"sh2_spell_cure_plus", "sh1_spell_gale", "kdl_spell_emigre"};
        sm.players[0].graveyard = {"kdl_elaine_final"};
        check(sm.play_card(0, 0, 0) && sm.players[0].soul_energy == 7,
              "Crest Spell Harmonixer Surge grants +2 Soul Energy");
        check(sm.play_card(0, 0, 0) && sm.reverse_sweep_this_round && sm.sweep_node_for_step(0) == 4,
              "Crest Spell Judgment Reversal flips sweep Counter-Clockwise (5->1)");
        check(sm.play_card(0, 0, 0) && sm.nodes[0].slots[0].occupied &&
              sm.nodes[0].slots[0].card_id == "kdl_elaine_final",
              "Crest Spell Emigre Resurrection revives strongest Graveyard unit onto Pillar");
    }

    // Verify Smart AI Seal Defense & Crest Spell Casting (Hard AI contests Player's 3-Seal threat!)
    {
        card_game::DuelMatch aim;
        aim.start(trial, 4, true, false, 12345u, true);  // Hard AI (Albert Simon)
        aim.nodes[0].seal_owner = 0;
        aim.nodes[1].seal_owner = 0;
        aim.nodes[2].seal_owner = 0;
        aim.nodes[2].slots[0].occupied = true;
        aim.nodes[2].slots[0].card_id = "kdl_edward";
        aim.nodes[2].slots[0].base_power = 4;
        aim.nodes[2].slots[0].ward_active = true;
        aim.players[1].soul_energy = 6;
        aim.players[1].hand = {"sh1_spell_holy", "sh1_alice"};
        aim.run_ai_deploy();
        check(!aim.nodes[2].slots[0].ward_active && aim.nodes[2].slots[1].occupied,
              "Hard AI casts Holy to strip Ward and contests Player's 3-Seal threat Pillar");
    }

    // Verify In-Game NPC Challengers, 3-Difficulty Wager Scaling & True Triple Triad Card Removal
    {
        const auto *roger_npc = card_game::find_npc_for_room(cards::SeriesGame::Koudelka, 0x18u);
        check(roger_npc != nullptr && roger_npc->wager_type == card_game::WagerType::Card &&
              roger_npc->wager_card_id == "kdl_roger",
              "Koudelka room 0x18 maps to Roger Bacon Card Wager NPC Challenger");
        check(card_game::money_bet_win_profit(400, card_game::AiDifficulty::Easy) == 0 &&
              card_game::money_bet_win_profit(400, card_game::AiDifficulty::Normal) == 400 &&
              card_game::money_bet_win_profit(400, card_game::AiDifficulty::Hard) == 700,
              "Money bet payout rules: Easy=0 (no bet), Normal=+0% (1x), Hard=+75% (1.75x)");
        col.grant_card("kdl_alias", cards::CardFinish::Standard, "Test Ante");
        check(col.remove_card_copy("kdl_alias"),
              "Collection::remove_card_copy removes forfeited ante card on Card Wager loss");
    }

    // 5. Verify 6-Duelist Anthology Ladder, Boss Arena Modifiers & Headless Direct2D renders
    check(card_game::opponents().size() == 6u, "6-Duelist Anthology Ladder is populated");
    {
        card_game::DuelMatch simon_match;
        simon_match.start(trial, 4, true, false, 777u);  // Albert Simon: Neameto Cataclysm (2 starting Soul Energy)
        check(simon_match.active_arena_mod() == card_game::ArenaMod::NeametoSurge &&
              simon_match.players[0].max_soul_energy == 2,
              "Boss Arena Modifier (Neameto Cataclysm) grants 2 starting Soul Energy on Round 1");
    }
    // Soul Tarot builds its language pack keys from the English text, so check_lang.py cannot see one that is missing
    {
        std::unordered_map<std::string, std::string> meta;
        std::unordered_map<std::string, std::string> en;
        const bool en_ok = nocturne::i18n::detail::parse_lang_file("assets/lang/en.json", meta, &en);
        int missing = 0;
        const auto want = [&](const std::string &key, const std::string &english) {
            const auto it = en.find(key);
            if (!english.empty() && (it == en.end() || it->second != english)) {
                ++missing;
                std::printf("  no matching en.json entry: %s = %s\n", key.c_str(), english.c_str());
            }
        };
        const auto text = [&](const char *kind, const std::string &english) { want(card_text::key(kind, english), english); };
        for (const auto &def : cards::catalog()) {
            text("subtitle", def.subtitle);
            text("lore", def.lore);
            text("obtain", def.obtain_hint);
            text("arcana", def.arcana.substr(def.arcana.find(' ') + 1));
            text("rarity", cards::rarity_name(def.rarity));
            text("element", cards::element_name(def.element));
            text("category", cards::category_name(def.category));
            text("category_short", cards::category_short(def.category, def.is_boss));
        }
        for (int a = 0; a <= static_cast<int>(cards::AbilityId::SpellAwakerVis); ++a) {
            const auto id = static_cast<cards::AbilityId>(a);
            text("ability", cards::ability_name(id));
            want(card_text::key("ability_desc", cards::ability_name(id)), cards::ability_description(id));
        }
        for (int f = 0; f < 3; ++f) text("finish", cards::finish_name(static_cast<cards::CardFinish>(f)));
        for (int wins = 0; wins <= 25; ++wins) text("rank", cards::duelist_rank_name(wins));
        for (const auto &opp : card_game::opponents()) {
            text("duelist", opp.title);
            text("arena", opp.arena_name);
            text("arena_desc", opp.arena_desc);
        }
        for (const auto &npc : card_game::npc_challengers()) text("place", npc.location);
        check(en_ok && missing == 0, "Every Soul Tarot card, ability, duelist and place text is in the language packs");
    }
    col.duel_rules_seen = true;
    col.duel_wins = 9;
    col.duel_win_streak = 4;
    check(col.save() && col.load(col_path) && col.duel_rules_seen && col.duel_wins == 9 &&
          col.duel_win_streak == 4 && std::string(cards::duelist_rank_name(col.duel_wins)) == "Gold Inquisitor",
          "Duel rules_seen, W/L, win streak & Duelist Rank persist cleanly");

    launcher::LauncherApp app(tmp);
    app.set_page(launcher::Page::CardAlbum);
    app.set_card_view_mode(0);
    check(app.render_to_png(tmp / "binder_preview.png", 1220, 740),
          "Headless Direct2D renders 3-Ring Card Binder cleanly");
    app.start_card_duel_preview(0, true);
    check(app.render_to_png(tmp / "duel_preview.png", 1220, 740),
          "Headless Direct2D renders Judgment Ring Duel arena cleanly");
    app.set_card_rules_open(true);
    check(app.render_to_png(tmp / "rules_preview.png", 1220, 740),
          "Headless Direct2D renders Judgment Ring Duel Rules Grimoire modal cleanly");

    std::filesystem::remove_all(tmp, ec);
}

void test_turbo_ring_pause() {
    // 1. Detector state machine: 0-frame entry, kReleaseGraceFrames combo-ring hold, clean exit & reset
    nocturne::ring::Detector det;
    check(!det.active(), "RingDetector starts inactive");
    check(det.update(true), "RingDetector activates on frame 0 when ring appears");
    for (int i = 1; i < nocturne::ring::kReleaseGraceFrames; ++i) {
        check(det.update(false), "RingDetector holds active during post-ring combo grace window");
    }
    check(!det.update(false), "RingDetector releases after grace window expires");

    // Re-trigger during grace window resets timer cleanly
    check(det.update(true), "RingDetector re-activates on next ring");
    check(det.update(false), "RingDetector holds on grace frame 1");
    check(det.update(true), "RingDetector refreshes grace window on chained combo ring");
    check(det.hold_frames() == nocturne::ring::kReleaseGraceFrames, "Grace window refreshed to full duration");
    det.reset();
    check(!det.active() && det.hold_frames() == 0, "RingDetector::reset clears active & hold state");

    // 2. Effective turbo & non-destructive F3 restore logic
    // F3 ON + pause_on_ring ON + ring ON -> suspended (not turned off)
    check(!nocturne::ring::effective_turbo(true, false, true, true, false, false),
          "F3 fast-forward suspends while Judgment Ring is active");
    check(nocturne::ring::turbo_paused_for_ring(true, false, true, true, false, false),
          "HUD reports TURBO PAUSED (RING) when F3 is armed and suspended");
    // Ring finishes -> F3 restores automatically
    check(nocturne::ring::effective_turbo(true, false, true, false, false, false),
          "F3 fast-forward resumes automatically after Judgment Ring closes");
    // F3 OFF -> stays OFF before, during, and after ring
    check(!nocturne::ring::effective_turbo(false, false, true, true, false, false),
          "Fast-forward stays OFF during ring when F3 was off");
    check(!nocturne::ring::effective_turbo(false, false, true, false, false, false),
          "Fast-forward stays OFF after ring when F3 was off");
    check(!nocturne::ring::turbo_paused_for_ring(false, false, true, true, false, false),
          "HUD does not show paused banner when F3 was off");
    // Option OFF -> F3 stays ON during ring
    check(nocturne::ring::effective_turbo(true, false, false, true, false, false),
          "With auto-pause OFF, F3 stays active during ring");
    // Explicit Tab/R3 hold overrides ring pause
    check(nocturne::ring::effective_turbo(true, true, true, true, false, false),
          "Explicit Tab/R3 hold overrides ring auto-pause");
    // FMV / Co-op still always block turbo
    check(!nocturne::ring::effective_turbo(true, true, false, false, true, false),
          "FMV always blocks fast-forward");
    check(!nocturne::ring::effective_turbo(true, true, false, false, false, true),
          "Co-op always blocks fast-forward");

    // 2b. [BETA] Turbo Loads only fires on sustained loading (host/turbo_load.hpp), using read patterns measured in-game.
    {
        using nocturne::turbo_load::Detector;
        // FTNW walking around: ~48 KB on one frame about once a second. Must never lift the cap.
        Detector walk;
        bool walk_fired = false;
        for (int f = 0; f < 600; ++f) walk_fired |= walk.update(f % 54 == 0 ? 49152u : 0u);
        check(!walk_fired, "Turbo Loads ignores FTNW's once-a-second gameplay streaming");
        // Covenant/FTNW movie-style streaming: 50 KB on up to 4 frames in a row.
        Detector stream;
        bool stream_fired = false;
        for (int rep = 0; rep < 20; ++rep) {
            for (int f = 0; f < 4; ++f) stream_fired |= stream.update(51200u);
            for (int f = 0; f < 12; ++f) stream_fired |= stream.update(0u);
        }
        check(!stream_fired, "Turbo Loads ignores short 4-frame streaming bursts");
        // Covenant boot load: 26 frames at ~73 KB. Fires once sustained, holds 6 frames after, then stops.
        Detector load;
        int first_on = -1, last_on = -1;
        for (int f = 0; f < 60; ++f) {
            if (load.update(f < 26 ? 74752u : 0u)) {
                if (first_on < 0) first_on = f;
                last_on = f;
            }
        }
        check(first_on >= 0 && first_on <= 7, "Turbo Loads fires within 8 frames of a sustained load");
        check(last_on >= 26 && last_on <= 26 + 8 + 6, "Turbo Loads lets go within a few frames after the load ends");
        // reset() forgets earlier reads, so an allowed-again frame cannot fire from old data.
        Detector gated;
        for (int f = 0; f < 7; ++f) gated.update(262144u);
        gated.reset();
        check(!gated.update(0u), "Turbo Loads reset() clears the window and the hold");
    }

    // 3. Launcher keys.ini round-trip for turbo_ring_pause
    std::error_code ec;
    const std::filesystem::path tmp = std::filesystem::temp_directory_path(ec) / "nocturne_ring_pause_test";
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);
    const std::filesystem::path ini = tmp / "keys.ini";
    launcher::Settings s;
    check(!s.turbo_ring_pause, "turbo_ring_pause defaults to OFF");
    check(!s.turbo_loads, "turbo_loads defaults to OFF");
    check(!s.low_latency, "low_latency defaults to OFF");
    check(s.button_icons == 1, "button_icons defaults to Auto");
    check(!s.stutter_log, "stutter_log defaults to OFF");
    check(s.fmv_upscale == 0 && s.fmv_deblock == 50 && s.fmv_sharpness == 50,
          "FMV Enhancer v2 defaults to Off (0), Deblock 50%, Sharpness 50%");
    s.turbo_ring_pause = true;
    s.turbo_loads = true;
    s.low_latency = true;
    s.button_icons = 4;
    s.stutter_log = true;
    s.fmv_upscale = 3;
    s.fmv_deblock = 75;
    s.fmv_sharpness = 40;
    check(launcher::save_settings(ini, s), "save_settings writes turbo_ring_pause, turbo_loads, low_latency & FMV v2");
    const launcher::Settings loaded = launcher::load_settings(ini);
    check(loaded.turbo_ring_pause, "load_settings round-trips turbo_ring_pause = on");
    check(loaded.turbo_loads, "load_settings round-trips turbo_loads = on");
    check(loaded.button_icons == 4, "load_settings round-trips button_icons = nintendo");
    check(loaded.low_latency, "load_settings round-trips low_latency = on");
    check(loaded.stutter_log, "load_settings round-trips stutter_log = on");
    check(loaded.fmv_upscale == 3 && loaded.fmv_deblock == 75 && loaded.fmv_sharpness == 40,
          "load_settings round-trips FMV Cinema (2-Pass) + deblock/sharpness sliders");
    s.turbo_ring_pause = false;
    s.turbo_loads = false;
    s.low_latency = false;
    s.stutter_log = false;
    s.fmv_upscale = 0;
    s.fmv_deblock = 50;
    s.fmv_sharpness = 50;
    check(launcher::save_settings(ini, s), "save_settings writes turbo_ring_pause, turbo_loads & low_latency = off");
    const launcher::Settings reloaded = launcher::load_settings(ini);
    check(!reloaded.turbo_ring_pause, "load_settings round-trips turbo_ring_pause = off");
    check(!reloaded.turbo_loads, "load_settings round-trips turbo_loads = off");
    check(!reloaded.low_latency, "load_settings round-trips low_latency = off");
    check(!reloaded.stutter_log, "load_settings round-trips stutter_log = off");
    std::filesystem::remove_all(tmp, ec);

    // 4. Per-game EE RAM probe verification (SH1 / SH2: Covenant / SH3: FTNW — Issue #19 regression coverage)
    std::vector<std::uint8_t> ram(0x00C00000u, 0u);
    auto wr32 = [&](std::uint32_t addr, std::uint32_t v) { std::memcpy(ram.data() + addr, &v, 4u); };
    auto wrf = [&](std::uint32_t addr, float v) { std::memcpy(ram.data() + addr, &v, 4u); };

    // SH1: "Changchun" @ 0x004CAE40 + live CRing object (vtable 0x004D4A60 @ 0x00AEBD60)
    ram[0x004CAE40u] = 'C'; ram[0x004CAE41u] = 'h';
    wrf(0x004D6BC8u, 1.835f);  // Non-zero BSS float outside battle MUST NOT trigger ring pause (Issue #19)
    check(!nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh1, ram.data(), ram.size()),
          "SH1 ring OFF outside battle even when 0x004D6BC8 > 0");
    {
        constexpr std::uint32_t kObj = 0x00AEBD60u;
        wr32(kObj, 0x004D4A60u);          // CRing vtable
        wrf(kObj + 0x070u, 1.6f);         // rev_cur
        wrf(kObj + 0x074u, 45.0f);        // needle angle
        wrf(kObj + 0x42F0u + 0x04u, 90.0f);  // sector 0 start
        wrf(kObj + 0x42F0u + 0x08u, 135.0f); // sector 0 end
        nocturne::ring::Sh1Tracker sh1_tr;
        check(nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh1, ram.data(), ram.size(), &sh1_tr),
              "SH1 ring ON when live CRing spinning with active sector");
        // Frozen needle for 10+ consecutive frames MUST release (ended/idle CRing)
        bool still_on = true;
        for (int f = 0; f < 12; ++f) {
            still_on = nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh1, ram.data(), ram.size(), &sh1_tr);
        }
        check(!still_on, "SH1 ring returns OFF when needle is frozen >= 10 frames");
        wrf(kObj + 0x074u, 0.0f);
        check(!nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh1, ram.data(), ram.size(), &sh1_tr),
              "SH1 ring OFF when needle == 0.0f");
    }

    // SH2: "BTL0" @ 0x00100120 + CRing* pair @ 0x0043FD38 / 0x0043FD3C + state (+0x046) + count (+0x0FC)
    wr32(0x00100120u, 0x304C5442u);
    check(!nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh2, ram.data(), ram.size()), "SH2 ring OFF when NULL");
    {
        constexpr std::uint32_t kSh2Obj = 0x00600000u;
        wr32(0x0043FD38u, kSh2Obj); wr32(0x0043FD3Cu, kSh2Obj);
        ram[kSh2Obj + 0x046u] = 0u;  // Options/tutorial idle state
        wr32(kSh2Obj + 0x0FCu, 2u);
        check(!nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh2, ram.data(), ram.size()),
              "SH2 ring OFF during menu/tutorial idle state (state=0)");
        ram[kSh2Obj + 0x046u] = 6u;  // Ended state
        check(!nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh2, ram.data(), ram.size()),
              "SH2 ring OFF when ended (state=6)");
        ram[kSh2Obj + 0x046u] = 4u;  // Spinning
        wr32(kSh2Obj + 0x0FCu, 0u);  // No active sectors
        check(!nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh2, ram.data(), ram.size()),
              "SH2 ring OFF when sector count == 0");
        wr32(kSh2Obj + 0x0FCu, 3u);
        check(nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh2, ram.data(), ram.size()),
              "SH2 ring ON when state=4 (spinning) and count=3");
        ram[kSh2Obj + 0x046u] = 3u;  // Intro
        check(nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh2, ram.data(), ram.size()),
              "SH2 ring ON when state=3 (intro) and count=3");
        wr32(0x0043FD38u, 0u); wr32(0x0043FD3Cu, 0u);
        check(!nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh2, ram.data(), ram.size()), "SH2 ring returns OFF when NULL");
    }

    // SH3: "BTL " @ 0x00100D40 + CRing* pair @ 0x003C868C / 0x003C8690 + state (+0x045) + count (+0x158)
    wr32(0x00100D40u, 0x204C5442u);
    check(!nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh3, ram.data(), ram.size()), "SH3 ring OFF when NULL");
    {
        constexpr std::uint32_t kSh3Obj = 0x00610000u;
        wr32(0x003C868Cu, kSh3Obj); wr32(0x003C8690u, kSh3Obj);
        ram[kSh3Obj + 0x045u] = 0u;
        wr32(kSh3Obj + 0x158u, 2u);
        check(!nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh3, ram.data(), ram.size()),
              "SH3 ring OFF during menu/idle state (state=0)");
        ram[kSh3Obj + 0x045u] = 4u;
        check(nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh3, ram.data(), ram.size()),
              "SH3 ring ON when state=4 (spinning) and count=2");
        wr32(0x003C868Cu, 0u); wr32(0x003C8690u, 0u);
        check(!nocturne::ring::probe_ram(nocturne::Ps2GameProfile::Sh3, ram.data(), ram.size()), "SH3 ring returns OFF when NULL");
    }
}

void test_bug_reporter_collector_and_redaction() {
    // 1. Privacy path redaction (backslash, forward slash, case-insensitive, multiple occurrences)
    const std::string raw =
        "Loaded from C:\\Users\\AliceSmith\\Desktop\\Nocturne\\rom.iso and d:/USERS/Bob99/Downloads/test.log (ok)";
    const std::string red = launcher::redact_user_paths(raw);
    check(red.find("AliceSmith") == std::string::npos && red.find("Bob99") == std::string::npos,
          "redact_user_paths scrubs all Windows usernames");
    check(red.find("C:\\Users\\<USER>\\Desktop\\Nocturne\\rom.iso") != std::string::npos &&
              red.find("d:/Users/<USER>/Downloads/test.log") != std::string::npos,
          "redact_user_paths preserves rest of path and separators");

    // 2. URL encoding & GitHub issue pre-fill URL length cap
    const std::string enc = launcher::url_encode_component("A B+C/D\nE");
    check(enc == "A%20B%2BC%2FD%0AE", "url_encode_component RFC 3986 encoding");
    const std::string huge_logs(20000, 'X');
    const std::string gh_url = launcher::build_github_bug_issue_url(
        launcher::BugReportScope::Covenant,
        "NR-20261201-ABCD",
        "Windows 11 • GPU • main (abc1234)",
        "**Report ID:** `NR-20261201-ABCD`",
        huge_logs);
    check(gh_url.find("template=bug_report.yml") != std::string::npos &&
              gh_url.find("NR-20261201-ABCD") != std::string::npos &&
              gh_url.size() <= 5400u,
          "build_github_bug_issue_url builds bounded GitHub Issue URL");

    // 3. End-to-end portable .md collection in a temp workspace
    std::error_code ec;
    const std::filesystem::path tmp_root = std::filesystem::temp_directory_path() / "sh2_bugreport_test";
    std::filesystem::remove_all(tmp_root, ec);
    std::filesystem::create_directories(tmp_root / "logs", ec);
    std::filesystem::create_directories(tmp_root / "games" / "sh2-covenant" / "disc1_files" / "layer0", ec);

    std::ofstream(tmp_root / "launcher.ini") << "update_channel = nightly\nsource_repo = C:\\Users\\SecretPlayer\\Nocturne\n";
    std::ofstream(tmp_root / "nocturne_version.json") << R"({"commit":"9d9f934abc","date":"2026-12-01"})";
    std::ofstream(tmp_root / "logs" / "last_setup.log")
        << "[setup] Scanning C:\\Users\\SecretPlayer\\Desktop\\Nocturne Roms\\sh2.iso\n[setup] OK\n";
    std::ofstream(tmp_root / "games" / "sh2-covenant" / "game.dll") << "DLL";
    std::ofstream(tmp_root / "games" / "sh2-covenant" / "keys.ini") << "scale = 4\naspect = 16:9\nexperimental_beta = 0\n";
    std::ofstream(tmp_root / "games" / "sh2-covenant" / "disc1_files" / "layer0" / "SYSTEM.CNF")
        << "BOOT2 = cdrom0:\\SLUS_210.41;1\nVER = 1.00\n";

    int progress_ticks = 0;
    float last_p = -1.0f;
    bool mono = true;
    const launcher::BugReportResult res = launcher::collect_bug_report_sync(
        tmp_root, tmp_root, launcher::BugReportScope::Covenant, "nightly",
        [&](float p, const std::string &, const std::string &) {
            ++progress_ticks;
            if (p < last_p) mono = false;
            last_p = p;
        });

    check(res.ok && res.report_id.rfind("NR-", 0) == 0, "collect_bug_report_sync succeeds with NR- report ID");
    check(std::filesystem::is_regular_file(res.md_path, ec) &&
              res.md_path.parent_path().filename() == "bug_reports",
          "collect_bug_report_sync writes portable .md file inside bug_reports/");
    check(res.full_markdown.find("SLUS_210.41") != std::string::npos &&
              res.full_markdown.find("9d9f934") != std::string::npos &&
              res.full_markdown.find("scale=4") != std::string::npos,
          "collect_bug_report_sync captures disc serial, commit SHA, and keys.ini");
    check(res.full_markdown.find("SecretPlayer") == std::string::npos &&
              res.full_markdown.find("C:\\Users\\<USER>\\") != std::string::npos,
          "collect_bug_report_sync redacts Windows username across config & logs");
    check(res.logs_collected >= 1 && progress_ticks >= 4 && mono && last_p >= 0.99f,
          "collect_bug_report_sync collects logs and reports monotonic 4-step progress to 100%");

    std::filesystem::remove_all(tmp_root, ec);
}

void test_emulator_memcard_importer() {
    std::error_code ec;
    const std::filesystem::path tmp_root = std::filesystem::temp_directory_path(ec) / "nocturne_mc_import_test";
    std::filesystem::remove_all(tmp_root, ec);
    std::filesystem::create_directories(tmp_root / "ext", ec);

    // 1. PS1 Koudelka .mcr validation + import + auto-backup
    const auto kdl_paths = launcher::resolve_paths(tmp_root, launcher::GameId::Koudelka);
    std::filesystem::create_directories(kdl_paths.game_dir, ec);
    {
        std::vector<char> orig_mcr(131072, 0);
        orig_mcr[0] = 'M'; orig_mcr[1] = 'C'; orig_mcr[2] = '1';
        std::ofstream(kdl_paths.memcard_path, std::ios::binary).write(orig_mcr.data(), static_cast<std::streamsize>(orig_mcr.size()));
    }
    const auto bad_mcr = tmp_root / "ext" / "bad.mcr";
    std::ofstream(bad_mcr, std::ios::binary) << "NOT_A_CARD";
    std::string msg;
    check(!launcher::import_emulator_memcard(kdl_paths, launcher::GameId::Koudelka, bad_mcr, nullptr, &msg),
          "import_emulator_memcard rejects wrong-size PS1 .mcr");

    const auto good_mcr = tmp_root / "ext" / "duckstation.mcr";
    {
        std::vector<char> imp_mcr(131072, 0);
        imp_mcr[0] = 'M'; imp_mcr[1] = 'C'; imp_mcr[2] = '9';
        std::ofstream(good_mcr, std::ios::binary).write(imp_mcr.data(), static_cast<std::streamsize>(imp_mcr.size()));
    }
    std::filesystem::path kdl_bak;
    check(launcher::import_emulator_memcard(kdl_paths, launcher::GameId::Koudelka, good_mcr, &kdl_bak, &msg),
          "import_emulator_memcard imports valid 128 KB PS1 .mcr");
    check(!kdl_bak.empty() && std::filesystem::is_regular_file(kdl_bak, ec),
          "import_emulator_memcard automatically backs up previous memcard.mcr before replacing");

    // 2. PS2 Covenant .ps2 validation + import + auto-backup
    const auto sh2_paths = launcher::resolve_paths(tmp_root, launcher::GameId::Covenant);
    std::filesystem::create_directories(sh2_paths.game_dir, ec);
    static constexpr char kPs2Magic[] = "Sony PS2 Memory Card Format ";
    {
        std::vector<char> orig_ps2(8650752, 0);
        std::memcpy(orig_ps2.data(), kPs2Magic, 28);
        orig_ps2[64] = 'A';
        std::ofstream(sh2_paths.memcard_path, std::ios::binary).write(orig_ps2.data(), static_cast<std::streamsize>(orig_ps2.size()));
    }
    const auto bad_ps2 = tmp_root / "ext" / "bad_hdr.ps2";
    {
        std::vector<char> bad(8650752, 0);
        std::ofstream(bad_ps2, std::ios::binary).write(bad.data(), static_cast<std::streamsize>(bad.size()));
    }
    check(!launcher::import_emulator_memcard(sh2_paths, launcher::GameId::Covenant, bad_ps2, nullptr, &msg),
          "import_emulator_memcard rejects 8 MB PS2 file missing Sony PS2 Memory Card magic");

    const auto good_ps2 = tmp_root / "ext" / "pcsx2_disc2.ps2";
    {
        std::vector<char> imp_ps2(8650752, 0);
        std::memcpy(imp_ps2.data(), kPs2Magic, 28);
        imp_ps2[64] = 'Z';
        std::ofstream(good_ps2, std::ios::binary).write(imp_ps2.data(), static_cast<std::streamsize>(imp_ps2.size()));
    }
    std::filesystem::path sh2_bak;
    check(launcher::import_emulator_memcard(sh2_paths, launcher::GameId::Covenant, good_ps2, &sh2_bak, &msg),
          "import_emulator_memcard imports valid 8 MB PCSX2 .ps2 card");
    check(!sh2_bak.empty() && std::filesystem::is_regular_file(sh2_bak, ec),
          "import_emulator_memcard automatically backs up previous memcard.ps2 before replacing");

    std::filesystem::remove_all(tmp_root, ec);
}

void test_credits_roster_parse_and_sort() {
    const std::string sample = R"({
      "version": 1,
      "updated": "2026-12-02",
      "active_poll": {
        "title": "Next Focus Priority",
        "subtitle": "Vote on r/ShadowHeartsNocturne",
        "url": "https://www.reddit.com/r/ShadowHeartsNocturne/"
      },
      "supporters": [
        {"name": "ZedPatron", "role": "Supporter", "note": "Keep it going!", "added": "2026-12-01", "manual": true},
        {"name": "AmyPatron", "role": "Supporter", "note": "Love SH2!", "added": "2026-12-02", "manual": true}
      ],
      "testers": [
        {"name": "AliceQA", "role": "Bug Hunter", "note": "5 confirmed reports", "url": "https://github.com/AliceQA", "added": "2026-12-02", "count": 5, "tier": 3, "stargazer": true, "manual": false}
      ],
      "modders": [
        {"name": "AliceQA", "role": "Mod Maker", "note": "Custom HUD mod", "added": "2026-12-02", "manual": false}
      ],
      "translators": [],
      "community_helpers": [
        {"name": "u/RedditHelper", "role": "Reddit Helper", "note": "Answers setup questions on r/ShadowHeartsNocturne", "url": "https://www.reddit.com/u/RedditHelper", "added": "2026-12-02", "manual": true}
      ],
      "special_thanks": [
        {"name": "SDL2", "role": "Open Source", "note": "Window & input", "url": "https://www.libsdl.org/", "added": "2026-12-01", "manual": true}
      ]
    })";
    launcher::CreditsRoster r;
    check(launcher::parse_credits_json(sample, r), "parse_credits_json parses valid credits.json");
    check(r.supporters.size() == 2 && r.testers.size() == 1 && r.testers[0].count == 5 &&
              r.testers[0].tier == 3 && r.testers[0].stargazer &&
              r.modders.size() == 1 && r.community_helpers.size() == 1 && r.special_thanks.size() == 1,
          "parse_credits_json populates all 6 sections, counts, tiers, stargazer flair, and URLs accurately");
    check(r.active_poll.active() && r.active_poll.title == "Next Focus Priority",
          "parse_credits_json parses active_poll banner cleanly");
    check(r.section_count_for("AliceQA") == 2 && r.section_count_for("u/RedditHelper") == 1,
          "CreditsRoster::section_count_for detects multi-section contributors accurately");

    const auto az = launcher::sort_credit_entries(r.supporters, launcher::CreditSort::AlphaAZ);
    check(az.size() == 2 && az[0].name == "AmyPatron" && az[1].name == "ZedPatron",
          "sort_credit_entries AlphaAZ sorts case-insensitively A-Z");
    const auto newest = launcher::sort_credit_entries(r.supporters, launcher::CreditSort::Newest);
    check(newest.size() == 2 && newest[0].name == "AmyPatron" && newest[1].name == "ZedPatron",
          "sort_credit_entries Newest puts most recent YYYY-MM-DD first");

    launcher::CreditsRoster bad;
    check(!launcher::parse_credits_json("not valid json{{{", bad),
          "parse_credits_json safely rejects malformed JSON");

    // Verify merged per-person grid deduplication, multi-badge podium ranking, Legends, unranked Supporters & GitHub handle extraction
    const auto featured = launcher::build_merged_credit_people(r, launcher::CreditCategory::All, launcher::CreditSort::Featured);
    check(featured.size() == 5, "build_merged_credit_people merges AliceQA (Tester + Modder) into 1 tile");
    check(featured[0].name == "AliceQA" && featured[0].rank == 1 && featured[0].total_medals() == 3,
          "Featured merit sort ranks AliceQA #1 Gold with 3 total medals (Tester + Modder + Stargazer)");
    const auto legends = launcher::build_multicategory_legends(r, launcher::CreditSort::Featured);
    check(legends.size() == 1 && legends[0].name == "AliceQA" && legends[0].rank == 1,
          "build_multicategory_legends spotlights multi-category contributors with #1 Gold podium");
    const auto sup_only = launcher::build_category_credit_people(r, launcher::CreditCategory::Supporters, launcher::CreditSort::Featured);
    check(sup_only.size() == 2 && sup_only[0].rank == 0 && sup_only[1].rank == 0,
          "Supporters category stays strictly unranked (no money leaderboard)");
    check(launcher::extract_github_handle("https://github.com/NfgOdin") == "NfgOdin" &&
          launcher::extract_github_handle("https://github.com/NfgOdin/Shadow-Hearts-Nocturne/stargazers").empty(),
          "extract_github_handle extracts personal GitHub profiles and skips repo URLs");
    const auto az_people = launcher::build_merged_credit_people(r, launcher::CreditCategory::All, launcher::CreditSort::AlphaAZ);
    check(az_people.size() == 5 && az_people[0].name == "AliceQA" && az_people[0].badges.size() == 2 && az_people[0].stargazer,
          "AlphaAZ sort puts AliceQA first with both Tester & Modder badges + Stargazer flair combined on 1 tile");
    const auto mod_only = launcher::build_merged_credit_people(r, launcher::CreditCategory::Modders, launcher::CreditSort::Featured);
    check(mod_only.size() == 1 && mod_only[0].name == "AliceQA" && mod_only[0].rank == 1,
          "Category filter returns only people holding a badge in that category with #1 Gold podium");

    // Verify optional custom avatar_url parsing (HTTPS-only), cache key hashing, and GitHub fallback
    const std::string custom_av_json = R"({
      "version": 1,
      "community_helpers": [
        {
          "name": "u/FirstVoice",
          "role": "Community Helper",
          "url": "https://www.reddit.com/user/FirstVoice",
          "avatar_url": "https://styles.redditmedia.com/t5_abc/styles/profileIcon_1.png",
          "manual": true
        },
        {
          "name": "u/UnsafeAvatar",
          "role": "Community Helper",
          "url": "https://www.reddit.com/user/UnsafeAvatar",
          "avatar_url": "http://insecure.example/pic.png",
          "manual": true
        },
        {
          "name": "GhUser",
          "role": "Field Helper",
          "url": "https://github.com/GhUser",
          "manual": false
        }
      ]
    })";
    launcher::CreditsRoster av_r;
    check(launcher::parse_credits_json(custom_av_json, av_r) && av_r.community_helpers.size() == 3,
          "parse_credits_json parses custom avatar_url entries cleanly");
    const auto av_people = launcher::build_merged_credit_people(av_r, launcher::CreditCategory::All, launcher::CreditSort::AlphaAZ);
    check(av_people.size() == 3, "custom avatar test builds 3 merged people");
    const launcher::MergedCreditPerson *gh_p = nullptr;
    const launcher::MergedCreditPerson *red_p = nullptr;
    const launcher::MergedCreditPerson *unsafe_p = nullptr;
    for (const auto &p : av_people) {
        if (p.name == "GhUser") gh_p = &p;
        else if (p.name == "u/FirstVoice") red_p = &p;
        else if (p.name == "u/UnsafeAvatar") unsafe_p = &p;
    }
    check(red_p && launcher::credit_avatar_download_url(*red_p) == "https://styles.redditmedia.com/t5_abc/styles/profileIcon_1.png" &&
          launcher::credit_avatar_cache_filename(*red_p).rfind("custom_ufirstvoice_", 0) == 0,
          "HTTPS avatar_url resolves custom download URL and hashed portable cache filename");
    if (red_p) {
        launcher::MergedCreditPerson red_updated = *red_p;
        red_updated.avatar_url = "https://styles.redditmedia.com/t5_abc/styles/profileIcon_2.png";
        check(launcher::credit_avatar_cache_filename(*red_p) != launcher::credit_avatar_cache_filename(red_updated),
              "Updating avatar_url produces a distinct cache filename to auto-refresh cached avatars");
    }
    check(unsafe_p && unsafe_p->avatar_url.empty() && launcher::credit_avatar_download_url(*unsafe_p).empty(),
          "Non-HTTPS avatar_url is rejected and falls back to gothic monogram");
    check(gh_p && launcher::credit_avatar_download_url(*gh_p) == "https://github.com/GhUser.png?size=96" &&
          launcher::credit_avatar_cache_filename(*gh_p) == "ghuser.png",
          "GitHub profile without custom avatar_url retains exact legacy GitHub avatar URL and cache filename");
}

void test_dev_branch_and_build_stamp_audit() {
    check(nocturne::build_stamp::canonical_channel("nfgodin") == "NfgOdin", "canonical_channel normalizes NfgOdin");
    check(nocturne::build_stamp::canonical_channel("nfganarchy") == "NfgAnarchy", "canonical_channel normalizes NfgAnarchy");
    check(nocturne::build_stamp::is_dev_channel("NfgOdin") && nocturne::build_stamp::is_dev_channel("NfgAnarchy"),
          "is_dev_channel identifies NfgOdin and NfgAnarchy");
    check(!nocturne::build_stamp::is_dev_channel("main") && !nocturne::build_stamp::is_dev_channel("nightly"),
          "is_dev_channel returns false for main and nightly");
    check(nocturne::build_stamp::canonical_channel("nvidia-only") == "NVIDIA-only" &&
              nocturne::build_stamp::is_valid_channel("NVIDIA-only"),
          "canonical_channel keeps the NVIDIA-only special build instead of falling back to main");
    check(nocturne::build_stamp::is_special_channel("NVIDIA-only") && !nocturne::build_stamp::is_dev_channel("NVIDIA-only") &&
              nocturne::build_stamp::is_local_build_channel("NVIDIA-only") &&
              nocturne::build_stamp::is_local_build_channel("NfgOdin") && !nocturne::build_stamp::is_local_build_channel("nightly"),
          "NVIDIA-only is a special local-build channel, separate from the dev branches");
    check(nocturne::gpu_probe::is_nvidia_rtx_adapter(0x10DEu, L"NVIDIA GeForce RTX 2050") &&
              nocturne::gpu_probe::is_nvidia_rtx_adapter(0x10DEu, L"NVIDIA RTX A4000") &&
              !nocturne::gpu_probe::is_nvidia_rtx_adapter(0x10DEu, L"NVIDIA GeForce GTX 1660") &&
              !nocturne::gpu_probe::is_nvidia_rtx_adapter(0x1002u, L"AMD Radeon RX 7900 XTX") &&
              !nocturne::gpu_probe::is_nvidia_rtx_adapter(0x8086u, L"Intel(R) Arc(TM) A770 RTX"),
          "Special Builds are offered only on NVIDIA RTX adapters");

    std::error_code ec;
    const std::filesystem::path tmp = std::filesystem::temp_directory_path(ec) / "nocturne_build_stamp_test";
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp / "engine", ec);
    std::filesystem::create_directories(tmp / "games" / "koudelka", ec);

    // Verify GlobalLauncherConfig persists exact-case dev branch names
    launcher::GlobalLauncherConfig gcfg;
    gcfg.update_channel = "NfgOdin";
    gcfg.experimental_beta = true;
    check(launcher::save_global_config(tmp, gcfg), "save_global_config writes dev branch NfgOdin");
    const auto gload = launcher::load_global_config(tmp);
    check(gload.update_channel == "NfgOdin", "load_global_config preserves exact-case NfgOdin");

    // Matching stamped binaries -> OK (0 mismatches)
    std::ofstream(tmp / "install_config.json")
        << R"({"update_channel":"NfgOdin","installed_commit":"abc1234deadbeef","installed_date":"2026-12-03"})";
    const std::string ok_stamp = "PADDING_BYTES_NOCTURNE_BUILD_STAMP|branch=NfgOdin|commit=abc1234|END_TAIL";
    std::ofstream(tmp / "Shadow Hearts Nocturne.exe", std::ios::binary) << ok_stamp;
    std::ofstream(tmp / "engine" / "nfg_ps2.exe", std::ios::binary) << ok_stamp;
    std::ofstream(tmp / "engine" / "nfg_psx.exe", std::ios::binary) << ok_stamp;
    std::ofstream(tmp / "games" / "koudelka" / "game.dll", std::ios::binary) << "GAME_DLL";

    const auto rep_ok = nocturne::build_stamp::audit_install(tmp);
    check(rep_ok.is_dev && rep_ok.checked_count == 3 && rep_ok.mismatch_count == 0,
          "audit_install passes when all 3 engine binaries match expected branch & commit");
    const std::string md_ok = nocturne::build_stamp::format_markdown_section(rep_ok);
    check(md_ok.find("[UNSUPPORTED DEV BRANCH]") != std::string::npos &&
          md_ok.find("`NfgOdin @ abc1234`") != std::string::npos,
          "format_markdown_section stamps UNSUPPORTED DEV BRANCH banner and per-file table");

    // Now corrupt one binary with an older commit from main -> MISMATCH detected!
    std::ofstream(tmp / "engine" / "nfg_ps2.exe", std::ios::binary)
        << "NOCTURNE_BUILD_STAMP|branch=main|commit=9999999|END";
    const auto rep_bad = nocturne::build_stamp::audit_install(tmp);
    check(rep_bad.any_mismatch && rep_bad.mismatch_count == 1,
          "audit_install flags exact 1 mismatch when nfg_ps2.exe is from another branch/commit");
    const std::string md_bad = nocturne::build_stamp::format_markdown_section(rep_bad);
    check(md_bad.find("MISMATCH (branch & commit)") != std::string::npos,
          "format_markdown_section reports MISMATCH (branch & commit) for stale engine binary");

    // Issue #40: a pre-release zip built from nightly, installed with the channel still on main.
    // Same commit everywhere, so it is the same build and must not be flagged.
    std::ofstream(tmp / "install_config.json")
        << R"({"update_channel":"main","installed_commit":"19ec45d","installed_date":"2026-12-06"})";
    const std::string nightly_stamp = "NOCTURNE_BUILD_STAMP|branch=nightly|commit=19ec45d|END";
    std::ofstream(tmp / "Shadow Hearts Nocturne.exe", std::ios::binary) << nightly_stamp;
    std::ofstream(tmp / "engine" / "nfg_ps2.exe", std::ios::binary) << nightly_stamp;
    std::ofstream(tmp / "engine" / "nfg_psx.exe", std::ios::binary) << nightly_stamp;
    const auto rep_label = nocturne::build_stamp::audit_install(tmp);
    check(rep_label.checked_count == 3 && rep_label.mismatch_count == 0,
          "audit_install ignores a branch label difference when the commit matches");

    // Same branch label but an older commit is still a real mismatch.
    std::ofstream(tmp / "engine" / "nfg_psx.exe", std::ios::binary)
        << "NOCTURNE_BUILD_STAMP|branch=nightly|commit=1111111|END";
    const auto rep_stale = nocturne::build_stamp::audit_install(tmp);
    check(rep_stale.mismatch_count == 1,
          "audit_install still flags a binary whose commit differs");

    std::filesystem::remove_all(tmp, ec);
}

void test_dc_pack_v2_and_jp_native() {
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "sh2_launcher_dc_pack_v2_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    const std::filesystem::path gdir = tmp / "games" / "sh2-covenant";
    std::filesystem::create_directories(gdir / "disc1_files" / "layer0", ec);

    // 1. Native JP Director's Cut (SLPS_732.14) without dc_upgrade.json -> detected as jp_native
    {
        std::ofstream cnf(gdir / "disc1_files" / "layer0" / "SYSTEM.CNF", std::ios::binary);
        cnf << "BOOT2 = cdrom0:\\SLPS_732.14;1\r\nVER = 1.00\r\n";
    }
    check(launcher::detect_covenant_base_serial(gdir) == "SLPS_732.14",
          "detect_covenant_base_serial reads SLPS_732.14 from disc1_files/layer0/SYSTEM.CNF");
    bool upg = false;
    std::string ed;
    launcher::load_dc_upgrade_status(gdir, upg, ed);
    check(upg && ed == "jp_native", "load_dc_upgrade_status reports jp_native when SLPS_732.14 is installed directly");

    // 2. US Covenant + dc_pack_v2 (regular & undub built) -> instant switch_dc_pack_edition()
    {
        std::ofstream cnf(gdir / "disc1_files" / "layer0" / "SYSTEM.CNF", std::ios::binary);
        cnf << "BOOT2 = cdrom0:\\SLUS_210.41;1\r\nVER = 1.00\r\n";
    }
    std::filesystem::create_directories(gdir / "dc_pack" / "regular", ec);
    std::filesystem::create_directories(gdir / "dc_pack" / "undub", ec);
    std::ofstream(gdir / "dc_pack" / "regular" / "disc1_manifest.tsv") << "TOTAL_SECTORS\t1\n";
    std::ofstream(gdir / "dc_pack" / "undub" / "disc1_manifest.tsv") << "TOTAL_SECTORS\t1\n";
    {
        std::ofstream jf(gdir / "dc_upgrade.json");
        jf << R"({
  "installed": true,
  "pack_format": "dc_pack_v2",
  "edition": "regular",
  "available_editions": ["regular", "undub"]
}
)";
    }

    bool pack_v2 = false, has_reg = false, has_und = false;
    launcher::load_dc_upgrade_status(gdir, upg, ed, &pack_v2, &has_reg, &has_und);
    check(upg && ed == "regular" && pack_v2 && has_reg && has_und,
          "load_dc_upgrade_status parses dc_pack_v2 and both available editions");

    check(launcher::switch_dc_pack_edition(gdir, "undub"), "switch_dc_pack_edition switches regular -> undub");
    launcher::load_dc_upgrade_status(gdir, upg, ed, &pack_v2, &has_reg, &has_und);
    check(upg && ed == "undub" && pack_v2 && has_reg && has_und, "dc_upgrade.json updated cleanly to undub");

    check(launcher::switch_dc_pack_edition(gdir, "off"), "switch_dc_pack_edition toggles off");
    launcher::load_dc_upgrade_status(gdir, upg, ed, &pack_v2, &has_reg, &has_und);
    check(!upg && ed == "off" && pack_v2 && has_reg && has_und,
          "dc_upgrade.json preserves dc_pack_v2 editions while installed is off");

    std::filesystem::remove_all(tmp, ec);
}

std::vector<std::uint8_t> make_synthetic_png_header(int width, int height) {
    // 8-byte PNG signature + IHDR length(13) + "IHDR" + width(BE) + height(BE) + bit_depth/color/etc
    std::vector<std::uint8_t> out = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
        0x00, 0x00, 0x00, 0x0D, 'I', 'H', 'D', 'R',
        static_cast<std::uint8_t>((width >> 24) & 0xFF),
        static_cast<std::uint8_t>((width >> 16) & 0xFF),
        static_cast<std::uint8_t>((width >> 8) & 0xFF),
        static_cast<std::uint8_t>(width & 0xFF),
        static_cast<std::uint8_t>((height >> 24) & 0xFF),
        static_cast<std::uint8_t>((height >> 16) & 0xFF),
        static_cast<std::uint8_t>((height >> 8) & 0xFF),
        static_cast<std::uint8_t>(height & 0xFF),
        8, 6, 0, 0, 0, 0, 0, 0, 0
    };
    return out;
}

void write_store_zip_with_entries(const std::filesystem::path &zip_path,
                                  const std::vector<std::pair<std::string, std::vector<std::uint8_t>>> &entries) {
    auto le16 = [](std::vector<std::uint8_t> &b, std::uint16_t v) {
        b.push_back(static_cast<std::uint8_t>(v & 0xFF));
        b.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
    };
    auto le32 = [](std::vector<std::uint8_t> &b, std::uint32_t v) {
        b.push_back(static_cast<std::uint8_t>(v & 0xFF));
        b.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
        b.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFF));
        b.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFF));
    };
    std::vector<std::uint8_t> file_buf;
    std::vector<std::uint8_t> cd_buf;
    for (const auto &kv : entries) {
        const std::string &name = kv.first;
        const auto &data = kv.second;
        const std::uint32_t offset = static_cast<std::uint32_t>(file_buf.size());
        const std::uint16_t nlen = static_cast<std::uint16_t>(name.size());
        const std::uint32_t dlen = static_cast<std::uint32_t>(data.size());
        // Local file header (30 bytes)
        le32(file_buf, 0x04034B50u);
        le16(file_buf, 20);
        le16(file_buf, 0);
        le16(file_buf, 0); // STORE
        le16(file_buf, 0);
        le16(file_buf, 0);
        le32(file_buf, 0); // CRC unchecked on store check in test
        le32(file_buf, dlen);
        le32(file_buf, dlen);
        le16(file_buf, nlen);
        le16(file_buf, 0);
        file_buf.insert(file_buf.end(), name.begin(), name.end());
        file_buf.insert(file_buf.end(), data.begin(), data.end());

        // Central directory header (46 bytes)
        le32(cd_buf, 0x02014B50u);
        le16(cd_buf, 20);
        le16(cd_buf, 20);
        le16(cd_buf, 0);
        le16(cd_buf, 0);
        le16(cd_buf, 0);
        le16(cd_buf, 0);
        le32(cd_buf, 0);
        le32(cd_buf, dlen);
        le32(cd_buf, dlen);
        le16(cd_buf, nlen);
        le16(cd_buf, 0);
        le16(cd_buf, 0);
        le16(cd_buf, 0);
        le16(cd_buf, 0);
        le32(cd_buf, 0);
        le32(cd_buf, offset);
        cd_buf.insert(cd_buf.end(), name.begin(), name.end());
    }
    const std::uint32_t cd_off = static_cast<std::uint32_t>(file_buf.size());
    const std::uint32_t cd_sz = static_cast<std::uint32_t>(cd_buf.size());
    file_buf.insert(file_buf.end(), cd_buf.begin(), cd_buf.end());
    le32(file_buf, 0x06054B50u);
    le16(file_buf, 0);
    le16(file_buf, 0);
    le16(file_buf, static_cast<std::uint16_t>(entries.size()));
    le16(file_buf, static_cast<std::uint16_t>(entries.size()));
    le32(file_buf, cd_sz);
    le32(file_buf, cd_off);
    le16(file_buf, 0);

    std::ofstream out(zip_path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(file_buf.data()), static_cast<std::streamsize>(file_buf.size()));
}

void test_wave3_save_settings_skip_and_nctp_card_packs() {
    std::error_code ec;
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "sh2_wave3_card_packs_test";
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);

    // 1. Single-pass save_settings() writes & skips redundant disk write when file is unchanged.
    {
        const std::filesystem::path ini = tmp / "keys.ini";
        launcher::Settings st;
        st.scale = 5;
        st.bloom = 25;
        st.filmic = true;
        check(launcher::save_settings(ini, st), "save_settings initial write succeeds");
        const auto t1 = std::filesystem::last_write_time(ini, ec);
        // Shift mtime cleanly backwards by 3s so a rewrite would produce a noticeably newer timestamp
        std::filesystem::last_write_time(ini, t1 - std::chrono::seconds(3), ec);
        const auto t_back = std::filesystem::last_write_time(ini, ec);
        check(launcher::save_settings(ini, st), "save_settings unchanged call returns true");
        const auto t2 = std::filesystem::last_write_time(ini, ec);
        check(t2 == t_back, "save_settings skips redundant disk write when content is unchanged");
    }

    // 2. probe_image_dimensions & validate_card_dimensions ladder
    {
        int w = 0, h = 0;
        const auto p1 = make_synthetic_png_header(320, 512);
        check(nfg::card_packs::probe_image_dimensions(p1.data(), p1.size(), w, h) && w == 320 && h == 512,
              "probe_image_dimensions parses PNG IHDR 320x512");
        check(nfg::card_packs::validate_card_dimensions(320, 512).status == nfg::card_packs::DimStatus::Exact1x,
              "320x512 classified as Exact1x");
        check(nfg::card_packs::validate_card_dimensions(640, 1024).status == nfg::card_packs::DimStatus::Exact2x,
              "640x1024 classified as Exact2x");
        check(nfg::card_packs::validate_card_dimensions(1280, 2048).status == nfg::card_packs::DimStatus::Exact4x,
              "1280x2048 classified as Exact4x");
        const auto v_cap = nfg::card_packs::validate_card_dimensions(2560, 4096);
        check(!v_cap.ok && v_cap.status == nfg::card_packs::DimStatus::ExceedsCap,
              "2560x4096 exceeds max cap and flags ExceedsCap");
        const auto v_bad = nfg::card_packs::validate_card_dimensions(500, 500);
        check(!v_bad.ok && v_bad.status == nfg::card_packs::DimStatus::AspectMismatch,
              "500x500 flags AspectMismatch");
    }

    // 3. build_nctp_pack -> PackManager::scan -> per-card artists + priority stacking + packs_order.json + traversal guard
    {
        const std::filesystem::path src = tmp / "src_pack";
        const std::filesystem::path packs_dir = tmp / "assets" / "cards" / "packs";
        std::filesystem::create_directories(src, ec);
        std::filesystem::create_directories(packs_dir, ec);

        const auto hdr2x = make_synthetic_png_header(640, 1024);
        const auto hdr1x = make_synthetic_png_header(320, 512);
        {
            std::ofstream f1(src / "kdl_koudelka.png", std::ios::binary);
            f1.write(reinterpret_cast<const char *>(hdr2x.data()), static_cast<std::streamsize>(hdr2x.size()));
            std::ofstream f2(src / "sh2_yuri.png", std::ios::binary);
            f2.write(reinterpret_cast<const char *>(hdr1x.data()), static_cast<std::streamsize>(hdr1x.size()));
            std::ofstream fb(src / "card_back.png", std::ios::binary);
            fb.write(reinterpret_cast<const char *>(hdr2x.data()), static_cast<std::streamsize>(hdr2x.size()));
        }

        const auto scan = nfg::card_packs::PackManager::scan_source_folder(src);
        check(scan.matched_count == 2 && scan.has_card_back && scan.warning_count == 0,
              "scan_source_folder matches 2 cards + card_back cleanly");

        const std::filesystem::path nctp_path = packs_dir / "NfgOdin Cards.nctp";
        const auto rep = nfg::card_packs::PackManager::build_nctp_pack(
            src, nctp_path, "NfgOdin Cards", "NfgOdin", "1.2");
        check(rep.ok && std::filesystem::exists(nctp_path) && rep.matched_count == 2,
              "build_nctp_pack writes portable .nctp archive");

        // Second unpacked folder pack overriding kdl_koudelka with a per-card artist override
        const std::filesystem::path folder_pack = packs_dir / "AA_Collab_Folder";
        std::filesystem::create_directories(folder_pack, ec);
        {
            std::ofstream mf(folder_pack / "pack.json");
            mf << R"({"name":"Collab Pack","artist":"DefaultCollab","version":"1.0","artists":{"kdl_koudelka":"GuestArtist"}})";
            std::ofstream fk(folder_pack / "kdl_koudelka.png", std::ios::binary);
            fk.write(reinterpret_cast<const char *>(hdr2x.data()), static_cast<std::streamsize>(hdr2x.size()));
        }

        // Third malicious .zip pack attempting path traversal ../sh1_alice.png
        const std::filesystem::path evil_zip = packs_dir / "zz_traversal.zip";
        const std::string evil_mf = R"({"name":"Traversal Test","artist":"Evil","version":"1.0"})";
        write_store_zip_with_entries(evil_zip, {
            {"pack.json", std::vector<std::uint8_t>(evil_mf.begin(), evil_mf.end())},
            {"../sh1_alice.png", hdr1x}
        });

        nfg::card_packs::PackManager mgr;
        mgr.scan(tmp);
        check(mgr.packs().size() == 3, "PackManager scans .nctp archive, folder pack, and .zip pack");

        // Locate traversal pack and ensure ../sh1_alice.png was rejected
        const cards::CardDef *alice = cards::find_card_def("sh1_alice");
        check(alice != nullptr, "catalog contains sh1_alice");
        if (alice) {
            const auto alice_res = mgr.resolve_card(*alice, true);
            check(!alice_res.found, "path traversal entry ../sh1_alice.png rejected safely");
        }

        // AA_Collab_Folder is alphabetically before NfgOdin Cards.nctp -> GuestArtist wins on kdl_koudelka, NfgOdin wins on sh2_yuri & card_back
        const cards::CardDef *kdl = cards::find_card_def("kdl_koudelka");
        const cards::CardDef *yuri = cards::find_card_def("sh2_yuri");
        check(kdl && yuri, "catalog contains kdl_koudelka and sh2_yuri");
        if (kdl && yuri) {
            auto r_kdl = mgr.resolve_card(*kdl, true);
            auto r_yuri = mgr.resolve_card(*yuri, true);
            auto r_back = mgr.resolve_card_back(true);
            check(r_kdl.found && !r_kdl.from_archive && r_kdl.artist == "GuestArtist",
                  "folder pack top-priority override returns per-card GuestArtist credit");
            check(r_yuri.found && r_yuri.from_archive && r_yuri.artist == "NfgOdin" && !r_yuri.bytes.empty(),
                  ".nctp archive returns default NfgOdin credit and image bytes");
            check(r_back.found && r_back.from_archive && !r_back.bytes.empty(),
                  ".nctp archive resolves card_back.png");

            // Disable AA_Collab_Folder (index 0) and verify NfgOdin Cards.nctp now wins for kdl_koudelka
            check(mgr.set_enabled(0, false) && mgr.save_order(tmp), "set_enabled & save_order persist packs_order.json");
            nfg::card_packs::PackManager mgr2;
            mgr2.scan(tmp);
            check(!mgr2.packs()[0].enabled, "packs_order.json disabled state persisted across rescan");
            auto r_kdl2 = mgr2.resolve_card(*kdl, true);
            check(r_kdl2.found && r_kdl2.from_archive && r_kdl2.artist == "NfgOdin" && !r_kdl2.bytes.empty(),
                  "after disabling folder pack, .nctp archive wins with NfgOdin credit");

            // Move NfgOdin Cards.nctp up to top and re-enable folder pack -> .nctp stays top!
            std::size_t nctp_idx = 0;
            for (std::size_t i = 0; i < mgr2.packs().size(); ++i) {
                if (mgr2.packs()[i].name == "NfgOdin Cards") nctp_idx = i;
            }
            check(nctp_idx > 0 && mgr2.move_pack(nctp_idx, -static_cast<int>(nctp_idx)),
                  "move_pack reorders .nctp to top");
            mgr2.set_enabled(1, true);
            mgr2.save_order(tmp);
            nfg::card_packs::PackManager mgr3;
            mgr3.scan(tmp);
            auto r_kdl3 = mgr3.resolve_card(*kdl, false);
            check(r_kdl3.found && r_kdl3.from_archive && r_kdl3.artist == "NfgOdin",
                  "packs_order.json keeps reordered .nctp at highest priority");
        }
    }

    std::filesystem::remove_all(tmp, ec);
}

}  // namespace

// Raw deflate (fixed Huffman) for card pack tests: the given text as literals, then `repeat` copies of
// 258 bytes repeating its last byte. No compressor is vendored, so the stream is built bit by bit.
static std::vector<std::uint8_t> deflate_fixed_literals_then_repeat(const std::string &text, std::size_t repeat) {
    std::vector<std::uint8_t> out;
    std::uint32_t acc = 0;
    int nbits = 0;
    auto put = [&](std::uint32_t v, int n) {  // LSB first
        acc |= v << nbits;
        nbits += n;
        while (nbits >= 8) { out.push_back(static_cast<std::uint8_t>(acc & 0xFF)); acc >>= 8; nbits -= 8; }
    };
    auto put_code = [&](std::uint32_t code, int n) {  // Huffman codes go MSB first
        std::uint32_t r = 0;
        for (int i = 0; i < n; ++i) r |= ((code >> i) & 1u) << (n - 1 - i);
        put(r, n);
    };
    put(1, 1);  // BFINAL
    put(1, 2);  // BTYPE 01, fixed Huffman
    for (unsigned char c : text) {
        if (c < 144) put_code(0x30u + c, 8);
        else put_code(0x190u + (c - 144u), 9);
    }
    for (std::size_t i = 0; i < repeat; ++i) {
        put_code(0xC0u + (285u - 280u), 8);  // length 258
        put_code(0, 5);                      // distance 1
    }
    put_code(0, 7);  // end of block
    if (nbits > 0) out.push_back(static_cast<std::uint8_t>(acc & 0xFF));
    return out;
}

static std::uint32_t test_crc32(const std::string &s) {
    std::uint32_t c = 0xFFFFFFFFu;
    for (unsigned char b : s) {
        c ^= b;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

// One-entry zip whose entry is already deflated, with sizes and CRC as given.
static void write_deflate_zip(const std::filesystem::path &zip_path, const std::string &name,
                              const std::vector<std::uint8_t> &comp, std::uint32_t uncomp_size, std::uint32_t crc) {
    std::vector<std::uint8_t> b;
    auto le16 = [&](std::uint16_t v) { b.push_back(v & 0xFF); b.push_back(v >> 8); };
    auto le32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back((v >> (8 * i)) & 0xFF); };
    le32(0x04034b50u); le16(20); le16(0); le16(8); le16(0); le16(0);
    le32(crc); le32(static_cast<std::uint32_t>(comp.size())); le32(uncomp_size);
    le16(static_cast<std::uint16_t>(name.size())); le16(0);
    b.insert(b.end(), name.begin(), name.end());
    b.insert(b.end(), comp.begin(), comp.end());
    const std::uint32_t cd_off = static_cast<std::uint32_t>(b.size());
    le32(0x02014b50u); le16(20); le16(20); le16(0); le16(8); le16(0); le16(0);
    le32(crc); le32(static_cast<std::uint32_t>(comp.size())); le32(uncomp_size);
    le16(static_cast<std::uint16_t>(name.size())); le16(0); le16(0); le16(0); le16(0); le32(0); le32(0);
    b.insert(b.end(), name.begin(), name.end());
    const std::uint32_t cd_size = static_cast<std::uint32_t>(b.size()) - cd_off;
    le32(0x06054b50u); le16(0); le16(0); le16(1); le16(1); le32(cd_size); le32(cd_off); le16(0);
    std::ofstream(zip_path, std::ios::binary).write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size()));
}

// A deflated pack entry must inflate to exactly its declared size: the 32 MB entry cap only checked the sizes the
// archive declares, so an entry claiming a few bytes could inflate to gigabytes while the launcher scanned packs.
static void test_card_pack_deflate_bounded() {
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "nfg_card_pack_deflate_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    const fs::path packs = tmp / "assets" / "cards" / "packs";
    fs::create_directories(packs, ec);

    const std::string good = R"({"name":"Deflated Good"})";
    write_deflate_zip(packs / "good.nctp", "pack.json", deflate_fixed_literals_then_repeat(good, 0),
                      static_cast<std::uint32_t>(good.size()), test_crc32(good));
    const std::string liar = R"({"name":"Liar"} )";
    // 160,000 x 258 bytes = about 41 MB of spaces after the JSON, past the 32 MB cap, declared as 16 bytes.
    write_deflate_zip(packs / "liar.nctp", "pack.json", deflate_fixed_literals_then_repeat(liar, 160000),
                      static_cast<std::uint32_t>(liar.size()), test_crc32(liar));

    nfg::card_packs::PackManager mgr;
    mgr.scan(tmp);
    std::string good_name, liar_name;
    for (const auto &p : mgr.packs()) {
        if (p.id == "good.nctp") good_name = p.name;
        if (p.id == "liar.nctp") liar_name = p.name;
    }
    check(good_name == "Deflated Good", "card packs: a well-formed deflated pack.json is read");
    check(liar_name == "liar", "card packs: a deflated entry that inflates past its declared size is refused");
    fs::remove_all(tmp, ec);
}

// A game running beside the launcher writes keys.ini from its F1 menu. A later launcher save must keep that change
// and only write the settings the launcher itself changed since it last read the file.
static void test_save_settings_keeps_game_changes() {
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "nfg_save_settings_baseline";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    const fs::path ini = tmp / "keys.ini";
    auto read_all = [&]() {
        std::ifstream in(ini, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    launcher::Settings first;
    first.scale = 2;
    first.mute = false;
    first.brightness = 0;
    check(launcher::save_settings(ini, first), "baseline keys.ini written");
    launcher::Settings launcher_copy = launcher::load_settings(ini);
    const launcher::Settings baseline = launcher_copy;

    // The game's F1 menu changes scale and brightness while the launcher is open.
    std::string text = read_all();
    text = launcher::upsert_ini_setting(text, "scale", "4");
    text = launcher::upsert_ini_setting(text, "brightness", "10");
    { std::ofstream(ini, std::ios::binary) << text; }

    // The launcher then changes mute and, as it happens, brightness too.
    launcher_copy.mute = true;
    launcher_copy.brightness = -5;
    check(launcher::save_settings(ini, launcher_copy, &baseline), "launcher save with a baseline succeeds");
    const launcher::Settings after = launcher::load_settings(ini);
    check(after.scale == 4, "a setting only the game changed keeps the game's value");
    check(after.mute, "a setting the launcher changed is saved");
    check(after.brightness == -5, "a setting both changed takes the launcher's newer value");

    // A key missing from the file is still added even when the launcher did not change it.
    text = read_all();
    const std::size_t at = text.find("\nvignette");
    check(at != std::string::npos, "vignette is in keys.ini");
    if (at != std::string::npos) {
        const std::size_t end = text.find('\n', at + 1);
        text.erase(at, end == std::string::npos ? std::string::npos : end - at);
        { std::ofstream(ini, std::ios::binary) << text; }
    }
    check(launcher::save_settings(ini, after, &after), "save with nothing changed succeeds");
    check(read_all().find("vignette = ") != std::string::npos, "a missing key is written back");
    fs::remove_all(tmp, ec);
}

// save_global_config must report a launcher.ini it could not write (the launcher shows that instead of its usual
// confirmation) and leave the file as it was. A folder where launcher.ini.tmp should go blocks the write.
static void test_save_global_config_reports_failure() {
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "nfg_save_global_fail";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp / "launcher.ini.tmp", ec);
    const std::string original = "update_channel = nightly\ninstall_dir = D:/Games/Nocturne\n";
    { std::ofstream(tmp / "launcher.ini", std::ios::binary) << original; }
    launcher::GlobalLauncherConfig cfg;
    cfg.chimes = false;
    check(!launcher::save_global_config(tmp, cfg), "save_global_config reports a launcher.ini it could not write");
    std::ifstream in(tmp / "launcher.ini", std::ios::binary);
    const std::string after((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    check(after == original, "a failed save_global_config leaves launcher.ini as it was");
    fs::remove_all(tmp, ec);
}

// save_settings must report a write it could not make, so the launcher can tell the player instead of showing
// its usual confirmation. A folder where keys.ini.tmp should go stands in for a read-only or full disk.
static void test_save_settings_reports_failure() {
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "nfg_save_settings_fail";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp / "keys.ini.tmp", ec);
    const std::string original = "scale = 3\nup = w\n";
    { std::ofstream(tmp / "keys.ini", std::ios::binary) << original; }
    launcher::Settings st;
    st.scale = 6;
    check(!launcher::save_settings(tmp / "keys.ini", st), "save_settings reports a keys.ini it could not write");
    std::ifstream in(tmp / "keys.ini", std::ios::binary);
    const std::string after((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    check(after == original, "a failed save_settings leaves keys.ini as it was");
    fs::remove_all(tmp, ec);
}

// The launcher scans texture packs, mods and the library at every start. A folder whose name the system code page
// cannot hold (a Japanese pack name on a Western Windows) must not end the launcher.
static void test_startup_scans_non_ascii_names() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / L"nfg_scan_names_root";
    std::error_code ec;
    fs::remove_all(root, ec);
    launcher::LauncherState st;
    st.game_id = launcher::GameId::Covenant;
    st.paths = launcher::resolve_paths(root, launcher::GameId::Covenant);
    const fs::path pack = st.paths.texture_packs_dir / L"\u30c6\u30af\u30b9\u30c1\u30e3 Pack";
    fs::create_directories(pack, ec);
    { std::ofstream(pack / L"a.png") << "x"; }
    const fs::path mod = st.paths.mods_dir / L"Mod \u0444\u0438\u043a\u0441";
    fs::create_directories(mod, ec);
    bool threw = false;
    try {
        launcher::load_texture_packs(st);
        launcher::load_mods(st);
    } catch (const std::exception &) {
        threw = true;
    }
    check(!threw, "startup scans: pack and mod folders named outside the code page do not throw");
    bool pack_seen = false;
    for (const auto &tp : st.texture_packs) pack_seen = pack_seen || tp.png_count == 1;
    check(!threw && pack_seen, "startup scans: the pack is listed with its image");
    fs::remove_all(root, ec);
}

// The Setup Wizard's built-in disc scan must work in folders named in any language: an accented name gave
// ANSI bytes the builder could not decode, and a Japanese name made path::string() throw, ending the launcher.
static void test_setup_scan_non_ascii_folders() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / L"nfg_setup_scan_Jeux vid\u00e9o";
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path jp = root / L"\u30b2\u30fc\u30e0";
    fs::create_directories(jp, ec);
    // Plain text stand-ins: .cue files are matched by name, nothing is read from them.
    { std::ofstream(root / L"Koudelka Disc 1.cue") << "stand-in\n"; }
    { std::ofstream(jp / L"Shadow Hearts Covenant Disc 1.cue") << "stand-in\n"; }

    bool threw = false;
    launcher::NativeScanResult res;
    try {
        res = launcher::native_scan_folder_for_discs(root);
    } catch (const std::exception &) {
        threw = true;
    }
    check(!threw, "setup scan: a folder with a Japanese name does not throw");
    auto exists_u8 = [](const std::string &u8) {
        if (u8.empty()) return false;
        const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, u8.data(), static_cast<int>(u8.size()), nullptr, 0);
        if (n <= 0) return false;
        std::wstring w(static_cast<std::size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), w.data(), n);
        std::error_code e2;
        return std::filesystem::exists(std::filesystem::path(w), e2);
    };
    check(exists_u8(res.koudelka_dir), "setup scan: an accented folder path comes back as UTF-8 that still opens");
    check(exists_u8(res.sh2_d1), "setup scan: a disc under a Japanese folder comes back as UTF-8 that still opens");
    fs::remove_all(root, ec);
}

int main(int argc, char **argv) {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::string dump_dir;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--dump-dir") == 0) dump_dir = argv[i + 1];
    }

    test_catalog_and_settings_roundtrip();
    test_slots_backup_and_launch_cmd();
    test_wave_c_packs_mods_playtime_and_save_bundle();
    test_wave_f_dojo_and_archive_installer();
    test_layer3_lua_and_mod_manager();
    test_ra_list_and_koudelka_ram();
    test_card_binder_and_judgment_ring_duel();
    test_turbo_ring_pause();
    test_bug_reporter_collector_and_redaction();
    test_emulator_memcard_importer();
    test_credits_roster_parse_and_sort();
    test_dev_branch_and_build_stamp_audit();
    test_dc_pack_v2_and_jp_native();
    test_wave3_save_settings_skip_and_nctp_card_packs();
    test_setup_scan_non_ascii_folders();
    test_startup_scans_non_ascii_names();
    test_card_pack_deflate_bounded();
    test_save_settings_reports_failure();
    test_save_global_config_reports_failure();
    test_save_settings_keeps_game_changes();
    test_headless_d2d_renders(dump_dir);

    if (SUCCEEDED(hr)) CoUninitialize();
    if (g_fails == 0) {
        std::printf("ALL LAUNCHER & DIRECT2D VISUAL TESTS PASSED!\n");
        return 0;
    }
    std::fprintf(stderr, "%d test(s) failed.\n", g_fails);
    return 1;
}
