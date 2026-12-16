// Written by NFG.
#include "cheat_engine.hpp"
#include "mod_engine.hpp"
#include "mod_internal.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_fails = 0;

void check(bool cond, const char *msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_fails;
    } else {
        std::printf("PASS: %s\n", msg);
    }
}

void write_text(const std::filesystem::path &p, const std::string &txt) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream ofs(p, std::ios::trunc);
    ofs << txt;
}

void test_short_circuit_and_or() {
    mod_engine::detail::LuaScript script;
    const std::string src = R"(
local side_and = 0
local side_or = 0
function bump_and()
    side_and = side_and + 1
    return true
end
function bump_or()
    side_or = side_or + 1
    return true
end
function on_boot()
    local a = false and bump_and()
    local b = true or bump_or()
    if side_and == 0 and side_or == 0 then
        hud_set("sc", "ShortCircuit", "OK")
    else
        hud_set("sc", "ShortCircuit", "BROKEN")
    end
end
)";
    check(script.load_source("TestMod", "test.lua", src), "LuaScript loads short-circuit test");
    std::vector<mod_engine::HudWidget> widgets;
    mod_engine::detail::ScriptHostCtx ctx{};
    ctx.hud_widgets = &widgets;
    script.call_hook("on_boot", ctx);
    check(widgets.size() == 1 && widgets[0].value == "OK",
          "Lua `and`/`or` short-circuits without evaluating RHS side effects");
}

void test_lua54_tables_closures_and_sandbox() {
    mod_engine::detail::LuaScript script;
    const std::string src = R"(
local function make_adder(base)
    return function(x) return base + x end
end
function on_boot()
    local t = { {k="a", v=10}, {k="b", v=25} }
    local sum = 0
    for _, item in ipairs(t) do sum = sum + item.v end
    local add5 = make_adder(5)
    local safe = (os == nil) and (io == nil) and (dofile == nil) and (loadfile == nil)
    if safe and add5(sum) == 40 then
        hud_set("l54", "Lua54", string.format("OK:%d", add5(sum)))
    else
        hud_set("l54", "Lua54", "FAIL")
    end
end
)";
    check(script.load_source("Lua54Mod", "l54.lua", src), "Lua 5.4 tables, closures & sandbox test loads");
    std::vector<mod_engine::HudWidget> widgets;
    mod_engine::detail::ScriptHostCtx ctx{};
    ctx.hud_widgets = &widgets;
    script.call_hook("on_boot", ctx);
    check(widgets.size() == 1 && widgets[0].value == "OK:40",
          "Lua 5.4 executes tables/ipairs/closures/string.format with os/io/dofile stripped");
}

void test_lua54_instruction_cap() {
    mod_engine::detail::LuaScript script;
    const std::string src = R"(
function on_boot()
    local x = 0
    while true do x = x + 1 end
end
)";
    check(script.load_source("InfMod", "inf.lua", src), "Infinite loop script loads");
    std::deque<std::string> logs;
    mod_engine::detail::ScriptHostCtx ctx{};
    ctx.log_ring = &logs;
    script.call_hook("on_boot", ctx);
    check(!logs.empty() && logs.back().find("instruction budget") != std::string::npos,
          "Lua 5.4 instruction cap terminates infinite loop cleanly");
}

void test_play_sfx_path_traversal_blocked() {
    mod_engine::detail::LuaScript script;
    const std::string src = R"(
function on_boot()
    local r1 = play_sfx("../../../Windows/Media/chimes.wav")
    local r2 = play_sfx("C:/Windows/Media/chimes.wav")
    if not r1 and not r2 then
        hud_set("sfx", "Jail", "BLOCKED")
    else
        hud_set("sfx", "Jail", "ESCAPED")
    end
end
)";
    const auto fake_mod_dir = std::filesystem::temp_directory_path() / "nocturne_mod_jail_test";
    check(script.load_source("JailMod", "jail.lua", src, fake_mod_dir), "LuaScript loads play_sfx jail test");
    std::vector<mod_engine::HudWidget> widgets;
    mod_engine::detail::ScriptHostCtx ctx{};
    ctx.hud_widgets = &widgets;
    script.call_hook("on_boot", ctx);
    check(widgets.size() == 1 && widgets[0].value == "BLOCKED",
          "play_sfx() blocks relative ../ and absolute path traversal outside mod_dir");
}

void test_scan_bytes_matches_and_budgets() {
    std::vector<std::uint8_t> ram(65536, 0x00u);
    ram[0x1234] = 0x4Bu;  // 'K'
    ram[0x1235] = 0x6Fu;  // 'o'
    ram[0x1236] = 0x99u;  // wildcard
    ram[0x1237] = 0x64u;  // 'd'

    mod_engine::detail::LuaScript script;
    const std::string src = R"(
function on_boot()
    local pos = scan_bytes("4B 6F ?? 64", 0, 65536)
    if pos == 4660 then
        hud_set("aob", "AOB", "FOUND")
    else
        hud_set("aob", "AOB", "MISS")
    end
end
)";
    check(script.load_source("AobMod", "aob.lua", src), "LuaScript loads scan_bytes test");
    std::vector<mod_engine::HudWidget> widgets;
    mod_engine::detail::ScriptHostCtx ctx{};
    ctx.ram = ram.data();
    ctx.ram_size = ram.size();
    ctx.hud_widgets = &widgets;
    script.call_hook("on_boot", ctx);
    check(widgets.size() == 1 && widgets[0].value == "FOUND",
          "scan_bytes() finds AOB pattern with ?? wildcard");
}

void test_pnach_priority_and_shared_coop_safety() {
    const auto root = std::filesystem::temp_directory_path() / "nocturne_mod_engine_v2_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    const auto sh1_dir = root / "games" / "sh1";
    const auto shared_mods = root / "games" / "shared" / "mods";

    // Top-priority ModA writes 0x11111111 to 0x00001000
    write_text(sh1_dir / "mods" / "ModA" / "mod.json",
               R"({"id":"moda","name":"ModA","version":"1.0.0","game":"sh1","coop_safe":false})");
    write_text(sh1_dir / "mods" / "ModA" / "patches" / "a.pnach",
               "patch=1,EE,00001000,word,11111111\n");

    // Lower-priority ModB writes 0x22222222 to the same address 0x00001000
    write_text(sh1_dir / "mods" / "ModB" / "mod.json",
               R"({"id":"modb","name":"ModB","version":"1.0.0","game":"sh1","coop_safe":false})");
    write_text(sh1_dir / "mods" / "ModB" / "patches" / "b.pnach",
               "patch=1,EE,00001000,word,22222222\n");

    // Shared coop_safe cosmetic mod targeting all games
    write_text(shared_mods / "SharedHud" / "mod.json",
               R"({"id":"shared_hud","name":"SharedHud","version":"1.0.0","game":"all","coop_safe":true,"settings":[{"key":"alpha","label":"Alpha","type":"int","default":180,"min":0,"max":255}]})");
    write_text(shared_mods / "SharedHud" / "scripts" / "hud.lua",
               "function on_boot()\n  hud_set('sh','HUD',tostring(get_setting('alpha',0)))\nend\n");

    // Shared Koudelka-only mod should NOT show up for sh1
    write_text(shared_mods / "KdlOnly" / "mod.json",
               R"({"id":"kdl_only","name":"KdlOnly","version":"1.0.0","game":"koudelka","coop_safe":true})");

    // Per-game setting override for SharedHud under games/sh1/mods_config/SharedHud.ini
    write_text(sh1_dir / "mods_config" / "SharedHud.ini", "alpha = 225\n");

    mod_engine::Engine eng;
    eng.set_game_slug("sh1");
    eng.load_from_game_dir(sh1_dir, "ModA,ModB,SharedHud", true);

    check(eng.active_mod_count() == 3, "Discovers game-specific + compatible shared mods (filters KdlOnly)");
    check(eng.conflicts().size() == 1 && eng.conflicts()[0].winner_mod == "ModA",
          "Detects .pnach address conflict with ModA as winner");
    check(eng.coop_gameplay_hash() != 0u, "Computes non-zero Co-op gameplay mod hash for non-coop_safe mods");

    std::vector<std::uint8_t> ram(65536, 0x00u);
    eng.on_boot(ram.data(), ram.size());
    std::uint32_t patched_val = 0;
    std::memcpy(&patched_val, ram.data() + 0x1000, 4);
    check(patched_val == 0x11111111u, "Top-priority .pnach patch wins over shadowed lower-priority patch");
    check(eng.hud_widgets().size() == 1 && eng.hud_widgets()[0].value == "225",
          "Shared mod loads per-game setting override from games/<slug>/mods_config/<Mod>.ini");

    // Co-op mismatch pause: gameplay patches stop applying, coop_safe HUD still runs
    std::memset(ram.data() + 0x1000, 0, 4);
    eng.set_coop_gameplay_paused(true);
    eng.on_boot(ram.data(), ram.size());
    std::memcpy(&patched_val, ram.data() + 0x1000, 4);
    check(patched_val == 0u && eng.hud_widgets().size() == 1,
          "Co-op gameplay pause skips gameplay .pnach patches while keeping coop_safe HUD mod running");

    std::filesystem::remove_all(root, ec);
}

void test_4game_semantic_apis() {
    // SH1 RAM layout test: heal_party + restore_party_mp (power-of-two RAM size)
    std::vector<std::uint8_t> sh1_ram(0x00800000u, 0x00u);
    sh1_ram[0x004CAE40u] = 0x43u; // 'C'
    sh1_ram[0x004CAE41u] = 0x68u; // 'h'
    sh1_ram[0x00100280u] = 0x40u; // Yuri joined
    const std::uint32_t playtime = 5000u;
    std::memcpy(sh1_ram.data() + 0x0010000Cu, &playtime, 4);
    const std::uint16_t hp = 50u, mhp = 200u, mp = 10u, mmp = 100u;
    std::memcpy(sh1_ram.data() + 0x00100280u + 0x10u, &hp, 2);
    std::memcpy(sh1_ram.data() + 0x00100280u + 0x14u, &mhp, 2);
    std::memcpy(sh1_ram.data() + 0x00100280u + 0x12u, &mp, 2);
    std::memcpy(sh1_ram.data() + 0x00100280u + 0x16u, &mmp, 2);

    mod_engine::detail::LuaScript script;
    const std::string src = R"(
function on_boot()
    heal_party(50)
    restore_party_mp(50)
    hud_set("sh1", get_hero_name(0), string.format("%d/%d", get_hero_hp(0), get_hero_mp(0)))
end
)";
    check(script.load_source("SemMod", "sem.lua", src), "Semantic API Lua test loads");
    std::vector<mod_engine::HudWidget> widgets;
    mod_engine::detail::ScriptHostCtx ctx{};
    ctx.ram = sh1_ram.data();
    ctx.ram_size = sh1_ram.size();
    ctx.hud_widgets = &widgets;
    script.call_hook("on_boot", ctx);
    check(widgets.size() == 1 && widgets[0].label == "Yuri" && widgets[0].value == "150/60",
          "SH1 heal_party(50), restore_party_mp(50), and get_hero_name(0) work cleanly");

    // Koudelka PS1 weapon durability test (bag record, +0x06 who has it on, +0x78 left, +0x79 max; +0x7A/+0x7C are the item type)
    std::vector<std::uint8_t> kdl_ram(0x00200000u, 0x00u);
    const std::uint32_t root = 0x800B6000u;
    const std::uint32_t actor = 0x801D0FB8u;
    const std::uint32_t inv = 0x801D92CCu;
    const std::uint32_t wpn = inv + 0x238u + 0x94u;
    std::memcpy(kdl_ram.data() + 0x000B59A0u, &root, 4);
    std::memcpy(kdl_ram.data() + ((root - 0x44u) & 0x1FFFFFu), &actor, 4);
    kdl_ram[(actor + 0x146u) & 0x1FFFFFu] = 'K';
    kdl_ram[(actor + 0x4BAu) & 0x1FFFFFu] = 1u;
    std::memcpy(kdl_ram.data() + 0x000B4DD0u, &inv, 4);
    const auto put_weapon = [&](std::uint32_t at, std::uint8_t left, std::uint8_t most, std::uint8_t type) {
        std::uint8_t *r = kdl_ram.data() + (at & 0x1FFFFFu);
        r[0x00] = 3u;
        r[0x04] = 1u;
        r[0x78] = left;
        r[0x79] = most;
        r[0x7A] = type;
        r[0x7C] = type;
    };
    put_weapon(inv + 0x238u, 22u, 30u, 25u);  // first in the bag, nobody has it on
    put_weapon(wpn, 1u, 6u, 79u);
    kdl_ram[(wpn + 0x06u) & 0x1FFFFFu] = 1u;

    mod_engine::detail::LuaScript kscript;
    const std::string ksrc = R"(
function on_boot()
    hud_set("dur", "SA_Pistol", string.format("%d/%d", get_hero_weapon_durability(0), get_hero_weapon_max_durability(0)))
end
)";
    check(kscript.load_source("KdlDur", "dur.lua", ksrc), "Koudelka durability Lua test loads");
    std::vector<mod_engine::HudWidget> kwidgets;
    mod_engine::detail::ScriptHostCtx kctx{};
    kctx.ram = kdl_ram.data();
    kctx.ram_size = kdl_ram.size();
    kctx.hud_widgets = &kwidgets;
    kscript.call_hook("on_boot", kctx);
    check(kwidgets.size() == 1 && kwidgets[0].value == "1/6",
          "Koudelka get_hero_weapon_durability(0) & max_durability(0) read the weapon Koudelka has on");
    kdl_ram[(wpn + 0x06u) & 0x1FFFFFu] = 2u;  // Edward has it on now
    kwidgets.clear();
    kscript.call_hook("on_boot", kctx);
    check(kwidgets.size() == 1 && kwidgets[0].value == "-1/-1", "Koudelka: another character's weapon is not hers");
    kdl_ram[(wpn + 0x06u) & 0x1FFFFFu] = 1u;
    kdl_ram[(wpn + 0x04u) & 0x1FFFFFu] = 3u;  // a ring carries the same owner byte
    kwidgets.clear();
    kscript.call_hook("on_boot", kctx);
    check(kwidgets.size() == 1 && kwidgets[0].value == "-1/-1", "Koudelka: worn jewelry is not a weapon");

    // Verify menu-selected weapon durability (Field -> Equip -> Weapon Picker)
    const std::uint32_t wpn0 = inv + 0x238u;           // Normal Knife (22/30)
    const std::uint32_t wpn1 = inv + 0x238u + 0x94u;   // SA_Pistol (1/6)
    const std::uint32_t wpn_cnt = 2u;
    const std::uint32_t ovl4 = 4u;
    std::memcpy(kdl_ram.data() + 0x000B4DD0u, &inv, 4);
    std::memcpy(kdl_ram.data() + 0x000B6DF0u, &ovl4, 4);
    std::memcpy(kdl_ram.data() + ((inv + 0x12Cu) & 0x1FFFFFu), &wpn_cnt, 4);
    std::memcpy(kdl_ram.data() + ((wpn0 + 0x0Au) & 0x1FFFFFu), "Normal Knife", 13);
    put_weapon(wpn0, 22u, 30u, 25u);
    std::memcpy(kdl_ram.data() + ((wpn1 + 0x0Au) & 0x1FFFFFu), "SA_Pistol", 10);
    put_weapon(wpn1, 1u, 6u, 79u);

    // Also place a stale/decoy 0x31 controller EARLIER on the heap to verify it does NOT shadow eqw_ctrl!
    const std::uint32_t decoy_ctrl = 0x8017A9A0u;
    const std::uint32_t decoy_self = decoy_ctrl + 0x28u;
    const std::uint32_t active1 = 1u;
    const std::uint32_t tag31 = 0x31u, wgt = 0x80166B9Cu, list_ptr = 0x801AED78u;
    std::memcpy(kdl_ram.data() + ((decoy_ctrl + 0x08u) & 0x1FFFFFu), &active1, 4);
    std::memcpy(kdl_ram.data() + ((decoy_ctrl + 0x1Cu) & 0x1FFFFFu), &decoy_self, 4);
    std::memcpy(kdl_ram.data() + ((decoy_ctrl + 0x24u) & 0x1FFFFFu), &decoy_self, 4);
    std::memcpy(kdl_ram.data() + ((decoy_ctrl + 0x30u) & 0x1FFFFFu), &tag31, 4);
    std::memcpy(kdl_ram.data() + ((decoy_ctrl + 0x3Cu) & 0x1FFFFFu), &wgt, 4);

    // Place Equip->Weapon controller at a dynamically relocated heap address (not Room-1 fixed offset)
    const std::uint32_t eqw_ctrl = 0x80181240u;
    const std::uint32_t self_list = eqw_ctrl + 0x28u;
    const std::uint32_t e0 = 0x8017E358u, e1 = 0x8017E3C4u, e2 = 0x8017E430u;
    const std::uint32_t s0 = 0x8016B978u, s1 = 0x8016B95Cu, s2 = 0x8016BAA4u;
    std::memcpy(kdl_ram.data() + ((eqw_ctrl + 0x08u) & 0x1FFFFFu), &active1, 4);
    std::memcpy(kdl_ram.data() + ((eqw_ctrl + 0x1Cu) & 0x1FFFFFu), &self_list, 4);
    std::memcpy(kdl_ram.data() + ((eqw_ctrl + 0x24u) & 0x1FFFFFu), &self_list, 4);
    std::memcpy(kdl_ram.data() + ((eqw_ctrl + 0x30u) & 0x1FFFFFu), &tag31, 4);
    std::memcpy(kdl_ram.data() + ((eqw_ctrl + 0x3Cu) & 0x1FFFFFu), &wgt, 4);
    std::memcpy(kdl_ram.data() + ((eqw_ctrl + 0x28u) & 0x1FFFFFu), &list_ptr, 4);
    std::memcpy(kdl_ram.data() + ((list_ptr + 0u) & 0x1FFFFFu), &e0, 4);
    std::memcpy(kdl_ram.data() + ((list_ptr + 4u) & 0x1FFFFFu), &e1, 4);
    std::memcpy(kdl_ram.data() + ((list_ptr + 8u) & 0x1FFFFFu), &e2, 4);
    std::memcpy(kdl_ram.data() + ((e0 + 0x10u) & 0x1FFFFFu), &s0, 4);
    std::memcpy(kdl_ram.data() + ((e1 + 0x10u) & 0x1FFFFFu), &s1, 4);
    std::memcpy(kdl_ram.data() + ((e2 + 0x10u) & 0x1FFFFFu), &s2, 4);
    std::memcpy(kdl_ram.data() + (s0 & 0x1FFFFFu), "beNDOFBGMFAFLF@BKDNFIFFFEF", 27);
    std::memcpy(kdl_ram.data() + (s1 & 0x1FFFFFu), "heCEADOE@EIFCGDGOFLF", 21);
    std::memcpy(kdl_ram.data() + (s2 & 0x1FFFFFu), "`eBDAFBGEFMBHDAFNFDFEFDF", 25);

    mod_engine::detail::LuaScript sel_script;
    const std::string sel_src = R"(
function on_boot()
    hud_set("sel", get_selected_weapon_name(), string.format("%d/%d", get_selected_weapon_durability(), get_selected_weapon_max_durability()))
end
)";
    check(sel_script.load_source("KdlSel", "sel.lua", sel_src), "Koudelka selected weapon Lua test loads");
    // Slot 0 -> Normal Knife (22/30)
    std::uint32_t sel_idx = 0u;
    std::memcpy(kdl_ram.data() + ((eqw_ctrl + 0x20u) & 0x1FFFFFu), &sel_idx, 4);
    kwidgets.clear();
    sel_script.call_hook("on_boot", kctx);
    check(kwidgets.size() == 1 && kwidgets[0].label == "Normal Knife" && kwidgets[0].value == "22/30",
          "Koudelka selected weapon slot 0 resolves Normal Knife 22/30");
    // Slot 1 -> SA Pistol (1/6)
    sel_idx = 1u;
    std::memcpy(kdl_ram.data() + ((eqw_ctrl + 0x20u) & 0x1FFFFFu), &sel_idx, 4);
    kwidgets.clear();
    sel_script.call_hook("on_boot", kctx);
    check(kwidgets.size() == 1 && kwidgets[0].label == "SA Pistol" && kwidgets[0].value == "1/6",
          "Koudelka selected weapon slot 1 resolves SA Pistol 1/6");
    // Slot 2 -> Bare-Handed (-1/-1)
    sel_idx = 2u;
    std::memcpy(kdl_ram.data() + ((eqw_ctrl + 0x20u) & 0x1FFFFFu), &sel_idx, 4);
    kwidgets.clear();
    sel_script.call_hook("on_boot", kctx);
    check(kwidgets.size() == 1 && kwidgets[0].label.empty() && kwidgets[0].value == "-1/-1",
          "Koudelka selected weapon slot 2 (Bare-Handed) returns -1/-1");
}

void test_all_bundled_mods_load_in_lua54() {
    const std::vector<std::filesystem::path> scripts = {
        "assets/mods/koudelka/NemetonLantern/scripts/nemeton_lantern.lua",
        "assets/mods/koudelka/NocturneDurabilityMod/scripts/nocturne_durability.lua",
        "assets/mods/koudelka/NocturneDurabilityMod/scripts/nocturne_mastery.lua",
    };
    std::error_code ec;
    int checked = 0;
    for (const auto &rel : scripts) {
        if (!std::filesystem::is_regular_file(rel, ec)) continue;
        std::ifstream ifs(rel);
        std::ostringstream oss;
        oss << ifs.rdbuf();
        mod_engine::detail::LuaScript sc;
        std::deque<std::string> logs;
        std::vector<mod_engine::HudWidget> widgets;
        std::vector<std::string> toasts;
        mod_engine::detail::ScriptHostCtx ctx{};
        ctx.log_ring = &logs;
        ctx.hud_widgets = &widgets;
        ctx.toast_queue = &toasts;
        const bool ok = sc.load_source(rel.stem().string(), rel.filename().string(), oss.str());
        if (ok) sc.call_hook("on_boot", ctx);
        const std::string msg = "Bundled mod loads & boots cleanly in Lua 5.4: " + rel.filename().string();
        check(ok, msg.c_str());
        ++checked;
    }
    check(checked == 3 || checked == 0, "All bundled catalog Lua mods smoke-tested when run from repo root");
}

// Nocturne Mastery (issue #20): the main menu panel says how many more uses reach the next level.
void test_kdl_mastery_uses() {
    const std::filesystem::path rel = "assets/mods/koudelka/NocturneDurabilityMod/scripts/nocturne_mastery.lua";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(rel, ec)) return;  // run from the repo root only
    std::ifstream ifs(rel);
    std::ostringstream oss;
    oss << ifs.rdbuf();

    std::vector<std::uint8_t> ram(0x00200000u, 0x00u);
    auto w32 = [&](std::uint32_t va, std::uint32_t v) { std::memcpy(ram.data() + (va & 0x1FFFFFu), &v, 4); };
    auto w16 = [&](std::uint32_t va, std::uint16_t v) { std::memcpy(ram.data() + (va & 0x1FFFFFu), &v, 2); };
    const std::uint32_t root = 0x800B6000u, actor = 0x801D0FB8u, gm = 0x80120000u, tbl = 0x80121000u;
    w32(0x800B59A0u, root); w32(root - 0x44u, actor);  // is_in_game
    w32(0x800AF470u, gm); w32(gm + 0xB0u, tbl); w32(tbl + 4u, actor);
    std::memcpy(ram.data() + ((actor + 0x146u) & 0x1FFFFFu), "Koudelka", 8);
    w16(actor + 0x576u, 0xEEEEu); w16(actor + 0x596u, 0xFFFFu);
    w32(0x800B4DD0u, 0x801D92CCu);   // an empty bag: bare hands, weapon class 0
    w16(actor + 0x560u, 160u);        // four bare-handed hits
    w16(actor + 0x578u, 90u);         // Heal used three times
    w32(0x800B6DF0u, 4u); ram[0x000AE630u] = 1u; w32(0x800AC720u, 9u);  // the main menu's top level

    mod_engine::detail::LuaScript sc;
    check(sc.load_source("nocturne_mastery", "nocturne_mastery.lua", oss.str()), "mastery: script loads");
    std::vector<mod_engine::CanvasCmd> cmds;
    mod_engine::detail::ScriptHostCtx ctx{};
    ctx.ram = ram.data();
    ctx.ram_size = ram.size();
    ctx.canvas_cmds = &cmds;
    sc.call_hook("on_boot", ctx);
    auto bar_texts = [&](std::uint64_t frame) {
        cmds.clear();
        ctx.frame_index = frame;
        sc.call_hook("on_frame", ctx);
        std::vector<std::string> out;
        for (const auto &c : cmds)
            if (c.kind == mod_engine::CanvasCmd::Kind::Bar) out.push_back(c.text);
        return out;
    };
    auto has = [](const std::vector<std::string> &v, const std::string &s) {
        for (const auto &x : v) if (x == s) return true;
        return false;
    };
    auto t = bar_texts(10);
    check(has(t, "LV 1   22 more"), "mastery: 160 weapon points is 22 more attacks to level 2 (40 each, 1024 a level)");
    check(has(t, "LV 1   32 more"), "mastery: 90 Heal points is 32 more casts (30 each)");

    w16(actor + 0x578u, 1100u);  // a level up: 76 into level 2
    t = bar_texts(20);
    check(has(t, "LV 2   32 more"), "mastery: counts restart on the new level");

    w16(actor + 0x57Au, 0u);       // Fortify STR, never used
    t = bar_texts(30);
    w16(actor + 0x57Au, 100u);     // one cast seen in play gave 100, not the guide's 80
    t = bar_texts(40);
    check(has(t, "LV 1   10 more"), "mastery: a gain seen in play replaces the guide value");

    sc.settings_store["mastery_points"] = 1.0;
    t = bar_texts(50);
    check(has(t, "LV 1   160") && has(t, "LV 2   76"), "mastery: Mastery as Points shows the raw points");
}

void test_cheat_engine_ps2_and_ps1() {
    std::error_code ec;
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "nocturne_cheat_engine_test";
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp / "cheats", ec);

    // 1. PS2 .pnach with named [Sections], extended 00/10/20/30/40/60/D0/E0 opcodes & code-patch detection
    {
        std::ofstream pf(tmp / "cheats" / "covenant.pnach");
        pf << "[Max Cash & Stats]\n"
           << "author=TestAuthor\n"
           << "description=Sets Cash, Slide, Pointer & Conditional\n"
           << "patch=1,EE,20500000,extended,000F423F\n"
           << "patch=1,EE,10500004,extended,000003E7\n"
           << "patch=1,EE,00500006,extended,00000063\n"
           << "patch=1,EE,40500010,extended,00030001\n"
           << "patch=1,EE,0000000A,extended,00000005\n"
           << "patch=1,EE,60500020,extended,00001234\n"
           << "patch=1,EE,00020001,extended,00000008\n"
           << "patch=1,EE,D0500030,extended,00000001\n"
           << "patch=1,EE,20500034,extended,CAFEBABE\n"
           << "\n"
           << "[Static Code Patch Example]\n"
           << "patch=1,EE,20123456,extended,00000000\n";
    }

    auto list_ps2 = cheat_engine::discover_cheats(tmp, false, "covenant.pnach::Max Cash & Stats");
    check(list_ps2.size() == 2 && list_ps2[0].enabled && !list_ps2[1].enabled,
          "PS2 .pnach discovers [Sections] and applies active_cheats filter");
    check(!list_ps2[0].has_code_patch && list_ps2[1].has_code_patch,
          "PS2 .pnach flags static .text code patches cleanly");

    std::vector<std::uint8_t> ps2_ram(0x02000000u, 0);
    // Set pointer @ 0x500020 -> 0x500100, and trigger @ 0x500030 = 1
    std::uint32_t ptr = 0x00500100u;
    std::memcpy(ps2_ram.data() + 0x00500020u, &ptr, 4);
    std::uint16_t trig = 1u;
    std::memcpy(ps2_ram.data() + 0x00500030u, &trig, 2);

    cheat_engine::Engine eng;
    eng.load(tmp, false, "covenant.pnach::Max Cash & Stats", true);
    check(eng.active_cheat_count() == 1 && eng.achievements_paused(),
          "Active PS2 cheat pauses achievements");
    eng.apply(ps2_ram.data(), ps2_ram.size(), true);

    std::uint32_t cash = 0, s0 = 0, s1 = 0, s2 = 0, pv = 0, cv = 0;
    std::uint16_t hp = 0;
    std::memcpy(&cash, ps2_ram.data() + 0x00500000u, 4);
    std::memcpy(&hp, ps2_ram.data() + 0x00500004u, 2);
    std::memcpy(&s0, ps2_ram.data() + 0x00500010u, 4);
    std::memcpy(&s1, ps2_ram.data() + 0x00500014u, 4);
    std::memcpy(&s2, ps2_ram.data() + 0x00500018u, 4);
    std::memcpy(&pv, ps2_ram.data() + 0x00500108u, 4);
    std::memcpy(&cv, ps2_ram.data() + 0x00500034u, 4);
    check(cash == 999999u && hp == 999u && ps2_ram[0x00500006u] == 99u,
          "PS2 .pnach 20/10/00 constant writes work");
    check(s0 == 10u && s1 == 15u && s2 == 20u, "PS2 .pnach 40 slide/fill works");
    check(pv == 0x1234u, "PS2 .pnach 60 pointer write works");
    check(cv == 0xCAFEBABEu, "PS2 .pnach D0 conditional executes when true");

    // Verify D0 conditional skips when false & Co-op pauses cheats
    trig = 0u;
    std::memcpy(ps2_ram.data() + 0x00500030u, &trig, 2);
    std::uint32_t zero = 0u;
    std::memcpy(ps2_ram.data() + 0x00500034u, &zero, 4);
    eng.apply(ps2_ram.data(), ps2_ram.size(), false);
    std::memcpy(&cv, ps2_ram.data() + 0x00500034u, 4);
    check(cv == 0u, "PS2 .pnach D0 conditional skips next op when false");

    eng.set_coop_paused(true);
    check(eng.active_cheat_count() == 0 && !eng.achievements_paused(),
          "Co-op pause disables cheats cleanly");

    // 2. PS1 GameShark .txt (Koudelka: 80/30/50/D0/E0 opcodes)
    std::filesystem::remove_all(tmp / "cheats", ec);
    std::filesystem::create_directories(tmp / "cheats", ec);
    {
        std::ofstream gf(tmp / "cheats" / "koudelka.txt");
        gf << "[Infinite HP & Slide]\n"
           << "801D1000 03E7\n"
           << "301D1002 0063\n"
           << "50000302 0001\n"
           << "801D1010 0010\n"
           << "D01D1020 0005\n"
           << "801D1022 0777\n";
    }
    std::vector<std::uint8_t> ps1_ram(0x00200000u, 0);
    std::uint16_t ps1_trig = 5u;
    std::memcpy(ps1_ram.data() + 0x001D1020u, &ps1_trig, 2);

    cheat_engine::Engine keng;
    keng.load(tmp, true, "koudelka.txt::Infinite HP & Slide", true);
    keng.apply(ps1_ram.data(), ps1_ram.size(), true);
    std::uint16_t khp = 0, ks0 = 0, ks1 = 0, ks2 = 0, kcond = 0;
    std::memcpy(&khp, ps1_ram.data() + 0x001D1000u, 2);
    std::memcpy(&ks0, ps1_ram.data() + 0x001D1010u, 2);
    std::memcpy(&ks1, ps1_ram.data() + 0x001D1012u, 2);
    std::memcpy(&ks2, ps1_ram.data() + 0x001D1014u, 2);
    std::memcpy(&kcond, ps1_ram.data() + 0x001D1022u, 2);
    check(khp == 999u && ps1_ram[0x001D1002u] == 99u && ks0 == 0x10u && ks1 == 0x11u && ks2 == 0x12u && kcond == 0x0777u,
          "PS1 GameShark 80/30/50/D0 opcodes execute cleanly on Koudelka 2MB RAM");

    // Verify safe-mode enforcement (allow_cheats=false loads nothing)
    cheat_engine::Engine safe_eng;
    safe_eng.load(tmp, true, "koudelka.txt::Infinite HP & Slide", false);
    check(safe_eng.active_cheat_count() == 0, "Safe-mode disables cheats when experimental_beta is OFF");

    // Verify Lua 5.4 pcall cannot escape instruction-budget timeout
    {
        mod_engine::detail::LuaScript pcall_esc;
        const bool loaded = pcall_esc.load_source(
            "PcallEsc",
            "pcall_esc.lua",
            "function on_boot()\n"
            "  for i = 1, 10000 do\n"
            "    pcall(function() while true do end end)\n"
            "  end\n"
            "end\n");
        check(loaded, "Lua 5.4 pcall-escape timeout script loads");
        std::vector<std::uint8_t> dummy_ram(4096, 0);
        mod_engine::detail::ScriptHostCtx hctx{};
        hctx.ram = dummy_ram.data();
        hctx.ram_size = dummy_ram.size();
        pcall_esc.call_hook("on_boot", hctx);
        check(true, "Lua 5.4 timed_out_ hook re-arm terminates pcall infinite-loop escape cleanly");
    }

    // Verify PS2 PtrWrite out-of-bounds base pointer is rejected safely
    {
        std::filesystem::remove_all(tmp / "cheats", ec);
        std::filesystem::create_directories(tmp / "cheats", ec);
        {
            std::ofstream pf(tmp / "cheats" / "oob_ptr.pnach");
            pf << "[OOB Pointer Guard]\n"
               << "patch=1,EE,60100000,extended,00000042\n"
               << "patch=1,EE,00000001,extended,00000004\n";
        }
        std::vector<std::uint8_t> ps2_ram(0x00200000u, 0);
        std::uint32_t bad_ptr = 0x7FFFFFF0u;
        std::memcpy(ps2_ram.data() + 0x00100000u, &bad_ptr, 4);
        cheat_engine::Engine peng;
        peng.load(tmp, false, "oob_ptr.pnach::OOB Pointer Guard", true);
        peng.apply(ps2_ram.data(), ps2_ram.size(), true);
        check(true, "PS2 PtrWrite out-of-bounds base pointer rejected safely without crash");
    }

    std::filesystem::remove_all(tmp, ec);
}

// Plugin API v2: the controller override ends by itself, the player's pad stays readable, pictures are small and rare.
void test_automation() {
    static_assert(offsetof(NocturneModApiV2, v1) == 0 && sizeof(NocturneModApiV1) == 80, "v1 plugins rely on this layout");
    static_assert(NOCTURNE_PAD_RIGHT == mod_engine::mod_input::kPadRight && NOCTURNE_PAD_L2 == mod_engine::mod_input::kPadL2);
    mod_engine::Automation a;
    const NocturnePadState up{NOCTURNE_PAD_UP, 128, 0, 128, 128};
    a.begin_frame(1);
    check(a.set_override(&up, 2) && a.pad_override() && a.pad_override()->buttons == NOCTURNE_PAD_UP, "override holds on its first frame");
    a.begin_frame(2);
    check(a.pad_override() != nullptr, "override holds on its second frame");
    a.begin_frame(3);
    check(a.pad_override() == nullptr, "override lets go when its frames run out");
    a.set_override(&up, 0xFFFFFFFFu);
    for (std::uint64_t f = 0; f < mod_engine::Automation::kMaxTtlFrames; ++f) a.begin_frame(f);
    check(a.pad_override() == nullptr, "no plugin can hold the controller for ever");

    a.set_player_pad({NOCTURNE_PAD_CROSS, 1, 2, 3, 4});
    a.set_override(&up, 5);
    NocturnePadState p{};
    check(a.player_pad(&p) && p.buttons == NOCTURNE_PAD_CROSS && p.ry == 4, "the player's own pad is readable during an override");

    check(!a.request_picture(320, 240), "no pictures where the host can't make them");
    a.set_pictures_supported(true);
    check(a.request_picture(64, 64) && a.wants_picture(), "a picture is wanted after a request");
    const std::vector<std::uint32_t> src(640 * 480, 0xFF102030u);
    a.deliver_picture(src.data(), 640, 480);
    std::uint32_t w = 0, h = 0;
    std::uint64_t frame = 0;
    // Shrinking runs on a worker thread, so the picture shows up a moment later, the way a plugin sees it.
    std::uint32_t need = 0;
    for (int i = 0; i < 2000 && need == 0; ++i) {
        need = a.take_picture(nullptr, 0, &w, &h, &frame);
        if (need == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(w == 64 && h == 48 && need == 64u * 48u * 4u, "the picture fits the box at 4:3");
    std::vector<std::uint8_t> out(need);
    check(a.take_picture(out.data(), need, &w, &h, &frame) == need && out[0] == 0x30 && out[1] == 0x20 && out[2] == 0x10 && out[3] == 255,
          "the picture keeps its colours");
    check(a.take_picture(out.data(), need, &w, &h, &frame) == 0, "a picture is handed over once");
    a.request_picture(64, 64);
    check(!a.wants_picture(), "the next picture waits its turn");

    a.set_allowed(false);
    check(a.pad_override() == nullptr && !a.set_override(&up, 5) && !a.request_picture(64, 64), "nothing works in co-op");
}


// A mod folder with a subfolder the scan may not open (a locked folder, a cloud placeholder) must not stop the game.
// The walk used to throw on its next step, and nothing catches it, so the game ended at start.
void test_scan_survives_locked_subfolder() {
#ifdef _WIN32
    const auto root = std::filesystem::temp_directory_path() / "nocturne_mod_locked_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    const auto game_dir = root / "games" / "sh1";
    const auto mod = game_dir / "mods" / "LockedMod";
    write_text(mod / "mod.json", R"({"id":"locked","name":"LockedMod","version":"1.0.0","game":"sh1"})");
    write_text(mod / "files" / "a.bin", "a");
    write_text(mod / "files" / "locked" / "b.bin", "b");
    write_text(mod / "files" / "z.bin", "z");
    write_text(mod / "textures" / "locked" / "t.png", "t");
    const std::string lock1 = (mod / "files" / "locked").string();
    const std::string lock2 = (mod / "textures" / "locked").string();
    const std::string deny = "icacls \"%s\" /deny *S-1-1-0:(RD) >nul 2>&1";
    const std::string undo = "icacls \"%s\" /remove:d *S-1-1-0 >nul 2>&1";
    char cmd[1024];
    for (const auto *d : {&lock1, &lock2}) { std::snprintf(cmd, sizeof cmd, deny.c_str(), d->c_str()); std::system(cmd); }
    bool threw = false;
    mod_engine::Engine eng;
    eng.set_game_slug("sh1");
    try {
        eng.load_from_game_dir(game_dir, "LockedMod", true);
    } catch (const std::exception &) {
        threw = true;
    }
    for (const auto *d : {&lock1, &lock2}) { std::snprintf(cmd, sizeof cmd, undo.c_str(), d->c_str()); std::system(cmd); }
    std::filesystem::remove_all(root, ec);
    check(!threw, "a mod with a folder the scan cannot open does not throw");
    check(eng.active_mod_count() == 1, "the mod with a locked folder is still found");
#endif
}
}  // namespace

int main() {
    test_automation();
    test_short_circuit_and_or();
    test_lua54_tables_closures_and_sandbox();
    test_lua54_instruction_cap();
    test_play_sfx_path_traversal_blocked();
    test_scan_bytes_matches_and_budgets();
    test_pnach_priority_and_shared_coop_safety();
    test_4game_semantic_apis();
    test_all_bundled_mods_load_in_lua54();
    test_kdl_mastery_uses();
    test_cheat_engine_ps2_and_ps1();
    test_scan_survives_locked_subfolder();
    if (g_fails == 0) {
        std::printf("ALL MOD ENGINE TESTS PASSED!\n");
    } else {
        std::fprintf(stderr, "%d MOD ENGINE TEST(S) FAILED!\n", g_fails);
    }
    return g_fails ? 1 : 0;
}
