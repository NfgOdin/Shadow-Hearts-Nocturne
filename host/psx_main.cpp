// Written by NFG.
#include "psx/game_dll_abi.hpp"
#include "psx/gpu.hpp"
#include "psx/gpu_thread.hpp"
#include "psx/mdec.hpp"
#include "psx/spu.hpp"
#include "psx/state.hpp"
#include "psx/system.hpp"

#include "build_stamp.hpp"
#include "card_album.hpp"
#include "ingame_bug_snapshot.hpp"
#include "npc_duel_prompt.hpp"
#include "kdl_item_desc.hpp"
#include "kdl_save_hint.hpp"
#include "kdl_subtitles.hpp"
#include "kdl_equip_swap.hpp"
#include "kdl_examine_hint.hpp"
#include "kdl_no_battles.hpp"
#include "kdl_quick_map.hpp"
#include "coop_overlay.hpp"
#include "coop_session.hpp"
#include "debug_hud.hpp"
#include "fmv_player.hpp"
#include "hires_sleep.hpp"
#include "hotkeys.hpp"
#include "i18n.hpp"
#include "toast_text.hpp"
#include "keymap.hpp"
#include "cheat_engine.hpp"
#include "mod_engine.hpp"
#include "mod_overlays.hpp"
#include "achievements.hpp"
#include "psx_game_state.hpp"
#include "psx_mod_pad.hpp"
#include "psx_rewind.hpp"
#include "psx_hats.hpp"
#include "psx_model_swap.hpp"
#include "ra_engine.hpp"
#include "ra_memory.hpp"
#include "quickmenu.hpp"
#include "restart_helper.hpp"
#include "screenshot.hpp"
#include "stretch.hpp"
#include "ui_chimes.hpp"
#include "ui_draw.hpp"
#include "win_perf.hpp"

#include "psx_host_ui.hpp"
#include "psx_photo_freecam.hpp"
#include "psx_disc_prompt.hpp"
#include "button_prompts_sdl.hpp"
#include "psx_tex_dump.hpp"
#ifdef PSX_HAS_GENERATED
#include "psx_units.hpp"
#endif

#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <SDL_syswm.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include <mmsystem.h>
#include <shellapi.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

extern "C" const char nocturne_build_version[];  // the build stamp, for the RetroAchievements User-Agent
extern "C" const char nocturne_build_commit[];

#ifdef PSX_DYNAMIC_GAME_DLL
#ifndef _WIN32
#include <dlfcn.h>
#endif
NOCTURNE_EXPORT_HIGH_PERF_GPU()

namespace {
bool load_psx_game_dll(const std::filesystem::path &dll_path, psx::System &sys, std::string &err_out) {
    static const psx::PsxGameHost psx_host = [] {
        psx::PsxGameHost h{};
        h.abi_version = psx::kPsxGameAbiVersion;
        h.layout = psx::psx_game_dll_layout();
        h.mem_read8 = [](const psx::Memory *m, psx::System &s, std::uint32_t a) { return m->read8(s, a); };
        h.mem_read16 = [](const psx::Memory *m, psx::System &s, std::uint32_t a) { return m->read16(s, a); };
        h.mem_read32 = [](const psx::Memory *m, psx::System &s, std::uint32_t a) { return m->read32(s, a); };
        h.mem_write8 = [](psx::Memory *m, psx::System &s, std::uint32_t a, std::uint8_t v) { m->write8(s, a, v); };
        h.mem_write16 = [](psx::Memory *m, psx::System &s, std::uint32_t a, std::uint16_t v) { m->write16(s, a, v); };
        h.mem_write32 = [](psx::Memory *m, psx::System &s, std::uint32_t a, std::uint32_t v) { m->write32(s, a, v); };
        h.mem_read32_reg = [](const psx::Memory *m, psx::System &s, std::uint32_t a, std::uint32_t r) { return m->read32_reg(s, a, r); };
        h.mem_write32_reg = [](psx::Memory *m, psx::System &s, std::uint32_t a, std::uint32_t r, std::uint32_t v) { m->write32_reg(s, a, r, v); };
        h.mem_read32_gte = [](const psx::Memory *m, psx::System &s, std::uint32_t a, std::uint32_t r) { return m->read32_gte(s, a, r); };
        h.mem_write32_gte = [](psx::Memory *m, psx::System &s, std::uint32_t a, std::uint32_t r, std::uint32_t v) { m->write32_gte(s, a, r, v); };
        h.mem_pgxp_move_reg = [](const psx::Memory *m, std::uint32_t d, std::uint32_t s) { m->pgxp_move_reg(d, s); };
        h.gte_mfc2 = [](const psx::Gte *g, std::uint32_t r) { return g->mfc2(r); };
        h.gte_mtc2 = [](psx::Gte *g, std::uint32_t r, std::uint32_t v) { g->mtc2(r, v); };
        h.gte_mfc2_raw = [](const psx::Gte *g, std::uint32_t r) { return g->mfc2_raw(r); };
        h.gte_mtc2_raw = [](psx::Gte *g, std::uint32_t r, std::uint32_t v) { g->mtc2_raw(r, v); };
        h.gte_mfc2_reg = [](const psx::Gte *g, std::uint32_t rt, std::uint32_t r) { return g->mfc2_reg(rt, r); };
        h.gte_mtc2_reg = [](psx::Gte *g, std::uint32_t rt, std::uint32_t r, std::uint32_t v) { g->mtc2_reg(rt, r, v); };
        h.gte_cfc2 = [](const psx::Gte *g, std::uint32_t r) { return g->cfc2(r); };
        h.gte_ctc2 = [](psx::Gte *g, std::uint32_t r, std::uint32_t v) { g->ctc2(r, v); };
        h.gte_execute = [](psx::Gte *g, std::uint32_t c) { g->execute(c); };
        h.hw_update_cpu_irq = [](psx::Hardware *hw, psx::System &s) { hw->update_cpu_irq(s); };
        h.bios_handle_vector = [](psx::Bios *b, psx::System &s, std::uint32_t v) { return b->handle_vector(s, v); };
        h.bios_handle_syscall = [](psx::Bios *b, psx::System &s) { b->handle_syscall(s); };
        h.sys_step_hardware = [](psx::System *s, std::uint32_t c) { s->step_hardware(c); };
        h.sys_register_aot = [](psx::System *s, const psx::AotEntry *e, std::size_t n) { s->register_aot(e, n); };
        h.dispatch_fn = &psx::dispatch;
        return h;
    }();

    std::error_code ec;
    if (!std::filesystem::is_regular_file(dll_path, ec)) {
        err_out = "PS1 game module not found: " + dll_path.string();
        return false;
    }
#ifdef _WIN32
    HMODULE mod = LoadLibraryW(dll_path.c_str());
    if (!mod) {
        err_out = "Failed to load " + dll_path.string() + " (Win32 error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    const auto abi_fn = reinterpret_cast<psx::PsxGameAbiFn>(GetProcAddress(mod, "nocturne_psx_game_abi"));
    const auto layout_fn = reinterpret_cast<psx::PsxGameLayoutFn>(GetProcAddress(mod, "nocturne_psx_game_layout"));
    const auto init_fn = reinterpret_cast<psx::PsxGameInitFn>(GetProcAddress(mod, "nocturne_psx_game_init"));
#else
    void *mod = dlopen(dll_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!mod) {
        err_out = std::string("Failed to load ") + dll_path.string() + ": " + (dlerror() ? dlerror() : "unknown");
        return false;
    }
    const auto abi_fn = reinterpret_cast<psx::PsxGameAbiFn>(dlsym(mod, "nocturne_psx_game_abi"));
    const auto layout_fn = reinterpret_cast<psx::PsxGameLayoutFn>(dlsym(mod, "nocturne_psx_game_layout"));
    const auto init_fn = reinterpret_cast<psx::PsxGameInitFn>(dlsym(mod, "nocturne_psx_game_init"));
#endif
    auto unload_mod = [&]() {
#ifdef _WIN32
        if (mod) { FreeLibrary(mod); mod = nullptr; }
#else
        if (mod) { dlclose(mod); mod = nullptr; }
#endif
    };
    if (!abi_fn || !layout_fn || !init_fn) {
        unload_mod();
        err_out = "Invalid PS1 game.dll (missing nocturne_psx_game_* exports): " + dll_path.string();
        return false;
    }
    const std::uint32_t dll_abi = abi_fn();
    const std::uint64_t dll_layout = layout_fn();
    if (dll_abi != psx::kPsxGameAbiVersion || dll_layout != psx::psx_game_dll_layout()) {
        unload_mod();
        char layout_buf[96];
        std::snprintf(layout_buf, sizeof(layout_buf), "layout 0x%016llX != engine layout 0x%016llX",
                      static_cast<unsigned long long>(dll_layout),
                      static_cast<unsigned long long>(psx::psx_game_dll_layout()));
        err_out = "ABI mismatch in " + dll_path.string() + " (game.dll ABI " + std::to_string(dll_abi) +
                  " vs engine ABI " + std::to_string(psx::kPsxGameAbiVersion) + ", " + layout_buf +
                  "). Please run Shadow Hearts Nocturne Updater/Setup to rebuild Koudelka's game module.";
        return false;
    }
    if (!init_fn(&psx_host, &sys)) {
        unload_mod();
        err_out = "nocturne_psx_game_init() failed for " + dll_path.string();
        return false;
    }
    std::fprintf(stderr, "[engine] loaded PS1 game module: %s (ABI v%u)\n",
                 dll_path.string().c_str(), static_cast<unsigned>(dll_abi));
    return true;
}
}  // namespace
#endif

namespace {

namespace fs = std::filesystem;

// Most frames Max fast-forward runs before it must show one, even when the time budget isn't used up.
constexpr int kTurboBurstMaxFrames = 32;

double steady_seconds() {
    using Clock = std::chrono::steady_clock;
    static const auto t0 = Clock::now();
    return std::chrono::duration<double>(Clock::now() - t0).count();
}


using namespace psx_host;

#ifdef _WIN32
bool has_std_handle(DWORD which) {
    const HANDLE h = GetStdHandle(which);
    return h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
}

void connect_stream(std::FILE *stream, DWORD which, bool console) {
    const char *target = console ? "CONOUT$" : "NUL";
    if (!std::freopen(target, "wb", stream)) std::freopen("NUL", "wb", stream);
    const wchar_t *wide_target = console ? L"CONOUT$" : L"NUL";
    HANDLE h = CreateFileW(wide_target, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) SetStdHandle(which, h);
}

void connect_output() {
    const bool need_out = !has_std_handle(STD_OUTPUT_HANDLE);
    const bool need_err = !has_std_handle(STD_ERROR_HANDLE);
    if (need_out || need_err) {
        const bool console = AttachConsole(ATTACH_PARENT_PROCESS) || GetLastError() == ERROR_ACCESS_DENIED;
        if (need_out) connect_stream(stdout, STD_OUTPUT_HANDLE, console);
        if (need_err) connect_stream(stderr, STD_ERROR_HANDLE, console);
    }
    for (std::FILE *stream : {stdout, stderr}) {
        const int fd = _fileno(stream);
        if (fd >= 0) _setmode(fd, _O_BINARY);
    }
}

std::string narrow_utf8(const wchar_t *w) {
    if (!w || !*w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<std::size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
    return out;
}
#endif

fs::path locate_game_dir(const char *argv0) {
    std::error_code ec;
#ifdef _WIN32
    wchar_t mod_buf[MAX_PATH * 4]{};
    const DWORD mod_n = GetModuleFileNameW(nullptr, mod_buf, static_cast<DWORD>(std::size(mod_buf)));
    if (mod_n > 0 && mod_n < std::size(mod_buf)) {
        const fs::path exe_dir = fs::path(mod_buf).parent_path();
        if (fs::exists(exe_dir / "disc_files" / "disc_manifest.tsv", ec)) return exe_dir;
        if (fs::exists(exe_dir / "games" / "koudelka" / "disc_files" / "disc_manifest.tsv", ec)) {
            return exe_dir / "games" / "koudelka";
        }
    }
#endif
    if (argv0 && *argv0) {
        const fs::path exe_dir = fs::weakly_canonical(fs::path(argv0), ec).parent_path();
        if (fs::exists(exe_dir / "disc_files" / "disc_manifest.tsv", ec)) return exe_dir;
        if (fs::exists(exe_dir / "games" / "koudelka" / "disc_files" / "disc_manifest.tsv", ec)) {
            return exe_dir / "games" / "koudelka";
        }
    }
    const fs::path cwd = fs::current_path(ec);
    if (fs::exists(cwd / "disc_files" / "disc_manifest.tsv", ec)) return cwd;
    if (fs::exists(cwd / "games" / "koudelka" / "disc_files" / "disc_manifest.tsv", ec)) {
        return cwd / "games" / "koudelka";
    }
    return cwd;
}

}  // namespace

int main(int argc, char **argv) {
#ifdef _WIN32
    connect_output();
    std::vector<std::string> utf8_args;
    std::vector<char *> utf8_argv;
    int wide_argc = 0;
    if (wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &wide_argc)) {
        for (int i = 0; i < wide_argc; ++i) utf8_args.push_back(narrow_utf8(wide[i]));
        LocalFree(wide);
        for (std::string &a : utf8_args) utf8_argv.push_back(a.data());
        utf8_argv.push_back(nullptr);
        argc = wide_argc;
        argv = utf8_argv.data();
    }
#endif
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--print-abi") == 0) {
            std::printf("{\"engine\":\"psx\",\"abi\":%u,\"layout\":\"0x%016llX\"}\n",
                        static_cast<unsigned>(psx::kPsxGameAbiVersion),
                        static_cast<unsigned long long>(psx::psx_game_dll_layout()));
            return 0;
        }
    }
    fs::path game_dir = locate_game_dir(argc > 0 ? argv[0] : nullptr);
#ifdef _WIN32
    win_perf::MmcssGuard mmcss_games(L"Games");
#endif
    fs::path game_dll_arg;
    fs::path memcard_arg;
    fs::path memcard2_arg;
    int start_disc = 1;
    int cli_scale = 0;
    int cli_fullscreen = -1;  // -1 = keys.ini default, 0 = windowed, 1 = fullscreen
    int cli_pgxp = -1;        // -1 = keys.ini default, 0 = off, 1 = on
    int cli_seam_fill = -1;   // -1 = keys.ini default, 0 = off, 1 = on (forces it on even with Beta off); always on with PGXP
    int cli_cpu_clock = -1;   // -1 = keys.ini default, 0 = 1x, 1 = 2x, 2 = 4x
    int cli_bg_upscale = -1;  // -1 = keys.ini default, 0 = off, 1 = on (forces it on even with Beta off)
    int cli_gpu_thread = -1;  // -1 = keys.ini default, 0 = off, 1 = on (forces it on even with Beta off)
    int cli_fast_load_div = 0; // 0 = default, 1..24 CD data divisor (8 = 16x, 12 = 24x)
    int cli_renderer = -1;    // -1 = keys.ini default, 0 = sw, 1 = hw (D3D11)
    int cli_filter_3d = -1;   // -1 = keys.ini default, 0 = nearest, 1 = bilinear, 2 = sharp
    int cli_fmv_upscale = -1; // -1 = keys.ini default, 0 = off, 1 = standard, 2 = strong, 3 = cinema (runtime-only)
    int cli_fmv_split_pos = 0; // Optional --fmv-split [5..95] runtime-only split curtain % (default 50)
    int cli_tex_dump = -1;    // -1 = keys.ini (Beta-gated tex_dump), 1 = --tex-dump / --tex-dump-dir (runtime-only)
    std::string cli_tex_dump_dir;
    int max_frames = 0;
    int telemetry_interval = 0;
    bool headless = false;
    bool no_aot = false;
    bool cli_no_battles = false;  // --no-random-battles: No Random Battles on for a headless run
    bool aot_dll_mismatch = false;
    std::string dump_frame_path;
    std::string photo_cam_arg;  // --photo-cam yaw_deg,pitch_deg,dolly,strafe,rise[,end] (headless free camera check)
    std::string hat_still_arg;  // --hat-still hat,size,height[,end]: the paused redraw of a hat change, headless (--photo-cam-at N too)
    int photo_cam_at = 0;       // --photo-cam-at N: do the check after frame N instead of at the end
    std::string load_state_arg;
    std::string load_slot_arg;
    std::string save_state_arg;
    std::string dump_audio_path;
    std::string dump_ram_path;
    std::string watch_ram_arg;
    std::string input_script_arg;
    std::string cli_ui_lang;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--game-dir") == 0 && i + 1 < argc) {
            game_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--ui-lang") == 0 && i + 1 < argc) {
            cli_ui_lang = argv[++i];
        } else if (std::strcmp(argv[i], "--game-dll") == 0 && i + 1 < argc) {
            game_dll_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--memcard") == 0 && i + 1 < argc) {
            memcard_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--memcard2") == 0 && i + 1 < argc) {
            memcard2_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--disc") == 0 && i + 1 < argc) {
            const char *val = argv[++i];
            if (val[0] >= '1' && val[0] <= '4' && val[1] == '\0') {
                start_disc = val[0] - '0';
            }
        } else if (std::strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
            cli_scale = std::clamp(std::atoi(argv[++i]), 1, 8);
        } else if (std::strcmp(argv[i], "--pgxp") == 0) {
            cli_pgxp = 1;
        } else if (std::strcmp(argv[i], "--no-pgxp") == 0) {
            cli_pgxp = 0;
        } else if (std::strcmp(argv[i], "--bg-upscale") == 0) {
            cli_bg_upscale = 1;
        } else if (std::strcmp(argv[i], "--no-bg-upscale") == 0) {
            cli_bg_upscale = 0;
        } else if (std::strcmp(argv[i], "--gpu-thread") == 0) {
            cli_gpu_thread = 1;
        } else if (std::strcmp(argv[i], "--no-gpu-thread") == 0) {
            cli_gpu_thread = 0;
        } else if (std::strcmp(argv[i], "--seam-fill") == 0) {
            cli_seam_fill = 1;
        } else if (std::strcmp(argv[i], "--no-seam-fill") == 0) {
            cli_seam_fill = 0;
        } else if (std::strcmp(argv[i], "--cpu-clock") == 0 && i + 1 < argc) {
            const int cv = std::atoi(argv[++i]);
            cli_cpu_clock = (cv >= 4) ? 2 : (cv >= 2 ? 1 : 0);
        } else if (std::strcmp(argv[i], "--fast-load-div") == 0 && i + 1 < argc) {
            cli_fast_load_div = std::clamp(std::atoi(argv[++i]), 1, 24);
        } else if (std::strcmp(argv[i], "--renderer") == 0 && i + 1 < argc) {
            const char *rv = argv[++i];
            cli_renderer = (std::strcmp(rv, "sw") == 0 || std::strcmp(rv, "cpu") == 0 || std::strcmp(rv, "0") == 0) ? 0 : 1;
        } else if (std::strcmp(argv[i], "--filter-3d") == 0 && i + 1 < argc) {
            const char *fv = argv[++i];
            if (std::strcmp(fv, "nearest") == 0 || std::strcmp(fv, "0") == 0) cli_filter_3d = 0;
            else if (std::strcmp(fv, "bilinear") == 0 || std::strcmp(fv, "1") == 0) cli_filter_3d = 1;
            else cli_filter_3d = 2;
        } else if (std::strcmp(argv[i], "--fmv-upscale") == 0 && i + 1 < argc) {
            const char *uv = argv[++i];
            if (std::strcmp(uv, "cinema") == 0 || std::strcmp(uv, "3") == 0 || std::strcmp(uv, "2pass") == 0) cli_fmv_upscale = 3;
            else if (std::strcmp(uv, "strong") == 0 || std::strcmp(uv, "2") == 0 || std::strcmp(uv, "high") == 0) cli_fmv_upscale = 2;
            else if (std::strcmp(uv, "standard") == 0 || std::strcmp(uv, "1") == 0 || std::strcmp(uv, "on") == 0) cli_fmv_upscale = 1;
            else cli_fmv_upscale = 0;
        } else if (std::strcmp(argv[i], "--tex-dump") == 0) {
            cli_tex_dump = 1;
        } else if (std::strcmp(argv[i], "--tex-dump-dir") == 0 && i + 1 < argc) {
            cli_tex_dump = 1;
            cli_tex_dump_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--fmv-split") == 0) {
            cli_fmv_split_pos = 50;
            if (i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9') {
                const int pct = std::atoi(argv[++i]);
                if (pct >= 5 && pct <= 95) cli_fmv_split_pos = pct;
            }
        } else if (std::strcmp(argv[i], "--fullscreen") == 0) {
            cli_fullscreen = 1;
        } else if (std::strcmp(argv[i], "--window") == 0) {
            cli_fullscreen = 0;
        } else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            max_frames = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--telemetry") == 0 && i + 1 < argc) {
            telemetry_interval = std::max(1, std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--input") == 0 && i + 1 < argc) {
            input_script_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (std::strcmp(argv[i], "--no-aot") == 0) {
            no_aot = true;
        } else if (std::strcmp(argv[i], "--no-random-battles") == 0) {
            cli_no_battles = true;
        } else if (std::strcmp(argv[i], "--dump-frame") == 0 && i + 1 < argc) {
            dump_frame_path = argv[++i];
        } else if (std::strcmp(argv[i], "--photo-cam") == 0 && i + 1 < argc) {
            photo_cam_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--hat-still") == 0 && i + 1 < argc) {
            hat_still_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--photo-cam-at") == 0 && i + 1 < argc) {
            photo_cam_at = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--load-state") == 0 && i + 1 < argc) {
            load_state_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--load-slot") == 0 && i + 1 < argc) {
            load_slot_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--save-state") == 0 && i + 1 < argc) {
            save_state_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--dump-audio") == 0 && i + 1 < argc) {
            dump_audio_path = argv[++i];
        } else if (std::strcmp(argv[i], "--dump-ram") == 0 && i + 1 < argc) {
            dump_ram_path = argv[++i];
        } else if (std::strcmp(argv[i], "--watch-ram") == 0 && i + 1 < argc) {
            watch_ram_arg = argv[++i];
        }
    }
    {
        const char *env_lang = std::getenv("NOCTURNE_LANG");
        const std::string want_lang = !cli_ui_lang.empty() ? cli_ui_lang : ((env_lang && *env_lang) ? std::string(env_lang) : std::string("en"));
        const std::filesystem::path exe_dir = std::filesystem::path(argv[0]).parent_path();
        nocturne::i18n::init(exe_dir.empty() ? std::filesystem::current_path() : exe_dir, want_lang);
    }

    // Wave E: Parse Co-op CLI flags (up to 3 players for Koudelka) before resolving save/state paths
    coop::LaunchConfig coop_cfg;
    coop::parse_coop_cli_args(argc, argv, coop::GameKind::Koudelka, coop_cfg);
    coop::CoopSession coop_session;
    coop::CoopOverlayState coop_overlay;
    fs::path coop_dir;
    if (coop_cfg.enabled) {
        coop_dir = game_dir / "coop_saves" / (coop_cfg.settings.campaign_name.empty() ? "nocturne_coop" : coop_cfg.settings.campaign_name);
        std::error_code cec;
        fs::create_directories(coop_dir / "states", cec);
    }

    const fs::path states_dir = coop_cfg.enabled ? (coop_dir / "states") : (game_dir / "states");
    if (!coop_cfg.enabled) migrate_legacy_states(game_dir, states_dir);

#ifdef _WIN32
    // Ensure direct launches (outside Shadow Hearts Nocturne.exe) still save F12 screenshots
    {
        std::error_code sc_ec;
        const fs::path sc_dir = (game_dir / "shader_cache").lexically_normal();
        fs::create_directories(sc_dir, sc_ec);
#ifdef _WIN32
        if (!std::getenv("NOCTURNE_SHADER_CACHE_DIR")) {
            SetEnvironmentVariableA("NOCTURNE_SHADER_CACHE_DIR", sc_dir.string().c_str());
        }
#endif
    }
    // into the Koudelka subfolder with the Koudelka_ filename prefix so the Launcher finds them.
    if (!std::getenv("PS2_SCREENSHOT_PREFIX")) {
        SetEnvironmentVariableA("PS2_SCREENSHOT_PREFIX", "Koudelka");
    }
    if (!std::getenv("PS2_SCREENSHOTS_DIR")) {
        const fs::path shots = game_dir / "screenshots";
        SetEnvironmentVariableW(L"PS2_SCREENSHOTS_DIR", shots.wstring().c_str());
    }
#endif

    // 1. Load keys.ini configuration
    const fs::path keys_path = game_dir / "keys.ini";
    keymap::Config cfg = keymap::defaults();
    std::string keys_text = read_text_file(keys_path);
    if (keys_text.empty()) {
        keys_text = keymap::default_file_text(true);
        write_text_file(keys_path, keys_text);
    }
    std::vector<std::string> problems;
    keymap::parse(keys_text, cfg, problems);
    PsxVideoExtras vex;
    parse_psx_video_extras(keys_text, cfg, vex);
    g_psx_hotkeys = vex.hotkeys;
    nocturne::prompts::configure(cfg.button_icons, cfg.experimental_beta != 0);
    nocturne::prompts::set_bindings(vex.hotkeys);
    if (cli_fullscreen >= 0) cfg.fullscreen = cli_fullscreen;
    if (cli_renderer >= 0) vex.hw_renderer = (cli_renderer != 0);
    if (cli_pgxp >= 0) vex.pgxp = (cli_pgxp != 0);
    if (cli_seam_fill >= 0) vex.seam_fill = (cli_seam_fill != 0);
    if (cli_bg_upscale >= 0) vex.bg_upscale = (cli_bg_upscale != 0);
    if (cli_gpu_thread >= 0) vex.gpu_thread = (cli_gpu_thread != 0);
    if (cli_cpu_clock >= 0) vex.kdl_cpu_clock = cli_cpu_clock;
    if (cli_filter_3d >= 0) vex.filter_3d = cli_filter_3d;
    const int init_scale = (cli_scale > 0) ? cli_scale : vex.scale;
    vex.scale = init_scale;

    // Persist a lightweight session log in games/koudelka/logs/last_run.log for the Launcher Bug Reporter
    if (!headless) {
        std::error_code lec;
        const fs::path klog_dir = game_dir / "logs";
        fs::create_directories(klog_dir, lec);
        std::ofstream klf(klog_dir / "last_run.log", std::ios::binary | std::ios::trunc);
        if (klf.is_open()) {
            const std::time_t now_t = std::time(nullptr);
            std::tm tm_now{};
#ifdef _WIN32
            localtime_s(&tm_now, &now_t);
#else
            localtime_r(&now_t, &tm_now);
#endif
            char ts[32] = {};
            std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm_now);
            klf << "[koudelka] Session started " << ts << "\n"
                << "[koudelka] Renderer: " << (vex.hw_renderer ? "D3D11 HW" : "Software")
                << "  Scale: " << vex.scale << "x  Aspect: " << cfg.aspect
                << "  Fullscreen: " << (cfg.fullscreen ? 1 : 0)
                << "  ExperimentalBeta: " << cfg.experimental_beta << "\n"
                << "[koudelka] PGXP: " << (vex.pgxp ? 1 : 0)
                << "  SeamFill: " << ((vex.seam_fill || vex.pgxp) ? 1 : 0)
                << "  BgUpscale: " << (((cli_bg_upscale == 1) || (cfg.experimental_beta != 0 && vex.bg_upscale)) ? 1 : 0)
                << "  GpuThread: " << (((cli_gpu_thread == 1) || (cfg.experimental_beta != 0 && vex.gpu_thread)) ? 1 : 0)
                << "  HDR: " << vex.hdr_mode
                << "  ModernPad: " << (vex.kdl_pad_modern ? 1 : 0)
                << "  VSync: " << cfg.present_mode << "\n";
        }
    }

    // 2. Initialize PS1 System + GPU + MDEC + SPU1 + 4-Disc Virtual CD-ROM
    psx::System sys;
    psx::Gpu gpu;
    psx::Mdec mdec;
    psx::Spu spu;
    gpu.hw_renderer = vex.hw_renderer;
    gpu.set_pgxp_enabled((cli_pgxp == 1) ? true : (cfg.experimental_beta != 0 && vex.pgxp));
    gpu.seam_fill_enabled = (cli_seam_fill == 1) || (cfg.experimental_beta != 0 && vex.seam_fill);
    gpu.backdrop_upscale_enabled = (cli_bg_upscale == 1) || (cfg.experimental_beta != 0 && vex.bg_upscale);
    gpu.set_filter_3d(vex.filter_3d);
    gpu.set_anisotropy(cfg.anisotropy);
    gpu.set_scale(init_scale);
    spu.bgm_gain = std::clamp(cfg.bgm_volume, 0, 100) / 100.0f;
    spu.sfx_gain = std::clamp(cfg.sfx_volume, 0, 100) / 100.0f;

    // Every GPU command goes through gpu_link; with the GPU Thread setting it runs on a worker (psx/gpu_thread.hpp).
    psx::GpuThread gpu_link(gpu);
    sys.gpu = &gpu_link;
    sys.mdec = &mdec;
    sys.spu = &spu;
    auto cpu_mul_from_idx = [](int idx) -> std::uint32_t {
        return (idx == 2) ? 4u : (idx == 1 ? 2u : 1u);
    };
    const std::uint32_t init_cpu_mul = (cli_cpu_clock >= 0)
        ? cpu_mul_from_idx(cli_cpu_clock)
        : ((cfg.experimental_beta != 0) ? cpu_mul_from_idx(vex.kdl_cpu_clock) : 1u);
    sys.set_cpu_clock_mul(init_cpu_mul);
    spu.set_irq_callback([&]() { sys.hw.raise_irq(sys, psx::kIrqSpu); });

    // Hook XA-ADPCM sectors from CD-ROM directly into SPU1 XA decoder
    std::uint64_t xa_sectors_total = 0;
    sys.cdrom.set_xa_callback([&](const std::uint8_t *raw2352, std::uint8_t, std::uint8_t) {
        ++xa_sectors_total;
        spu.decode_xa_sector(raw2352);
    });

    // Load 128 KB PS1 memory card (memcard.mcr) — isolated under coop_saves/<campaign>/ when in Co-op
    const fs::path memcard_path = coop_cfg.enabled ? (coop_dir / "memcard.mcr")
                                                   : (memcard_arg.empty() ? (game_dir / "memcard.mcr") : memcard_arg);
    // Slot 2 (memcard2.mcr). Co-op mirrors only the slot 1 card between players, so a co-op run has no card in slot 2.
    const fs::path memcard2_path = coop_cfg.enabled ? fs::path()
                                                    : (memcard2_arg.empty() ? (game_dir / "memcard2.mcr") : memcard2_arg);
    // "<card>.lock" is held for the whole run, the same rule as the PS2 card (runtime/src/os.cpp FileLock): a second window
    // with the same card gets no card in that slot instead of writing its saves over the first one's.
    struct PsxCardLock {
#ifdef _WIN32
        HANDLE h = INVALID_HANDLE_VALUE;
        ~PsxCardLock() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
#endif
        // false only when another run holds the lock; a lock file that cannot be made is not a reason to refuse the card
        bool take(const fs::path &card) {
#ifdef _WIN32
            fs::path lock = card;
            lock += ".lock";
            h = CreateFileW(lock.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                const DWORD code = GetLastError();
                if (code == ERROR_SHARING_VIOLATION) return false;
                std::fprintf(stderr, "[psx-mc] note: cannot make the lock file %s (error %lu); the card is used without it.\n",
                             lock.string().c_str(), static_cast<unsigned long>(code));
            }
#else
            (void)card;
#endif
            return true;
        }
    };
    static PsxCardLock mc_locks[2];
    auto same_card_file = [](const fs::path &a, const fs::path &b) {
        std::error_code ec;
        const fs::path ca = fs::weakly_canonical(fs::absolute(a, ec), ec);
        const fs::path cb = fs::weakly_canonical(fs::absolute(b, ec), ec);
        if (ec) return a == b;
        std::wstring wa = ca.wstring(), wb = cb.wstring();
        for (auto *w : {&wa, &wb})
            for (wchar_t &ch : *w) ch = static_cast<wchar_t>(std::towlower(ch));
        return wa == wb;
    };
    std::error_code mc_ec;
    const bool mc_existed_before = fs::exists(memcard_path, mc_ec) && !mc_ec;
    const bool mc_locked_busy = !mc_locks[0].take(memcard_path);
    bool mc_loaded_ok = false;
    if (mc_locked_busy) {
        // The card stays untouched and the slot is empty: nothing is read from it or written to it this run.
        sys.hw.memcards[0].path.clear();
        sys.hw.memcards[0].present = false;
        std::fprintf(stderr, "[psx-mc] warning: another copy of the game is running with the memory card %s; this run has no card in slot 1.\n",
                     memcard_path.string().c_str());
    } else {
        mc_loaded_ok = sys.hw.memcards[0].load(memcard_path.string());
    }
    // A card that exists but would not open is left untouched and the run saves to memcard.fresh.mcr instead.
    const bool mc_fallback_fresh = !mc_locked_busy && sys.hw.memcards[0].path != memcard_path.string();
    const bool mc_corrupt_backed_up = !mc_locked_busy && mc_existed_before && !mc_loaded_ok && !mc_fallback_fresh;
    // The file this run actually reads and writes (memcard.fresh.mcr after a fallback); co-op mirrors this one.
    const fs::path active_card_path = fs::path(sys.hw.memcards[0].path);
    if (mc_corrupt_backed_up) {
        std::fprintf(stderr, "[psx-mc] warning: %s was unreadable/corrupt — backed up to backups/memcard_corrupt_*.mcr and initialized fresh card\n",
                     memcard_path.string().c_str());
    }
    // Slot 2: the same protections as slot 1 (lock, fresh card beside one that will not open, a backup before a damaged one is replaced).
    bool mc2_locked_busy = false, mc2_fallback_fresh = false, mc2_corrupt_backed_up = false;
    if (!memcard2_path.empty() && same_card_file(memcard2_path, memcard_path)) {
        std::fprintf(stderr, "[psx-mc] warning: %s is the card in slot 1 too, so slot 2 stays empty.\n", memcard2_path.string().c_str());
    } else if (!memcard2_path.empty()) {
        std::error_code mc2_ec;
        const bool mc2_existed_before = fs::exists(memcard2_path, mc2_ec) && !mc2_ec;
        mc2_locked_busy = !mc_locks[1].take(memcard2_path);
        if (mc2_locked_busy) {
            std::fprintf(stderr, "[psx-mc] warning: another copy of the game is running with the memory card %s; this run has no card in slot 2.\n",
                         memcard2_path.string().c_str());
        } else {
            const bool mc2_loaded_ok = sys.hw.memcards[1].load(memcard2_path.string());
            sys.hw.memcards[1].present = true;
            mc2_fallback_fresh = sys.hw.memcards[1].path != memcard2_path.string();
            mc2_corrupt_backed_up = mc2_existed_before && !mc2_loaded_ok && !mc2_fallback_fresh;
            std::fprintf(stderr, "[psx-mc] card in slot 2: %s\n", sys.hw.memcards[1].path.c_str());
        }
    }

    bool kdl_mod_dev_cli = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--mod-dev") == 0) {
            kdl_mod_dev_cli = true;
        }
    }

    // Wave C+: Load enabled Gameplay Mods (Layer 1-4 + optional --mod-dev hot-reload & F10 Inspector) for Koudelka
    mod_engine::Engine kdl_mod_engine;
    bool kdl_mod_boot_done = false;
    cheat_engine::Engine kdl_cheat_engine;
    bool kdl_cheat_boot_done = false;
    bool kdl_mod_inspector_open = false;
    std::vector<mod_engine::InstalledMod> kdl_installed_mods;
    kdl_model_swap::Swapper kdl_swap;
    auto kdl_model_swap_missing_hint = [&]() {
        const std::string swap = kdl_model_swap::missing_hint(gpu);
        return swap.empty() ? kdl_hats::missing_hint(gpu) : swap;
    };
    auto refresh_kdl_model_swap = [&](bool force = false) { kdl_swap.refresh(kdl_mod_engine, gpu, force); };
    // [BETA] Hats (psx_hats.hpp). Call it after any change to vex.kdl_hats or Beta, with the GPU thread idle.
    const fs::path kdl_hats_dir = kdl_hats::folder(game_dir);
    kdl_hats::Wardrobe kdl_wardrobe;
    std::vector<kdl_hats::Item> kdl_hat_items;  // empty: the F1 menu reads the folder
    auto refresh_kdl_hats = [&](bool force = false) {
        kdl_wardrobe.refresh(vex.kdl_hats, cfg.experimental_beta != 0, kdl_hats_dir, gpu, force);
        if (force) kdl_hat_items.clear();
    };
    refresh_kdl_hats();
    psx_freecam::FreeCam hat_still_cam;
    auto hat_still_check = [&]() {  // what a hat row in the paused F1 menu does, for all three characters
        gpu_link.sync();
        const bool was_threaded = gpu_link.threaded();
        gpu_link.set_threaded(false);
        char hat[64] = {};
        int size = 100, height = 0, end = 0;
        std::sscanf(hat_still_arg.c_str(), "%63[^,],%d,%d,%d", hat, &size, &height, &end);
        const kdl_hats::Choice before = vex.kdl_hats;
        const double t0 = steady_seconds();
        const auto r = hat_still_cam.begin_still(sys, gpu, mdec, spu);
        vex.kdl_hats.on = true;
        vex.kdl_hats.hat.fill(hat);
        vex.kdl_hats.size.fill(size);
        vex.kdl_hats.height.fill(height);
        refresh_kdl_hats();
        const int frames = hat_still_cam.redraw_still(sys, gpu, mdec, spu);
        std::printf("[hat-still] %s size=%d height=%d refused=%d frames=%d %.1fms\n", hat, size, height, static_cast<int>(r), frames,
                    (steady_seconds() - t0) * 1000.0);
        if (end) {
            hat_still_cam.end(sys, gpu, mdec, spu);
            vex.kdl_hats = before;
            refresh_kdl_hats();
        }
        gpu_link.set_threaded(was_threaded);
    };
    auto refresh_kdl_fmv_overrides = [&]() {
        const bool allow_beta = (cfg.experimental_beta != 0) || kdl_mod_engine.dev_mode();
        const auto mod_vid_dirs = allow_beta ? kdl_mod_engine.video_override_dirs() : std::vector<fs::path>{};
        const bool scan_packs = allow_beta && (cfg.hd_fmv != 0);
        const bool fmv_on = allow_beta && (scan_packs || !mod_vid_dirs.empty());
        fmvplayer::configure(game_dir / "mods" / "fmv", fmv_on, scan_packs);
        fmvplayer::set_extra_dirs(mod_vid_dirs);
    };
    {
        const char *env_dev = std::getenv("PS2_MOD_DEV");
        const bool dev_on = kdl_mod_dev_cli || (cfg.mod_dev_mode != 0) ||
                            (env_dev && (std::strcmp(env_dev, "1") == 0 || std::strcmp(env_dev, "true") == 0));
        kdl_mod_engine.set_dev_mode(dev_on);
        kdl_mod_engine.set_allow_native_plugins(cfg.allow_native_plugins != 0);
        const char *env_mods = std::getenv("PS2_ACTIVE_MODS");
        const std::string mods_spec = (env_mods && *env_mods) ? std::string(env_mods) : cfg.active_mods;
        kdl_mod_engine.set_game_slug("koudelka");
        kdl_mod_engine.automation().set_pictures_supported(true);
        kdl_installed_mods = mod_engine::Engine::scan_installed_mods(game_dir, mods_spec);
        if (cfg.experimental_beta != 0 || dev_on) {
            kdl_mod_engine.load_from_game_dir(game_dir, mods_spec, true);
            refresh_kdl_model_swap();
        }
        refresh_kdl_fmv_overrides();
        kdl_cheat_boot_done = false;
        kdl_cheat_engine.load(game_dir, /*is_ps1=*/true, cfg.active_cheats,
                              (cfg.experimental_beta != 0) && !coop_cfg.enabled);
        if (kdl_cheat_engine.active_cheat_count() > 0) {
            std::fprintf(stderr, "[koudelka][cheats] loaded %zu active cheat(s) (%s) — trophies paused\n",
                         kdl_cheat_engine.active_cheat_count(), kdl_cheat_engine.active_summary().c_str());
        }
        if (dev_on) {
            std::fprintf(stderr, "[koudelka][mods] DEV MODE ACTIVE (auto hot-reload ON | F9 reload | F10 inspector)\n");
        }
        if (kdl_mod_engine.active_mod_count() > 0) {
            std::fprintf(stderr, "[koudelka][mods] loaded %zu mod(s): %zu .pnach patch(es), %zu Lua hook(s), %zu plugin(s)\n",
                         kdl_mod_engine.active_mod_count(), kdl_mod_engine.patch_count(),
                         kdl_mod_engine.script_op_count(), kdl_mod_engine.loaded_plugin_count());
        }
    }

    // Load 4-disc manifest
    std::string err;
    const fs::path disc_files_dir = game_dir / "disc_files";
    if (!sys.cdrom.load_manifest(disc_files_dir.string(), &err)) {
        std::fprintf(stderr, "[koudelka] error loading 4-disc manifest: %s\n", err.c_str());
        return 1;
    }
    sys.cdrom.set_active_disc_immediate(start_disc);
    sys.cdrom.set_fast_loading(!headless && cfg.fast_disc != 0);
    if (cli_fast_load_div > 0) {
        sys.cdrom.set_fast_loading(true);
        sys.cdrom.set_fast_load_divisor(static_cast<std::uint32_t>(cli_fast_load_div));
    }
    gpu.set_disable_dithering(cfg.dedither != 0);
    gpu.visual_preset = std::clamp(cfg.visual_preset, 0, 4);
    gpu.cas_sharpening = (cfg.cas_sharpen != 0);
    gpu.fsr_upscale = (cfg.fsr_upscale != 0);
    gpu.vsync = vex.vsync;
    gpu.hdr_mode = (cfg.experimental_beta != 0) ? std::clamp(vex.hdr_mode, 0, 2) : 0;
    gpu.hdr_peak_nits = psx::hdr::peak_setting(vex.hdr_peak_nits);
    gpu.hdr_paper_white = psx::hdr::paper_setting(vex.hdr_paper_white);
    gpu.fmv_upscale = (cli_fmv_upscale >= 0) ? cli_fmv_upscale : ((cfg.experimental_beta != 0) ? std::clamp(vex.fmv_upscale, 0, 3) : 0);
    gpu.fmv_deblock = std::clamp(vex.fmv_deblock, 0, 100);
    gpu.fmv_sharpness = std::clamp(vex.fmv_sharpness, 0, 100);
    gpu.fmv_split_pos = (gpu.fmv_upscale > 0 && cli_fmv_split_pos > 0) ? std::clamp(cli_fmv_split_pos, 5, 95) : 0;
    gpu.bloom = std::clamp(vex.bloom, 0, 100) / 100.0f;
    gpu.fxaa = vex.fxaa || (cfg.aa_mode != 0);
    gpu.vignette = std::clamp(vex.vignette, 0, 100) / 100.0f;

    // Insert-disc screen with no swap queued (a state saved or loaded on it): put the wanted disc in.
    psx_host::KoudelkaDiscPrompt kdl_disc_prompt;

    // [BETA] Runtime GPU Texture Dumping (tex_dump): same setting, folder and file naming as the PS2 dumper.
    psx_host::TexDumpController tex_dump_ctl;
    const fs::path tex_dump_root = cli_tex_dump_dir.empty() ? (game_dir / "dumps" / "textures") : fs::path(cli_tex_dump_dir);
    auto tex_dump_wanted = [&]() {
        return cli_tex_dump == 1 || (cfg.experimental_beta != 0 && cfg.tex_dump != 0);
    };
    tex_dump_ctl.apply(gpu, tex_dump_wanted(), tex_dump_root);

    // Load PS-X EXE (SLUS_010.51)
    const fs::path exe_path = game_dir / "exe" / "SLUS_010.51";
    if (!sys.load_psx_exe(exe_path.string(), &err)) {
        std::fprintf(stderr, "[koudelka] error loading PS-X EXE: %s\n", err.c_str());
        return 1;
    }

#ifdef PSX_DYNAMIC_GAME_DLL
    if (!no_aot) {
        const fs::path dll_path = game_dll_arg.empty() ? (game_dir / "game.dll") : game_dll_arg;
        std::string dll_err;
        if (!load_psx_game_dll(dll_path, sys, dll_err)) {
            std::fprintf(stderr, "[koudelka] warning: %s (falling back to interpreter)\n", dll_err.c_str());
            no_aot = true;
            aot_dll_mismatch = true;
        }
    }
#elif defined(PSX_HAS_GENERATED)
    if (!no_aot) {
        psx_gen::register_all(sys);
    }
#endif
    sys.aot_enabled = !no_aot;

    std::string startup_toast;
    if (load_state_arg.empty() && !load_slot_arg.empty()) {
        if (load_slot_arg == "auto" || load_slot_arg == "autosave") {
            load_state_arg = (states_dir / "autosave.state").string();
            startup_toast = nocturne::i18n::tr("toast.loaded_auto", "Autosave loaded");
        } else {
            const int s = std::clamp(std::atoi(load_slot_arg.c_str()), 0, 9);
            cfg.save_slot = s;
            load_state_arg = (states_dir / ("slot_" + std::to_string(s) + ".state")).string();
            startup_toast = nocturne::i18n::tr_fmt("toast.loaded_slot", "Slot {0} loaded", {std::to_string(s)});
        }
    }
    if (!load_state_arg.empty()) {
        if (!psx::load_state_file(load_state_arg, sys, gpu, mdec, spu)) {
            startup_toast.clear();
        }
    }

    // 3. Headless execution path (for automated boot/cutscene/save-state verification)
    if (headless) {
        struct InputEvent { int start_frame = 0; int end_frame = 0; std::uint16_t mask = 0; };
        std::vector<InputEvent> script_events;
        if (!input_script_arg.empty()) {
            std::size_t p = 0;
            while (p < input_script_arg.size()) {
                std::size_t c = input_script_arg.find(',', p);
                std::string tok = (c == std::string::npos) ? input_script_arg.substr(p) : input_script_arg.substr(p, c - p);
                const std::size_t c1 = tok.find(':');
                const std::size_t c2 = (c1 != std::string::npos) ? tok.find(':', c1 + 1) : std::string::npos;
                if (c1 != std::string::npos && c2 != std::string::npos) {
                    const int sf = std::atoi(tok.substr(0, c1).c_str());
                    const std::string btn = tok.substr(c1 + 1, c2 - c1 - 1);
                    const int dur = std::max(1, std::atoi(tok.substr(c2 + 1).c_str()));
                    std::uint16_t m = 0;
                    if (btn == "start") m = psx::kPadStart;
                    else if (btn == "select") m = psx::kPadSelect;
                    else if (btn == "cross" || btn == "x") m = psx::kPadCross;
                    else if (btn == "circle" || btn == "o") m = psx::kPadCircle;
                    else if (btn == "square") m = psx::kPadSquare;
                    else if (btn == "triangle") m = psx::kPadTriangle;
                    else if (btn == "up") m = psx::kPadUp;
                    else if (btn == "down") m = psx::kPadDown;
                    else if (btn == "left") m = psx::kPadLeft;
                    else if (btn == "right") m = psx::kPadRight;
                    else if (btn == "l1") m = psx::kPadL1;
                    else if (btn == "r1") m = psx::kPadR1;
                    else if (btn == "l2") m = psx::kPadL2;
                    else if (btn == "r2") m = psx::kPadR2;
                    else if (btn == "l3") m = psx::kPadL3;
                    else if (btn == "r3") m = psx::kPadR3;
                    if (m != 0) script_events.push_back({sf, sf + dur, m});
                }
                if (c == std::string::npos) break;
                p = c + 1;
            }
        }

        double audio_sum_sq = 0.0;
        std::uint64_t audio_samples = 0;
        // --dump-audio: raw 48 kHz stereo PCM of the whole headless run, written as a WAV at the end
        // so SPU changes can be compared by measurement (spectrum, reverb tail) instead of by ear.
        std::vector<std::int16_t> audio_dump;
        spu.set_audio_callback([&](const std::int16_t *lr, std::size_t frames) {
            if (!dump_audio_path.empty()) audio_dump.insert(audio_dump.end(), lr, lr + frames * 2u);
            for (std::size_t i = 0; i < frames * 2u; ++i) {
                const double v = static_cast<double>(lr[i]) / 32768.0;
                audio_sum_sq += v * v;
            }
            audio_samples += frames * 2u;
        });

        auto compute_frame_metrics = [&](int &fw, int &fh, double &non_black_pct, double &mean_luma,
                                         double &mean_r, double &mean_g, double &mean_b, std::uint64_t &hash) {
            std::vector<std::uint32_t> rgba;
            gpu.present_rgba8888(rgba, fw, fh);
            std::uint64_t nb = 0;
            double luma_sum = 0.0, r_sum = 0.0, g_sum = 0.0, b_sum = 0.0;
            std::uint64_t h = 14695981039346656037ull;
            const std::size_t n = rgba.size();
            for (std::size_t i = 0; i < n; ++i) {
                const std::uint32_t px = rgba[i];
                const int r = px & 0xFF;
                const int g = (px >> 8) & 0xFF;
                const int b = (px >> 16) & 0xFF;
                if ((r | g | b) > 4) ++nb;
                r_sum += r; g_sum += g; b_sum += b;
                luma_sum += (0.299 * r + 0.587 * g + 0.114 * b);
                h = (h ^ px) * 1099511628211ull;
            }
            const double inv = (n > 0) ? (1.0 / static_cast<double>(n)) : 0.0;
            non_black_pct = 100.0 * static_cast<double>(nb) * inv;
            mean_luma = luma_sum * inv;
            mean_r = r_sum * inv;
            mean_g = g_sum * inv;
            mean_b = b_sum * inv;
            hash = h;
        };

        // --watch-ram ADDR[:WIDTH],...: print watched RAM values on frame 1 and whenever one changes.
        // Used with scripts/kdl_ram_diff.py candidates to see which byte follows an on-screen event.
        struct RamWatch { std::uint32_t off = 0; int width = 1; std::uint32_t last = 0; };
        std::vector<RamWatch> ram_watch;
        for (std::size_t p = 0; p < watch_ram_arg.size();) {
            std::size_t c = watch_ram_arg.find(',', p);
            if (c == std::string::npos) c = watch_ram_arg.size();
            const std::string tok = watch_ram_arg.substr(p, c - p);
            const std::size_t colon = tok.find(':');
            RamWatch w;
            w.off = static_cast<std::uint32_t>(std::strtoul(tok.substr(0, colon).c_str(), nullptr, 0)) & 0x1FFFFFu;
            if (colon != std::string::npos) w.width = std::atoi(tok.c_str() + colon + 1);
            if (w.width != 2 && w.width != 4) w.width = 1;
            w.off &= ~static_cast<std::uint32_t>(w.width - 1);
            if (w.off + static_cast<std::uint32_t>(w.width) <= psx::kRamSize) ram_watch.push_back(w);
            p = c + 1;
        }
        auto report_ram_watch = [&](int frame, bool force) {
            bool changed = force;
            for (auto &w : ram_watch) {
                std::uint32_t v = 0;
                std::memcpy(&v, sys.mem.ram + w.off, static_cast<std::size_t>(w.width));
                if (v != w.last) changed = true;
                w.last = v;
            }
            if (!changed) return;
            std::printf("[ram f=%4d]", frame);
            for (const auto &w : ram_watch) std::printf(" %08X=%0*X", 0x80000000u | w.off, w.width * 2, w.last);
            std::printf("\n");
            std::fflush(stdout);
        };

        kdl_save_hint::Tracker headless_save_hint;  // logs the save point banner (host/kdl_save_hint.hpp)
        bool headless_examine = false;  // logs the Examine Hint (host/kdl_examine_hint.hpp)
        kdl_item_desc::Finder headless_item_finder;  // logs the highlighted item's description (host/kdl_item_desc.hpp)
        kdl_item_desc::Selection headless_item_sel;
        kdl_subtitles::Tracker headless_subs;  // logs when a subtitle comes and goes, never its words (host/kdl_subtitles.hpp)
        headless_subs.configure(game_dir / "subtitles", nocturne::i18n::active_code());
        // Quick Map (host/kdl_quick_map.hpp): a scripted R3 tap drives it; time is the emulated 60 Hz clock.
        static_assert(kdl_quick_map::kPadUp == psx::kPadUp && kdl_quick_map::kPadDown == psx::kPadDown &&
                      kdl_quick_map::kPadCross == psx::kPadCross && kdl_quick_map::kPadCircle == psx::kPadCircle &&
                      kdl_quick_map::kPadSquare == psx::kPadSquare && kdl_quick_map::kPadTriangle == psx::kPadTriangle &&
                      kdl_quick_map::kPadR3 == psx::kPadR3);
        kdl_quick_map::Tap headless_map_tap;
        kdl_quick_map::Macro headless_map;
        kdl_quick_map::Macro::Step headless_map_step = kdl_quick_map::Macro::Step::Idle;
        // Take From Party (host/kdl_equip_swap.hpp): a scripted confirm press on a greyed item drives it.
        static_assert(kdl_equip_swap::kPadR1 == psx::kPadR1);
        kdl_equip_swap::Macro headless_swap;
        kdl_equip_swap::Macro::Step headless_swap_step = kdl_equip_swap::Macro::Step::Idle;
        std::uint16_t headless_prev_pressed = 0;
        const double t0 = steady_seconds();
        const int target_frames = (max_frames > 0) ? max_frames : 60;
        gpu_link.set_threaded((cli_gpu_thread == 1) || (cfg.experimental_beta != 0 && vex.gpu_thread));
        for (int f = 0; f < target_frames && !sys.cpu.halted; ++f) {
            std::uint16_t pressed = 0;
            for (const auto &ev : script_events) {
                if (f >= ev.start_frame && f < ev.end_frame) pressed |= ev.mask;
            }
            {
                const bool tap = headless_map_tap.update((pressed & psx::kPadR3) != 0, f / 60.0,
                    kdl_quick_map::Tap::ffw_uses_r3(vex.hotkeys.ffw_hold_pad, vex.hotkeys.ffw_toggle_pad));
                pressed |= headless_map.update(sys.mem.ram, psx::kRamSize, tap, psx_state::walking_in_room(sys.mem.ram));
                if (headless_map.step() != headless_map_step) {
                    headless_map_step = headless_map.step();
                    std::fprintf(stderr, "[kdl-quick-map] f=%d step %d state %u\n", f, static_cast<int>(headless_map_step),
                                 sys.mem.ram[kdl_quick_map::kStateOffset]);
                }
            }
            {
                const std::uint16_t confirm = kdl_quick_map::pad_bit(
                    kdl_save_hint::config_button(sys.mem.ram, psx::kRamSize, 2, kdl_save_hint::Face::Cross));
                const bool fresh = (pressed & confirm) != 0 && (headless_prev_pressed & confirm) == 0;
                headless_prev_pressed = pressed;
                const std::uint16_t sw = headless_swap.update(sys.mem.ram, psx::kRamSize, fresh);
                if (headless_swap.busy() || sw) pressed = sw;
                if (headless_swap.step() != headless_swap_step) {
                    headless_swap_step = headless_swap.step();
                    std::fprintf(stderr, "[kdl-equip-swap] f=%d step %d state %u character %u\n", f, static_cast<int>(headless_swap_step),
                                 sys.mem.ram[kdl_equip_swap::kStateOffset], sys.mem.ram[kdl_equip_swap::kCharacterOffset]);
                }
                if (headless_swap.take_done())
                    std::fprintf(stderr, "[kdl-equip-swap] f=%d took %s from %d\n", f, headless_swap.item().c_str(), headless_swap.from());
            }
            sys.hw.pads[0].buttons = static_cast<std::uint16_t>(~pressed);
            if (kdl_mod_engine.active_mod_count() > 0) {
                if (!kdl_mod_boot_done) {
                    kdl_mod_boot_done = true;
                    kdl_mod_engine.on_boot(sys.mem.ram, psx::kRamSize);
                }
                kdl_mod_engine.automation().set_player_pad(psx_mod_pad::read(sys.hw.pads[0]));
                kdl_mod_engine.on_frame(sys.mem.ram, psx::kRamSize);
                psx_mod_pad::apply(kdl_mod_engine, sys.hw.pads[0]);
                if (gpu.model_swap_active() || gpu.hats_active()) gpu_link.set_model_swap_live(kdl_model_swap::live_params(sys));
                gpu_link.set_item_glow(psx_state::walking_in_room(sys.mem.ram) ? kdl_mod_engine.item_glow_strength() : 0.0f,
                                       kdl_mod_engine.item_glow_rgb(), kdl_mod_engine.item_glow_pulse_speed());
            } else {
                gpu_link.set_item_glow_strength(0.0f);
            }
            if (cli_no_battles || (cfg.experimental_beta != 0 && vex.kdl_no_battles)) {
                if (kdl_no_battles::apply(sys.mem.ram, psx::kRamSize)) std::fprintf(stderr, "[kdl-no-battles] f=%d countdown topped up\n", f + 1);
            }
            sys.run_frame();
            if (!ram_watch.empty()) report_ram_watch(f + 1, f == 0);
            if (const kdl_save_hint::Event sh = headless_save_hint.update(sys.mem.ram, psx::kRamSize); sh != kdl_save_hint::Event::None) {
                std::fprintf(stderr, "[kdl-save-hint] f=%d banner %s\n", f + 1, sh == kdl_save_hint::Event::Show ? "up" : "gone");
            }
            if (const bool ex = kdl_examine_hint::examinable(sys.mem.ram, psx::kRamSize); ex != headless_examine) {
                headless_examine = ex;
                std::fprintf(stderr, "[kdl-examine-hint] f=%d %s\n", f + 1, ex ? "on" : "off");
            }
            if (cfg.experimental_beta != 0 && vex.kdl_subtitles) {
                const psx::Cdrom::StreamPosition sp = sys.cdrom.stream_position();
                if (headless_subs.update(sp.iso_path, sp.sector, sp.reading, sp.total_sectors))
                    std::fprintf(stderr, "[kdl-subtitles] f=%d %s +%u: %s\n", f + 1, sp.iso_path ? sp.iso_path->c_str() : "none",
                                 sp.sector, headless_subs.text().empty() ? "off" : "on");
            }
            if (const kdl_item_desc::Selection is = headless_item_finder.update(sys.mem.ram, psx::kRamSize); is != headless_item_sel) {
                headless_item_sel = is;
                const kdl_item_desc::Description d = kdl_item_desc::read(sys.cdrom, is.picture);
                const kdl_item_desc::Layout lf = kdl_item_desc::lay_out(d, 76), lb = kdl_item_desc::lay_out(d, 212);
                std::fprintf(stderr, "[kdl-item-desc] f=%d %s picture %d: %zu words, field %dx%d, battle %dx%d\n", f + 1,
                             is.where == kdl_item_desc::Where::Field ? "field" : is.where == kdl_item_desc::Where::Battle ? "battle" : "none",
                             is.picture, d.words.size(), lf.w, lf.h, lb.w, lb.h);
            }
            if (psx_mod_pad::picture_needs_gpu(kdl_mod_engine, gpu)) {
                gpu_link.sync();
                psx_mod_pad::serve_picture(kdl_mod_engine, gpu);
            }
            if (!hat_still_arg.empty() && photo_cam_at > 0 && f + 1 == photo_cam_at) hat_still_check();
            if (!photo_cam_arg.empty() && photo_cam_at > 0 && f + 1 == photo_cam_at) {
                gpu_link.sync();
                psx_freecam::headless_check(photo_cam_arg, sys, gpu, mdec, spu);
            }
            if (const int put_in = kdl_disc_prompt.on_frame(sys)) {
                std::fprintf(stderr, "[psx-disc] insert-disc screen waiting: put disc %d in\n", put_in);
            }
            if (telemetry_interval > 0 && ((f + 1) % telemetry_interval == 0 || f == 0)) {
                gpu_link.sync();
                int fw = 0, fh = 0;
                double nb = 0.0, luma = 0.0, mr = 0.0, mg = 0.0, mb = 0.0;
                std::uint64_t fhash = 0;
                compute_frame_metrics(fw, fh, nb, luma, mr, mg, mb, fhash);
                const double rms = (audio_samples > 0) ? std::sqrt(audio_sum_sq / static_cast<double>(audio_samples)) : 0.0;
                const double ms = (steady_seconds() - t0) * 1000.0;
                int spu_active = 0;
                for (int vi = 0; vi < psx::Spu::kNumVoices; ++vi) {
                    if (spu.voices[vi].phase != psx::Spu::EnvPhase::Off) ++spu_active;
                }
                std::printf("[telem f=%4d t=%6.0fms] pc=%08X prims=%llu pgxp=%llu/%llu mdec=%llu xa=%llu rms=%.4f spu=%d nb=%5.1f%% luma=%5.1f rgb=(%5.1f,%5.1f,%5.1f) hash=%016llX %dx%d %s\n",
                            f + 1, ms, sys.cpu.pc,
                            static_cast<unsigned long long>(gpu.primitives_drawn),
                            static_cast<unsigned long long>(gpu.pgxp_hits),
                            static_cast<unsigned long long>(gpu.pgxp_hits + gpu.pgxp_misses),
                            static_cast<unsigned long long>(mdec.blocks_decoded),
                            static_cast<unsigned long long>(xa_sectors_total),
                            rms, spu_active, nb, luma, mr, mg, mb, static_cast<unsigned long long>(fhash), fw, fh,
                            gpu.is_hw_renderer_active() ? "D3D11" : "SW");
                audio_sum_sq = 0.0;
                audio_samples = 0;
                std::fflush(stdout);
            }
        }
        gpu_link.sync();
        if (gpu_link.threaded()) {
            std::fprintf(stderr, "[koudelka-headless] GPU thread: on, %llu waits, %.1f ms waiting\n",
                         static_cast<unsigned long long>(gpu_link.sync_waits()), gpu_link.sync_wait_ms());
        }
        gpu_link.set_threaded(false);
        if (!hat_still_arg.empty() && photo_cam_at <= 0) hat_still_check();
        if (!photo_cam_arg.empty() && photo_cam_at <= 0) psx_freecam::headless_check(photo_cam_arg, sys, gpu, mdec, spu);
        std::vector<std::uint32_t> frame_rgba;
        int fw = 0, fh = 0;
        gpu.present_rgba8888(frame_rgba, fw, fh);

        if (!dump_frame_path.empty() && fw > 0 && fh > 0) {
            screenshot::write_png(dump_frame_path, frame_rgba.data(),
                                  static_cast<std::uint32_t>(fw), static_cast<std::uint32_t>(fh));
        }
        if (!save_state_arg.empty()) {
            psx::save_state_file(save_state_arg, sys, gpu, mdec, spu);
        }
        // --dump-ram: raw 2 MB main RAM at the end of the headless run, for scripts/kdl_ram_diff.py
        // (finding game flags by comparing save states). Meant for %TEMP%, deleted by the script.
        if (!dump_ram_path.empty()) {
            std::FILE *rf = std::fopen(dump_ram_path.c_str(), "wb");
            const bool ok = rf && std::fwrite(sys.mem.ram, 1, psx::kRamSize, rf) == psx::kRamSize;
            if (rf) std::fclose(rf);
            if (!ok) std::fprintf(stderr, "[koudelka-headless] --dump-ram failed: %s\n", dump_ram_path.c_str());
        }
        if (!dump_audio_path.empty()) {
            std::FILE *wf = std::fopen(dump_audio_path.c_str(), "wb");
            if (wf) {
                const std::uint32_t data_bytes = static_cast<std::uint32_t>(audio_dump.size() * sizeof(std::int16_t));
                const std::uint32_t rate = psx::Spu::kOutputRate;
                auto put32 = [&](std::uint32_t v) { std::fwrite(&v, 4, 1, wf); };
                auto put16 = [&](std::uint16_t v) { std::fwrite(&v, 2, 1, wf); };
                std::fwrite("RIFF", 1, 4, wf); put32(36u + data_bytes);
                std::fwrite("WAVEfmt ", 1, 8, wf); put32(16u); put16(1u); put16(2u);
                put32(rate); put32(rate * 4u); put16(4u); put16(16u);
                std::fwrite("data", 1, 4, wf); put32(data_bytes);
                std::fwrite(audio_dump.data(), 1, data_bytes, wf);
                std::fclose(wf);
                std::printf("[koudelka-headless] audio: %zu frames -> %s\n", audio_dump.size() / 2u, dump_audio_path.c_str());
            } else {
                std::fprintf(stderr, "[koudelka-headless] could not write audio dump %s\n", dump_audio_path.c_str());
            }
        }
        const double total_ms = (steady_seconds() - t0) * 1000.0;
        std::printf("[koudelka-headless] ran %llu frames in %.1f ms (%.1f fps) (pc=0x%08X ra=0x%08X sp=0x%08X aot=%llu interp=%llu gpu_prims=%llu mask_set=%llu mask_check=%llu spu_rev=%llu/%d pgxp=%llu/%llu rnd=%s vram_uploads=%llu mdec_blks=%llu xa=%llu disc=%d frame=%dx%d)\n",
                    static_cast<unsigned long long>(sys.frame_count), total_ms,
                    total_ms > 0.1 ? (1000.0 * sys.frame_count / total_ms) : 0.0,
                    sys.cpu.pc, sys.cpu.r[31], sys.cpu.r[29],
                    static_cast<unsigned long long>(sys.aot_hits),
                    static_cast<unsigned long long>(sys.interp_fallbacks),
                    static_cast<unsigned long long>(gpu.primitives_drawn),
                    static_cast<unsigned long long>(gpu.mask_set_draws),
                    static_cast<unsigned long long>(gpu.mask_check_draws),
                    static_cast<unsigned long long>(spu.reverb_steps), spu.reverb_peak,
                    static_cast<unsigned long long>(gpu.pgxp_hits),
                    static_cast<unsigned long long>(gpu.pgxp_hits + gpu.pgxp_misses),
                    gpu.is_hw_renderer_active() ? "D3D11" : "SW",
                    static_cast<unsigned long long>(gpu.vram_uploads),
                    static_cast<unsigned long long>(mdec.blocks_decoded),
                    static_cast<unsigned long long>(xa_sectors_total),
                    sys.cdrom.active_disc(), fw, fh);
        if (tex_dump_ctl.active()) {
            tex_dump_ctl.wait_idle();
            const auto ts = tex_dump_ctl.stats();
            std::printf("[koudelka-headless] texdump: %llu PNGs written, %llu unique queued, %llu textured draws, %llu straddles, %llu render-target skips, %llu dropped -> %s\n",
                        static_cast<unsigned long long>(ts.written), static_cast<unsigned long long>(ts.queued),
                        static_cast<unsigned long long>(ts.draws), static_cast<unsigned long long>(ts.straddles),
                        static_cast<unsigned long long>(ts.skipped_rt), static_cast<unsigned long long>(ts.dropped),
                        tex_dump_root.string().c_str());
        }
        const std::uint64_t total_pgxp = gpu.pgxp_hits + gpu.pgxp_misses;
        if (gpu.pgxp_enabled && mdec.blocks_decoded == 0 && total_pgxp >= 200u) {
            const double hit_pct = 100.0 * static_cast<double>(gpu.pgxp_hits) / static_cast<double>(total_pgxp);
            if (hit_pct < 95.0) {
                std::fprintf(stderr, "[PGXP-WARN] low 3D PGXP hit rate: %.1f%% (%llu/%llu) — check interpreter/memory/recomp PGXP propagation!\n",
                             hit_pct, static_cast<unsigned long long>(gpu.pgxp_hits), static_cast<unsigned long long>(total_pgxp));
            }
        }
        std::fflush(stdout);
        return 0;
    }

    // 4. Interactive Windowed / Fullscreen SDL2 + SoundPipe initialization
#ifdef _WIN32
    struct WinTimerPeriodGuard {
        WinTimerPeriodGuard() {
            timeBeginPeriod(1);
            using SetProcInfoFn = BOOL(WINAPI *)(HANDLE, int, LPVOID, DWORD);
            if (HMODULE k32 = GetModuleHandleW(L"kernel32.dll")) {
                if (auto fn = reinterpret_cast<SetProcInfoFn>(GetProcAddress(k32, "SetProcessInformation"))) {
                    struct { ULONG Version; ULONG ControlMask; ULONG StateMask; } pts{1u, 1u, 0u};
                    fn(GetCurrentProcess(), 4 /*ProcessPowerThrottling*/, &pts, sizeof(pts));
                }
            }
        }
        ~WinTimerPeriodGuard() { timeEndPeriod(1); }
    } timer_period_guard;
#endif
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "[koudelka] SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, cfg.sharp_2d <= 0 ? "linear" : "nearest");

    std::uint32_t win_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
    if (cfg.fullscreen) win_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

    SDL_Window *window = SDL_CreateWindow(
        "Koudelka (1898 Prequel) — Disc 1/4",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        960, 720, win_flags);
    if (!window) {
        std::fprintf(stderr, "[koudelka] SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    bool direct_d3d11 = false;
    void *direct_hwnd = nullptr;  // kept so a lost D3D11 device can get its swap chain back
#ifdef _WIN32
    {
        SDL_SysWMinfo wmi{};
        SDL_VERSION(&wmi.version);
        if (SDL_GetWindowWMInfo(window, &wmi) && wmi.subsystem == SDL_SYSWM_WINDOWS) {
            int init_w = 960, init_h = 720;
            SDL_GetWindowSizeInPixels(window, &init_w, &init_h);
            direct_hwnd = wmi.info.win.window;
            direct_d3d11 = gpu.init_direct_present(wmi.info.win.window, std::max(1, init_w), std::max(1, init_h));
            if (direct_d3d11) {
                std::fprintf(stderr, "[koudelka] D3D11 DXGI Flip-Model direct present active (zero CPU readback)\n");
            }
        }
    }
#endif
    SDL_Renderer *renderer = nullptr;
    if (!direct_d3d11) {
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
        if (!renderer) {
            renderer = SDL_CreateRenderer(window, -1, 0);
        }
    }

    // Audio time-stretcher pipe (48,000 Hz stereo)
    ps2sound::PipeConfig pcfg;
    pcfg.stretch = (cfg.audio_stretch != 0);
    ps2sound::SoundPipe sound_pipe(pcfg);
    sound_pipe.set_volume(std::clamp(cfg.master_volume, 0, cfg.volume_boost ? 200 : 100) / 100.0f);
    sound_pipe.set_muted(cfg.mute != 0);
    sound_pipe.set_stretch_enabled(cfg.audio_stretch != 0);
    ui_chimes::ChimeMixer kdl_chimes;
    kdl_chimes.set_volume(cfg.chime_volume);

    bool suppress_catchup_audio = false;
    bool turbo_audio_active = false;
    spu.set_audio_callback([&](const std::int16_t *lr, std::size_t frames) {
        if (suppress_catchup_audio) return;
        // During Fast-Forward (Turbo), cap audio queue smoothly around ~95 ms instead of overflowing into dropped samples.
        if (turbo_audio_active && sound_pipe.queued_ms() > 95.0) return;
        sound_pipe.push(lr, frames, steady_seconds());
    });

    struct PsxAudioCbCtx {
        ps2sound::SoundPipe *pipe;
        ui_chimes::ChimeMixer *chimes;
    } audio_cb_ctx{&sound_pipe, &kdl_chimes};

    SDL_AudioSpec want = {}, have = {};
    auto open_psx_audio = [&](bool low_lat) -> SDL_AudioDeviceID {
        want = {};
        want.freq = ps2sound::kRate;
        want.format = AUDIO_S16LSB;
        want.channels = 2;
        want.samples = low_lat ? 256 : 1024;
        want.userdata = &audio_cb_ctx;
        want.callback = [](void *ud, Uint8 *stream, int len) {
            auto *ctx = static_cast<PsxAudioCbCtx *>(ud);
            auto *pcm = reinterpret_cast<std::int16_t *>(stream);
            const std::size_t frames = static_cast<std::size_t>(len) / (2 * sizeof(std::int16_t));
            ctx->pipe->render(pcm, frames, steady_seconds());
            ctx->chimes->mix(pcm, frames);
        };
        SDL_AudioDeviceID dev = SDL_OpenAudioDevice(
            cfg.audio_device.empty() ? nullptr : cfg.audio_device.c_str(),
            0, &want, &have, 0);
        if (dev != 0) SDL_PauseAudioDevice(dev, 0);
        return dev;
    };
    SDL_AudioDeviceID audio_dev = open_psx_audio(cfg.experimental_beta != 0 && cfg.low_latency != 0);
    auto reopen_psx_audio = [&](bool low_lat) {
        if (audio_dev != 0) {
            SDL_CloseAudioDevice(audio_dev);
            audio_dev = 0;
        }
        sound_pipe.flush();
        audio_dev = open_psx_audio(low_lat);
    };

    SDL_GameController *controller = nullptr;
    // Rewind (host/psx_rewind.hpp): a point every 30 frames while a rewind key is bound; holding it steps back.
    psx_rewind::Ring rewind_ring;
    SDL_Scancode rewind_kb_scancode = SDL_SCANCODE_UNKNOWN;
    bool rewind_was_held = false;
    bool rewind_refresh = false;  // one silent frame after a step back so the picture shows the restored point
    double rewind_next_pop = 0.0;
    std::uint64_t rewind_last_frame = 0;
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (SDL_IsGameController(i)) {
            controller = SDL_GameControllerOpen(i);
            if (controller) break;
        }
    }

    SDL_Texture *tex = nullptr;
    int tex_w = 0, tex_h = 0;
    bool tex_filter_dirty = false;
    std::vector<std::uint32_t> frame_rgba;

    SDL_Texture *ui_tex = nullptr;
    int ui_tex_w = 0, ui_tex_h = 0;
    std::vector<std::uint32_t> ui_rgba;

    // Compact top-strip HUD/toast texture (avoids clearing & uploading a full-screen 3-7 MB RGBA buffer every frame)
    constexpr int kHudStripH = 48;
    SDL_Texture *hud_tex = nullptr;
    int hud_tex_w = 0;
    std::vector<std::uint32_t> hud_rgba;
    struct HudCacheKey {
        int uw = 0;
        bool show_hud = false;
        bool turbo = false;
        int turbo_mul = 0;
        int disc = 0;
        int scale = 0;
        int fps_tenths = -1;
        std::string toast;
        std::string coop_diag;
        bool operator==(const HudCacheKey &o) const = default;
    } last_hud_key;
    double last_hud_fps_t = -1.0;
    int hud_fps_tenths = 600;
    struct FullUiCacheState {
        int uw = 0;
        int uh = 0;
        bool menu_open = false;
        bool trophy_toast = false;
        std::uint64_t trophy_toast_key = 0;
        bool show_photo_bar = false;
        int photo_free_cam = 0;
        bool show_mod_hud = false;
        std::uint64_t mod_hud_hash = 0;
        bool show_mod_dev = false;
        bool show_coop_ov = false;
        bool show_debug_full = false;
        bool toast_active = false;
        std::string toast_msg;
        bool save_prompt = false;
        bool swap_prompt = false;
        bool examine_prompt = false;
        bool subtitle = false;
        int item_desc = 0;  // (where << 16) | picture of the item description drawn, 0 = none
        double last_draw_t = -1.0;
        bool force_dirty = true;
    } full_ui_cache;
    auto hash_mod_hud_state = [](const mod_engine::Engine &eng) -> std::uint64_t {
        std::uint64_t h = 14695981039346656037ull;
        auto mix_bytes = [&](const void *p, std::size_t n) {
            const auto *b = static_cast<const std::uint8_t *>(p);
            for (std::size_t i = 0; i < n; ++i) {
                h ^= b[i];
                h *= 1099511628211ull;
            }
        };
        auto mix_str = [&](const std::string &s) {
            const std::size_t sz = s.size();
            mix_bytes(&sz, sizeof(sz));
            if (sz > 0) mix_bytes(s.data(), sz);
        };
        for (const auto &w : eng.hud_widgets()) {
            mix_str(w.id);
            mix_str(w.label);
            mix_str(w.value);
            mix_bytes(&w.color_rgb, sizeof(w.color_rgb));
        }
        for (const auto &c : eng.canvas_cmds()) {
            mix_bytes(&c.kind, sizeof(c.kind));
            mix_bytes(&c.x, sizeof(c.x));
            mix_bytes(&c.y, sizeof(c.y));
            mix_bytes(&c.w, sizeof(c.w));
            mix_bytes(&c.h, sizeof(c.h));
            mix_bytes(&c.ratio, sizeof(c.ratio));
            mix_bytes(&c.font_size, sizeof(c.font_size));
            mix_bytes(&c.color_rgb, sizeof(c.color_rgb));
            mix_bytes(&c.bg_rgb, sizeof(c.bg_rgb));
            mix_bytes(&c.alpha, sizeof(c.alpha));
            mix_str(c.text);
        }
        return h;
    };

    bool running = true;
    int menu_exit_code = 0;
    bool menu_open = false;
    quickmenu::Menu qm;
    qm.set_profile(quickmenu::ConsoleProfile::ps1);
    qm.set_saved_position(cfg.menu_pos_x, cfg.menu_pos_y);
    quickmenu::Picture qm_pic;
    std::vector<achievements::Entry> qm_ach_entries;
    std::array<ps2::SaveSlotInfo, 10> qm_slots{};
    bool qm_slots_dirty = true;
    int capturing_key_row = -1;
    int mod_settings_idx = -1;
    bool turbo_toggle = false;
    bool prev_combo = false;
    std::string toast_msg;
    double toast_until = 0.0;
    kdl_save_hint::Tracker kdl_save_tracker;  // [BETA] Save Point Hint (host/kdl_save_hint.hpp)
    kdl_save_hint::Prompt kdl_save_prompt;
    // [BETA] Item Descriptions (host/kdl_item_desc.hpp): the highlighted item and its description from the disc.
    kdl_item_desc::Finder kdl_item_finder;
    kdl_item_desc::Selection kdl_item_sel;
    kdl_item_desc::Description kdl_item_text;
    int kdl_item_text_pic = 0;   // picture index kdl_item_text came from (0 = none read yet)
    int kdl_item_text_disc = 0;  // and the disc it was read from
    bool kdl_item_desc_on = false;
    // [BETA] Subtitles (host/kdl_subtitles.hpp): the player's own .srt files for cutscenes and movies.
    const fs::path kdl_subs_dir = game_dir / "subtitles";
    kdl_subtitles::Tracker kdl_subs;
    kdl_subs.configure(kdl_subs_dir, nocturne::i18n::active_code());
    bool kdl_save_prompt_on = false;
    kdl_save_hint::Prompt kdl_examine_prompt;  // [BETA] Examine Hint (host/kdl_examine_hint.hpp)
    // [BETA] No Random Battles (host/kdl_no_battles.hpp). Off in co-op: a RAM write on one side only would split the game.
    const auto kdl_no_battles_on = [&]() { return cfg.experimental_beta != 0 && vex.kdl_no_battles && !coop_session.active(); };
    bool kdl_examine_prompt_on = false;
    // [BETA] Quick Map (host/kdl_quick_map.hpp): an R3 tap while walking opens the game's map, another closes it.
    kdl_quick_map::Tap kdl_map_tap;
    kdl_quick_map::Macro kdl_map;
    bool kdl_map_tap_pending = false;
    bool kdl_map_pressed = false;  // the macro pressed something last step, so the next step starts from the player's pad
    // [BETA] Take From Party (host/kdl_equip_swap.hpp): in Equip, confirm on another character's item takes it.
    kdl_equip_swap::Macro kdl_take;
    kdl_equip_swap::Finder kdl_take_finder;  // for the hint; the macro keeps its own
    bool kdl_take_pressed = false;
    bool kdl_take_confirm_down = false;
    kdl_save_hint::Prompt kdl_take_prompt;
    bool kdl_take_prompt_on = false;

    // RetroAchievements' list for Koudelka and its popups (casual only, [BETA], off in co-op). The link is made on the
    // first frame; rules: .agents/rules/retroachievements-compliance.md.
    achievements::Manager kdl_list(achievements::CatalogGame::Koudelka);
    std::unique_ptr<nocturne::ra::EngineLink> kdl_ra;
    int kdl_ra_disc = -1;
    achievements::ToastPicture kdl_toast_pic;
    std::uint64_t kdl_toast_version = 0;
    double kdl_toast_last = -1.0;
    fs::path kdl_root = game_dir;
    if (kdl_root.filename() == "koudelka" && kdl_root.parent_path().filename() == "games") {
        kdl_root = kdl_root.parent_path().parent_path();
    }
    cards::Collection kdl_cards;
    kdl_cards.load(cards::Collection::default_path_for_root(kdl_root));
    std::uint64_t kdl_prev_total_exp = 0;
    bool kdl_exp_seeded = false;
    std::uint32_t kdl_room_stay_id = 0xFFFFFFFFu;
    int kdl_room_stay_ticks = 0;

    if (coop_cfg.enabled) {
        coop::SessionHooks hooks;
        hooks.save_state_mem = [&](std::vector<std::uint8_t> &out) {
            return psx::save_state_to_memory(out, sys, gpu, mdec, spu);
        };
        hooks.load_state_mem = [&](const std::uint8_t *data, std::size_t size) {
            return psx::load_state_from_memory(data, size, sys, gpu, mdec, spu);
        };
        hooks.compute_ram_hash = [&]() -> std::uint64_t {
            // Hash canonical semantic Koudelka gameplay state (immune to 1-cycle MDEC/DMA/SPU
            // phase jitter after checkpoint loads, while instantly catching any real overlay,
            // battle/field, room, turn, HP/MP/EXP/Level desync!).
            auto rd32 = [&](std::uint32_t off) -> std::uint32_t {
                std::uint32_t v = 0;
                if (off + 4u <= psx::kRamSize) std::memcpy(&v, sys.mem.ram + off, 4);
                return v;
            };
            const std::uint32_t gm_va = rd32(0x0AF470u);
            const std::uint32_t gm_off = (gm_va >= 0x80000000u && gm_va < 0x80200000u - 0x400u)
                                             ? (gm_va - 0x80000000u)
                                             : 0u;
            const psx_state::PartySnapshot snap = psx_state::inspect_ram(sys.mem.ram);
            std::uint32_t words[28]{};
            words[0] = rd32(0x0B6DF0u); // ovl_id (4=Menu/PostBattle, 5=Field/Battle, 6/7=FMV)
            words[1] = (words[0] == 5u) ? rd32(0x0D5DACu) : 0u; // sub_ovl (9=Battle, 10=Field)
            words[2] = rd32(0x0B4D5Cu); // active_char (0..2)
            words[3] = gm_off ? rd32(gm_off + 0x36Cu) : 0u; // battle_flag
            words[4] = gm_off ? rd32(gm_off + 0x378u) : 0u; // scene_mode
            words[5] = (gm_off && rd32(gm_off + 0x358u) >= 0x80000000u) ? 1u : 0u; // lvlup open
            words[6] = snap.valid ? snap.room_id : 0u;
            words[7] = snap.valid ? static_cast<std::uint32_t>(snap.joined_count) : 0u;
            for (int i = 0; i < 3; ++i) {
                const int b = 8 + i * 6;
                words[b + 0] = snap.valid ? static_cast<std::uint32_t>(snap.level[i]) : 0u;
                words[b + 1] = snap.valid ? snap.exp[i] : 0u;
                words[b + 2] = snap.valid ? snap.hp_cur[i] : 0u;
                words[b + 3] = snap.valid ? snap.hp_max[i] : 0u;
                words[b + 4] = snap.valid ? snap.mp_cur[i] : 0u;
                words[b + 5] = snap.valid ? snap.mp_max[i] : 0u;
            }
            return coop::fnv1a_64(reinterpret_cast<const std::uint8_t *>(words), sizeof(words));
        };
        hooks.read_ram_u32 = [&](std::uint32_t addr) -> std::uint32_t {
            if (addr + 4u > psx::kRamSize) return 0u;
            std::uint32_t v = 0;
            std::memcpy(&v, sys.mem.ram + addr, 4);
            return v;
        };
        hooks.on_memcard_mirrored = [&](const std::string &mc_path) {
            sys.hw.memcards[0].load(mc_path);
        };
        coop_session.set_local_mod_manifest(kdl_mod_engine.coop_gameplay_hash(), kdl_mod_engine.coop_gameplay_summary());
        coop_session.start(coop_cfg, game_dir.string(), std::move(hooks));
        if (!active_card_path.empty()) coop_session.set_memcard_path(active_card_path.string());
        coop_session.set_debug_telemetry(cfg.perf_hud != 0);
    }

    fs::file_time_type keys_mtime{};
    bool has_keys_mtime = false;
    auto record_keys_mtime = [&]() {
        std::error_code ec;
        const auto mt = fs::last_write_time(keys_path, ec);
        if (!ec) {
            keys_mtime = mt;
            has_keys_mtime = true;
        }
    };
    record_keys_mtime();

    PsxSlotPreview slot_preview;
    auto invalidate_slot_preview = [&]() {
        slot_preview.loaded_slot = -1;
    };
    [[maybe_unused]] auto ensure_slot_preview = [&]() {
        if (slot_preview.loaded_slot != cfg.save_slot) {
            slot_preview = load_psx_slot_preview(states_dir, cfg.save_slot);
        }
    };

    debug_hud::Snapshot kdl_frozen_debug_snap;
    debug_hud::FrameTimeHistory kdl_frozen_debug_hist;
    debug_hud::FullHudCache kdl_debug_hud_cache;  // F10 Full HUD card backgrounds, reused between redraws
    bool kdl_frozen_debug_valid = false;

    // Hats changed while the F1 menu has the game paused: draw the frozen moment again with them. The game is put back to
    // that moment before it goes on, and before any other menu command runs.
    psx_freecam::FreeCam kdl_hat_still;
    auto hat_still_stop = [&]() {
        if (!kdl_hat_still.active()) return;
        gpu_link.set_threaded(false);
        kdl_hat_still.end(sys, gpu, mdec, spu);
    };
    auto hat_still_show = [&]() {
        gpu_link.set_threaded(false);  // it reads the GPU between frames
        if (kdl_hat_still.begin_still(sys, gpu, mdec, spu) != psx_freecam::Refusal::none) return;  // a movie: no hats in it
        suppress_catchup_audio = true;
        kdl_hat_still.redraw_still(sys, gpu, mdec, spu);
        suppress_catchup_audio = false;
    };

    auto set_menu_open = [&](bool open) {
        hat_still_stop();
        const bool was_open = menu_open;
        menu_open = open;
        capturing_key_row = -1;
        if (open) {
            qm.open();
            qm.set_key_rows(kPsxControlsRowCount - 1);
            qm.set_mod_rows(static_cast<int>(kdl_installed_mods.size()));
            qm_slots_dirty = true;
            invalidate_slot_preview();
            if (!was_open) kdl_chimes.trigger(ui_chimes::Kind::MenuOpen);
        } else {
            qm.close();
            kdl_frozen_debug_valid = false;
            if (was_open) kdl_chimes.trigger(ui_chimes::Kind::MenuClose);
        }
        sound_pipe.set_paused(menu_open && !coop_session.active());
    };

    auto show_toast = [&](const std::string &msg) {
        toast_msg = msg;
        toast_until = steady_seconds() + 2.8;
        full_ui_cache.force_dirty = true;
    };
    // A prompt's button for the game's face button `f`: the icon of the controller in use, or a key cap with the
    // player's key for it, or its PlayStation name. With the Modern pad layout the game's Circle and Cross trade places
    // on the controller (psx_host_ui.cpp); keys never swap.
    auto kdl_prompt_button = [&](kdl_save_hint::Face f, kdl_save_hint::Prompt &np) {
        namespace pr = nocturne::prompts;
        namespace glyph = ui_draw::glyph;
        const pr::Look look = pr::look();
        using Face = kdl_save_hint::Face;
        if (look.kind == pr::Look::Pad) {
            glyph::Button b = glyph::Button::B;
            switch (f) {
            case Face::Circle: b = vex.kdl_pad_modern ? glyph::Button::A : glyph::Button::B; break;
            case Face::Cross: b = vex.kdl_pad_modern ? glyph::Button::B : glyph::Button::A; break;
            case Face::Square: b = glyph::Button::X; break;
            case Face::Triangle: b = glyph::Button::Y; break;
            }
            const std::string ic = pr::icon(look.family, b);  // Nintendo by position is handled in there
            np.pad = glyph::at(ic, 0, np.family, np.button);
        }
        static constexpr int kAction[4] = {keymap::Cross, keymap::Circle, keymap::Square, keymap::Triangle};
        static constexpr const char *kWord[4] = {"{cross}", "{circle}", "{square}", "{triangle}"};
        const auto &keys = cfg.inputs[kAction[static_cast<int>(f)]];
        if (!np.pad && !keys.empty()) np.key = keymap::input_name(keys.front());
        np.word = pr::words(kWord[static_cast<int>(f)]);
    };
    if (aot_dll_mismatch) {
        toast_msg = nocturne::i18n::tr("toast.dll_outdated", "Koudelka's game.dll is out of date, so the game runs slowly. Run the Updater to rebuild it.");
        toast_until = steady_seconds() + 10.0;
    } else if (mc_locked_busy) {
        toast_msg = nocturne::i18n::tr("mc.alert.locked_busy",
            "Memory Card in use by another window — Slot 1 disabled this run");
        toast_until = steady_seconds() + 7.0;
    } else if (mc_fallback_fresh) {
        toast_msg = nocturne::i18n::tr("mc.alert.ps1_fallback_fresh",
            "PS1 Memory Card could not be opened. The original is left as it is; this run saves to memcard.fresh.mcr");
        toast_until = steady_seconds() + 7.0;
    } else if (mc_corrupt_backed_up) {
        toast_msg = nocturne::i18n::tr("mc.alert.ps1_corrupt_backup",
            "PS1 Memory Card unreadable — backed up to backups/memcard_corrupt_*.mcr");
        toast_until = steady_seconds() + 7.0;
    } else if (mc2_locked_busy) {
        toast_msg = nocturne::i18n::tr("mc.alert.slot2.locked_busy",
            "Memory Card 2 is in use by another window, so Slot 2 is empty this run");
        toast_until = steady_seconds() + 7.0;
    } else if (mc2_fallback_fresh) {
        toast_msg = nocturne::i18n::tr("mc.alert.slot2.fallback_fresh",
            "Memory Card 2 can't be read. It is left as it is, and this run saves to a fresh card beside it");
        toast_until = steady_seconds() + 7.0;
    } else if (mc2_corrupt_backed_up) {
        toast_msg = nocturne::i18n::tr("mc.alert.slot2.ps1_corrupt_backup",
            "Memory Card 2 was unreadable. A copy went to backups/memcard2_corrupt_*.mcr and a blank card is in Slot 2");
        toast_until = steady_seconds() + 7.0;
    } else if (!startup_toast.empty()) {
        show_toast(startup_toast);
    } else if (const std::string ms_hint = kdl_model_swap_missing_hint(); !ms_hint.empty()) {
        toast_msg = ms_hint;
        toast_until = steady_seconds() + 6.0;
    } else {
        std::string boot_banner = "Koudelka";
        if (cfg.experimental_beta != 0 && vex.pgxp) boot_banner += "  •  PGXP";
        if (fmvplayer::is_enabled() && fmvplayer::stats().indexed_videos > 0) boot_banner += "  •  HD FMV";
        if (kdl_mod_engine.active_mod_count() > 0) {
            boot_banner += "  •  " + nocturne::i18n::tr_fmt("toast.boot_mods", "Mods ({0})", {std::to_string(kdl_mod_engine.active_mod_count())});
        }
        if (kdl_cheat_engine.active_cheat_count() > 0) {
            boot_banner += "  •  " + nocturne::i18n::tr_fmt("toast.boot_cheats", "Cheats ({0}), achievements paused", {std::to_string(kdl_cheat_engine.active_cheat_count())});
        }
        boot_banner += "  •  " + nocturne::i18n::tr("toast.boot_menu", "F1 = Menu");
        show_toast(boot_banner);
    }

    auto slot_path = [&](int slot) -> std::string {
        return (states_dir / ("slot_" + std::to_string(std::clamp(slot, 0, 9)) + ".state")).string();
    };

    // Every quick load keeps the game as it was in memory first, so Undo Last Load (F1) can put it back. The state is
    // only kept once the load worked; a failed load leaves the earlier one.
    std::vector<std::uint8_t> load_undo_state;
    auto load_with_undo = [&](const std::string &path) -> bool {
        std::vector<std::uint8_t> before;
        const bool have_before = psx::save_state_to_memory(before, sys, gpu, mdec, spu);
        if (!psx::load_state_file(path, sys, gpu, mdec, spu)) return false;
        if (have_before) load_undo_state = std::move(before);
        return true;
    };

    // What a quick load says when it does not load: an empty slot, or a file that could not be used. In the second case
    // psx::load_state_file has already put the game back as it was.
    auto slot_load_failed_text = [&](int slot) -> std::string {
        const std::string n = std::to_string(std::clamp(slot, 0, 9));
        std::error_code ec;
        if (fs::exists(fs::path(slot_path(slot)), ec)) {
            return nocturne::i18n::tr_fmt("qm.ps1.state_load_failed",
                                          "Could not load Slot {0}. The game goes on where it was.", {n});
        }
        return nocturne::i18n::tr_fmt("qm.ps1.state_slot_empty", "Slot {0} is Empty", {n});
    };

    auto persist_keys = [&]() {
        write_text_file(keys_path, keys_text);
        record_keys_mtime();
    };

    auto reload_keys_if_modified = [&]() {
        std::error_code ec;
        const auto mt = fs::last_write_time(keys_path, ec);
        if (ec || (has_keys_mtime && mt == keys_mtime)) return;
        const std::string fresh_text = read_text_file(keys_path);
        if (fresh_text.empty()) return;

        keymap::Config fresh = keymap::defaults();
        std::vector<std::string> reload_problems;
        keymap::parse(fresh_text, fresh, reload_problems);
        keys_text = fresh_text;
        cfg = fresh;
        parse_psx_video_extras(keys_text, cfg, vex);
        keys_mtime = mt;
        has_keys_mtime = true;

        const bool beta_on = (cfg.experimental_beta != 0);
        nocturne::prompts::configure(cfg.button_icons, beta_on);
        nocturne::prompts::set_bindings(vex.hotkeys);
        gpu.set_hw_renderer(vex.hw_renderer);
        gpu.set_pgxp_enabled((cli_pgxp == 1) ? true : (beta_on && vex.pgxp));
        gpu.seam_fill_enabled = (cli_seam_fill == 1) || (beta_on && vex.seam_fill);
        gpu.backdrop_upscale_enabled = (cli_bg_upscale == 1) || (beta_on && vex.bg_upscale);
        sys.set_cpu_clock_mul((cli_cpu_clock >= 0) ? cpu_mul_from_idx(cli_cpu_clock) : (beta_on ? cpu_mul_from_idx(vex.kdl_cpu_clock) : 1u));
        refresh_kdl_hats(true);
        gpu.set_filter_3d(vex.filter_3d);
    gpu.set_anisotropy(cfg.anisotropy);
        gpu.set_disable_dithering(cfg.dedither != 0);
        gpu.visual_preset = std::clamp(cfg.visual_preset, 0, 4);
        gpu.cas_sharpening = (cfg.cas_sharpen != 0);
        gpu.fsr_upscale = (cfg.fsr_upscale != 0);
        gpu.vsync = vex.vsync;
        gpu.hdr_mode = beta_on ? std::clamp(vex.hdr_mode, 0, 2) : 0;
        gpu.hdr_peak_nits = psx::hdr::peak_setting(vex.hdr_peak_nits);
        gpu.hdr_paper_white = psx::hdr::paper_setting(vex.hdr_paper_white);
        gpu.fmv_upscale = beta_on ? std::clamp(vex.fmv_upscale, 0, 3) : 0;
        gpu.fmv_deblock = std::clamp(vex.fmv_deblock, 0, 100);
        gpu.fmv_sharpness = std::clamp(vex.fmv_sharpness, 0, 100);
        if (!beta_on || gpu.fmv_upscale == 0) gpu.fmv_split_pos = 0;
        if (!beta_on) turbo_toggle = false;
        tex_dump_ctl.apply(gpu, tex_dump_wanted(), tex_dump_root);
        gpu.bloom = std::clamp(vex.bloom, 0, 100) / 100.0f;
        gpu.fxaa = vex.fxaa || (cfg.aa_mode != 0);
        gpu.vignette = std::clamp(vex.vignette, 0, 100) / 100.0f;
        sys.cdrom.set_fast_loading(cfg.fast_disc != 0);
        if (vex.scale >= 1 && vex.scale <= 8 && vex.scale != gpu.scale) {
            gpu.set_scale(vex.scale);
        }
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, cfg.sharp_2d <= 0 ? "linear" : "nearest");
        tex_filter_dirty = true;
        sound_pipe.set_volume(std::clamp(cfg.master_volume, 0, cfg.volume_boost ? 200 : 100) / 100.0f);
        sound_pipe.set_muted(cfg.mute != 0);
        sound_pipe.set_stretch_enabled(cfg.audio_stretch != 0);
        kdl_chimes.set_volume(cfg.chime_volume);
        spu.bgm_gain = std::clamp(cfg.bgm_volume, 0, 100) / 100.0f;
        spu.sfx_gain = std::clamp(cfg.sfx_volume, 0, 100) / 100.0f;
        refresh_kdl_fmv_overrides();
        invalidate_slot_preview();
        show_toast(nocturne::i18n::tr("toast.keys_reloaded", "Reloaded keys.ini"));
    };

    auto get_ui_size = [&](int &uw, int &uh) {
        int rw = 960, rh = 720;
        if (renderer) SDL_GetRendererOutputSize(renderer, &rw, &rh);
        else SDL_GetWindowSizeInPixels(window, &rw, &rh);
        rw = std::max(rw, 640);
        rh = std::max(rh, 480);
        // Cap software UI canvas cleanly at 1600x1200 while preserving aspect ratio
        if (rw > 1600 || rh > 1200) {
            const double sc = std::min(1600.0 / rw, 1200.0 / rh);
            rw = std::max(640, static_cast<int>(rw * sc + 0.5));
            rh = std::max(480, static_cast<int>(rh * sc + 0.5));
        }
        uw = rw;
        uh = rh;
    };

    // RetroAchievements popups: ticked once per frame at the UI canvas size, drawn into the software UI layer.
    auto kdl_tick_toast = [&](double now) -> bool {
        if (now != kdl_toast_last) {
            kdl_toast_last = now;
            int uw = 960, uh = 720;
            get_ui_size(uw, uh);
            const achievements::ToastTickResult r = kdl_list.tick_toast(now, uw, uh, cfg.toast_theme, kdl_toast_pic);
            if (r.chime) kdl_chimes.trigger(ui_chimes::Kind::Achievement);
            if (r.changed) ++kdl_toast_version;
        }
        return kdl_toast_pic.active && !kdl_toast_pic.rgba.empty();
    };
    auto kdl_toast_key = [&]() -> std::uint64_t {
        return ((kdl_toast_version + 1u) * 0x9E3779B97F4A7C15ull) ^ (static_cast<std::uint64_t>(kdl_toast_pic.x) << 1) ^ 1u;
    };
    auto kdl_draw_toast = [&](ui_draw::Surface &surf) {
        if (!kdl_toast_pic.active || kdl_toast_pic.rgba.empty()) return;
        const int w = static_cast<int>(kdl_toast_pic.width), h = static_cast<int>(kdl_toast_pic.height);
        surf.blit_rgba_fit(static_cast<int>(kdl_toast_pic.x), static_cast<int>(kdl_toast_pic.y), w, h, kdl_toast_pic.rgba.data(), w, h, 0.0f);
    };
    auto kdl_disc_reader = [&sys]() -> nocturne::ra::SectorReader {
        const int disc = sys.cdrom.active_disc();
        return [&sys, disc](std::uint32_t lba, void *out, std::size_t bytes) -> std::size_t {
            std::uint8_t sector[2048];
            if (bytes > sizeof sector || !sys.cdrom.read_sector_user2048(disc, lba, sector)) return 0;
            std::memcpy(out, sector, bytes);
            return bytes;
        };
    };

    auto map_window_to_ui = [&](int wx, int wy, int &ux, int &uy) {
        int win_w = 1, win_h = 1;
        SDL_GetWindowSize(window, &win_w, &win_h);
        int uw = 960, uh = 720;
        get_ui_size(uw, uh);
        ux = (win_w > 0) ? (wx * uw) / win_w : wx;
        uy = (win_h > 0) ? (wy * uh) / win_h : wy;
    };

    auto take_clean_screenshot = [&]() {
        int sw = 0, sh = 0;
        std::vector<std::uint32_t> clean;
        gpu.present_rgba8888(clean, sw, sh);
        if (sw > 0 && sh > 0) {
            float target_ar = 4.0f / 3.0f;
            if (vex.aspect_mode == 2) target_ar = 16.0f / 10.0f;
            else if (vex.aspect_mode == 3) target_ar = 16.0f / 9.0f;
            else if (vex.aspect_mode == 4) target_ar = 21.0f / 9.0f;
            else if (vex.aspect_mode == 5) target_ar = 32.0f / 9.0f;
            else if (vex.aspect_mode == 6) {
                int ww = 0, wh = 0;
                SDL_GetWindowSize(window, &ww, &wh);
                if (ww > 0 && wh > 0) target_ar = static_cast<float>(ww) / static_cast<float>(wh);
            }
            screenshot::save_game_async(std::move(clean),
                                        static_cast<std::uint32_t>(sw),
                                        static_cast<std::uint32_t>(sh),
                                        nullptr,
                                        target_ar);
            show_toast(nocturne::i18n::tr("toast.shot_saved", "Screenshot saved"));
        }
    };

    // Applies cfg.experimental_beta to everything it gates at runtime. Used by the F1 Beta toggle and by
    // "Reset Visuals & Beta to Defaults", so turning Beta off really switches off gameplay mods, cheats and the model
    // swap (their per-frame hooks only check whether anything is loaded). Mods stay loaded in Mod Dev mode, as at boot.
    auto apply_kdl_beta_runtime = [&](bool prev_low_lat) {
        const bool now_beta = (cfg.experimental_beta != 0);
        const bool new_low_lat = now_beta && (cfg.low_latency != 0);
        nocturne::prompts::configure(cfg.button_icons, now_beta);
        gpu.set_pgxp_enabled((cli_pgxp == 1) ? true : (now_beta && vex.pgxp));
        gpu.seam_fill_enabled = (cli_seam_fill == 1) || (now_beta && vex.seam_fill);
        gpu.backdrop_upscale_enabled = (cli_bg_upscale == 1) || (now_beta && vex.bg_upscale);
        sys.set_cpu_clock_mul(now_beta ? cpu_mul_from_idx(vex.kdl_cpu_clock) : 1u);
        gpu.hdr_mode = now_beta ? std::clamp(vex.hdr_mode, 0, 2) : 0;
        gpu.fmv_upscale = now_beta ? std::clamp(vex.fmv_upscale, 0, 3) : 0;
        if (gpu.fmv_upscale == 0) gpu.fmv_split_pos = 0;
        tex_dump_ctl.apply(gpu, tex_dump_wanted(), tex_dump_root);
        if (new_low_lat != prev_low_lat) reopen_psx_audio(new_low_lat);
        if (!now_beta) turbo_toggle = false;
        if (now_beta || kdl_mod_engine.dev_mode()) {
            kdl_mod_engine.load_from_game_dir(game_dir, cfg.active_mods, true);
        } else {
            kdl_mod_engine.clear();
        }
        kdl_mod_boot_done = false;
        if (coop_session.active()) {
            coop_session.set_local_mod_manifest(kdl_mod_engine.coop_gameplay_hash(), kdl_mod_engine.coop_gameplay_summary());
        }
        refresh_kdl_model_swap(true);
        refresh_kdl_hats();
        kdl_cheat_boot_done = false;
        kdl_cheat_engine.load(game_dir, /*is_ps1=*/true, cfg.active_cheats, now_beta && !coop_session.active());
        refresh_kdl_fmv_overrides();
    };

    auto step_menu_item = [&](int tab, int row, int dir) {
        if (tab == 0) {  // GRAPHICS
            const auto vis_rows = psx_visible_video_rows(cfg.experimental_beta != 0);
            if (row < 0 || row >= static_cast<int>(vis_rows.size())) return;
            row = vis_rows[static_cast<std::size_t>(row)];
            if (row == 0) {
                vex.hw_renderer = !gpu.is_hw_renderer_active();
                gpu.set_hw_renderer(vex.hw_renderer);
                vex.scale = gpu.scale;
                if (!gpu.is_hw_renderer_active() && cfg.visual_preset >= 4) {
                    cfg.visual_preset = 0;
                    gpu.visual_preset = 0;
                    keys_text = keymap::with_setting(keys_text, "visual_preset", kPsxVisualPresetKeys[0]);
                }
                keys_text = keymap::with_setting(keys_text, "renderer", vex.hw_renderer ? "hw" : "sw");
                keys_text = keymap::with_setting(keys_text, "scale", std::to_string(gpu.scale));
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.kdl_rend", "Koudelka Renderer"), gpu.is_hw_renderer_active() ? nocturne::i18n::tr("opt.d3d11", "Direct3D 11") : nocturne::i18n::tr("opt.cpu_soft", "Software (CPU)")));
            } else if (row == 1) {
                const int max_s = gpu.is_hw_renderer_active() ? 8 : 4;
                const int ns = std::clamp(gpu.scale + dir, 1, max_s);
                if (ns != gpu.scale) {
                    gpu.set_scale(ns);
                    vex.scale = ns;
                    cfg.scale = std::min(ns, 4);
                    keys_text = keymap::with_setting(keys_text, "scale", std::to_string(ns));
                    persist_keys();
                    show_toast(nocturne::i18n::tr_fmt("toast.scale_resume", "{0} (sharpens on resume)", {nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.scale", "Internal Resolution Scale"), std::to_string(ns) + "x, " + std::to_string(320 * ns) + "x" + std::to_string(240 * ns))}));
                }
            } else if (row == 2) {
                vex.pgxp = !gpu.pgxp_enabled;
                gpu.set_pgxp_enabled(vex.pgxp);
                keys_text = keymap::with_setting(keys_text, "pgxp", vex.pgxp ? "1" : "0");
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.kdl_pgxp", "PGXP Geometry Precision"), vex.pgxp));
            } else if (row == 3) {
                vex.filter_3d = (gpu.filter_3d + 3 + dir) % 3;
                gpu.set_filter_3d(vex.filter_3d);
    gpu.set_anisotropy(cfg.anisotropy);
                cfg.sharp_3d = (vex.filter_3d == 2) ? 1 : 0;
                keys_text = keymap::with_setting(keys_text, "filter_3d", kPsxFilter3dKeys[vex.filter_3d]);
                keys_text = keymap::with_setting(keys_text, "sharp_3d", (vex.filter_3d == 2) ? "1" : "0");
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.kdl_f3d", "3D Texture Filter"), vex.filter_3d == 0 ? nocturne::i18n::tr("opt.nearest", "Nearest") : vex.filter_3d == 1 ? nocturne::i18n::tr("opt.bilinear", "Bilinear") : nocturne::i18n::tr("opt.sharp", "Sharp")));
            } else if (row == 4) {
                vex.aspect_mode = (vex.aspect_mode + 7 + dir) % 7;
                keys_text = keymap::with_setting(keys_text, "aspect", kPsxAspectKeys[vex.aspect_mode]);
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.aspect", "Aspect Ratio"), nocturne::toast::aspect_ps1(vex.aspect_mode)));
            } else if (row == 5) {
                cfg.fullscreen = !cfg.fullscreen;
                SDL_SetWindowFullscreen(window, cfg.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                keys_text = keymap::with_setting(keys_text, "fullscreen", cfg.fullscreen ? "1" : "0");
                persist_keys();
            } else if (row == 6) {
                cfg.sharp_2d = (cfg.sharp_2d <= 0) ? 1 : 0;
                SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, cfg.sharp_2d <= 0 ? "linear" : "nearest");
                tex_filter_dirty = true;
                keys_text = keymap::with_sharp_2d(keys_text, cfg.sharp_2d);
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.sharp_2d", "2D Text & UI Filtering"), cfg.sharp_2d <= 0 ? nocturne::i18n::tr("opt.smooth", "Smooth") : nocturne::i18n::tr("opt.crisp", "Crisp")));
            } else if (row == 7) {
                cfg.brightness = std::clamp(cfg.brightness + dir * 5, -50, 50);
                keys_text = keymap::with_setting(keys_text, "brightness", std::to_string(cfg.brightness));
                persist_keys();
            } else if (row == 8) {
                cfg.contrast = std::clamp(cfg.contrast + dir * 5, 50, 150);
                keys_text = keymap::with_setting(keys_text, "contrast", std::to_string(cfg.contrast));
                persist_keys();
            } else if (row == 9) {
                cfg.scanlines = std::clamp(cfg.scanlines + dir * 10, 0, 100);
                keys_text = keymap::with_setting(keys_text, "scanlines", std::to_string(cfg.scanlines));
                persist_keys();
            } else if (row == 10) {
                cfg.perf_hud = debug_hud::next_mode(cfg.perf_hud, dir);
                if (coop_session.active()) coop_session.set_debug_telemetry(cfg.perf_hud != 0);
                keys_text = keymap::with_setting(keys_text, "perf_hud", debug_hud::mode_config_value(cfg.perf_hud));
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("qm.graphics.debug_hud", "Debug & Performance HUD (F10)"), nocturne::toast::debug_hud_mode(cfg.perf_hud)));
            } else if (row == 11) {
                cfg.dedither = !cfg.dedither;
                gpu.set_disable_dithering(cfg.dedither != 0);
                keys_text = keymap::with_setting(keys_text, "dedither", cfg.dedither ? "on" : "off");
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.kdl_dedither", "24-Bit Smooth De-Dither"), cfg.dedither != 0));
            } else if (row == 12) {
                const int preset_cnt = gpu.is_hw_renderer_active() ? 5 : 4;  // Hide Preset 4 (1898 Candlelight) in CPU mode
                cfg.visual_preset = (cfg.visual_preset + preset_cnt + dir) % preset_cnt;
                gpu.visual_preset = cfg.visual_preset;
                keys_text = keymap::with_setting(keys_text, "visual_preset", kPsxVisualPresetKeys[cfg.visual_preset]);
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.kdl_preset", "Koudelka Visual Preset"), nocturne::toast::ps1_preset(cfg.visual_preset)));
            } else if (row == 13) {
                cfg.cas_sharpen = !cfg.cas_sharpen;
                gpu.cas_sharpening = (cfg.cas_sharpen != 0);
                keys_text = keymap::with_setting(keys_text, "cas_sharpen", cfg.cas_sharpen ? "on" : "off");
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.cas", "AMD CAS Adaptive Sharpening"), cfg.cas_sharpen != 0));
            } else if (row == 14) {
                cfg.fsr_upscale = (cfg.fsr_upscale != 0) ? 0 : 1;
                gpu.fsr_upscale = (cfg.fsr_upscale != 0);
                keys_text = keymap::with_setting(keys_text, "fsr_upscale", cfg.fsr_upscale ? "quality" : "off");
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.fsr", "AMD FSR 1.0 Spatial Upscaling"), cfg.fsr_upscale != 0));
            } else if (row == 15) {
                vex.vsync = !vex.vsync;
                gpu.vsync = vex.vsync;
                keys_text = keymap::with_setting(keys_text, "vsync", vex.vsync ? "on" : "off");
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.kdl_vsync", "VSync (Sync to Display)"), vex.vsync));
            } else if (row == 16) {
                vex.bloom = std::clamp(vex.bloom + dir * 25, 0, 100);
                gpu.bloom = vex.bloom / 100.0f;
                keys_text = keymap::with_setting(keys_text, "psx_bloom", std::to_string(vex.bloom));
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.bloom", "HDR Bloom Glow"), nocturne::toast::percent(vex.bloom)));
            } else if (row == 17) {
                vex.fxaa = !vex.fxaa;
                gpu.fxaa = vex.fxaa;
                keys_text = keymap::with_setting(keys_text, "psx_fxaa", vex.fxaa ? "1" : "0");
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.fxaa", "FXAA Edge Anti-Aliasing"), vex.fxaa));
            } else if (row == 18) {
                vex.vignette = std::clamp(vex.vignette + dir * 25, 0, 100);
                gpu.vignette = vex.vignette / 100.0f;
                keys_text = keymap::with_setting(keys_text, "psx_vignette", std::to_string(vex.vignette));
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.vignette", "Gothic Vignette"), nocturne::toast::percent(vex.vignette)));
            } else if (row == 19) {
                vex.hdr_mode = (vex.hdr_mode + 3 + dir) % 3;
                gpu.hdr_mode = vex.hdr_mode;
                keys_text = keymap::with_setting(keys_text, "hdr_mode", kPsxHdrModeKeys[vex.hdr_mode]);
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("qm.graphics.hdr_mode", "Native HDR Output (scRGB)"), vex.hdr_mode == 1 ? nocturne::i18n::tr("opt.auto", "Auto") : nocturne::toast::on_off(vex.hdr_mode == 2)));
            } else if (row == 20) {
                vex.hdr_peak_nits = psx::hdr::step_peak(vex.hdr_peak_nits, dir);
                gpu.hdr_peak_nits = vex.hdr_peak_nits;
                keys_text = keymap::with_setting(keys_text, "hdr_peak_nits", psx::hdr::setting_text(vex.hdr_peak_nits));
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("qm.graphics.hdr_peak", "HDR Peak Brightness"), vex.hdr_peak_nits > 0 ? std::to_string(vex.hdr_peak_nits) + " nits" : nocturne::i18n::tr("opt.auto", "Auto")));
            } else if (row == 21) {
                vex.hdr_paper_white = psx::hdr::step_paper(vex.hdr_paper_white, dir);
                gpu.hdr_paper_white = vex.hdr_paper_white;
                keys_text = keymap::with_setting(keys_text, "hdr_paper_white", psx::hdr::setting_text(vex.hdr_paper_white));
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("qm.graphics.hdr_paper_white", "HDR Paper White (UI)"), vex.hdr_paper_white > 0 ? std::to_string(vex.hdr_paper_white) + " nits" : nocturne::i18n::tr("opt.auto", "Auto")));
            } else if (row == 22) {
                vex.fmv_upscale = (vex.fmv_upscale + 3 + dir) % 3;
                gpu.fmv_upscale = vex.fmv_upscale;
                keys_text = keymap::with_setting(keys_text, "fmv_upscale", kPsxFmvUpscaleKeys[vex.fmv_upscale]);
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.fmv_upscale", "Real-Time FMV Enhancer"), nocturne::toast::fmv_enhancer(vex.fmv_upscale)));
            }
        } else if (tab == 1) {  // AUDIO
            if (row == 0) {
                cfg.mute = 0;
                cfg.master_volume = std::clamp(cfg.master_volume + dir * 5, 0, cfg.volume_boost ? 200 : 100);
                sound_pipe.set_muted(false);
                sound_pipe.set_volume(cfg.master_volume / 100.0f);
                keys_text = keymap::with_setting(keys_text, "master_volume", std::to_string(cfg.master_volume));
                persist_keys();
            } else if (row == 1) {
                cfg.volume_boost = cfg.volume_boost ? 0 : 1;
                if (!cfg.volume_boost && cfg.master_volume > 100) {
                    cfg.master_volume = 100;
                    sound_pipe.set_volume(1.0f);
                    keys_text = keymap::with_setting(keys_text, "master_volume", "100");
                }
                keys_text = keymap::with_setting(keys_text, "volume_boost", cfg.volume_boost ? "on" : "off");
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.volume_boost", "Allow Volume Boost (up to 200%)"), cfg.volume_boost != 0));
            } else if (row == 2) {
                cfg.mute = !cfg.mute;
                sound_pipe.set_muted(cfg.mute != 0);
                keys_text = keymap::with_setting(keys_text, "mute", cfg.mute ? "1" : "0");
                persist_keys();
            } else if (row == 3) {
                cfg.bgm_volume = std::clamp(cfg.bgm_volume + dir * 5, 0, 100);
                spu.bgm_gain = cfg.bgm_volume / 100.0f;
                keys_text = keymap::with_setting(keys_text, "bgm_volume", std::to_string(cfg.bgm_volume));
                persist_keys();
            } else if (row == 4) {
                cfg.sfx_volume = std::clamp(cfg.sfx_volume + dir * 5, 0, 100);
                spu.sfx_gain = cfg.sfx_volume / 100.0f;
                keys_text = keymap::with_setting(keys_text, "sfx_volume", std::to_string(cfg.sfx_volume));
                persist_keys();
            } else if (row == 5) {
                cfg.audio_stretch = (cfg.audio_stretch == 0) ? 1 : 0;
                sound_pipe.set_stretch_enabled(cfg.audio_stretch != 0);
                keys_text = keymap::with_setting(keys_text, "audio_stretch", cfg.audio_stretch ? "1" : "0");
                persist_keys();
            }
        } else if (tab == 2) {  // SAVE STATES
            if (row == 0) {
                cfg.save_slot = (cfg.save_slot + 10 + dir) % 10;
                keys_text = keymap::with_setting(keys_text, "save_slot", std::to_string(cfg.save_slot));
                persist_keys();
                invalidate_slot_preview();
            }
        } else if (tab == 5) {  // DISC & SYSTEM
            const bool beta_on = (cfg.experimental_beta != 0);
            if (row == 0) {
                const int nd = ((sys.cdrom.active_disc() - 1 + 4 + dir) % 4) + 1;
                sys.cdrom.swap_disc(nd);
                show_toast(nocturne::i18n::tr_fmt("toast.disc_swapping", "Swapping to Koudelka Disc {0}...", {std::to_string(nd)}));
            } else if (row == 1) {
                cfg.fast_disc = !cfg.fast_disc;
                sys.cdrom.set_fast_loading(cfg.fast_disc != 0);
                keys_text = keymap::with_setting(keys_text, "fast_disc", cfg.fast_disc ? "on" : "off");
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.fast_disc", "Fast SSD Disc Loading"), cfg.fast_disc != 0));
            } else if (row == 2) {
                const bool prev_low_lat = (cfg.experimental_beta != 0 && cfg.low_latency != 0);
                cfg.experimental_beta = cfg.experimental_beta ? 0 : 1;
                const bool now_beta = (cfg.experimental_beta != 0);
                keys_text = keymap::with_setting(keys_text, "experimental_beta", now_beta ? "on" : "off");
                persist_keys();
                apply_kdl_beta_runtime(prev_low_lat);
                show_toast(now_beta
                    ? nocturne::i18n::tr("qm.beta.toast_on", "Experimental / Beta Features: ON (Use at your own risk)")
                    : nocturne::i18n::tr("qm.beta.toast_off", "Experimental / Beta Features: OFF (Safe Greenlit Mode)"));
            } else if (beta_on && row == 3) {
                turbo_toggle = !turbo_toggle;
                show_toast(nocturne::toast::fast_forward(turbo_toggle, cfg.turbo_speed));
            } else if (beta_on && row == 4) {
                static constexpr int kSpeeds[5] = {15, 2, 3, 4, 0};
                int idx = 2;
                for (int i = 0; i < 5; ++i)
                    if (kSpeeds[i] == cfg.turbo_speed) idx = i;
                idx = (idx + 5 + dir) % 5;
                cfg.turbo_speed = kSpeeds[idx];
                const std::string word = cfg.turbo_speed <= 0 ? "max" : (cfg.turbo_speed == 15 ? "1.5x" : (std::to_string(cfg.turbo_speed) + "x"));
                keys_text = keymap::with_setting(keys_text, "turbo_speed", word);
                persist_keys();
                show_toast(nocturne::toast::setting(nocturne::i18n::tr("toast.turbo_speed", "Fast-Forward Speed"), nocturne::toast::turbo_speed(cfg.turbo_speed)));
            } else if (beta_on && row == 5) {
                vex.kdl_pad_modern = !vex.kdl_pad_modern;
                keys_text = keymap::with_setting(keys_text, "kdl_pad_modern", vex.kdl_pad_modern ? "on" : "off");
                persist_keys();
                show_toast("[BETA] " + nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.kdl_pad_modern", "Modernized Gamepad Layout"), vex.kdl_pad_modern));
            } else if (beta_on && row == 6) {
                cfg.turbo_loads = cfg.turbo_loads ? 0 : 1;
                keys_text = keymap::with_setting(keys_text, "turbo_loads", cfg.turbo_loads ? "on" : "off");
                persist_keys();
                show_toast("[BETA] " + nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.turbo_loads", "Turbo Load Screens"), cfg.turbo_loads != 0));
            } else if (beta_on && row == 7) {
                cfg.low_latency = cfg.low_latency ? 0 : 1;
                reopen_psx_audio(cfg.low_latency != 0);
                keys_text = keymap::with_setting(keys_text, "low_latency", cfg.low_latency ? "on" : "off");
                persist_keys();
                show_toast("[BETA] " + nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.low_latency", "Low-Latency / Ring Pro"), cfg.low_latency != 0));
            }
        } else if (tab == 6) {  // GAMEPLAY MODS & PER-MOD SETTINGS
            if (mod_settings_idx >= 0 && mod_settings_idx < static_cast<int>(kdl_installed_mods.size())) {
                auto &m = kdl_installed_mods[static_cast<std::size_t>(mod_settings_idx)];
                if (row >= 0 && row < static_cast<int>(m.settings.size())) {
                    auto &sd = m.settings[static_cast<std::size_t>(row)];
                    mod_engine::step_mod_setting(sd, dir);
                    kdl_mod_engine.apply_mod_settings_live(m.folder, m.settings, sys.mem.ram, psx::kRamSize);
                    show_toast(sd.label + ": " + mod_engine::format_mod_setting_value(sd));
                }
            } else if (dir > 0 && row >= 0 && row < static_cast<int>(kdl_installed_mods.size())) {
                const auto &m = kdl_installed_mods[static_cast<std::size_t>(row)];
                if (!m.settings.empty()) {
                    mod_settings_idx = row;
                }
            }
        }
    };

    bool photo_mode = false;
    bool photo_frozen = true;
    bool photo_step_once = false;
    bool photo_show_bar = true;
    bool photo_drag_l = false;
    bool photo_drag_r = false;
    Uint32 photo_last_tick_ms = 0;
    // [BETA] free 3D camera inside Photo Mode (host/psx_photo_freecam.*). C / Select turns it on and off.
    psx_freecam::FreeCam photo_freecam;
    bool photo_freecam_wanted = false;  // asked for while the HUD-less frame was still pending; started next loop
    auto freecam_redraw = [&]() {
        gpu_link.set_threaded(false);  // the redraw reads the GPU between frames
        suppress_catchup_audio = true;  // redraw frames are a replay of the frozen moment, never heard
        photo_freecam.redraw(sys, gpu, mdec, spu);
        suppress_catchup_audio = false;
    };
    auto freecam_stop = [&](bool toast) {
        if (!photo_freecam.active()) return;
        gpu_link.set_threaded(false);
        suppress_catchup_audio = true;
        photo_freecam.end(sys, gpu, mdec, spu);
        suppress_catchup_audio = false;
        if (toast) show_toast(nocturne::i18n::tr("photo.freecam_off", "Free Camera off"));
    };
    auto freecam_start = [&]() {
        photo_freecam_wanted = false;
        if (coop_session.active()) {
            show_toast(nocturne::i18n::tr("photo.freecam_coop", "Free Camera is not available in co-op"));
            return;
        }
        photo_frozen = true;
        sound_pipe.set_paused(true);
        gpu.photo_pan_x = gpu.photo_pan_y = gpu.photo_roll_deg = 0.0f;
        gpu.photo_zoom = 1.0f;
        gpu_link.set_threaded(false);
        suppress_catchup_audio = true;
        const psx_freecam::Refusal r = photo_freecam.begin(sys, gpu, mdec, spu);
        suppress_catchup_audio = false;
        if (r == psx_freecam::Refusal::movie) {
            show_toast(nocturne::i18n::tr("photo.freecam_movie", "Free Camera does not work on movies"));
        } else if (r != psx_freecam::Refusal::none) {
            kdl_chimes.trigger(ui_chimes::Kind::Trouble);
            show_toast(nocturne::i18n::tr("photo.freecam_failed", "Free Camera could not start"));
        } else {
            freecam_redraw();
            show_toast(nocturne::i18n::tr("photo.freecam_on",
                                          "Free Camera on. Painted field backgrounds stay fixed; battles are full 3D"));
        }
    };
    auto freecam_toggle = [&]() {
        if (photo_freecam.active()) {
            freecam_stop(true);
        } else if (cfg.experimental_beta != 0) {
            if (photo_step_once) photo_freecam_wanted = true;
            else freecam_start();
        }
    };

    auto set_photo_mode = [&](bool on) {
        if (!on) {
            photo_freecam_wanted = false;
            freecam_stop(false);  // puts the frozen moment back before the game goes on
        }
        photo_mode = on;
        gpu.photo_mode = on;
        photo_drag_l = false;
        photo_drag_r = false;
        photo_last_tick_ms = SDL_GetTicks();
        if (on) {
            if (menu_open) set_menu_open(false);
            photo_frozen = true;
            photo_step_once = true;  // render 1 frame with 2D HUD hidden
            photo_show_bar = true;
            gpu.photo_hide_hud = true;
            gpu.photo_pan_x = 0.0f;
            gpu.photo_pan_y = 0.0f;
            gpu.photo_zoom = 1.0f;
            gpu.photo_roll_deg = 0.0f;
            sound_pipe.set_paused(true);
            show_toast(nocturne::i18n::tr("photo.active", "Photo Mode") + "  •  " +
                       nocturne::prompts::hint({{nocturne::prompts::Act::Bar, "bar", "Bar"}, {nocturne::prompts::Act::Shot, "shot", "Capture"},
                                                {nocturne::prompts::Act::Exit, "exit", "Exit"}}, "  •  "));
        } else {
            gpu.photo_hide_hud = false;
            gpu.photo_pan_x = 0.0f;
            gpu.photo_pan_y = 0.0f;
            gpu.photo_zoom = 1.0f;
            gpu.photo_roll_deg = 0.0f;
            photo_frozen = false;
            photo_step_once = false;
            sound_pipe.set_paused(menu_open);
            show_toast(nocturne::i18n::tr("toast.photo_exit", "Left Photo Mode"));
        }
    };

    auto activate_menu_item = [&](int tab, int row) {
        if (tab == 0 || tab == 1) {
            step_menu_item(tab, row, 1);
            return;
        }
        if (tab == 2) {
            if (row == 0) {
                step_menu_item(tab, row, 1);
            } else if (row == 1) {
                if (save_koudelka_slot(states_dir, cfg.save_slot, sys, gpu, mdec, spu)) {
                    invalidate_slot_preview();
                    show_toast(nocturne::i18n::tr_fmt("toast.state_saved", "Saved to Slot {0}", {std::to_string(cfg.save_slot)}));
                } else {
                    show_toast(nocturne::i18n::tr("toast.state_save_failed", "Save state failed"));
                }
            } else if (row == 2) {
                if (load_with_undo(slot_path(cfg.save_slot))) {
                    sound_pipe.flush();
                    if (coop_session.active() && coop_session.has_authority()) coop_session.broadcast_checkpoint(true);
                    show_toast(nocturne::i18n::tr_fmt("toast.state_loaded", "Loaded Slot {0}", {std::to_string(cfg.save_slot)}));
                    set_menu_open(false);
                } else {
                    show_toast(slot_load_failed_text(cfg.save_slot));
                }
            } else if (row == 3) {
                set_photo_mode(true);
            } else if (row == 4) {
                take_clean_screenshot();
            } else if (row == 5) {
                if (sys.hw.memcards[1].present) sys.hw.memcards[1].save();
                if (sys.hw.memcards[0].save()) show_toast(nocturne::i18n::tr("toast.mc_written", "Memory card written (memcard.mcr)"));
                else show_toast(nocturne::i18n::tr("toast.mc_write_failed", "Could not write the memory card"));
            } else if (row == 6) {
                const std::filesystem::path bug_dir = ingame_bug::resolve_bug_reports_dir(game_dir);
                const std::string stem = "ingame_koudelka_" + ingame_bug::timestamp_stamp();
                ingame_bug::SnapshotInfo snap;
                snap.game_title = "Koudelka (PS1)";
                snap.game_slug = "koudelka";
                const int ad = sys.cdrom.active_disc();
                snap.serial = format_psx_disc_serial(sys.cdrom);
                snap.disc_label = "Disc " + std::to_string(ad) + "/4";
                const psx_state::PartySnapshot psnap = psx_state::inspect_ram(sys.mem.ram);
                if (psnap.valid) {
                    char rbuf[32]{};
                    std::snprintf(rbuf, sizeof(rbuf), "Room 0x%04X", static_cast<unsigned>(psnap.room_id));
                    snap.stage_or_room = rbuf;
                }
                snap.frame_count = sys.frame_count;
                snap.experimental_beta = (cfg.experimental_beta != 0);
                snap.coop_active = coop_session.active();
                snap.api_and_sync = gpu.is_hw_renderer_active() ? "D3D11 Hardware" : "CPU Software";
                snap.resolution = std::to_string(gpu.scale) + "x";
                snap.post_fx = (cfg.experimental_beta != 0 && vex.pgxp) ? "PGXP ON" : "PGXP OFF";
                snap.active_mods = kdl_mod_engine.active_mod_count() > 0
                    ? (std::to_string(kdl_mod_engine.active_mod_count()) + " loaded")
                    : "None";
                snap.active_cheats = kdl_cheat_engine.active_cheat_count() > 0
                    ? (std::to_string(kdl_cheat_engine.active_cheat_count()) + " active (" + kdl_cheat_engine.active_summary() + ")")
                    : "None";
                snap.audio_status = cfg.audio_stretch ? "Stretch ON" : "Stretch OFF";
                int sw = 0, sh = 0;
                std::vector<std::uint32_t> clean;
                gpu.present_rgba8888(clean, sw, sh);
                if (sw > 0 && sh > 0) {
                    std::error_code ec;
                    std::filesystem::create_directories(bug_dir, ec);
                    const std::filesystem::path png_path = bug_dir / (stem + ".png");
                    if (screenshot::write_png(png_path, clean.data(), static_cast<std::uint32_t>(sw), static_cast<std::uint32_t>(sh))) {
                        snap.screenshot_filename = stem + ".png";
                    }
                }
                std::filesystem::path md_path;
                std::string md_body;
                if (ingame_bug::write_snapshot_markdown(bug_dir, stem, snap, &md_path, &md_body)) {
                    const bool copied = (!md_body.empty() && SDL_SetClipboardText(md_body.c_str()) == 0);
                    std::error_code aec;
                    const std::filesystem::path abs_md = std::filesystem::absolute(md_path, aec);
                    qm.open_bug_snapshot_result(true, (aec ? md_path : abs_md).string(), snap.screenshot_filename, copied);
                    kdl_chimes.trigger(ui_chimes::Kind::Report);
                    show_toast(nocturne::i18n::tr_fmt("toast.bug_saved", "Bug Snapshot saved: bug_reports/{0}.md", {stem}));
                } else {
                    qm.open_bug_snapshot_result(false, "", "", false,
                        nocturne::i18n::tr("qm.bug.write_failed", "Could not write to the bug_reports/ folder."));
                    kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                    show_toast(nocturne::i18n::tr("qm.bug.write_failed", "Could not write to the bug_reports/ folder."));
                }
            }
        } else if (tab == 3) {  // CONTROLS
            if (row >= 0 && row < kPsxBindCount) {
                capturing_key_row = row;
                show_toast(nocturne::i18n::tr_fmt("toast.bind_press", "Press a key for {0} (Esc cancels)", {keymap::action_label(kPsxBindActions[row])}));
            } else if (row == kPsxQuickSaveKbRow || row == kPsxQuickLoadKbRow) {
                capturing_key_row = row;
                show_toast(nocturne::i18n::tr_fmt("toast.bind_chord", "Press a key or chord for {0} (Backspace or Del clears, Esc cancels)", {row == kPsxQuickSaveKbRow ? nocturne::i18n::tr("qm.main.save", "Quick Save") : nocturne::i18n::tr("qm.main.load", "Quick Load")}));
            } else if (row == kPsxRewindKbRow) {
                capturing_key_row = row;
                show_toast(nocturne::i18n::tr("qm.keys.rewind_capture", "Press a key for Rewind (Backspace or Delete clears, Esc cancels)"));
            } else if (row == kPsxResetKeysRow) {
                capturing_key_row = -1;
                std::vector<int> changed;
                keymap::restore_default_inputs(cfg, changed);
                for (int act : changed) {
                    keys_text = keymap::with_inputs(keys_text, act, cfg.inputs[act]);
                }
                vex.hotkeys.quicksave_kb.clear();
                vex.hotkeys.quickload_kb.clear();
                vex.hotkeys.rewind_kb.clear();
                g_psx_hotkeys = vex.hotkeys;
                keys_text = keymap::with_setting(keys_text, "hotkey_quicksave_kb", "none");
                keys_text = keymap::with_setting(keys_text, "hotkey_quickload_kb", "none");
                keys_text = keymap::with_setting(keys_text, "hotkey_rewind_kb", "none");
                persist_keys();
                show_toast(nocturne::i18n::tr("toast.bind_reset", "Default keys restored"));
            }
        } else if (tab == 5) {  // DISC & SYSTEM
            const bool beta_on = (cfg.experimental_beta != 0);
            const int resume_row = beta_on ? 6 : 3;
            const int quit_row = beta_on ? 7 : 4;
            if (row < resume_row) {
                step_menu_item(tab, row, 1);
            } else if (row == resume_row) {
                set_menu_open(false);
            } else if (row == quit_row) {
                sys.hw.memcards[0].save();
                if (sys.hw.memcards[1].present) sys.hw.memcards[1].save();
                running = false;
            }
        } else if (tab == 6) {  // GAMEPLAY MODS (LIVE TOGGLE + DRILL-IN SETTINGS)
            if (mod_settings_idx >= 0 && mod_settings_idx < static_cast<int>(kdl_installed_mods.size())) {
                auto &m = kdl_installed_mods[static_cast<std::size_t>(mod_settings_idx)];
                const int nset = static_cast<int>(m.settings.size());
                if (row >= 0 && row < nset) {
                    step_menu_item(tab, row, 1);
                } else if (row == nset) {
                    mod_engine::reset_mod_settings(m.settings);
                    kdl_mod_engine.apply_mod_settings_live(m.folder, m.settings, sys.mem.ram, psx::kRamSize);
                    show_toast(nocturne::i18n::tr_fmt("toast.mod_reset", "Reset {0} to its default settings", {m.name}));
                } else {
                    mod_settings_idx = -1;
                }
            } else if (row >= 0 && row < static_cast<int>(kdl_installed_mods.size())) {
                auto &m = kdl_installed_mods[static_cast<std::size_t>(row)];
                m.enabled = !m.enabled;
                cfg.active_mods = mod_engine::Engine::serialize_active_mods(kdl_installed_mods);
                keys_text = keymap::with_setting(keys_text, "active_mods", cfg.active_mods);
                persist_keys();
                kdl_mod_engine.load_from_game_dir(game_dir, cfg.active_mods, true);
                if (coop_session.active()) {
                    coop_session.set_local_mod_manifest(kdl_mod_engine.coop_gameplay_hash(), kdl_mod_engine.coop_gameplay_summary());
                }
                refresh_kdl_model_swap();
                refresh_kdl_fmv_overrides();
                kdl_mod_boot_done = false;
                if (const std::string ms_hint = m.enabled ? kdl_model_swap_missing_hint() : std::string{}; !ms_hint.empty()) {
                    toast_msg = ms_hint;
                    toast_until = steady_seconds() + 6.0;
                } else {
                    std::string msg = nocturne::toast::setting(m.name, m.enabled) + " " + (m.file_count > 0 ? nocturne::i18n::tr("qm.mods.restart", "(files need a restart)") : nocturne::i18n::tr("toast.mod_live", "(active right away)"));
                    show_toast(msg);
                }
            }
        }
    };

    // Unified Gothic Quick Menu bridge (shared with PS2 quickmenu::Menu via ConsoleProfile::ps1)
    auto refresh_qm_slots = [&]() {
        if (!qm_slots_dirty) return;
        qm_slots_dirty = false;
        for (int s = 0; s < 10; ++s) {
            const PsxSlotPreview p = load_psx_slot_preview(states_dir, s);
            ps2::SaveSlotInfo info{};
            info.slot = s;
            info.exists = p.exists;
            if (p.exists) {
                info.timestamp = p.timestamp;
                info.area = p.area.empty()
                    ? ("Koudelka — Disc " + std::to_string(std::clamp(p.disc > 0 ? p.disc : sys.cdrom.active_disc(), 1, 4)))
                    : p.area;
                std::error_code ec;
                const auto sz = fs::file_size(states_dir / ("slot_" + std::to_string(s) + ".state"), ec);
                info.bytes = ec ? 0u : static_cast<std::uint64_t>(sz);
            }
            qm_slots[static_cast<std::size_t>(s)] = std::move(info);
        }
    };

    auto build_qm_values = [&]() -> quickmenu::Values {
        quickmenu::Values v{};
        v.profile = quickmenu::ConsoleProfile::ps1;
        v.experimental_beta = (cfg.experimental_beta != 0);
        // PS1 Graphics & Post-FX
        v.ps1_hw_renderer = gpu.is_hw_renderer_active();
        v.ps1_scale = gpu.scale;
        v.ps1_pgxp = gpu.pgxp_enabled;
        v.ps1_seam_fill = gpu.seam_fill_active();
        v.ps1_bg_upscale = gpu.backdrop_upscale_enabled;
        v.ps1_gpu_thread = (cfg.experimental_beta != 0) && vex.gpu_thread;
        v.ps1_cpu_clock = std::clamp(vex.kdl_cpu_clock, 0, 2);
        v.ps1_filter_3d = std::clamp(gpu.filter_3d, 0, 2);
        v.anisotropy = gpu.anisotropy;
        v.aspect_mode = std::clamp(vex.aspect_mode, 0, 6);
        v.fullscreen = (cfg.fullscreen != 0);
        v.ps1_vsync = gpu.vsync;
        v.sharp_now = cfg.sharp_2d;
        v.sharp_next = cfg.sharp_2d;
        v.fmv_upscale = std::clamp(gpu.fmv_upscale, 0, 3);
        v.tex_dump_on = tex_dump_ctl.active();
        v.tex_dumped_count = tex_dump_ctl.written();
        v.fmv_deblock = std::clamp(vex.fmv_deblock, 0, 100);
        v.fmv_sharpness = std::clamp(vex.fmv_sharpness, 0, 100);
        v.fmv_split_pos = (gpu.fmv_upscale > 0 && gpu.fmv_split_pos > 0) ? std::clamp(gpu.fmv_split_pos, 5, 95) : 0;
        v.ps1_hdr_mode = std::clamp(vex.hdr_mode, 0, 2);
        v.ps1_hdr_active = gpu.is_hdr_active();
        v.ps1_hdr_peak_nits = psx::hdr::peak_setting(vex.hdr_peak_nits);
        v.ps1_hdr_paper_white = psx::hdr::paper_setting(vex.hdr_paper_white);
        {
            float used_peak = 0.0f, used_paper = 0.0f;
            if (gpu.hdr_levels_nits(used_peak, used_paper)) {
                v.ps1_hdr_peak_used = static_cast<int>(std::lround(used_peak));
                v.ps1_hdr_paper_used = static_cast<int>(std::lround(used_paper));
            }
        }
        v.perf_hud = debug_hud::clamp_mode(cfg.perf_hud);
        v.ps1_visual_preset = std::clamp(gpu.visual_preset, 0, 4);
        v.ps1_dedither = gpu.disable_dithering;
        v.fsr_upscale = gpu.fsr_upscale ? 1 : 0;
        v.cas_sharpen = gpu.cas_sharpening ? 1 : 0;
        v.aa_mode = gpu.fxaa ? 1 : 0;
        v.brightness = cfg.brightness;
        v.contrast = cfg.contrast;
        v.bloom = vex.bloom;
        v.vignette = vex.vignette;
        v.scanlines = cfg.scanlines;
        v.toast_theme = std::clamp(cfg.toast_theme, 0, 3);
        v.button_icons = cfg.button_icons;
        // Audio
        v.master_volume = cfg.master_volume;
        v.volume_boost = (cfg.volume_boost != 0);
        v.muted = (cfg.mute != 0);
        v.chime_volume = std::clamp(cfg.chime_volume, 0, 100);
        v.bgm_volume = cfg.bgm_volume;
        v.sfx_volume = cfg.sfx_volume;
        v.audio_stretch = (cfg.audio_stretch != 0);
        // Controls / Disc / Co-op / Save Slots
        v.active_slot = cfg.save_slot;
        v.fast_disc = sys.cdrom.fast_loading();
        v.active_disc = std::clamp(sys.cdrom.active_disc() - 1, 0, 3);
        v.disc_count = 4;
        v.turbo_speed = cfg.turbo_speed;
        v.turbo_loads = (cfg.turbo_loads != 0);
        v.low_latency = (cfg.low_latency != 0);
        v.ps1_pad_modern = vex.kdl_pad_modern;
        v.ps1_save_hint = (cfg.experimental_beta != 0) && vex.kdl_save_hint;
        v.ps1_examine_hint = (cfg.experimental_beta != 0) && vex.kdl_examine_hint;
        v.ps1_item_desc = (cfg.experimental_beta != 0) && vex.kdl_item_desc;
        v.ps1_quick_map = (cfg.experimental_beta != 0) && vex.kdl_quick_map;
        v.ps1_equip_swap = (cfg.experimental_beta != 0) && vex.kdl_equip_swap;
        v.ps1_no_battles = (cfg.experimental_beta != 0) && vex.kdl_no_battles;
        v.ps1_subtitles = (cfg.experimental_beta != 0) && vex.kdl_subtitles;
        v.ps1_hats = (cfg.experimental_beta != 0) && vex.kdl_hats.on;
        if (cfg.experimental_beta != 0) {
            if (kdl_hat_items.empty()) kdl_hat_items = kdl_hats::list(kdl_hats_dir);
            for (std::size_t i = 0; i < kdl_hats::kCount; ++i) {
                v.ps1_hat[i] = kdl_hats::label(kdl_hat_items, vex.kdl_hats.hat[i]);
                v.ps1_hat_size[i] = vex.kdl_hats.size[i];
                v.ps1_hat_height[i] = vex.kdl_hats.height[i];
            }
        }
        v.coop_active = coop_session.active();
        v.coop_is_host = coop_session.is_host();
        v.coop_room_code = coop::format_room_code_pretty(coop_session.room_code());
        v.coop_status = coop_session.status_summary();
        v.coop_peer_count = coop_session.connected_peers();
        v.coop_slot_owners = coop_session.settings().slot_owner;
        v.coop_auto_turn = coop_session.settings().auto_battle_turn;
        v.coop_show_hud = coop_session.settings().show_hud;
        v.coop_allow_pings = coop_session.settings().allow_pings;
        v.coop_show_chat = coop_session.settings().show_chat;
        refresh_qm_slots();
        v.slots = qm_slots;
        const int sel_slot = qm.on_save_states_page() ? std::clamp(qm.selected_slot(), 0, 9) : cfg.save_slot;
        if (slot_preview.loaded_slot != sel_slot) {
            slot_preview = load_psx_slot_preview(states_dir, sel_slot);
        }
        if (slot_preview.exists && !slot_preview.thumb_rgba.empty() && slot_preview.thumb_w > 0 && slot_preview.thumb_h > 0) {
            v.slot_thumb_rgba = &slot_preview.thumb_rgba;
            v.slot_thumb_w = slot_preview.thumb_w;
            v.slot_thumb_h = slot_preview.thumb_h;
        }
        // Keys page
        v.key_rows.reserve(static_cast<std::size_t>(kPsxControlsRowCount - 1));
        for (int i = 0; i < kPsxBindCount; ++i) {
            const int act = kPsxBindActions[i];
            v.key_rows.push_back({keymap::action_label(act), keymap::keys_text(cfg, act)});
        }
        v.key_rows.push_back({nocturne::i18n::tr("qm.keys.quicksave_kb", "Quick Save Hotkey"),
                              vex.hotkeys.quicksave_kb.empty() ? nocturne::i18n::tr("qm.keys.unbound", "Unbound") : vex.hotkeys.quicksave_kb});
        v.key_rows.push_back({nocturne::i18n::tr("qm.keys.quickload_kb", "Quick Load Hotkey"),
                              vex.hotkeys.quickload_kb.empty() ? nocturne::i18n::tr("qm.keys.unbound", "Unbound") : vex.hotkeys.quickload_kb});
        v.key_rows.push_back({nocturne::i18n::tr("qm.keys.rewind_kb", "Rewind Hotkey (hold)"),
                              vex.hotkeys.rewind_kb.empty() ? nocturne::i18n::tr("qm.keys.unbound", "Unbound") : vex.hotkeys.rewind_kb});
        if (capturing_key_row >= 0) {
            v.key_note = (capturing_key_row == kPsxQuickSaveKbRow || capturing_key_row == kPsxQuickLoadKbRow ||
                          capturing_key_row == kPsxRewindKbRow)
                ? nocturne::i18n::tr("qm.keys.press_chord", "Press key or chord... (Backspace/Del clears, Esc cancels)")
                : nocturne::i18n::tr("qm.keys.press_key", "Press any key or mouse button... (Esc cancels)");
        }
        // Achievements page
        qm_ach_entries = kdl_list.entries();
        v.ach_entries = &qm_ach_entries;
        v.ach_unlocked = kdl_list.unlocked_count();
        v.ach_total = kdl_list.total_count();
        v.ach_points = kdl_list.points_unlocked();
        v.ach_points_total = kdl_list.points_total();
        v.ach_game = kdl_list.game_title();
        v.ach_user = kdl_list.user();
        v.ach_ra_on = cfg.experimental_beta != 0 && !coop_session.active();
        // Same rule and wording as the PS2 page: what kdl_ra->frame() is told to pause on.
        v.ach_paused = kdl_mod_engine.achievements_paused() || kdl_cheat_engine.achievements_paused() || kdl_no_battles_on();
        v.ach_paused_by = kdl_no_battles_on() ? nocturne::i18n::tr("qm.ps1.no_battles", "No Random Battles")
                        : kdl_cheat_engine.achievements_paused() ? (nocturne::i18n::tr("launcher.mods.tab_cheats", "Cheats") + ": " + kdl_cheat_engine.active_summary())
                        : kdl_mod_engine.achievements_paused_by();
        // Mods page
        v.mod_rows.reserve(kdl_installed_mods.size());
        int active_mods = 0;
        for (const auto &m : kdl_installed_mods) {
            quickmenu::Values::ModRow mr;
            mr.folder = m.folder;
            mr.name = m.name;
            mr.version = m.version;
            mr.author = m.author;
            mr.description = m.description;
            mr.enabled = m.enabled;
            mr.file_count = m.file_count;
            mr.patch_count = m.patch_count;
            mr.script_count = m.script_count;
            for (const auto &ms : m.settings) {
                mr.settings.push_back({ms.label, ms.description, mod_engine::format_mod_setting_value(ms)});
            }
            if (m.enabled) ++active_mods;
            v.mod_rows.push_back(std::move(mr));
        }
        v.active_mod_count = active_mods;
        return v;
    };

    auto blit_qm_picture = [](ui_draw::Surface &dst, const quickmenu::Picture &pic) {
        if (pic.width <= 0 || pic.height <= 0 || pic.rgba.size() < static_cast<std::size_t>(pic.width * pic.height)) return;
        for (int py = 0; py < pic.height; ++py) {
            const int dy = pic.y + py;
            if (dy < 0 || dy >= dst.height) continue;
            const std::uint32_t *srow = pic.rgba.data() + static_cast<std::size_t>(py * pic.width);
            std::uint32_t *drow = dst.pixels + static_cast<std::size_t>(dy * dst.width);
            for (int px = 0; px < pic.width; ++px) {
                const int dx = pic.x + px;
                if (dx < 0 || dx >= dst.width) continue;
                const std::uint32_t sc = srow[px];
                const std::uint32_t sa = (sc >> 24) & 0xFFu;
                if (sa == 0u) continue;
                if (sa == 255u) {
                    drow[dx] = sc;
                } else {
                    const std::uint32_t dc = drow[dx];
                    const std::uint32_t da = (dc >> 24) & 0xFFu;
                    const std::uint32_t inv = 255u - sa;
                    const std::uint32_t r = (((sc & 0xFFu) * sa + (dc & 0xFFu) * inv + 127u) / 255u);
                    const std::uint32_t g = ((((sc >> 8) & 0xFFu) * sa + ((dc >> 8) & 0xFFu) * inv + 127u) / 255u);
                    const std::uint32_t b = ((((sc >> 16) & 0xFFu) * sa + ((dc >> 16) & 0xFFu) * inv + 127u) / 255u);
                    const std::uint32_t a = std::min<std::uint32_t>(255u, sa + (da * inv + 127u) / 255u);
                    drow[dx] = r | (g << 8) | (b << 16) | (a << 24);
                }
            }
        }
    };

    auto run_qm_command = [&](quickmenu::Command cmd, int step, bool from_side = false) {
        using C = quickmenu::Command;
        if (cmd == C::none) return;
        const int dir = (step < 0) ? -1 : 1;
        switch (cmd) {
        case C::resume:
            set_menu_open(false);
            break;
        case C::save:
            if (save_koudelka_slot(states_dir, cfg.save_slot, sys, gpu, mdec, spu)) {
                qm_slots_dirty = true;
                invalidate_slot_preview();
                kdl_chimes.trigger(ui_chimes::Kind::Saved);
                show_toast(nocturne::i18n::tr_fmt("toast.state_saved", "Saved to Slot {0}", {std::to_string(cfg.save_slot)}));
            } else {
                kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                show_toast(nocturne::i18n::tr("toast.state_save_failed", "Save state failed"));
            }
            break;
        case C::load:
            if (load_with_undo(slot_path(cfg.save_slot))) {
                sound_pipe.flush();
                if (coop_session.active() && coop_session.has_authority()) coop_session.broadcast_checkpoint(true);
                show_toast(nocturne::i18n::tr_fmt("toast.state_loaded", "Loaded Slot {0}", {std::to_string(cfg.save_slot)}));
                set_menu_open(false);
                kdl_chimes.trigger(ui_chimes::Kind::Loaded);
            } else {
                kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                show_toast(slot_load_failed_text(cfg.save_slot));
            }
            break;
        case C::undo_load: {
            if (coop_session.active()) {
                kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                show_toast(nocturne::i18n::tr("qs.undo_coop", "Undo Last Load is off during co-op"));
                break;
            }
            if (load_undo_state.empty()) {
                kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                show_toast(nocturne::i18n::tr("qs.undo_none", "No load to undo yet"));
                break;
            }
            // The game as it is now takes the undo's place, so a second undo goes back to the loaded state.
            std::vector<std::uint8_t> now_state;
            const bool have_now = psx::save_state_to_memory(now_state, sys, gpu, mdec, spu);
            if (psx::load_state_from_memory(load_undo_state.data(), load_undo_state.size(), sys, gpu, mdec, spu)) {
                sound_pipe.flush();
                load_undo_state = have_now ? std::move(now_state) : std::vector<std::uint8_t>{};
                show_toast(nocturne::i18n::tr("qs.undo_done", "Load undone: back to where you were"));
                set_menu_open(false);
                kdl_chimes.trigger(ui_chimes::Kind::Loaded);
            } else {
                kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                show_toast(nocturne::i18n::tr("qs.undo_failed", "Could not undo the load; the game goes on where it was"));
            }
            break;
        }
        case C::slot_save: {
            const int s = std::clamp(qm.selected_slot(), 0, 9);
            if (qm_slots[static_cast<std::size_t>(s)].exists && !qm.slot_save_armed()) {
                qm.arm_slot_save();
                kdl_chimes.trigger(ui_chimes::Kind::MenuSelect);
                show_toast(nocturne::i18n::tr_fmt("qm.saves.overwrite_again", "Press {0} again to OVERWRITE this slot!",
                                                  {nocturne::prompts::act(nocturne::prompts::Act::Save)}));
                break;
            }
            qm.clear_slot_armed();
            cfg.save_slot = s;
            keys_text = keymap::with_setting(keys_text, "save_slot", std::to_string(cfg.save_slot));
            persist_keys();
            if (save_koudelka_slot(states_dir, s, sys, gpu, mdec, spu)) {
                qm_slots_dirty = true;
                invalidate_slot_preview();
                kdl_chimes.trigger(ui_chimes::Kind::Saved);
                show_toast(nocturne::i18n::tr_fmt("toast.state_saved", "Saved to Slot {0}", {std::to_string(s)}));
            } else {
                kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                show_toast(nocturne::i18n::tr("toast.state_save_failed", "Save state failed"));
            }
            break;
        }
        case C::slot_load: {
            const int s = std::clamp(qm.selected_slot(), 0, 9);
            qm.clear_slot_armed();
            cfg.save_slot = s;
            keys_text = keymap::with_setting(keys_text, "save_slot", std::to_string(cfg.save_slot));
            persist_keys();
            if (load_with_undo(slot_path(s))) {
                sound_pipe.flush();
                if (coop_session.active() && coop_session.has_authority()) coop_session.broadcast_checkpoint(true);
                show_toast(nocturne::i18n::tr_fmt("toast.state_loaded", "Loaded Slot {0}", {std::to_string(s)}));
                set_menu_open(false);
                kdl_chimes.trigger(ui_chimes::Kind::Loaded);
            } else {
                kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                show_toast(slot_load_failed_text(s));
            }
            break;
        }
        case C::slot_delete: {
            const int s = std::clamp(qm.selected_slot(), 0, 9);
            if (!qm_slots[static_cast<std::size_t>(s)].exists) break;
            if (!qm.slot_delete_armed()) {
                qm.arm_slot_delete();
                kdl_chimes.trigger(ui_chimes::Kind::MenuSelect);
                show_toast(nocturne::i18n::tr_fmt("qm.saves.delete_again", "Press {0} again to DELETE this slot!",
                                                  {nocturne::prompts::act(nocturne::prompts::Act::Delete)}));
                break;
            }
            qm.clear_slot_armed();
            std::error_code ec;
            const fs::path state_file = states_dir / ("slot_" + std::to_string(s) + ".state");
            fs::remove(state_file, ec);
            // The slot only counts as deleted when its state is gone (a file held open by another program stays); the
            // .meta and .thumb go with it, and a failure says nothing it did not do, as the PS2 quick menu does.
            const bool gone = !fs::exists(state_file, ec) && !ec;
            qm_slots_dirty = true;
            invalidate_slot_preview();
            if (!gone) {
                kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                break;
            }
            fs::remove(states_dir / ("slot_" + std::to_string(s) + ".meta"), ec);
            fs::remove(states_dir / ("slot_" + std::to_string(s) + ".thumb"), ec);
            kdl_chimes.trigger(ui_chimes::Kind::Saved);
            show_toast(nocturne::i18n::tr_fmt("toast.deleted", "Deleted {0}", {nocturne::i18n::tr_fmt("qm.common.slot", "Slot {0}", {std::to_string(s)})}));
            break;
        }
        case C::photo_mode:
            set_photo_mode(true);
            break;
        case C::screenshot:
            take_clean_screenshot();
            break;
        case C::bug_snapshot:
            activate_menu_item(2, 6);
            break;
        case C::bug_open_folder: {
            const std::filesystem::path bug_dir = ingame_bug::resolve_bug_reports_dir(game_dir);
            std::error_code ec;
            std::filesystem::path newest_md;
            std::filesystem::file_time_type newest_t{};
            if (std::filesystem::is_directory(bug_dir, ec)) {
                for (const auto &ent : std::filesystem::directory_iterator(bug_dir, ec)) {
                    if (!ec && ent.is_regular_file(ec) && ent.path().extension() == ".md") {
                        const auto mt = ent.last_write_time(ec);
                        if (!ec && (newest_md.empty() || mt > newest_t)) {
                            newest_t = mt;
                            newest_md = ent.path();
                        }
                    }
                }
            }
            ingame_bug::open_bug_reports_folder(newest_md.empty() ? bug_dir : newest_md);
            show_toast(nocturne::i18n::tr("toast.bug_folder", "Opened the bug_reports folder"));
            break;
        }
        case C::bug_open_github:
            ingame_bug::open_github_bug_form();
            show_toast(nocturne::i18n::tr("toast.bug_form", "Opened the GitHub bug form in your browser"));
            break;
        case C::quit:
            menu_exit_code = 0;
            running = false;
            break;
        case C::restart_game:
            menu_exit_code = quickmenu::kExitCodeRestart;
            running = false;
            break;
        case C::exit_all:
            menu_exit_code = quickmenu::kExitCodeExitAll;
            running = false;
            break;
        case C::experimental_beta:
            step_menu_item(5, 2, dir);
            break;
        case C::ps1_renderer: {
            const bool want_hw = !gpu.is_hw_renderer_active();
            vex.hw_renderer = want_hw;
            gpu.set_hw_renderer(want_hw);
            keys_text = keymap::with_setting(keys_text, "renderer", want_hw ? "d3d11" : "sw");
            persist_keys();
            show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.kdl_rend", "Koudelka Renderer"), want_hw ? nocturne::i18n::tr("opt.d3d11", "Direct3D 11") : nocturne::i18n::tr("opt.cpu_soft", "Software (CPU)")));
            break;
        }
        case C::ps1_scale: {
            const int nxt = std::clamp(gpu.scale + dir, 1, 8);
            vex.scale = nxt;
            gpu.set_scale(nxt);
            keys_text = keymap::with_setting(keys_text, "scale", std::to_string(nxt));
            persist_keys();
            break;
        }
        case C::tex_dump: {
            cfg.tex_dump = (cfg.tex_dump != 0) ? 0 : 1;
            tex_dump_ctl.apply(gpu, tex_dump_wanted(), tex_dump_root);
            keys_text = keymap::with_setting(keys_text, "tex_dump", cfg.tex_dump ? "on" : "off");
            persist_keys();
            show_toast(cfg.tex_dump ? nocturne::i18n::tr("qm.toast.tex_dump_on", "Texture dumping on: new textures go to dumps/textures/")
                                    : nocturne::i18n::tr("qm.toast.tex_dump_off", "Texture dumping off"));
            break;
        }
        case C::ps1_pgxp: {
            vex.pgxp = !vex.pgxp;
            gpu.set_pgxp_enabled((cfg.experimental_beta != 0) && vex.pgxp);
            keys_text = keymap::with_setting(keys_text, "pgxp", vex.pgxp ? "on" : "off");
            persist_keys();
            show_toast("[BETA] " + nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.kdl_pgxp", "PGXP Geometry Precision"), vex.pgxp));
            break;
        }
        case C::ps1_seam_fill: {
            if (gpu.pgxp_enabled) {  // the player's own choice is kept for when PGXP goes off
                show_toast("[BETA] " + nocturne::i18n::tr("qm.ps1.seam_fill_pgxp", "Seam Fill stays on while PGXP is on"));
                break;
            }
            vex.seam_fill = !vex.seam_fill;
            gpu.seam_fill_enabled = (cfg.experimental_beta != 0) && vex.seam_fill;
            keys_text = keymap::with_setting(keys_text, "seam_fill", vex.seam_fill ? "on" : "off");
            persist_keys();
            show_toast("[BETA] " + (vex.seam_fill ? nocturne::i18n::tr("qm.toast.seam_fill_on", "Seam Fill: ON")
                                                   : nocturne::i18n::tr("qm.toast.seam_fill_off", "Seam Fill: OFF")));
            break;
        }
        case C::ps1_bg_upscale: {
            vex.bg_upscale = !vex.bg_upscale;
            gpu.backdrop_upscale_enabled = (cfg.experimental_beta != 0) && vex.bg_upscale;
            keys_text = keymap::with_setting(keys_text, "bg_upscale", vex.bg_upscale ? "on" : "off");
            persist_keys();
            show_toast("[BETA] " + (vex.bg_upscale ? nocturne::i18n::tr("qm.toast.bg_upscale_on", "Background Upscaling: ON")
                                                    : nocturne::i18n::tr("qm.toast.bg_upscale_off", "Background Upscaling: OFF")));
            break;
        }
        case C::ps1_save_hint: {
            vex.kdl_save_hint = !vex.kdl_save_hint;  // the save point watch follows it from the next frame
            keys_text = keymap::with_setting(keys_text, "kdl_save_hint", vex.kdl_save_hint ? "on" : "off");
            persist_keys();
            show_toast("[BETA] " + (vex.kdl_save_hint ? nocturne::i18n::tr("qm.toast.save_hint_on", "Save Point Hint: ON")
                                                       : nocturne::i18n::tr("qm.toast.save_hint_off", "Save Point Hint: OFF")));
            break;
        }
        case C::ps1_examine_hint: {
            vex.kdl_examine_hint = !vex.kdl_examine_hint;
            keys_text = keymap::with_setting(keys_text, "kdl_examine_hint", vex.kdl_examine_hint ? "on" : "off");
            persist_keys();
            show_toast("[BETA] " + (vex.kdl_examine_hint ? nocturne::i18n::tr("qm.toast.examine_hint_on", "Examine Hint: ON")
                                                          : nocturne::i18n::tr("qm.toast.examine_hint_off", "Examine Hint: OFF")));
            break;
        }
        case C::ps1_item_desc: {
            vex.kdl_item_desc = !vex.kdl_item_desc;  // the item menu watch follows it from the next frame
            keys_text = keymap::with_setting(keys_text, "kdl_item_desc", vex.kdl_item_desc ? "on" : "off");
            persist_keys();
            show_toast("[BETA] " + (vex.kdl_item_desc ? nocturne::i18n::tr("qm.toast.item_desc_on", "Item Descriptions: ON")
                                                       : nocturne::i18n::tr("qm.toast.item_desc_off", "Item Descriptions: OFF")));
            break;
        }
        case C::ps1_subtitles: {
            vex.kdl_subtitles = !vex.kdl_subtitles;  // the frame loop follows it from the next frame
            keys_text = keymap::with_setting(keys_text, "kdl_subtitles", vex.kdl_subtitles ? "on" : "off");
            persist_keys();
            if (vex.kdl_subtitles && !kdl_subtitles::any_file(kdl_subs_dir)) {
                std::error_code ec;
                fs::create_directories(kdl_subs_dir, ec);  // so there is a folder to put them in
                show_toast("[BETA] " + nocturne::i18n::tr("qm.toast.subtitles_none", "Subtitles: ON. Put your .srt files in games/koudelka/subtitles"));
            } else {
                show_toast("[BETA] " + (vex.kdl_subtitles ? nocturne::i18n::tr("qm.toast.subtitles_on", "Subtitles: ON")
                                                           : nocturne::i18n::tr("qm.toast.subtitles_off", "Subtitles: OFF")));
            }
            break;
        }
        case C::ps1_hats:
        case C::ps1_hat_koudelka:
        case C::ps1_hat_edward:
        case C::ps1_hat_james:
        case C::ps1_hat_koudelka_size:
        case C::ps1_hat_edward_size:
        case C::ps1_hat_james_size:
        case C::ps1_hat_koudelka_height:
        case C::ps1_hat_edward_height:
        case C::ps1_hat_james_height: {
            kdl_hats::Choice &hats = vex.kdl_hats;
            const int who = quickmenu::hat_row(cmd, C::ps1_hat_koudelka);
            const int size = quickmenu::hat_row(cmd, C::ps1_hat_koudelka_size), height = quickmenu::hat_row(cmd, C::ps1_hat_koudelka_height);
            auto nudge = [dir](int &n, int lo, int hi) { n = std::clamp(n + dir * 5, lo, hi); };
            if (cmd == C::ps1_hats) hats.on = !hats.on;
            else if (!hats.on) break;  // the row is shown locked
            else if (size >= 0) nudge(hats.size[static_cast<std::size_t>(size)], kdl_hats::kSizeMin, kdl_hats::kSizeMax);
            else if (height >= 0) nudge(hats.height[static_cast<std::size_t>(height)], kdl_hats::kHeightMin, kdl_hats::kHeightMax);
            else {
                kdl_hat_items = kdl_hats::list(kdl_hats_dir);
                hats.hat[static_cast<std::size_t>(who)] = kdl_hats::step(kdl_hat_items, hats.hat[static_cast<std::size_t>(who)], dir);
            }
            refresh_kdl_hats();
            kdl_hats::write_settings(hats, [&](const std::string &key, const std::string &value) {
                keys_text = keymap::with_setting(keys_text, key, value);
            });
            persist_keys();
            if (who >= 0 && kdl_wardrobe.unreadable(hats.hat[static_cast<std::size_t>(who)])) {
                show_toast("[BETA] " + nocturne::i18n::tr_fmt("toast.hat_unreadable", "{0} can't be read as a hat model", {hats.hat[static_cast<std::size_t>(who)]}));
            } else if (cmd == C::ps1_hats) {
                const std::string hint = kdl_hats::missing_hint(gpu);
                show_toast(!hint.empty() ? hint : "[BETA] " + (hats.on ? nocturne::i18n::tr("launcher.hats.toast_on", "Hats are on")
                                                                      : nocturne::i18n::tr("launcher.hats.toast_off", "Hats are off")));
            }
            break;
        }
        case C::ps1_no_battles: {
            vex.kdl_no_battles = !vex.kdl_no_battles;  // the frame loop follows it from the next frame
            keys_text = keymap::with_setting(keys_text, "kdl_no_random_battles", vex.kdl_no_battles ? "on" : "off");
            persist_keys();
            show_toast("[BETA] " + (vex.kdl_no_battles ? nocturne::i18n::tr("qm.toast.no_battles_on", "No Random Battles: ON")
                                                        : nocturne::i18n::tr("qm.toast.no_battles_off", "No Random Battles: OFF")));
            break;
        }
        case C::ps1_equip_swap: {
            vex.kdl_equip_swap = !vex.kdl_equip_swap;
            keys_text = keymap::with_setting(keys_text, "kdl_equip_swap", vex.kdl_equip_swap ? "on" : "off");
            persist_keys();
            show_toast("[BETA] " + (vex.kdl_equip_swap ? nocturne::i18n::tr("qm.toast.equip_swap_on", "Take From Party: ON")
                                                        : nocturne::i18n::tr("qm.toast.equip_swap_off", "Take From Party: OFF")));
            break;
        }
        case C::ps1_quick_map: {
            vex.kdl_quick_map = !vex.kdl_quick_map;  // the R3 tap watch follows it from the next frame
            keys_text = keymap::with_setting(keys_text, "kdl_quick_map", vex.kdl_quick_map ? "on" : "off");
            persist_keys();
            show_toast("[BETA] " + (vex.kdl_quick_map ? nocturne::i18n::tr("qm.toast.quick_map_on", "Quick Map: ON")
                                                       : nocturne::i18n::tr("qm.toast.quick_map_off", "Quick Map: OFF")));
            break;
        }
        case C::ps1_gpu_thread: {
            vex.gpu_thread = !vex.gpu_thread;  // the main loop picks it up before the next frame
            keys_text = keymap::with_setting(keys_text, "gpu_thread", vex.gpu_thread ? "on" : "off");
            persist_keys();
            show_toast("[BETA] " + (vex.gpu_thread ? nocturne::i18n::tr("qm.toast.gpu_thread_on", "GPU Thread: ON")
                                                    : nocturne::i18n::tr("qm.toast.gpu_thread_off", "GPU Thread: OFF")));
            break;
        }
        case C::ps1_cpu_clock: {
            vex.kdl_cpu_clock = (std::clamp(vex.kdl_cpu_clock, 0, 2) + (dir < 0 ? 2 : 1)) % 3;
            const std::uint32_t mul = (cfg.experimental_beta != 0) ? cpu_mul_from_idx(vex.kdl_cpu_clock) : 1u;
            sys.set_cpu_clock_mul(mul);
            static const char *const kClockKeys[3] = {"1x", "2x", "4x"};
            keys_text = keymap::with_setting(keys_text, "kdl_cpu_clock", kClockKeys[vex.kdl_cpu_clock]);
            persist_keys();
            show_toast("[BETA] " + nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.kdl_cpu_clock", "CPU Headroom (Zero-Slowdown)"), vex.kdl_cpu_clock == 2 ? nocturne::i18n::tr("launcher.settings.kdl_cpu_4x", "4x Ultra") : vex.kdl_cpu_clock == 1 ? nocturne::i18n::tr("launcher.settings.kdl_cpu_2x", "2x Smooth") : nocturne::i18n::tr("launcher.settings.kdl_cpu_1x", "1x Stock")));
            break;
        }
        case C::ps1_filter_3d: {
            vex.filter_3d = (vex.filter_3d + (dir < 0 ? 2 : 1)) % 3;
            gpu.set_filter_3d(vex.filter_3d);
            static const char *const kF3dKeys[3] = {"nearest", "bilinear", "sharp"};
            keys_text = keymap::with_setting(keys_text, "filter_3d", kF3dKeys[vex.filter_3d]);
            persist_keys();
            break;
        }
        case C::anisotropy: {
            static constexpr int kAf[4] = {1, 4, 8, 16};
            int idx = (gpu.anisotropy >= 16) ? 3 : (gpu.anisotropy >= 8 ? 2 : (gpu.anisotropy >= 4 ? 1 : 0));
            idx = (idx + (dir < 0 ? 3 : 1)) % 4;
            cfg.anisotropy = kAf[idx];
            gpu.set_anisotropy(cfg.anisotropy);
            keys_text = keymap::with_setting(keys_text, "anisotropy", std::to_string(cfg.anisotropy));
            persist_keys();
            break;
        }
        case C::aspect: {
            vex.aspect_mode = (vex.aspect_mode + (dir < 0 ? 6 : 1)) % 7;
            static const char *const kAspKeys[7] = {"auto", "4:3", "16:10", "16:9", "21:9", "32:9", "stretch"};
            keys_text = keymap::with_setting(keys_text, "aspect", kAspKeys[vex.aspect_mode]);
            persist_keys();
            break;
        }
        case C::fullscreen:
            cfg.fullscreen = !cfg.fullscreen;
            SDL_SetWindowFullscreen(window, cfg.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
            keys_text = keymap::with_setting(keys_text, "fullscreen", cfg.fullscreen ? "1" : "0");
            persist_keys();
            break;
        case C::ps1_vsync:
            vex.vsync = !vex.vsync;
            gpu.vsync = vex.vsync;
            keys_text = keymap::with_setting(keys_text, "present_mode", vex.vsync ? "fifo" : "immediate");
            persist_keys();
            break;
        case C::sharp_2d:
            cfg.sharp_2d = (cfg.sharp_2d <= 0) ? 1 : 0;
            tex_filter_dirty = true;
            SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, cfg.sharp_2d <= 0 ? "linear" : "nearest");
            keys_text = keymap::with_setting(keys_text, "sharp_2d", cfg.sharp_2d <= 0 ? "soft" : "sharp");
            persist_keys();
            break;
        case C::fmv_upscale: {
            static const char *const kFmvKeys[4] = {"off", "standard", "strong", "cinema"};
            vex.fmv_upscale = (vex.fmv_upscale + (dir < 0 ? 3 : 1)) % 4;
            gpu.fmv_upscale = (cfg.experimental_beta != 0) ? vex.fmv_upscale : 0;
            if (gpu.fmv_upscale == 0) gpu.fmv_split_pos = 0;
            keys_text = keymap::with_setting(keys_text, "fmv_upscale", kFmvKeys[vex.fmv_upscale]);
            persist_keys();
            break;
        }
        case C::fmv_deblock:
            vex.fmv_deblock = std::clamp(vex.fmv_deblock + dir * 5, 0, 100);
            gpu.fmv_deblock = vex.fmv_deblock;
            keys_text = keymap::with_setting(keys_text, "fmv_deblock", std::to_string(vex.fmv_deblock));
            persist_keys();
            break;
        case C::fmv_sharpness:
            vex.fmv_sharpness = std::clamp(vex.fmv_sharpness + dir * 5, 0, 100);
            gpu.fmv_sharpness = vex.fmv_sharpness;
            keys_text = keymap::with_setting(keys_text, "fmv_sharpness", std::to_string(vex.fmv_sharpness));
            persist_keys();
            break;
        case C::fmv_split_preview:
            if (gpu.fmv_upscale <= 0) {
                gpu.fmv_split_pos = 0;
            } else if (!from_side) {
                gpu.fmv_split_pos = (gpu.fmv_split_pos > 0) ? 0 : 50;
            } else if (dir < 0) {
                gpu.fmv_split_pos = (gpu.fmv_split_pos <= 5) ? 0 : (gpu.fmv_split_pos - 5);
            } else {
                gpu.fmv_split_pos = (gpu.fmv_split_pos == 0) ? 50 : std::min(gpu.fmv_split_pos + 5, 95);
            }
            break;
        case C::ps1_hdr_mode: {
            static const char *const kHdrKeys[3] = {"off", "auto", "on"};
            vex.hdr_mode = (vex.hdr_mode + (dir < 0 ? 2 : 1)) % 3;
            gpu.hdr_mode = (cfg.experimental_beta != 0) ? vex.hdr_mode : 0;
            keys_text = keymap::with_setting(keys_text, "hdr_mode", kHdrKeys[vex.hdr_mode]);
            persist_keys();
            break;
        }
        case C::ps1_hdr_peak:
            vex.hdr_peak_nits = psx::hdr::step_peak(vex.hdr_peak_nits, dir);
            gpu.hdr_peak_nits = vex.hdr_peak_nits;
            keys_text = keymap::with_setting(keys_text, "hdr_peak_nits", psx::hdr::setting_text(vex.hdr_peak_nits));
            persist_keys();
            break;
        case C::ps1_hdr_paper:
            vex.hdr_paper_white = psx::hdr::step_paper(vex.hdr_paper_white, dir);
            gpu.hdr_paper_white = vex.hdr_paper_white;
            keys_text = keymap::with_setting(keys_text, "hdr_paper_white", psx::hdr::setting_text(vex.hdr_paper_white));
            persist_keys();
            break;
        case C::perf_hud:
            cfg.perf_hud = debug_hud::next_mode(cfg.perf_hud, dir);
            if (coop_session.active()) coop_session.set_debug_telemetry(cfg.perf_hud != 0);
            keys_text = keymap::with_setting(keys_text, "perf_hud", debug_hud::mode_config_value(cfg.perf_hud));
            persist_keys();
            break;
        case C::reset_graphics: {
            qm.reset_position();
            cfg.menu_pos_x = -1;
            cfg.menu_pos_y = -1;
            keys_text = keymap::with_setting(keys_text, "menu_pos_x", "-1");
            keys_text = keymap::with_setting(keys_text, "menu_pos_y", "-1");
            const bool prev_low_lat = (cfg.experimental_beta != 0 && cfg.low_latency != 0);
            cfg.experimental_beta = 0;
            cfg.turbo_loads = 0;
            cfg.low_latency = 0;
            cfg.button_icons = static_cast<int>(nocturne::prompts::Mode::Auto);
            cfg.brightness = 0; cfg.contrast = 100; cfg.scanlines = 0;
            cfg.anisotropy = 16; cfg.dedither = 1;
            cfg.visual_preset = 0; cfg.fsr_upscale = 0; cfg.cas_sharpen = 0; cfg.aa_mode = 0;
            vex.filter_3d = 2;
            vex.pgxp = false; vex.seam_fill = false; vex.bg_upscale = false; vex.gpu_thread = false; vex.kdl_cpu_clock = 0; vex.hdr_mode = 0; vex.hdr_peak_nits = psx::hdr::kAuto; vex.hdr_paper_white = psx::hdr::kAuto;
            sys.set_cpu_clock_mul(1u);
            vex.fmv_upscale = 0; vex.fmv_deblock = 50; vex.fmv_sharpness = 50; vex.bloom = 0; vex.fxaa = false; vex.vignette = 0;
            vex.kdl_pad_modern = false;
            vex.kdl_hats.on = false; vex.kdl_hats.size = kdl_hats::Choice{}.size; vex.kdl_hats.height = {};  // the picks stay
            cfg.tex_dump = 0;
            gpu.set_pgxp_enabled(false);
            gpu.seam_fill_enabled = false;
            gpu.backdrop_upscale_enabled = false;
            gpu.set_filter_3d(2);
            gpu.set_anisotropy(16);
            gpu.set_disable_dithering(true);
            gpu.fmv_upscale = 0; gpu.fmv_deblock = 50; gpu.fmv_sharpness = 50; gpu.fmv_split_pos = 0;
            gpu.hdr_mode = 0; gpu.hdr_peak_nits = psx::hdr::kAuto; gpu.hdr_paper_white = psx::hdr::kAuto;
            gpu.bloom = 0.0f; gpu.vignette = 0.0f;
            gpu.visual_preset = 0;
            gpu.fsr_upscale = false; gpu.cas_sharpening = false; gpu.fxaa = false;
            apply_kdl_beta_runtime(prev_low_lat);
            keys_text = keymap::with_setting(keys_text, "experimental_beta", "off");
            keys_text = keymap::with_setting(keys_text, "turbo_loads", "off");
            keys_text = keymap::with_setting(keys_text, "low_latency", "off");
            keys_text = keymap::with_setting(keys_text, "button_icons", "auto");
            keys_text = keymap::with_setting(keys_text, "filter_3d", "sharp");
            keys_text = keymap::with_setting(keys_text, "anisotropy", "16");
            keys_text = keymap::with_setting(keys_text, "dedither", "on");
            keys_text = keymap::with_setting(keys_text, "pgxp", "off");
            keys_text = keymap::with_setting(keys_text, "seam_fill", "off");
            keys_text = keymap::with_setting(keys_text, "bg_upscale", "off");
            keys_text = keymap::with_setting(keys_text, "gpu_thread", "off");
            keys_text = keymap::with_setting(keys_text, "kdl_cpu_clock", "1x");
            keys_text = keymap::with_setting(keys_text, "fmv_upscale", "off");
            keys_text = keymap::with_setting(keys_text, "fmv_deblock", "50");
            keys_text = keymap::with_setting(keys_text, "fmv_sharpness", "50");
            keys_text = keymap::with_setting(keys_text, "hdr_mode", "off");
            keys_text = keymap::with_setting(keys_text, "hdr_peak_nits", "auto");
            keys_text = keymap::with_setting(keys_text, "hdr_paper_white", "auto");
            keys_text = keymap::with_setting(keys_text, "bloom", "0");
            keys_text = keymap::with_setting(keys_text, "vignette", "0");
            keys_text = keymap::with_setting(keys_text, "visual_preset", "raw");
            keys_text = keymap::with_setting(keys_text, "fsr_upscale", "off");
            keys_text = keymap::with_setting(keys_text, "cas_sharpen", "0");
            keys_text = keymap::with_setting(keys_text, "aa_mode", "off");
            keys_text = keymap::with_setting(keys_text, "kdl_pad_modern", "off");
            kdl_hats::write_settings(vex.kdl_hats, [&](const std::string &key, const std::string &value) {
                keys_text = keymap::with_setting(keys_text, key, value);
            });
            keys_text = keymap::with_setting(keys_text, "tex_dump", "off");
            keys_text = keymap::with_setting(keys_text, "brightness", "0");
            keys_text = keymap::with_setting(keys_text, "contrast", "100");
            keys_text = keymap::with_setting(keys_text, "scanlines", "0");
            persist_keys();
            show_toast(nocturne::i18n::tr("toast.koudelka_reset", "Koudelka's graphics and Beta settings are back to their defaults"));
            break;
        }
        case C::ps1_visual_preset:
            gpu.visual_preset = (gpu.visual_preset + (dir < 0 ? 4 : 1)) % 5;
            keys_text = keymap::with_setting(keys_text, "visual_preset", std::to_string(gpu.visual_preset));
            persist_keys();
            break;
        case C::ps1_dedither:
            cfg.dedither = gpu.disable_dithering ? 0 : 1;
            gpu.set_disable_dithering(cfg.dedither != 0);
            keys_text = keymap::with_setting(keys_text, "dedither", cfg.dedither ? "on" : "off");
            persist_keys();
            break;
        case C::fsr_upscale:
            gpu.fsr_upscale = !gpu.fsr_upscale;
            keys_text = keymap::with_setting(keys_text, "fsr_upscale", gpu.fsr_upscale ? "1" : "0");
            persist_keys();
            break;
        case C::cas_sharpen:
            gpu.cas_sharpening = !gpu.cas_sharpening;
            keys_text = keymap::with_setting(keys_text, "cas_sharpen", gpu.cas_sharpening ? "1" : "0");
            persist_keys();
            break;
        case C::aa_mode:
            gpu.fxaa = !gpu.fxaa;
            vex.fxaa = gpu.fxaa;
            cfg.aa_mode = gpu.fxaa ? 1 : 0;
            keys_text = keymap::with_setting(keys_text, "aa_mode", gpu.fxaa ? "1" : "0");
            keys_text = keymap::with_setting(keys_text, "psx_fxaa", gpu.fxaa ? "1" : "0");
            persist_keys();
            break;
        case C::brightness:
            cfg.brightness = std::clamp(cfg.brightness + dir * 5, -50, 50);
            keys_text = keymap::with_setting(keys_text, "brightness", std::to_string(cfg.brightness));
            persist_keys();
            break;
        case C::contrast:
            cfg.contrast = std::clamp(cfg.contrast + dir * 5, 50, 150);
            keys_text = keymap::with_setting(keys_text, "contrast", std::to_string(cfg.contrast));
            persist_keys();
            break;
        case C::bloom:
            vex.bloom = std::clamp(vex.bloom + dir * 5, 0, 100);
            gpu.bloom = static_cast<float>(vex.bloom) * 0.01f;
            keys_text = keymap::with_setting(keys_text, "bloom", std::to_string(vex.bloom));
            persist_keys();
            break;
        case C::vignette:
            vex.vignette = std::clamp(vex.vignette + dir * 5, 0, 100);
            gpu.vignette = static_cast<float>(vex.vignette) * 0.01f;
            keys_text = keymap::with_setting(keys_text, "vignette", std::to_string(vex.vignette));
            persist_keys();
            break;
        case C::scanlines:
            cfg.scanlines = std::clamp(cfg.scanlines + dir * 5, 0, 100);
            keys_text = keymap::with_setting(keys_text, "scanlines", std::to_string(cfg.scanlines));
            persist_keys();
            break;
        case C::toast_theme:
            cfg.toast_theme = (cfg.toast_theme + (dir < 0 ? 3 : 1)) % 4;
            keys_text = keymap::with_setting(keys_text, "toast_theme", achievements::catalog_toast_theme_word(cfg.toast_theme));
            persist_keys();
            show_toast(nocturne::toast::setting(nocturne::i18n::tr("qm.graphics.toast_theme", "Achievement Banner Theme"), nocturne::toast::banner_theme(cfg.toast_theme)));
            break;
        case C::master_volume: step_menu_item(1, 0, dir); break;
        case C::volume_boost:  step_menu_item(1, 1, dir); break;
        case C::mute:          step_menu_item(1, 2, dir); break;
        case C::bgm_volume:    step_menu_item(1, 3, dir); break;
        case C::sfx_volume:    step_menu_item(1, 4, dir); break;
        case C::audio_stretch: step_menu_item(1, 5, dir); break;
        case C::chime_volume:
            cfg.chime_volume = std::clamp(cfg.chime_volume + dir * 5, 0, 100);
            kdl_chimes.set_volume(cfg.chime_volume);
            keys_text = keymap::with_setting(keys_text, "chime_volume", std::to_string(cfg.chime_volume));
            persist_keys();
            break;
        case C::switch_disc:   step_menu_item(5, 0, dir); break;
        case C::fast_disc:     step_menu_item(5, 1, dir); break;
        case C::turbo_speed:   step_menu_item(5, 4, dir); break;
        case C::turbo_loads:   step_menu_item(5, 6, dir); break;
        case C::low_latency:   step_menu_item(5, 7, dir); break;
        case C::button_icons: {
            constexpr int n = nocturne::prompts::kModeCount;
            cfg.button_icons = (std::clamp(cfg.button_icons, 0, n - 1) + (dir < 0 ? n - 1 : 1)) % n;
            nocturne::prompts::configure(cfg.button_icons, cfg.experimental_beta != 0);
            keys_text = keymap::with_setting(keys_text, "button_icons", nocturne::prompts::mode_word(cfg.button_icons));
            persist_keys();
            break;
        }
        case C::ps1_pad_modern:step_menu_item(5, 5, dir); break;
        case C::ps1_flush_memcard: activate_menu_item(2, 5); break;
        case C::coop_pass_control:
            if (coop_session.active()) coop_session.pass_authority_next(coop::AuthorityReason::ManualF6);
            break;
        case C::coop_resync:
            if (coop_session.active()) {
                if (coop_session.has_authority()) coop_session.broadcast_checkpoint(false);
                else coop_session.request_resync();
            }
            break;
        case C::coop_slot_1:
        case C::coop_slot_2:
        case C::coop_slot_3: {
            const int slot = static_cast<int>(cmd) - static_cast<int>(C::coop_slot_1);
            const std::uint8_t cur = coop_session.settings().slot_owner[slot];
            coop_session.set_slot_owner(slot, static_cast<std::uint8_t>((cur + (dir < 0 ? 2 : 1)) % 3u));
            break;
        }
        case C::coop_auto_turn:
            coop_session.set_auto_battle_turn(!coop_session.settings().auto_battle_turn);
            break;
        case C::coop_hud_toggle:
            coop_session.set_show_hud(!coop_session.settings().show_hud);
            break;
        case C::coop_ping_toggle:
            coop_session.set_allow_pings(!coop_session.settings().allow_pings);
            break;
        case C::coop_chat_toggle:
            coop_session.set_show_chat(!coop_session.settings().show_chat);
            break;
        case C::key_edit:
            capturing_key_row = qm.key_row();
            break;
        case C::key_defaults:
            activate_menu_item(3, kPsxControlsRowCount - 1);
            qm.stop_capture();
            capturing_key_row = -1;
            break;
        case C::mod_toggle: {
            const int mi = qm.selected_mod();
            if (mi >= 0 && mi < static_cast<int>(kdl_installed_mods.size())) {
                mod_settings_idx = -1;
                activate_menu_item(6, mi);
            }
            break;
        }
        case C::mod_open_settings: {
            const int mi = qm.selected_mod();
            if (mi >= 0 && mi < static_cast<int>(kdl_installed_mods.size())) {
                const auto &m = kdl_installed_mods[static_cast<std::size_t>(mi)];
                if (!m.settings.empty()) {
                    mod_settings_idx = mi;
                    qm.enter_mod_settings(mi, static_cast<int>(m.settings.size()));
                }
            }
            break;
        }
        case C::mod_setting_step: {
            const int mi = qm.active_mod_settings_index();
            const int si = qm.selected_mod_setting();
            if (mi >= 0 && mi < static_cast<int>(kdl_installed_mods.size()) && si >= 0) {
                mod_settings_idx = mi;
                step_menu_item(6, si, dir);
            }
            break;
        }
        case C::mod_settings_reset: {
            const int mi = qm.active_mod_settings_index();
            if (mi >= 0 && mi < static_cast<int>(kdl_installed_mods.size())) {
                mod_settings_idx = mi;
                activate_menu_item(6, static_cast<int>(kdl_installed_mods[static_cast<std::size_t>(mi)].settings.size()));
            }
            break;
        }
        default:
            break;
        }
        if (cmd != C::resume && cmd != C::quit && cmd != C::restart_game && cmd != C::exit_all &&
            cmd != C::save && cmd != C::load && cmd != C::undo_load &&
            cmd != C::slot_save && cmd != C::slot_load && cmd != C::slot_delete && cmd != C::bug_snapshot) {
            kdl_chimes.trigger(ui_chimes::Kind::MenuSelect);
        }
    };
    auto dispatch_qm_command = [&](quickmenu::Command cmd, int step, bool from_side = false) {
        if (cmd == quickmenu::Command::none) return;
        const bool hat = quickmenu::is_hat_command(cmd), showing = kdl_hat_still.active();
        if (showing && !hat) hat_still_stop();
        run_qm_command(cmd, step, from_side);
        if (menu_open && !coop_session.active() && (hat || showing)) hat_still_show();
    };

    double fps_smooth = 60.0;
    double dt_smooth = 1.0 / 60.0;
    double last_frame_t = steady_seconds();
    double next_frame_deadline = last_frame_t;
    debug_hud::FrameTimeHistory kdl_frame_hist;
    debug_hud::ProcessSampler kdl_proc_sampler;
    double kdl_cpu_pct = 0.0;
    double kdl_ram_mb = 0.0;
    std::uint64_t kdl_total_frames = 0;
    int last_disc_shown = -1;
    int turbo_half_phase = 0;

    bool win_minimized = false;
    bool win_focused = true;
    Uint32 last_shift_up_ms = 0;

    while (running && !sys.cpu.halted) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (nocturne::prompts::note_event(ev)) full_ui_cache.force_dirty = true;
            if ((ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP || ev.type == SDL_MOUSEMOTION ||
                 ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_MOUSEBUTTONUP || ev.type == SDL_MOUSEWHEEL ||
                 ev.type == SDL_CONTROLLERBUTTONDOWN || ev.type == SDL_CONTROLLERAXISMOTION) &&
                (menu_open || photo_mode || kdl_mod_inspector_open || coop_overlay.has_visible_content(coop_session))) {
                full_ui_cache.force_dirty = true;
            }
            if (ev.type == SDL_KEYUP &&
                (ev.key.keysym.scancode == SDL_SCANCODE_LSHIFT || ev.key.keysym.scancode == SDL_SCANCODE_RSHIFT)) {
                last_shift_up_ms = ev.key.timestamp;
            }
            if (ev.type == SDL_QUIT) {
                running = false;
            } else if (!photo_mode && coop_session.active() && [&]() {
                bool dummy_dirty = false;
                return coop_overlay.handle_sdl_event(ev, coop_session, menu_open, dummy_dirty);
            }()) {
                continue;
            } else if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_MINIMIZED) {
                win_minimized = true;
                if (!coop_session.active() && audio_dev != 0) sound_pipe.set_paused(true);
            } else if (ev.type == SDL_WINDOWEVENT &&
                       (ev.window.event == SDL_WINDOWEVENT_RESTORED || ev.window.event == SDL_WINDOWEVENT_MAXIMIZED)) {
                if (win_minimized) {
                    win_minimized = false;
                    if (!menu_open && !(photo_mode && photo_frozen) && audio_dev != 0) sound_pipe.set_paused(false);
                    next_frame_deadline = steady_seconds();
                }
            } else if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                win_focused = false;
            } else if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                win_focused = true;
                if (win_minimized) {
                    win_minimized = false;
                    if (!menu_open && !(photo_mode && photo_frozen) && audio_dev != 0) sound_pipe.set_paused(false);
                    next_frame_deadline = steady_seconds();
                }
                reload_keys_if_modified();
            } else if (ev.type == SDL_CONTROLLERDEVICEADDED && !controller) {
                controller = SDL_GameControllerOpen(ev.cdevice.which);
            } else if (ev.type == SDL_CONTROLLERDEVICEREMOVED && controller) {
                SDL_Joystick *joy = SDL_GameControllerGetJoystick(controller);
                if (!joy || SDL_JoystickInstanceID(joy) == ev.cdevice.which) {
                    SDL_GameControllerClose(controller);
                    controller = nullptr;
                }
            } else if (ev.type == SDL_MOUSEMOTION && menu_open && ev.motion.which != SDL_TOUCH_MOUSEID) {
                int ux = 0, uy = 0;
                map_window_to_ui(ev.motion.x, ev.motion.y, ux, uy);
                if (qm.dragging_window()) {
                    qm.update_drag(ux, uy);
                } else {
                    qm.select_at(ux, uy);
                }
            } else if (ev.type == SDL_MOUSEMOTION && photo_mode && !menu_open && ev.motion.which != SDL_TOUCH_MOUSEID) {
                if (photo_freecam.active()) {
                    // Free Camera: left drag orbits, right drag moves the orbit point sideways and up or down.
                    if (photo_drag_l) photo_freecam.orbit(ev.motion.xrel * 0.0025, ev.motion.yrel * 0.0025, 1.0);
                    if (photo_drag_r) photo_freecam.move(ev.motion.xrel * -0.002, 0.0, ev.motion.yrel * 0.002, 1.0);
                } else {
                    if (photo_drag_l) {
                        gpu.photo_pan_x = std::clamp(gpu.photo_pan_x + static_cast<float>(ev.motion.xrel) * 0.0012f / std::max(gpu.photo_zoom, 0.5f), -0.45f, 0.45f);
                        gpu.photo_pan_y = std::clamp(gpu.photo_pan_y + static_cast<float>(ev.motion.yrel) * 0.0012f / std::max(gpu.photo_zoom, 0.5f), -0.45f, 0.45f);
                    }
                    if (photo_drag_r) {
                        gpu.photo_roll_deg = std::clamp(gpu.photo_roll_deg + static_cast<float>(ev.motion.xrel) * 0.25f, -45.0f, 45.0f);
                    }
                }
            } else if (ev.type == SDL_MOUSEBUTTONDOWN && menu_open &&
                       ev.button.button == SDL_BUTTON_LEFT && ev.button.which != SDL_TOUCH_MOUSEID) {
                int ux = 0, uy = 0;
                map_window_to_ui(ev.button.x, ev.button.y, ux, uy);
                if (!qm.begin_drag_at(ux, uy)) {
                    quickmenu::Command cmd = quickmenu::Command::none;
                    if (qm.click_at(ux, uy, cmd)) {
                        if (cmd != quickmenu::Command::none) dispatch_qm_command(cmd, 1);
                    }
                }
            } else if (ev.type == SDL_MOUSEBUTTONUP && menu_open &&
                       ev.button.button == SDL_BUTTON_LEFT && ev.button.which != SDL_TOUCH_MOUSEID) {
                if (qm.end_drag() && qm.has_custom_position()) {
                    cfg.menu_pos_x = qm.custom_x();
                    cfg.menu_pos_y = qm.custom_y();
                    keys_text = keymap::with_setting(keys_text, "menu_pos_x", std::to_string(cfg.menu_pos_x));
                    keys_text = keymap::with_setting(keys_text, "menu_pos_y", std::to_string(cfg.menu_pos_y));
                    persist_keys();
                }
            } else if (ev.type == SDL_MOUSEBUTTONDOWN && photo_mode && !menu_open && ev.button.which != SDL_TOUCH_MOUSEID) {
                if (ev.button.button == SDL_BUTTON_LEFT) photo_drag_l = true;
                if (ev.button.button == SDL_BUTTON_RIGHT) photo_drag_r = true;
            } else if (ev.type == SDL_MOUSEBUTTONUP && photo_mode && !menu_open && ev.button.which != SDL_TOUCH_MOUSEID) {
                if (ev.button.button == SDL_BUTTON_LEFT) photo_drag_l = false;
                if (ev.button.button == SDL_BUTTON_RIGHT) photo_drag_r = false;
            } else if (ev.type == SDL_MOUSEWHEEL && photo_mode && !menu_open) {
                if (photo_freecam.active()) photo_freecam.dolly(static_cast<double>(ev.wheel.y) * 0.15, 1.0);
                else gpu.photo_zoom = std::clamp(gpu.photo_zoom + static_cast<float>(ev.wheel.y) * 0.10f, 0.50f, 3.00f);
            } else if (ev.type == SDL_MOUSEWHEEL && menu_open && capturing_key_row < 0) {
                if (ev.wheel.y != 0) {
                    int mx = 0, my = 0;
                    SDL_GetMouseState(&mx, &my);
                    int uw = 960, uh = 720, ww = 1, wh = 1;
                    get_ui_size(uw, uh);
                    SDL_GetWindowSize(window, &ww, &wh);
                    const int ux = (ww > 0) ? (mx * uw / ww) : mx;
                    const int uy = (wh > 0) ? (my * uh / wh) : my;
                    quickmenu::Command cmd = quickmenu::Command::none;
                    if (qm.wheel_at(ux, uy, cmd) && cmd != quickmenu::Command::none) {
                        dispatch_qm_command(cmd, ev.wheel.y > 0 ? 1 : -1, true);
                    } else if (ev.wheel.y > 0) {
                        qm.move(-1);
                    } else {
                        qm.move(1);
                    }
                }
            } else if (ev.type == SDL_FINGERDOWN && menu_open) {
                int uw = 960, uh = 720;
                get_ui_size(uw, uh);
                const int ux = static_cast<int>(ev.tfinger.x * uw);
                const int uy = static_cast<int>(ev.tfinger.y * uh);
                qm.select_at(ux, uy);
                quickmenu::Command cmd = quickmenu::Command::none;
                if (qm.click_at(ux, uy, cmd) && cmd != quickmenu::Command::none) {
                    dispatch_qm_command(cmd, 1);
                }
            } else if (ev.type == SDL_FINGERMOTION && menu_open) {
                int uw = 960, uh = 720;
                get_ui_size(uw, uh);
                qm.select_at(static_cast<int>(ev.tfinger.x * uw),
                             static_cast<int>(ev.tfinger.y * uh));
            } else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
                const auto btn = ev.cbutton.button;
                if (btn == SDL_CONTROLLER_BUTTON_GUIDE) {
                    if (photo_mode) set_photo_mode(false);
                    set_menu_open(!menu_open);
                } else if (photo_mode && !menu_open) {
                    if (btn == SDL_CONTROLLER_BUTTON_B) {
                        set_photo_mode(false);
                    } else if (btn == SDL_CONTROLLER_BUTTON_A) {
                        take_clean_screenshot();
                    } else if (btn == SDL_CONTROLLER_BUTTON_X) {
                        gpu.photo_hide_hud = !gpu.photo_hide_hud;
                        if (photo_freecam.active()) photo_freecam.touch();
                        else if (photo_frozen) photo_step_once = true;
                        show_toast(nocturne::toast::photo(gpu.photo_hide_hud ? nocturne::i18n::tr("toast.photo_hud_off", "HUD hidden") : nocturne::i18n::tr("toast.photo_hud_on", "HUD shown")));
                    } else if (btn == SDL_CONTROLLER_BUTTON_Y) {
                        photo_show_bar = !photo_show_bar;
                    } else if (btn == SDL_CONTROLLER_BUTTON_BACK) {
                        freecam_toggle();
                    } else if (btn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
                        freecam_stop(true);  // stepping runs the game on from the frozen moment
                        photo_frozen = true;
                        photo_step_once = true;
                        sound_pipe.set_paused(true);
                    } else if (btn == SDL_CONTROLLER_BUTTON_START) {
                        freecam_stop(true);
                        photo_frozen = !photo_frozen;
                        sound_pipe.set_paused(photo_frozen);
                        show_toast(nocturne::toast::photo(photo_frozen ? nocturne::i18n::tr("toast.photo_frozen", "Game frozen") : nocturne::i18n::tr("toast.photo_live", "Game running")));
                    } else if (btn == SDL_CONTROLLER_BUTTON_LEFTSTICK) {
                        gpu.photo_pan_x = gpu.photo_pan_y = gpu.photo_roll_deg = 0.0f;
                        gpu.photo_zoom = 1.0f;
                        if (photo_freecam.active()) photo_freecam.reset();
                    }
                } else if (menu_open) {
                    if (capturing_key_row >= 0) {
                        if (btn == SDL_CONTROLLER_BUTTON_B) {
                            capturing_key_row = -1;
                            qm.stop_capture();
                            show_toast(nocturne::i18n::tr("toast.bind_cancelled", "Key change cancelled"));
                        }
                    } else {
                        if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
                            qm.move(-1);
                            kdl_chimes.trigger(ui_chimes::Kind::MenuMove);
                        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
                            qm.move(1);
                            kdl_chimes.trigger(ui_chimes::Kind::MenuMove);
                        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT) {
                            if (qm.on_achievements_page()) { qm.cycle_ach_tier(-1); kdl_chimes.trigger(ui_chimes::Kind::MenuMove); }
                            else dispatch_qm_command(qm.side(), -1, true);
                        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
                            if (qm.on_achievements_page()) { qm.cycle_ach_tier(1); kdl_chimes.trigger(ui_chimes::Kind::MenuMove); }
                            else dispatch_qm_command(qm.side(), 1, true);
                        } else if (btn == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) {
                            if (qm.on_settings_page()) { qm.switch_tab(-1); kdl_chimes.trigger(ui_chimes::Kind::MenuMove); }
                            else if (qm.on_achievements_page()) { qm.cycle_ach_status(-1); kdl_chimes.trigger(ui_chimes::Kind::MenuMove); }
                        } else if (btn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
                            if (qm.on_settings_page()) { qm.switch_tab(1); kdl_chimes.trigger(ui_chimes::Kind::MenuMove); }
                            else if (qm.on_achievements_page()) { qm.cycle_ach_status(1); kdl_chimes.trigger(ui_chimes::Kind::MenuMove); }
                        } else if (btn == SDL_CONTROLLER_BUTTON_X && qm.on_save_states_page()) {
                            dispatch_qm_command(quickmenu::Command::slot_save, 1);
                        } else if (btn == SDL_CONTROLLER_BUTTON_Y && qm.on_settings_page()) {
                            qm.toggle_compact();
                            kdl_chimes.trigger(ui_chimes::Kind::MenuMove);
                        } else if (btn == SDL_CONTROLLER_BUTTON_Y && qm.on_save_states_page()) {
                            dispatch_qm_command(quickmenu::Command::slot_delete, 1);
                        } else if (btn == SDL_CONTROLLER_BUTTON_A) {
                            dispatch_qm_command(qm.choose(), 1);
                        } else if (btn == SDL_CONTROLLER_BUTTON_B) {
                            if (!qm.back()) set_menu_open(false);
                            else kdl_chimes.trigger(ui_chimes::Kind::MenuBack);
                        }
                    }
                }
            } else if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                const SDL_Keycode sym = ev.key.keysym.sym;
                const bool alt = (ev.key.keysym.mod & KMOD_ALT) != 0;

                if (menu_open && capturing_key_row >= 0) {
                    if (sym == SDLK_ESCAPE) {
                        capturing_key_row = -1;
                        qm.stop_capture();
                        show_toast(nocturne::i18n::tr("toast.bind_cancelled", "Key change cancelled"));
                    } else if (capturing_key_row == kPsxQuickSaveKbRow || capturing_key_row == kPsxQuickLoadKbRow ||
                               capturing_key_row == kPsxRewindKbRow) {
                        const bool is_qs = (capturing_key_row == kPsxQuickSaveKbRow);
                        const bool is_rw = (capturing_key_row == kPsxRewindKbRow);
                        const char *ini_key = is_rw ? "hotkey_rewind_kb" : is_qs ? "hotkey_quicksave_kb" : "hotkey_quickload_kb";
                        const std::string rw_label = nocturne::i18n::tr("qm.keys.rewind_kb", "Rewind Hotkey (hold)");
                        const std::string label = is_rw ? rw_label : is_qs ? nocturne::i18n::tr("qm.main.save", "Quick Save") : nocturne::i18n::tr("qm.main.load", "Quick Load");
                        std::string &target = is_rw ? vex.hotkeys.rewind_kb : is_qs ? vex.hotkeys.quicksave_kb : vex.hotkeys.quickload_kb;
                        if (sym == SDLK_BACKSPACE || sym == SDLK_DELETE) {
                            target.clear();
                            g_psx_hotkeys = vex.hotkeys;
                            keys_text = keymap::with_setting(keys_text, ini_key, "none");
                            persist_keys();
                            capturing_key_row = -1;
                            qm.stop_capture();
                            show_toast(nocturne::i18n::tr_fmt("toast.bind_cleared", "{0}: no key set", {label}));
                        } else {
                            const char *kname = SDL_GetScancodeName(ev.key.keysym.scancode);
                            if (kname && *kname && !nocturne::hotkeys::is_modifier_key_name(kname)) {
                                const bool kc = (ev.key.keysym.mod & KMOD_CTRL) != 0;
                                const bool ks = (ev.key.keysym.mod & KMOD_SHIFT) != 0;
                                const bool ka = (ev.key.keysym.mod & KMOD_ALT) != 0;
                                const std::string chord = nocturne::hotkeys::format_kb_chord(kname, kc, ks, ka);
                                if (!chord.empty()) {
                                    if (nocturne::hotkeys::kb_chord_is_hard_reserved(chord)) {
                                        show_toast(nocturne::i18n::tr("toast.bind_reserved", "F1 and Esc are reserved for the Quick Menu"));
                                    } else {
                                        target = chord;
                                        g_psx_hotkeys = vex.hotkeys;
                                        keys_text = keymap::with_setting(keys_text, ini_key, chord);
                                        persist_keys();
                                        capturing_key_row = -1;
                                        qm.stop_capture();
                                        std::string msg = nocturne::toast::setting(label, chord);
                                        if (nocturne::hotkeys::kb_chord_overlaps_mod_key(chord)) {
                                            msg += " (" + nocturne::i18n::tr("toast.bind_overlap", "F5 to F8 are also used by Lua mods and co-op") + ")";
                                        }
                                        show_toast(msg);
                                    }
                                }
                            }
                        }
                    } else {
                        const int act = kPsxBindActions[capturing_key_row];
                        std::vector<int> changed;
                        std::string msg;
                        if (keymap::assign_input(cfg, act, static_cast<int>(ev.key.keysym.scancode), changed, msg)) {
                            for (int ch : changed) {
                                keys_text = keymap::with_inputs(keys_text, ch, cfg.inputs[ch]);
                            }
                            persist_keys();
                            capturing_key_row = -1;
                            qm.stop_capture();
                            show_toast(msg);
                        } else {
                            show_toast(msg);
                        }
                    }
                } else if (sym == SDLK_F1 || (menu_open && sym == SDLK_ESCAPE)) {
                    if (menu_open && sym == SDLK_ESCAPE) {
                        if (!qm.back()) set_menu_open(false);
                        else kdl_chimes.trigger(ui_chimes::Kind::MenuBack);
                    } else {
                        if (photo_mode && sym == SDLK_F1) set_photo_mode(false);
                        set_menu_open(!menu_open);
                    }
                } else if (!menu_open && !photo_mode &&
                           !vex.hotkeys.quicksave_kb.empty() &&
                           nocturne::hotkeys::kb_chord_matches(
                               vex.hotkeys.quicksave_kb, SDL_GetScancodeName(ev.key.keysym.scancode),
                               (ev.key.keysym.mod & KMOD_CTRL) != 0,
                               (ev.key.keysym.mod & KMOD_SHIFT) != 0,
                               (ev.key.keysym.mod & KMOD_ALT) != 0)) {
                    if (save_koudelka_slot(states_dir, cfg.save_slot, sys, gpu, mdec, spu)) {
                        invalidate_slot_preview();
                        kdl_chimes.trigger(ui_chimes::Kind::Saved);
                        show_toast(nocturne::i18n::tr_fmt("toast.state_saved", "Saved to Slot {0}", {std::to_string(cfg.save_slot)}));
                    } else {
                        kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                        show_toast(nocturne::i18n::tr("toast.state_save_failed", "Save state failed"));
                    }
                } else if (!menu_open && !photo_mode &&
                           !vex.hotkeys.quickload_kb.empty() &&
                           nocturne::hotkeys::kb_chord_matches(
                               vex.hotkeys.quickload_kb, SDL_GetScancodeName(ev.key.keysym.scancode),
                               (ev.key.keysym.mod & KMOD_CTRL) != 0,
                               (ev.key.keysym.mod & KMOD_SHIFT) != 0,
                               (ev.key.keysym.mod & KMOD_ALT) != 0)) {
                    if (load_with_undo(slot_path(cfg.save_slot))) {
                        sound_pipe.flush();
                        if (coop_session.active() && coop_session.has_authority()) {
                            coop_session.broadcast_checkpoint(true);
                        }
                        kdl_chimes.trigger(ui_chimes::Kind::Loaded);
                        show_toast(nocturne::i18n::tr_fmt("toast.state_loaded", "Loaded Slot {0}", {std::to_string(cfg.save_slot)}));
                    } else {
                        kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                        show_toast(slot_load_failed_text(cfg.save_slot));
                    }
                } else if (!menu_open && !photo_mode && !vex.hotkeys.rewind_kb.empty() &&
                           nocturne::hotkeys::kb_chord_matches(
                               vex.hotkeys.rewind_kb, SDL_GetScancodeName(ev.key.keysym.scancode),
                               (ev.key.keysym.mod & KMOD_CTRL) != 0,
                               (ev.key.keysym.mod & KMOD_SHIFT) != 0,
                               (ev.key.keysym.mod & KMOD_ALT) != 0)) {
                    rewind_kb_scancode = ev.key.keysym.scancode;  // held until this key comes up
                } else if (sym == SDLK_F11 || (alt && sym == SDLK_RETURN)) {
                    cfg.fullscreen = !cfg.fullscreen;
                    SDL_SetWindowFullscreen(window, cfg.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                    keys_text = keymap::with_setting(keys_text, "fullscreen", cfg.fullscreen ? "1" : "0");
                    persist_keys();
                } else if (sym == SDLK_F9) {
                    if (kdl_mod_engine.dev_mode()) {
                        kdl_mod_engine.manual_reload(sys.mem.ram, psx::kRamSize, false);
                        refresh_kdl_model_swap(true);
                        refresh_kdl_hats(true);
                        refresh_kdl_fmv_overrides();
                        show_toast(nocturne::i18n::tr("toast.dev_reloaded", "Mod Dev: all active mods reloaded (F9)"));
                    } else {
                        std::error_code rec;
                        const fs::path rep_dir = game_dir / "reports";
                        fs::create_directories(rep_dir, rec);
                        const std::time_t now_t = std::time(nullptr);
                        std::tm tm_now{};
#ifdef _WIN32
                        localtime_s(&tm_now, &now_t);
#else
                        localtime_r(&now_t, &tm_now);
#endif
                        char stamp[32] = {};
                        std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tm_now);
                        const fs::path rep_path = rep_dir / (std::string("koudelka_f9_") + stamp + ".txt");
                        std::ofstream rf(rep_path, std::ios::binary | std::ios::trunc);
                        if (rf.is_open()) {
                            rf << "Problem report of nfg_psx (Koudelka - pressed F9)\n"
                               << "Timestamp: " << stamp << "\n"
                               << "Frame: " << kdl_total_frames << "  FPS: " << static_cast<int>(fps_smooth + 0.5)
                               << "  ActiveDisc: " << sys.cdrom.active_disc() << "\n"
                               << "Renderer: " << (vex.hw_renderer ? "D3D11 HW" : "Software")
                               << "  ResolutionScale: " << vex.scale << "x  AspectMode: " << cfg.aspect
                               << "  ExperimentalBeta: " << cfg.experimental_beta << "\n"
                               << "PGXP: " << (vex.pgxp ? 1 : 0) << "  HDR: " << vex.hdr_mode
                               << "  ModernPad: " << (vex.kdl_pad_modern ? 1 : 0)
                               << "  PresentMode: " << cfg.present_mode
                               << "  Fullscreen: " << (cfg.fullscreen ? 1 : 0) << "\n"
                               << "ActiveMods: " << kdl_installed_mods.size()
                               << "  CoopActive: " << (coop_session.active() ? 1 : 0) << "\n";
                            rf.flush();
                            kdl_chimes.trigger(ui_chimes::Kind::Report);
                            show_toast(nocturne::i18n::tr_fmt("toast.f9_saved", "Problem report saved to {0}", {"games/koudelka/reports/"}));
                        } else {
                            kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                            show_toast(nocturne::i18n::tr("toast.f9_failed", "Could not write the problem report"));
                        }
                    }
                } else if (sym == SDLK_F10) {
                    const bool shift_held = (ev.key.keysym.mod & KMOD_SHIFT) != 0;
                    if (kdl_mod_engine.dev_mode() && shift_held) {
                        kdl_mod_inspector_open = !kdl_mod_inspector_open;
                        show_toast(nocturne::toast::setting(nocturne::i18n::tr("toast.dev_inspector", "Mod Dev Inspector (Shift+F10)"), kdl_mod_inspector_open));
                    } else {
                        cfg.perf_hud = debug_hud::next_mode(cfg.perf_hud, 1);
                        if (coop_session.active()) coop_session.set_debug_telemetry(cfg.perf_hud != 0);
                        keys_text = keymap::with_setting(keys_text, "perf_hud", debug_hud::mode_config_value(cfg.perf_hud));
                        persist_keys();
                        show_toast(nocturne::toast::setting(nocturne::i18n::tr("qm.graphics.debug_hud", "Debug & Performance HUD (F10)"), nocturne::toast::debug_hud_mode(cfg.perf_hud)));
                    }
                } else if (!menu_open && (sym == SDLK_F4 || (photo_mode && sym == SDLK_ESCAPE))) {
                    set_photo_mode(!photo_mode);
                } else if (photo_mode && !menu_open && sym == SDLK_SPACE) {
                    freecam_stop(true);  // stepping runs the game on from the frozen moment
                    photo_frozen = true;
                    photo_step_once = true;
                    sound_pipe.set_paused(true);
                } else if (photo_mode && !menu_open && sym == SDLK_p) {
                    freecam_stop(true);
                    photo_frozen = !photo_frozen;
                    sound_pipe.set_paused(photo_frozen);
                    show_toast(nocturne::toast::photo(photo_frozen ? nocturne::i18n::tr("toast.photo_frozen", "Game frozen") : nocturne::i18n::tr("toast.photo_live", "Game running")));
                } else if (photo_mode && !menu_open && sym == SDLK_TAB) {
                    gpu.photo_hide_hud = !gpu.photo_hide_hud;
                    if (photo_freecam.active()) photo_freecam.touch();
                    else if (photo_frozen) photo_step_once = true;
                    show_toast(nocturne::toast::photo(gpu.photo_hide_hud ? nocturne::i18n::tr("toast.photo_hud_off", "HUD hidden") : nocturne::i18n::tr("toast.photo_hud_on", "HUD shown")));
                } else if (photo_mode && !menu_open && sym == SDLK_r) {
                    gpu.photo_pan_x = gpu.photo_pan_y = gpu.photo_roll_deg = 0.0f;
                    gpu.photo_zoom = 1.0f;
                    if (photo_freecam.active()) photo_freecam.reset();
                } else if (photo_mode && !menu_open && sym == SDLK_c) {
                    freecam_toggle();
                } else if (photo_mode && !menu_open && sym == SDLK_h) {
                    photo_show_bar = !photo_show_bar;
                } else if (photo_mode && !menu_open && (sym == SDLK_RETURN || sym == SDLK_KP_ENTER)) {
                    take_clean_screenshot();
                } else if (!menu_open && sym == SDLK_F3) {
                    if (cfg.experimental_beta != 0) {
                        turbo_toggle = !turbo_toggle;
                        show_toast(nocturne::toast::fast_forward(turbo_toggle, cfg.turbo_speed));
                    }
                } else if (!menu_open && sym == SDLK_F2) {
                    if (cfg.experimental_beta != 0) {
                        cfg.scanlines = (cfg.scanlines == 0) ? 25 : 0;
                        keys_text = keymap::with_setting(keys_text, "scanlines", std::to_string(cfg.scanlines));
                        persist_keys();
                        show_toast(nocturne::toast::setting(nocturne::i18n::tr("launcher.settings.scanlines", "CRT Scanlines"), nocturne::toast::percent(cfg.scanlines)));
                    }
                } else if (sym == SDLK_F6) {
                    if (coop_session.active()) {
                        coop_session.pass_authority_next(coop::AuthorityReason::ManualF6);
                        show_toast("Co-op: " + coop_session.status_summary());
                    } else if (!menu_open && !photo_mode) {
                        cfg.save_slot = (cfg.save_slot + 9) % 10;
                        keys_text = keymap::with_setting(keys_text, "save_slot", std::to_string(cfg.save_slot));
                        persist_keys();
                        invalidate_slot_preview();
                        show_toast(nocturne::i18n::tr_fmt("toast.save_slot", "Save Slot {0}", {std::to_string(cfg.save_slot)}));
                    }
                } else if (sym == SDLK_F7) {
                    if (coop_session.active()) {
                        coop_session.cycle_emote_ping();
                        if (const auto *b = coop_session.active_banner()) show_toast(b->title);
                    } else if (!menu_open && !photo_mode) {
                        cfg.save_slot = (cfg.save_slot + 1) % 10;
                        keys_text = keymap::with_setting(keys_text, "save_slot", std::to_string(cfg.save_slot));
                        persist_keys();
                        invalidate_slot_preview();
                        show_toast(nocturne::i18n::tr_fmt("toast.save_slot", "Save Slot {0}", {std::to_string(cfg.save_slot)}));
                    }
                } else if (!menu_open && !photo_mode &&
                           ((ev.key.keysym.scancode >= SDL_SCANCODE_KP_1 && ev.key.keysym.scancode <= SDL_SCANCODE_KP_9) ||
                            ev.key.keysym.scancode == SDL_SCANCODE_KP_0)) {
                    const int kp_slot = (ev.key.keysym.scancode == SDL_SCANCODE_KP_0)
                        ? 0
                        : (1 + static_cast<int>(ev.key.keysym.scancode - SDL_SCANCODE_KP_1));
                    bool ctrl_held = ((ev.key.keysym.mod & KMOD_CTRL) != 0) ||
                                     ((SDL_GetModState() & KMOD_CTRL) != 0);
                    bool shift_held = ((ev.key.keysym.mod & KMOD_SHIFT) != 0) ||
                                      ((SDL_GetModState() & KMOD_SHIFT) != 0);
#ifdef _WIN32
                    if (!ctrl_held) {
                        ctrl_held = ((GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0) ||
                                    ((GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0) ||
                                    ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
                    }
                    // Windows kbdhid/i8042 injects a synthetic Shift-UP right before Shift+Numpad 0-9 when NumLock is ON.
                    if (!shift_held) {
                        const bool win_shift = ((GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0) ||
                                               ((GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0) ||
                                               ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);
                        const bool numlock_on = ((ev.key.keysym.mod & KMOD_NUM) != 0) ||
                                                ((GetKeyState(VK_NUMLOCK) & 1) != 0);
                        const bool synth_shift_up = numlock_on && (last_shift_up_ms != 0) &&
                                                    (ev.key.timestamp >= last_shift_up_ms) &&
                                                    ((ev.key.timestamp - last_shift_up_ms) <= 50u);
                        shift_held = win_shift || synth_shift_up;
                    }
#endif
                    if (shift_held != ctrl_held) {
                        cfg.save_slot = kp_slot;
                        keys_text = keymap::with_setting(keys_text, "save_slot", std::to_string(cfg.save_slot));
                        persist_keys();
                        invalidate_slot_preview();
                        if (shift_held) {
                            if (load_with_undo(slot_path(kp_slot))) {
                                sound_pipe.flush();
                                if (coop_session.active() && coop_session.has_authority()) {
                                    coop_session.broadcast_checkpoint(true);
                                }
                                kdl_chimes.trigger(ui_chimes::Kind::Loaded);
                                show_toast(nocturne::i18n::tr_fmt("toast.state_loaded", "Loaded Slot {0}", {std::to_string(kp_slot)}));
                            } else {
                                kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                                show_toast(slot_load_failed_text(kp_slot));
                            }
                        } else {
                            if (save_koudelka_slot(states_dir, kp_slot, sys, gpu, mdec, spu)) {
                                invalidate_slot_preview();
                                kdl_chimes.trigger(ui_chimes::Kind::Saved);
                                show_toast(nocturne::i18n::tr_fmt("toast.state_saved", "Saved to Slot {0}", {std::to_string(kp_slot)}));
                            } else {
                                kdl_chimes.trigger(ui_chimes::Kind::Trouble);
                                show_toast(nocturne::i18n::tr("toast.state_save_failed", "Save state failed"));
                            }
                        }
                    }
                } else if (sym == SDLK_F12) {
                    take_clean_screenshot();
                } else if (menu_open) {
                    if (sym == SDLK_UP || sym == SDLK_w) {
                        qm.move(-1);
                        kdl_chimes.trigger(ui_chimes::Kind::MenuMove);
                    } else if (sym == SDLK_DOWN || sym == SDLK_s) {
                        qm.move(1);
                        kdl_chimes.trigger(ui_chimes::Kind::MenuMove);
                    } else if (sym == SDLK_PAGEUP) {
                        qm.page_move(-1);
                        kdl_chimes.trigger(ui_chimes::Kind::MenuMove);
                    } else if (sym == SDLK_PAGEDOWN) {
                        qm.page_move(1);
                        kdl_chimes.trigger(ui_chimes::Kind::MenuMove);
                    } else if (sym == SDLK_q) {
                        if (qm.on_settings_page()) { qm.switch_tab(-1); kdl_chimes.trigger(ui_chimes::Kind::MenuMove); }
                        else if (qm.on_achievements_page()) { qm.cycle_ach_status(-1); kdl_chimes.trigger(ui_chimes::Kind::MenuMove); }
                    } else if (sym == SDLK_e || sym == SDLK_TAB) {
                        if (qm.on_settings_page()) { qm.switch_tab(1); kdl_chimes.trigger(ui_chimes::Kind::MenuMove); }
                        else if (qm.on_achievements_page()) { qm.cycle_ach_status(1); kdl_chimes.trigger(ui_chimes::Kind::MenuMove); }
                    } else if (sym == SDLK_LEFT || sym == SDLK_a) {
                        if (qm.on_achievements_page()) { qm.cycle_ach_tier(-1); kdl_chimes.trigger(ui_chimes::Kind::MenuMove); }
                        else dispatch_qm_command(qm.side(), -1, true);
                    } else if (sym == SDLK_RIGHT || sym == SDLK_d) {
                        if (qm.on_achievements_page()) { qm.cycle_ach_tier(1); kdl_chimes.trigger(ui_chimes::Kind::MenuMove); }
                        else dispatch_qm_command(qm.side(), 1, true);
                    } else if (sym == SDLK_v && qm.on_settings_page()) {
                        qm.toggle_compact();
                        kdl_chimes.trigger(ui_chimes::Kind::MenuMove);
                    } else if (sym == SDLK_DELETE && qm.on_save_states_page()) {
                        dispatch_qm_command(quickmenu::Command::slot_delete, 1);
                    } else if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER || sym == SDLK_SPACE) {
                        dispatch_qm_command(qm.choose(), 1);
                    }
                }
            }
        }

        const bool psx_low_lat = (cfg.experimental_beta != 0 && cfg.low_latency != 0);
        if (psx_low_lat) {
            SDL_PumpEvents();
            SDL_GameControllerUpdate();
        }
        const std::uint8_t *kb = SDL_GetKeyboardState(nullptr);
        bool combo_now = false;
        if (photo_mode && !menu_open) {
            sys.hw.pads[0].buttons = 0xFFFFu;
            sys.hw.pads[0].lx = sys.hw.pads[0].ly = sys.hw.pads[0].rx = sys.hw.pads[0].ry = 0x80u;
        } else {
            update_pad_from_inputs(sys.hw.pads[0], cfg, kb, controller, combo_now,
                                   (cfg.experimental_beta != 0) && vex.kdl_pad_modern);
        }
        {
            // R3 toggles on the press, unless the player put R3 in a Fast Forward chord: then only a short tap counts.
            const bool map_on = cfg.experimental_beta != 0 && vex.kdl_quick_map && !coop_session.active();
            const bool r3 = map_on && !menu_open && !photo_mode && (g_psx_raw_pad_mask & psx::kPadR3) != 0;
            if (kdl_map_tap.update(r3, steady_seconds(),
                                   kdl_quick_map::Tap::ffw_uses_r3(vex.hotkeys.ffw_hold_pad, vex.hotkeys.ffw_toggle_pad)))
                kdl_map_tap_pending = true;
            if (!map_on) { kdl_map.reset(); kdl_map_tap_pending = false; }
        }
        if (coop_session.active()) {
            if (cfg.perf_hud != 0) {
                static std::uint64_t last_eng_tel_ms = 0;
                const std::uint64_t now_tel_ms = coop::steady_now_ms();
                if (now_tel_ms - last_eng_tel_ms >= 1000) {
                    last_eng_tel_ms = now_tel_ms;
                    const auto ps = sound_pipe.stats();
                    char ebuf[256];
                    std::snprintf(ebuf, sizeof ebuf,
                                  "fps=%.1f scale=%dx pgxp=%d vsync=%d audio=%.0fms tempo=%.2f dry=%llu drop=%llu disc=%d mods=%zu",
                                  fps_smooth, gpu.scale, gpu.pgxp_enabled ? 1 : 0, gpu.vsync ? 1 : 0,
                                  sound_pipe.queued_ms(), sound_pipe.tempo(),
                                  static_cast<unsigned long long>(ps.dry),
                                  static_cast<unsigned long long>(ps.dropped),
                                  sys.cdrom.active_disc(),
                                  kdl_mod_engine.active_mod_count());
                    coop_session.set_engine_telemetry(ebuf);
                }
            }
            coop::PadSample lp;
            lp.frame = static_cast<std::uint32_t>(sys.frame_count);
            if (menu_open || coop_overlay.capturing_keyboard()) {
                lp.buttons = 0xFFFFu;
                lp.lx = lp.ly = lp.rx = lp.ry = 0x80u;
            } else {
                lp.buttons = sys.hw.pads[0].buttons;
                lp.lx = sys.hw.pads[0].lx;
                lp.ly = sys.hw.pads[0].ly;
                lp.rx = sys.hw.pads[0].rx;
                lp.ry = sys.hw.pads[0].ry;
            }
            coop::PadSample ep;
            if (coop_session.tick_frame(lp.frame, lp, ep)) {
                sys.hw.pads[0].buttons = static_cast<std::uint16_t>(ep.buttons);
                sys.hw.pads[0].lx = ep.lx;
                sys.hw.pads[0].ly = ep.ly;
                sys.hw.pads[0].rx = ep.rx;
                sys.hw.pads[0].ry = ep.ry;
            }
            if (coop_session.host_disconnected()) {
                sound_pipe.set_paused(true);
                SDL_ShowSimpleMessageBox(
                    SDL_MESSAGEBOX_INFORMATION,
                    nocturne::i18n::tr("coop.ended_title", "Co-op Session Ended").c_str(),
                    nocturne::i18n::tr("coop.ended_body", "The host ended the co-op session.\nReturning to the Shadow Hearts: Nocturne Launcher.").c_str(),
                    window);
                coop_session.stop();
                running = false;
                break;
            }
            if (const auto *b = coop_session.active_banner()) {
                static std::string last_coop_banner;
                const std::string banner_key = b->title + "|" + b->subtitle + "|" + std::to_string(b->expires_ms);
                if (last_coop_banner != banner_key) {
                    last_coop_banner = banner_key;
                    show_toast(b->title + (b->subtitle.empty() ? "" : (" — " + b->subtitle)));
                }
            }
        }
        if (combo_now && !prev_combo) {
            set_menu_open(!menu_open);
            g_psx_block_pad_until_release = true;
        }
        prev_combo = combo_now;
        g_psx_hotkeys = vex.hotkeys;

        // Modular controller Fast-Forward chords: default L3 = Toggle, Hold unbound on the pad
        static bool prev_pad_ffw_toggle = false;
        const bool pad_ffw_toggle_now = !menu_open && !photo_mode &&
            nocturne::hotkeys::pad_chord_active(g_psx_raw_pad_mask, vex.hotkeys.ffw_toggle_pad);
        if (cfg.experimental_beta != 0 && pad_ffw_toggle_now && !prev_pad_ffw_toggle && !coop_session.active()) {
            turbo_toggle = !turbo_toggle;
            show_toast(nocturne::toast::fast_forward(turbo_toggle, cfg.turbo_speed));
        }
        prev_pad_ffw_toggle = pad_ffw_toggle_now;

        // Custom Quick Save / Quick Load controller chords (default unbound = 0)
        static bool prev_pad_qs = false, prev_pad_ql = false;
        const bool pad_qs_now = !menu_open && !photo_mode &&
            nocturne::hotkeys::pad_chord_active(g_psx_raw_pad_mask, vex.hotkeys.quicksave_pad);
        if (pad_qs_now && !prev_pad_qs) {
            if (save_koudelka_slot(states_dir, cfg.save_slot, sys, gpu, mdec, spu)) {
                invalidate_slot_preview();
                show_toast(nocturne::i18n::tr_fmt("toast.state_saved", "Saved to Slot {0}", {std::to_string(cfg.save_slot)}));
            } else {
                show_toast(nocturne::i18n::tr("toast.state_save_failed", "Save state failed"));
            }
        }
        prev_pad_qs = pad_qs_now;

        const bool pad_ql_now = !menu_open && !photo_mode &&
            nocturne::hotkeys::pad_chord_active(g_psx_raw_pad_mask, vex.hotkeys.quickload_pad);
        if (pad_ql_now && !prev_pad_ql) {
            if (load_with_undo(slot_path(cfg.save_slot))) {
                sound_pipe.flush();
                if (coop_session.active() && coop_session.has_authority()) {
                    coop_session.broadcast_checkpoint(true);
                }
                show_toast(nocturne::i18n::tr_fmt("toast.state_loaded", "Loaded Slot {0}", {std::to_string(cfg.save_slot)}));
            } else {
                show_toast(slot_load_failed_text(cfg.save_slot));
            }
        }
        prev_pad_ql = pad_ql_now;

        // Photo mode and screenshot controller chords (hotkey_photo_pad, hotkey_screenshot_pad; default unbound = 0)
        static bool prev_pad_photo = false, prev_pad_shot = false;
        const bool pad_photo_now = !menu_open && nocturne::hotkeys::pad_chord_active(g_psx_raw_pad_mask, vex.hotkeys.photo_pad);
        if (pad_photo_now && !prev_pad_photo) set_photo_mode(!photo_mode);
        prev_pad_photo = pad_photo_now;
        const bool pad_shot_now = !menu_open && nocturne::hotkeys::pad_chord_active(g_psx_raw_pad_mask, vex.hotkeys.screenshot_pad);
        if (pad_shot_now && !prev_pad_shot) take_clean_screenshot();
        prev_pad_shot = pad_shot_now;

        const bool pad_turbo = nocturne::hotkeys::pad_chord_active(g_psx_raw_pad_mask, vex.hotkeys.ffw_hold_pad);
        const bool turbo_active = (cfg.experimental_beta != 0) && !coop_session.active() && !menu_open && !photo_mode && (kb[SDL_SCANCODE_TAB] || turbo_toggle || pad_turbo);
        static std::uint64_t prev_form1_sectors = 0;
        static int load_boost_frames = 0;
        const std::uint64_t cur_form1_sectors = sys.cdrom.form1_sectors_delivered();
        const std::uint64_t form1_delta = (cur_form1_sectors >= prev_form1_sectors) ? (cur_form1_sectors - prev_form1_sectors) : 0;
        prev_form1_sectors = cur_form1_sectors;
        const bool rt_stream = sys.cdrom.is_realtime_stream_active() || gpu.is_24bit;
        if (cfg.experimental_beta != 0 && cfg.turbo_loads != 0 && !coop_session.active() && !menu_open && !photo_mode && !rt_stream) {
            if (form1_delta >= 2u || sys.cdrom.is_fast_data_reading()) load_boost_frames = 4;
            else if (load_boost_frames > 0) --load_boost_frames;
        } else {
            load_boost_frames = 0;
        }
        const bool load_turbo_active = !turbo_active && (load_boost_frames > 0);
        const bool any_turbo_active = turbo_active || load_turbo_active;
        turbo_audio_active = any_turbo_active;
        const int turbo_mul = (cfg.turbo_speed <= 0) ? 4 : (cfg.turbo_speed == 15 ? 15 : std::clamp(cfg.turbo_speed, 2, 4));
        // Max fast-forward is unlimited: it runs frames for one native frame time, then shows the last one.
        // Fixed speeds are paced by the clock below, so 2x means 2x on a 60 Hz or a 144 Hz screen alike.
        // Either way the present never waits for VSync while fast-forwarding (systems/fast-forward-speed.md).
        const bool turbo_unlimited = turbo_active && cfg.turbo_speed <= 0;
        gpu.present_no_wait = turbo_active;

        if (photo_mode && !menu_open) {
            const Uint32 now_ms = SDL_GetTicks();
            const float dt = photo_last_tick_ms
                ? std::clamp(static_cast<float>(now_ms - photo_last_tick_ms) / 1000.0f, 0.001f, 0.05f)
                : 0.016f;
            photo_last_tick_ms = now_ms;

            if (photo_freecam_wanted && !photo_step_once) freecam_start();
            if (photo_freecam.active()) {
                // Free Camera: WASD / left stick move, E-Q / R2-L2 up and down, arrows / right stick orbit,
                // +- / D-pad up-down dolly. One redraw per loop at most, only when the camera moved.
                const auto key = [&](SDL_Scancode s) { return kb[s] ? 1.0 : 0.0; };
                double strafe = key(SDL_SCANCODE_D) - key(SDL_SCANCODE_A);
                double forward = key(SDL_SCANCODE_W) - key(SDL_SCANCODE_S);
                double rise = key(SDL_SCANCODE_E) - key(SDL_SCANCODE_Q);
                double yaw = key(SDL_SCANCODE_RIGHT) - key(SDL_SCANCODE_LEFT);
                double pitch = key(SDL_SCANCODE_UP) - key(SDL_SCANCODE_DOWN);
                double dolly = (key(SDL_SCANCODE_EQUALS) + key(SDL_SCANCODE_KP_PLUS) > 0.0 ? 1.0 : 0.0) -
                               (key(SDL_SCANCODE_MINUS) + key(SDL_SCANCODE_KP_MINUS) > 0.0 ? 1.0 : 0.0);
                if (controller) {
                    const auto axis = [&](SDL_GameControllerAxis a) {
                        const double f = static_cast<double>(SDL_GameControllerGetAxis(controller, a)) / 32767.0;
                        return std::abs(f) < 0.18 ? 0.0 : f;
                    };
                    strafe += axis(SDL_CONTROLLER_AXIS_LEFTX);
                    forward -= axis(SDL_CONTROLLER_AXIS_LEFTY);
                    yaw += axis(SDL_CONTROLLER_AXIS_RIGHTX);
                    pitch -= axis(SDL_CONTROLLER_AXIS_RIGHTY);
                    const double l2 = axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT), r2 = axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
                    rise += (r2 > 0.12 ? r2 : 0.0) - (l2 > 0.12 ? l2 : 0.0);
                    if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_DPAD_UP)) dolly += 1.0;
                    if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) dolly -= 1.0;
                }
                const auto lim = [](double v) { return std::clamp(v, -1.0, 1.0); };
                photo_freecam.move(lim(strafe), lim(forward), lim(rise), dt);
                photo_freecam.orbit(lim(yaw), lim(pitch), dt);
                photo_freecam.dolly(lim(dolly), dt);
                if (photo_freecam.dirty()) freecam_redraw();
            } else {
                float dx = 0.0f, dy = 0.0f, dz = 0.0f, dr = 0.0f;
                if (kb[SDL_SCANCODE_A] || kb[SDL_SCANCODE_LEFT])  dx += 1.0f;
                if (kb[SDL_SCANCODE_D] || kb[SDL_SCANCODE_RIGHT]) dx -= 1.0f;
                if (kb[SDL_SCANCODE_W] || kb[SDL_SCANCODE_UP])    dy += 1.0f;
                if (kb[SDL_SCANCODE_S] || kb[SDL_SCANCODE_DOWN])  dy -= 1.0f;
                if (kb[SDL_SCANCODE_EQUALS] || kb[SDL_SCANCODE_KP_PLUS])  dz += 1.0f;
                if (kb[SDL_SCANCODE_MINUS]  || kb[SDL_SCANCODE_KP_MINUS]) dz -= 1.0f;
                if (kb[SDL_SCANCODE_Q]) dr -= 1.0f;
                if (kb[SDL_SCANCODE_E]) dr += 1.0f;
                if (controller) {
                    const auto norm = [](Sint16 v) {
                        const float f = static_cast<float>(v) / 32767.0f;
                        return std::abs(f) < 0.18f ? 0.0f : f;
                    };
                    dx -= norm(SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_LEFTX));
                    dy -= norm(SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_LEFTY));
                    dr += norm(SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_RIGHTX));
                    const float l2 = static_cast<float>(SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_TRIGGERLEFT)) / 32767.0f;
                    const float r2 = static_cast<float>(SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) / 32767.0f;
                    if (r2 > 0.12f) dz += r2;
                    if (l2 > 0.12f) dz -= l2;
                    if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) dr -= 1.0f;
                }
                const float pan_speed = 0.35f / std::max(gpu.photo_zoom, 0.5f);
                gpu.photo_pan_x = std::clamp(gpu.photo_pan_x + dx * pan_speed * dt, -0.45f, 0.45f);
                gpu.photo_pan_y = std::clamp(gpu.photo_pan_y + dy * pan_speed * dt, -0.45f, 0.45f);
                gpu.photo_zoom = std::clamp(gpu.photo_zoom + dz * 1.15f * dt, 0.50f, 3.00f);
                gpu.photo_roll_deg = std::clamp(gpu.photo_roll_deg + dr * 38.0f * dt, -45.0f, 45.0f);
            }
        }

        // Rewind: while the key is held, step back one point (half a second) every 0.1 s.
        const bool rewind_bound = !vex.hotkeys.rewind_kb.empty() || vex.hotkeys.rewind_pad != 0u;
        if (rewind_kb_scancode != SDL_SCANCODE_UNKNOWN && !kb[rewind_kb_scancode]) rewind_kb_scancode = SDL_SCANCODE_UNKNOWN;
        // PSX_TEST_REWIND=<from>-<to> holds rewind for those display frames (counted from launch), for scripted runs.
        static const auto rewind_test = []() {
            std::pair<long, long> r{-1, -1};
            if (const char *e = std::getenv("PSX_TEST_REWIND")) std::sscanf(e, "%ld-%ld", &r.first, &r.second);
            return r;
        }();
        static long rewind_loop = 0;
        const bool rewind_test_held = rewind_test.first >= 0 && rewind_loop >= rewind_test.first && rewind_loop < rewind_test.second;
        ++rewind_loop;
        const bool rewind_held = (rewind_bound || rewind_test.first >= 0) && !menu_open && !photo_mode &&
            (rewind_test_held || rewind_kb_scancode != SDL_SCANCODE_UNKNOWN ||
             nocturne::hotkeys::pad_chord_active(g_psx_raw_pad_mask, vex.hotkeys.rewind_pad));
        if (rewind_held && !rewind_was_held) {
            if (coop_session.active()) {
                show_toast(nocturne::i18n::tr("qs.rewind_coop", "Rewind is off in co-op"));
            } else if (rewind_ring.points() == 0) {
                show_toast(nocturne::i18n::tr("qs.rewind_none", "Nothing to rewind to yet"));
            }
        }
        rewind_was_held = rewind_held;
        const bool rewinding = rewind_held && !coop_session.active();
        if (rewinding && !rewind_refresh && steady_seconds() >= rewind_next_pop) {
            std::vector<std::uint8_t> point;
            if (rewind_ring.pop(point) && psx::load_state_from_memory(point.data(), point.size(), sys, gpu, mdec, spu)) {
                sound_pipe.flush();
                rewind_refresh = true;
                rewind_last_frame = sys.frame_count;
                std::fprintf(stderr, "[rewind] back to frame %llu (%zu points left, %zu KB)\n",
                             static_cast<unsigned long long>(sys.frame_count), rewind_ring.points(), rewind_ring.bytes() / 1024u);
            }
            rewind_next_pop = steady_seconds() + 0.1;
        }
        const bool psave_on = (cfg.power_save != 0) && !coop_session.active();
        const bool idle_minimized = psave_on && win_minimized;
        const bool idle_unfocused = psave_on && !win_minimized && !win_focused;
        const bool coop_holding = coop_session.active() && coop_session.hold_emulation_frame();
        if (coop_session.active()) hat_still_stop();  // a partner joined while the menu was open
        const bool emu_paused = (!coop_session.active() && menu_open) || idle_minimized ||
                                (!coop_session.active() && photo_mode && photo_frozen && !photo_step_once) ||
                                coop_holding || (rewinding && !rewind_refresh);
        if (coop_session.active()) {
            static bool prev_coop_holding = false;
            if (coop_holding != prev_coop_holding) {
                prev_coop_holding = coop_holding;
                sound_pipe.set_paused(coop_holding);
            }
        }
        bool did_coop_catchup = false;
        if (!emu_paused) {
            int steps = 1;
            if (rewind_refresh) {
                steps = 1;
            } else if (photo_mode && photo_step_once) {
                steps = 1;
                photo_step_once = false;
            } else if (coop_session.active() && coop_session.wants_catchup_step()) {
                steps = coop_session.catchup_steps(); // Exact frame-locked catch-up (2x normal, 4x after checkpoint)
                did_coop_catchup = true;
            } else if (turbo_unlimited) {
                steps = kTurboBurstMaxFrames;  // cut short by the time budget at the end of each step
            } else if (turbo_active) {
                if (turbo_mul == 15) {
                    steps = ((turbo_half_phase++ & 1) == 0) ? 2 : 1;  // 1.5x average (3 emulated frames per 2 display presents)
                } else {
                    steps = turbo_mul;  // 2x, 3x, 4x, or Max (skips non-displayed presents automatically!)
                }
            } else if (load_turbo_active) {
                steps = 4;  // Fast-forward non-AV Form1 load frames safely while updating audio queue cleanly
            }
            const auto player_pad = sys.hw.pads[0];  // before mods touch it, so a catch-up step starts from it again
            // GPU Thread [BETA]: GPU commands run on a worker during the steps; sync() below hands the Gpu back before
            // anything else in this loop touches it. Off in co-op, where save-state hooks run between steps.
            gpu_link.set_threaded(((cli_gpu_thread == 1) || (cfg.experimental_beta != 0 && vex.gpu_thread)) &&
                                  !coop_session.active());
            const double turbo_burst_end = steady_seconds() + (gpu.is_pal() ? 1.0 / 50.0 : 1.0 / 60.0);
            for (int s = 0; s < steps && !sys.cpu.halted; ++s) {
                if (s > 0 && kdl_mod_engine.automation().pad_override()) sys.hw.pads[0] = player_pad;
                if (!coop_session.active()) {
                    const std::uint16_t qm = kdl_map.update(sys.mem.ram, psx::kRamSize, kdl_map_tap_pending,
                                                            psx_state::walking_in_room(sys.mem.ram));
                    kdl_map_tap_pending = false;
                    if (qm || kdl_map_pressed) sys.hw.pads[0].buttons = static_cast<std::uint16_t>(player_pad.buttons & ~qm);
                    kdl_map_pressed = qm != 0u;
                    // Take From Party: a fresh confirm on a greyed item starts it; while it runs, only its presses go in.
                    if (cfg.experimental_beta != 0 && vex.kdl_equip_swap) {
                        const std::uint16_t cb = kdl_quick_map::pad_bit(
                            kdl_save_hint::config_button(sys.mem.ram, psx::kRamSize, 2, kdl_save_hint::Face::Cross));
                        const bool down = (player_pad.buttons & cb) == 0u;  // pad bits are active low
                        const bool fresh = s == 0 && down && !kdl_take_confirm_down;
                        if (s == 0) kdl_take_confirm_down = down;
                        const std::uint16_t sw = kdl_take.update(sys.mem.ram, psx::kRamSize, fresh);
                        if (kdl_take.busy() || sw || kdl_take_pressed)
                            sys.hw.pads[0].buttons = kdl_take.busy() || sw ? static_cast<std::uint16_t>(~sw) : player_pad.buttons;
                        kdl_take_pressed = kdl_take.busy() || sw != 0u;
                    } else if (kdl_take.busy()) {
                        kdl_take.reset();
                    }
                }
                suppress_catchup_audio = (did_coop_catchup && (s + 1 < steps)) || rewind_refresh;
                if (s > 0 && coop_session.active()) {
                    coop::PadSample lp2{};
                    lp2.frame = static_cast<std::uint32_t>(sys.frame_count);
                    lp2.buttons = 0xFFFFu;
                    coop::PadSample ep2{};
                    if (coop_session.tick_frame(lp2.frame, lp2, ep2)) {
                        if (coop_session.hold_emulation_frame()) break;
                        sys.hw.pads[0].buttons = static_cast<std::uint16_t>(ep2.buttons);
                        sys.hw.pads[0].lx = ep2.lx;
                        sys.hw.pads[0].ly = ep2.ly;
                        sys.hw.pads[0].rx = ep2.rx;
                        sys.hw.pads[0].ry = ep2.ry;
                    }
                }
                if (kdl_mod_engine.active_mod_count() > 0 || kdl_mod_engine.dev_mode()) {
                    if (kdl_mod_engine.wants_input()) {
                        const Uint8 *ks = SDL_GetKeyboardState(nullptr);
                        std::uint32_t km = 0u;
                        if (ks) {
                            const bool shift = (ks[SDL_SCANCODE_LSHIFT] || ks[SDL_SCANCODE_RSHIFT]);
                            if (ks[SDL_SCANCODE_F5]) km |= mod_engine::mod_input::kKeyF5;
                            // Reserve F6 exclusively for Co-op Pass-the-Stick while a co-op session is active
                            if (ks[SDL_SCANCODE_F6] && !coop_session.active()) km |= mod_engine::mod_input::kKeyF6;
                            if (ks[SDL_SCANCODE_F7]) km |= mod_engine::mod_input::kKeyF7;
                            if (ks[SDL_SCANCODE_F8]) km |= mod_engine::mod_input::kKeyF8;
                            if (ks[SDL_SCANCODE_1])  km |= mod_engine::mod_input::kKey1;
                            if (ks[SDL_SCANCODE_2])  km |= mod_engine::mod_input::kKey2;
                            if (ks[SDL_SCANCODE_3])  km |= mod_engine::mod_input::kKey3;
                            if (ks[SDL_SCANCODE_4])  km |= mod_engine::mod_input::kKey4;
                            if (ks[SDL_SCANCODE_5])  km |= mod_engine::mod_input::kKey5;
                            if (ks[SDL_SCANCODE_6])  km |= mod_engine::mod_input::kKey6;
                            if (ks[SDL_SCANCODE_7])  km |= mod_engine::mod_input::kKey7;
                            if (ks[SDL_SCANCODE_8] && !shift) km |= mod_engine::mod_input::kKey8;
                            if (ks[SDL_SCANCODE_9])  km |= mod_engine::mod_input::kKey9;
                            if (ks[SDL_SCANCODE_0])  km |= mod_engine::mod_input::kKey0;
                            if (shift) km |= mod_engine::mod_input::kKeyShift;
                            if (ks[SDL_SCANCODE_LCTRL] || ks[SDL_SCANCODE_RCTRL]) km |= mod_engine::mod_input::kKeyCtrl;
                            if (ks[SDL_SCANCODE_LALT]  || ks[SDL_SCANCODE_RALT])  km |= mod_engine::mod_input::kKeyAlt;
                            if (ks[SDL_SCANCODE_KP_MULTIPLY] || (shift && ks[SDL_SCANCODE_8])) {
                                km |= mod_engine::mod_input::kKeyAsterisk;
                            }
                        }
                        std::uint32_t pm = 0u;
                        if (g_psx_raw_pad_mask & psx::kPadCross)    pm |= mod_engine::mod_input::kPadCross;
                        if (g_psx_raw_pad_mask & psx::kPadCircle)   pm |= mod_engine::mod_input::kPadCircle;
                        if (g_psx_raw_pad_mask & psx::kPadSquare)   pm |= mod_engine::mod_input::kPadSquare;
                        if (g_psx_raw_pad_mask & psx::kPadTriangle) pm |= mod_engine::mod_input::kPadTriangle;
                        if (g_psx_raw_pad_mask & psx::kPadL1)       pm |= mod_engine::mod_input::kPadL1;
                        if (g_psx_raw_pad_mask & psx::kPadR1)       pm |= mod_engine::mod_input::kPadR1;
                        if (g_psx_raw_pad_mask & psx::kPadL2)       pm |= mod_engine::mod_input::kPadL2;
                        if (g_psx_raw_pad_mask & psx::kPadR2)       pm |= mod_engine::mod_input::kPadR2;
                        if (g_psx_raw_pad_mask & psx::kPadSelect)   pm |= mod_engine::mod_input::kPadSelect;
                        if (g_psx_raw_pad_mask & psx::kPadStart)    pm |= mod_engine::mod_input::kPadStart;
                        if (g_psx_raw_pad_mask & psx::kPadUp)       pm |= mod_engine::mod_input::kPadUp;
                        if (g_psx_raw_pad_mask & psx::kPadDown)     pm |= mod_engine::mod_input::kPadDown;
                        if (g_psx_raw_pad_mask & psx::kPadLeft)     pm |= mod_engine::mod_input::kPadLeft;
                        if (g_psx_raw_pad_mask & psx::kPadRight)    pm |= mod_engine::mod_input::kPadRight;
                        kdl_mod_engine.set_input_state(km, pm);
                    }
                    if (!kdl_mod_boot_done) {
                        kdl_mod_boot_done = true;
                        kdl_mod_engine.on_boot(sys.mem.ram, psx::kRamSize);
                    }
                    kdl_mod_engine.set_coop_gameplay_paused(coop_session.active() && coop_session.mod_mismatch());
                    kdl_mod_engine.automation().set_allowed(!coop_session.active());
                    kdl_mod_engine.automation().set_player_pad(psx_mod_pad::read(sys.hw.pads[0]));
                    kdl_mod_engine.on_frame(sys.mem.ram, psx::kRamSize);
                    if (gpu.model_swap_active() || gpu.hats_active()) gpu_link.set_model_swap_live(kdl_model_swap::live_params(sys));
                    // What mods do to the controller: plugin override first, then Lua pad_press / pad_block
                    psx_mod_pad::apply(kdl_mod_engine, sys.hw.pads[0]);
                    gpu_link.set_item_glow(psx_state::walking_in_room(sys.mem.ram) ? kdl_mod_engine.item_glow_strength() : 0.0f,
                                           kdl_mod_engine.item_glow_rgb(), kdl_mod_engine.item_glow_pulse_speed());
                    for (const auto &mt : kdl_mod_engine.take_toasts()) {
                        show_toast(mt);
                    }
                } else {
                    gpu_link.set_item_glow_strength(0.0f);
                }
                if (kdl_cheat_engine.active_cheat_count() > 0) {
                    kdl_cheat_engine.set_coop_paused(coop_session.active());
                    const bool cboot = !kdl_cheat_boot_done;
                    kdl_cheat_boot_done = true;
                    kdl_cheat_engine.apply(sys.mem.ram, psx::kRamSize, cboot);
                }
                if (kdl_no_battles_on()) kdl_no_battles::apply(sys.mem.ram, psx::kRamSize);  // [BETA] No Random Battles
                sys.run_frame();
                if (psx_mod_pad::picture_needs_gpu(kdl_mod_engine, gpu)) {
                    gpu_link.sync();
                    psx_mod_pad::serve_picture(kdl_mod_engine, gpu);
                }
                kdl_disc_prompt.on_frame(sys);
                if (turbo_unlimited && steady_seconds() >= turbo_burst_end) break;
            }
            gpu_link.sync();
            suppress_catchup_audio = false;
            if (rewind_refresh) {
                rewind_refresh = false;
            } else if ((rewind_bound || rewind_test.first >= 0) && !coop_session.active()) {
                if (sys.frame_count < rewind_last_frame) rewind_last_frame = sys.frame_count;  // a state load went back
                if (sys.frame_count >= rewind_last_frame + 30u) {
                    std::vector<std::uint8_t> point;
                    if (psx::save_state_to_memory(point, sys, gpu, mdec, spu)) rewind_ring.push(std::move(point));
                    rewind_last_frame = sys.frame_count;
                }
            } else if (rewind_ring.points() != 0) {
                rewind_ring.clear();  // unbound or co-op: no memory held for it
            }
            {
                // A disc change (automatic at a disc break, or the F1 "Active Disc" row) shows which disc went in.
                static bool lid_was_open = false;
                const bool lid_open = sys.cdrom.lid_open();
                if (lid_was_open && !lid_open) {
                    show_toast(nocturne::i18n::tr_fmt("qm.disc.inserted", "Disc {0} inserted",
                                                      {std::to_string(sys.cdrom.active_disc())}));
                }
                lid_was_open = lid_open;
            }
            if (coop_session.active() && coop_session.is_host() && (sys.frame_count % 120u) == 0u) {
                static fs::file_time_type kdl_last_mc_mtime{};
                static std::uint64_t kdl_last_mc_hash = 0u;
                static bool kdl_have_mc_mtime = false;
                std::error_code mce;
                const auto mt = fs::last_write_time(active_card_path, mce);
                if (!mce && (!kdl_have_mc_mtime || mt != kdl_last_mc_mtime)) {
                    std::ifstream mc_in(active_card_path, std::ios::binary);
                    if (mc_in.is_open()) {
                        std::vector<std::uint8_t> mc_bytes((std::istreambuf_iterator<char>(mc_in)),
                                                           std::istreambuf_iterator<char>());
                        const std::uint64_t h = mc_bytes.empty()
                                                    ? 0u
                                                    : coop::fnv1a_64(mc_bytes.data(), mc_bytes.size());
                        if (kdl_have_mc_mtime && h != 0u && h != kdl_last_mc_hash) {
                            coop_session.mirror_memcard_file(active_card_path.string());
                        }
                        kdl_last_mc_hash = h;
                    }
                    kdl_last_mc_mtime = mt;
                    kdl_have_mc_mtime = true;
                }
            }
            const double now_poll = steady_seconds();
            sound_pipe.frame(now_poll);
            const bool kdl_ach_paused = kdl_mod_engine.achievements_paused() || kdl_cheat_engine.achievements_paused() || kdl_no_battles_on();
            {
                // RetroAchievements: every frame, on this (the game's) thread. Off without [BETA] and in co-op.
                const bool want_ra = cfg.experimental_beta != 0 && !coop_session.active();
                if (!want_ra && kdl_ra) {
                    kdl_ra.reset();
                    kdl_list.clear_list();
                } else if (want_ra && !kdl_ra) {
                    nocturne::ra::EngineLink::Setup setup;
                    setup.console = nocturne::ra::Console::Ps1;
                    setup.game = achievements::CatalogGame::Koudelka;
                    setup.root = kdl_root;
                    setup.read_memory = [&sys](std::uint32_t address, std::uint8_t *out, std::uint32_t bytes) -> std::uint32_t {
                        return nocturne::ra::copy_ps1(sys.mem.ram, sys.mem.scratchpad, address, out, bytes);
                    };
                    setup.list = &kdl_list;
                    setup.version = nocturne_build_version;
                    setup.commit = nocturne_build_commit;
                    kdl_ra = std::make_unique<nocturne::ra::EngineLink>(std::move(setup));
                    kdl_ra_disc = sys.cdrom.active_disc();
                    kdl_ra->start(kdl_disc_reader());
                }
                if (kdl_ra && kdl_ra->active()) {
                    if (sys.cdrom.active_disc() != kdl_ra_disc) {
                        kdl_ra_disc = sys.cdrom.active_disc();
                        kdl_ra->change_disc(kdl_disc_reader());
                    }
                    kdl_ra->frame(kdl_ach_paused, now_poll);
                }
            }
            // [BETA] Save Point Hint (host/kdl_save_hint.hpp). Every frame, outside the trophy block below (mods and cheats
            // pause trophies). While the game's "S" banner is up, a large prompt names the button that opens the
            // temporary save: the game's menu button as set in its own Config (Circle by default), shown as the icon of
            // the controller in use or a key cap with the player's key for it. With the Modern pad layout the game's
            // Circle and Cross trade places on the controller (psx_host_ui.cpp); keys never swap.
            {
                const bool want = cfg.experimental_beta != 0 && vex.kdl_save_hint;
                if (want) kdl_save_tracker.update(sys.mem.ram, psx::kRamSize);
                else kdl_save_tracker.reset();
                const bool on = want && kdl_save_tracker.banner_up();
                kdl_save_hint::Prompt np;
                if (on) {
                    kdl_prompt_button(kdl_save_hint::menu_button(sys.mem.ram, psx::kRamSize), np);
                    np.text = nocturne::i18n::tr("prompts.save_point.hint", "Press {0} to make a temporary save");
                }
                if (on != kdl_save_prompt_on || (on && np != kdl_save_prompt)) {
                    kdl_save_prompt_on = on;
                    kdl_save_prompt = std::move(np);
                    full_ui_cache.force_dirty = true;
                }
            }
            // [BETA] Examine Hint (host/kdl_examine_hint.hpp). While a press of the game's Look/Open button where the
            // player stands, facing the way they face, would reach the room script, a prompt sits in the lower right.
            {
                const bool on = cfg.experimental_beta != 0 && vex.kdl_examine_hint && !coop_session.active() &&
                                kdl_examine_hint::examinable(sys.mem.ram, psx::kRamSize);
                kdl_save_hint::Prompt np;
                if (on) {
                    kdl_prompt_button(kdl_save_hint::config_button(sys.mem.ram, psx::kRamSize, 2, kdl_save_hint::Face::Cross), np);
                    np.text = nocturne::i18n::tr("prompts.examine.hint", "{0} Examine");
                }
                if (on != kdl_examine_prompt_on || (on && np != kdl_examine_prompt)) {
                    kdl_examine_prompt_on = on;
                    kdl_examine_prompt = std::move(np);
                    full_ui_cache.force_dirty = true;
                }
            }
            // [BETA] Take From Party (host/kdl_equip_swap.hpp). While the Equip list's cursor is on an item another
            // character has on, a prompt beside the list names them and the button that takes it.
            {
                const bool want = cfg.experimental_beta != 0 && vex.kdl_equip_swap && !coop_session.active() && !kdl_take.busy();
                kdl_save_hint::Prompt np;
                int who = 0;
                if (want) who = kdl_equip_swap::taken_by_other(sys.mem.ram, psx::kRamSize, kdl_take_finder.read(sys.mem.ram, psx::kRamSize));
                else kdl_take_finder.reset();
                if (who > 0) {
                    static constexpr const char *kName[3] = {"Koudelka", "Edward", "James"};
                    kdl_prompt_button(kdl_save_hint::config_button(sys.mem.ram, psx::kRamSize, 2, kdl_save_hint::Face::Cross), np);
                    np.text = nocturne::i18n::tr("prompts.equip_swap.hint", "{0} Take from {1}");
                    if (const std::size_t at = np.text.find("{1}"); at != std::string::npos) np.text.replace(at, 3, kName[who - 1]);
                }
                if ((who > 0) != kdl_take_prompt_on || (who > 0 && np != kdl_take_prompt)) {
                    kdl_take_prompt_on = who > 0;
                    kdl_take_prompt = std::move(np);
                    full_ui_cache.force_dirty = true;
                }
                if (kdl_take.take_done()) {
                    static constexpr const char *kName[3] = {"Koudelka", "Edward", "James"};
                    std::string item = kdl_take.item();
                    for (char &c : item) if (c == '_') c = ' ';
                    std::string msg = nocturne::i18n::tr("qm.toast.equip_swap_done", "Took {0} from {1}");
                    if (const std::size_t at = msg.find("{0}"); at != std::string::npos) msg.replace(at, 3, item);
                    if (const std::size_t at = msg.find("{1}"); at != std::string::npos && kdl_take.from() >= 0 && kdl_take.from() < 3)
                        msg.replace(at, 3, kName[kdl_take.from()]);
                    show_toast(msg);
                }
            }
            // [BETA] Item Descriptions (host/kdl_item_desc.hpp). While an item list has the focus, the highlighted
            // item's description picture is read from the disc once and drawn next to the list.
            {
                const bool want = cfg.experimental_beta != 0 && vex.kdl_item_desc;
                kdl_item_desc::Selection ns;
                if (want) ns = kdl_item_finder.update(sys.mem.ram, psx::kRamSize);
                else kdl_item_finder.reset();
                if (ns.picture > 0 && (ns.picture != kdl_item_text_pic || sys.cdrom.active_disc() != kdl_item_text_disc)) {
                    kdl_item_text = kdl_item_desc::read(sys.cdrom, ns.picture);
                    kdl_item_text_pic = ns.picture;
                    kdl_item_text_disc = sys.cdrom.active_disc();
                }
                const bool on = ns.where != kdl_item_desc::Where::None && !kdl_item_text.empty();
                if (on != kdl_item_desc_on || (on && ns != kdl_item_sel)) {
                    kdl_item_desc_on = on;
                    kdl_item_sel = ns;
                    full_ui_cache.force_dirty = true;
                }
            }
            // [BETA] Subtitles (host/kdl_subtitles.hpp): the line for where the drive is in the movie or cutscene.
            {
                const bool want = cfg.experimental_beta != 0 && vex.kdl_subtitles;
                const psx::Cdrom::StreamPosition sp = want ? sys.cdrom.stream_position() : psx::Cdrom::StreamPosition{};
                if (want ? kdl_subs.update(sp.iso_path, sp.sector, sp.reading, sp.total_sectors) : !kdl_subs.text().empty()) {
                    if (!want) kdl_subs.reset();
                    full_ui_cache.force_dirty = true;
                }
            }
            if ((sys.frame_count % 15u) == 0u && !kdl_ach_paused) {
                const std::vector<std::string> recent_unlocks = kdl_ra ? kdl_ra->take_new_unlocks() : std::vector<std::string>{};
                for (const auto &u : recent_unlocks) {
                    // Single-card reward on an achievement unlock (Soul Tarot [BETA], only with Experimental / Beta on)
                    if (cfg.experimental_beta != 0) {
                        kdl_cards.reload_if_changed();
                        const int trophy_cat = ((sys.frame_count & 1u) == 0u)
                            ? static_cast<int>(cards::CardCategory::MainCharacter)
                            : static_cast<int>(cards::CardCategory::Npc);
                        const auto drop = kdl_cards.roll_single_card(
                            cards::SeriesGame::Koudelka, 1, "Achievement: " + u, {}, trophy_cat, false);
                        if (const auto *def = cards::find_card_def(drop.card_id)) {
                            show_toast(nocturne::i18n::tr_fmt("toast.card_earned", "Soul Tarot earned! [{0}] {1}", {card_text::tier_label(drop.rarity, drop.foil), def->name}));
                        }
                    }
                }
                // Live Koudelka Soul Tarot [BETA] battle victory drops, hidden map pickups & [Square] NPC duels
                const psx_state::PartySnapshot csnap = psx_state::inspect_ram(sys.mem.ram);
                if (cfg.experimental_beta != 0 && csnap.valid && csnap.playtime_frames > 60u) {
                    const std::uint64_t cur_exp =
                        static_cast<std::uint64_t>(csnap.exp[0]) +
                        static_cast<std::uint64_t>(csnap.exp[1]) +
                        static_cast<std::uint64_t>(csnap.exp[2]);
                    if (!kdl_exp_seeded) {
                        kdl_prev_total_exp = cur_exp;
                        kdl_exp_seeded = true;
                    } else if (cur_exp > kdl_prev_total_exp && (cur_exp - kdl_prev_total_exp) < 500000u) {
                        const std::uint64_t gain = cur_exp - kdl_prev_total_exp;
                        kdl_prev_total_exp = cur_exp;
                        // Thematic Smart Routing:
                        //  - Boss-sized EXP gains: high-luck Boss Beasts & Main Characters
                        //  - Normal battles: 30% drop chance, primarily Beasts (80%) or Main Characters (20%)
                        const bool is_boss = (gain >= 200u);
                        const std::uint32_t roll = static_cast<std::uint32_t>((sys.frame_count * 2654435761u) >> 24) % 100u;
                        if (is_boss || roll < 30u) {
                            kdl_cards.reload_if_changed();
                            const int bcat = is_boss
                                ? -1
                                : (((roll % 5u) == 0u) ? static_cast<int>(cards::CardCategory::MainCharacter)
                                                       : static_cast<int>(cards::CardCategory::Beast));
                            const auto drop = kdl_cards.roll_single_card(
                                cards::SeriesGame::Koudelka, is_boss ? 2 : 0,
                                is_boss ? "Boss Victory" : "Battle Drop", {}, bcat, is_boss);
                            if (const auto *def = cards::find_card_def(drop.card_id)) {
                                show_toast(nocturne::i18n::tr_fmt("toast.card_drop", "Soul Tarot card found! [{0}] {1}", {card_text::tier_label(drop.rarity, drop.foil), def->name}));
                            }
                        }
                    } else if (cur_exp < kdl_prev_total_exp) {
                        kdl_prev_total_exp = cur_exp;  // Save state or new game loaded
                    }

                    // Hidden map pickups: track room presence + Confirm press to uncover hidden Tarot relics
                    if (csnap.room_id != kdl_room_stay_id) {
                        kdl_room_stay_id = csnap.room_id;
                        kdl_room_stay_ticks = 0;
                    } else if (kdl_room_stay_ticks < 200) {
                        ++kdl_room_stay_ticks;
                    }
                    const bool confirm_held = ((~sys.hw.pads[0].buttons) & psx::kPadCross) != 0;
                    if (kdl_room_stay_ticks >= 8 && confirm_held) {
                        for (const auto &pk : cards::hidden_pickups()) {
                            if (pk.game != cards::SeriesGame::Koudelka) continue;
                            if (pk.room_id != csnap.room_id) continue;
                            if (kdl_cards.collected_pickups.count(pk.id) != 0) continue;
                            kdl_cards.reload_if_changed();
                            if (kdl_cards.collected_pickups.count(pk.id) != 0) continue;
                            kdl_cards.collected_pickups.insert(pk.id);
                            const auto drop = kdl_cards.roll_single_card(
                                cards::SeriesGame::Koudelka, pk.luck_tier,
                                "Hidden Pickup: " + pk.area_name, pk.fixed_card_id);
                            if (const auto *def = cards::find_card_def(drop.card_id)) {
                                show_toast(nocturne::i18n::tr_fmt("toast.card_hidden", "Hidden card found! [{0}] {1}", {card_text::tier_label(drop.rarity, drop.foil), def->name}));
                            }
                            break;
                        }
                    }

                    // In-Game Square-to-Challenge NPC Duelist (safe field rooms only, never in battle or Co-op!)
                    {
                        static std::uint32_t s_last_npc_hint_room = 0u;
                        static bool s_prev_square = false;
                        const bool in_btl = (sys.mem.ram[0x000B4D5Cu] != 0u) || (csnap.room_id == 0u);
                        const bool sq_now = ((~sys.hw.pads[0].buttons) & psx::kPadSquare) != 0;
                        const auto *room_npc = (!coop_session.active() && !in_btl && kdl_room_stay_ticks >= 4)
                            ? card_game::find_npc_for_room(cards::SeriesGame::Koudelka, csnap.room_id)
                            : nullptr;
                        if (room_npc && csnap.room_id != s_last_npc_hint_room) {
                            s_last_npc_hint_room = csnap.room_id;
                            const auto &sq_keys = cfg.inputs[keymap::Square];
                            const std::string sq = nocturne::prompts::game_button(
                                nocturne::prompts::Button::X, sq_keys.empty() ? std::string() : keymap::input_name(sq_keys.front()));
                            show_toast(nocturne::i18n::tr_fmt("prompts.duel.challenge", "{0} Challenge {1} to a Judgment Ring Duel!",
                                                              {sq, room_npc->name}));
                        }
                        if (room_npc && sq_now && !s_prev_square) {
                            if (audio_dev != 0) {
                                sound_pipe.set_paused(true);
                                SDL_PauseAudioDevice(audio_dev, 1);
                            }
                            auto sdl_gp_poll = []() -> std::uint32_t {
                                SDL_GameControllerUpdate();
                                SDL_GameController *pad = SDL_GameControllerFromPlayerIndex(0);
                                if (!pad) return 0u;
                                std::uint32_t m = 0u;
                                const int lx = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
                                const int ly = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
                                if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP)    || ly < -16000) m |= npc_duel::MGP_UP;
                                if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN)  || ly >  16000) m |= npc_duel::MGP_DOWN;
                                if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT)  || lx < -16000) m |= npc_duel::MGP_LEFT;
                                if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) || lx >  16000) m |= npc_duel::MGP_RIGHT;
                                if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A))             m |= npc_duel::MGP_A;
                                if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_B))             m |= npc_duel::MGP_B;
                                if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_Y))             m |= npc_duel::MGP_Y;
                                if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER))  m |= npc_duel::MGP_LB;
                                if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) m |= npc_duel::MGP_RB;
                                return m;
                            };
                            const auto res = npc_duel::prompt_and_run_challenge(kdl_cards.file_path.parent_path(), *room_npc, kdl_cards, -1, sdl_gp_poll);
                            if (audio_dev != 0) {
                                sound_pipe.set_paused(false);
                                SDL_PauseAudioDevice(audio_dev, 0);
                            }
                            if (res.played && !res.summary.empty()) {
                                show_toast(res.summary);
                            }
                        }
                        s_prev_square = sq_now;
                    }
                }
            }
        }

        // Update window title when active disc or Co-op status changes
        static std::string last_coop_title_sig;
        const std::string coop_sig = coop_session.active() ? coop_session.status_summary() : std::string();
        if (sys.cdrom.active_disc() != last_disc_shown || coop_sig != last_coop_title_sig) {
            last_disc_shown = sys.cdrom.active_disc();
            last_coop_title_sig = coop_sig;
            char title[256];
            if (!coop_sig.empty()) {
                std::snprintf(title, sizeof(title), "Koudelka — Disc %d/4  [%s]", last_disc_shown, coop_sig.c_str());
            } else {
                std::snprintf(title, sizeof(title), "Koudelka (1898 Prequel) — Disc %d/4", last_disc_shown);
            }
            SDL_SetWindowTitle(window, title);
        }

        // Present game frame + independent window-resolution UI overlay (skip GPU blits while minimized or unfocused)
        int fw = 0, fh = 0;
        const bool skip_blit = (idle_minimized || idle_unfocused) && !menu_open;
        std::shared_ptr<const fmvplayer::VideoFrame> hd_fmv_frame;
        if (!headless && !skip_blit) {
            static bool kdl_str_saw_24bit = false;
            static std::string kdl_last_str_path;
            const auto &str_info = sys.cdrom.active_str_stream();
            if (!str_info.active || str_info.iso_path != kdl_last_str_path) {
                kdl_str_saw_24bit = false;
                kdl_last_str_path = str_info.iso_path;
            }
            if (str_info.active && gpu.is_24bit) {
                kdl_str_saw_24bit = true;
            }
            if (kdl_str_saw_24bit && !gpu.is_24bit) {
                sys.cdrom.clear_active_str_stream();
                kdl_str_saw_24bit = false;
                kdl_last_str_path.clear();
            }
            const auto &cur_str = sys.cdrom.active_str_stream();
            hd_fmv_frame = fmvplayer::poll_frame_by_name(cur_str.active && gpu.is_24bit && !gpu.display_disabled,
                                                           cur_str.iso_path, cur_str.disc_num, cur_str.elapsed_sec);
        }
        if (direct_d3d11 && !gpu.direct_present_active()) {
            // The D3D11 device was lost (driver reset or update, GPU timeout, GPU switch). Build the swap chain again
            // once; if that fails, draw through an SDL renderer from now on, as when D3D11 is not available at start.
            int rw = 0, rh = 0;
            SDL_GetWindowSizeInPixels(window, &rw, &rh);
            if (gpu.init_direct_present(direct_hwnd, std::max(1, rw), std::max(1, rh))) {
                std::fprintf(stderr, "[koudelka] D3D11 device lost; direct present rebuilt\n");
            } else {
                direct_d3d11 = false;
                if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
                if (!renderer) renderer = SDL_CreateRenderer(window, -1, 0);
                std::fprintf(stderr, "[koudelka] D3D11 device lost; drawing through SDL from now on%s\n",
                             renderer ? "" : " (SDL renderer failed too)");
            }
        }
        if (!skip_blit && gpu.direct_present_active()) {
            int win_w = 0, win_h = 0;
            SDL_GetWindowSizeInPixels(window, &win_w, &win_h);
            SDL_Rect dst = {0, 0, win_w, win_h};
            if (vex.aspect_mode >= 0 && vex.aspect_mode <= 5 && win_w > 0 && win_h > 0) {
                double target_ar = 4.0 / 3.0;
                if (vex.aspect_mode == 2) target_ar = 16.0 / 10.0;
                else if (vex.aspect_mode == 3) target_ar = 16.0 / 9.0;
                else if (vex.aspect_mode == 4) target_ar = 21.0 / 9.0;
                else if (vex.aspect_mode == 5) target_ar = 32.0 / 9.0;
                const double win_ar = static_cast<double>(win_w) / static_cast<double>(win_h);
                if (win_ar > target_ar) {
                    dst.w = static_cast<int>(win_h * target_ar + 0.5);
                    dst.x = (win_w - dst.w) / 2;
                } else {
                    dst.h = static_cast<int>(win_w / target_ar + 0.5);
                    dst.y = (win_h - dst.h) / 2;
                }
            }

            const double now = steady_seconds();
            const bool trophy_toast = !photo_mode && kdl_tick_toast(now);
            const bool show_photo_bar = photo_mode && !menu_open && photo_show_bar;
            const bool show_mod_hud = !photo_mode && !menu_open &&
                (!kdl_mod_engine.hud_widgets().empty() || !kdl_mod_engine.canvas_cmds().empty());
            const bool show_mod_dev = !menu_open && kdl_mod_engine.dev_mode() && kdl_mod_inspector_open;
            const bool show_coop_ov = !photo_mode && !menu_open && coop_overlay.has_visible_content(coop_session);
            const bool show_debug_full = !photo_mode && (cfg.perf_hud == 2);
            const bool toast_active = !toast_msg.empty() && now < toast_until;
            const bool show_save_prompt = kdl_save_prompt_on && !menu_open && !photo_mode;
            const bool show_swap_prompt = kdl_take_prompt_on && !menu_open && !photo_mode;
            const bool show_examine_prompt = kdl_examine_prompt_on && !menu_open && !photo_mode;
            const bool show_subtitle = !kdl_subs.text().empty() && !menu_open && !photo_mode;
            const int show_item_desc = (kdl_item_desc_on && !menu_open && !photo_mode)
                ? (static_cast<int>(kdl_item_sel.where) << 16) | kdl_item_sel.picture : 0;
            const bool need_full_ui = menu_open || trophy_toast || show_photo_bar || show_mod_hud || show_mod_dev || show_coop_ov || show_debug_full || show_save_prompt || show_swap_prompt || show_examine_prompt ||
                                      show_item_desc != 0 || show_subtitle;
            const bool need_hud_strip = !need_full_ui && ((!photo_mode && (cfg.perf_hud == 1 || turbo_active)) || toast_active);

            const std::uint32_t *ui_ptr = nullptr;
            int ui_w = 0, ui_h = 0, ui_dst_h = 0;
            bool ui_dirty = false;
            if (need_hud_strip && win_w > 0 && win_h > 0) {
                int uw = 960, uh = 720;
                get_ui_size(uw, uh);
                if (last_hud_fps_t < 0.0 || (now - last_hud_fps_t) >= 0.20) {
                    hud_fps_tenths = static_cast<int>(std::lround(fps_smooth * 10.0));
                    last_hud_fps_t = now;
                }
                HudCacheKey key;
                key.uw = uw;
                key.show_hud = (!photo_mode && cfg.perf_hud != 0);
                key.turbo = (!photo_mode && turbo_active);
                key.turbo_mul = turbo_mul;
                key.disc = sys.cdrom.active_disc();
                key.scale = gpu.scale;
                key.fps_tenths = hud_fps_tenths;
                if (toast_active) key.toast = toast_msg;
                if (coop_session.active()) key.coop_diag = coop_session.kdl_turn_diag();
                if (hud_rgba.size() != static_cast<std::size_t>(uw * kHudStripH) || !(key == last_hud_key)) {
                    hud_rgba.assign(static_cast<std::size_t>(uw * kHudStripH), 0u);
                    ui_draw::Surface hud_surf(hud_rgba.data(), uw, kHudStripH);
                    draw_hud_and_toast(hud_surf, key.show_hud, static_cast<double>(key.fps_tenths) * 0.1,
                                       key.turbo, key.turbo_mul, key.disc, key.scale,
                                       toast_msg, toast_until, now, key.coop_diag);
                    last_hud_key = std::move(key);
                    ui_dirty = true;
                }
                ui_ptr = hud_rgba.data();
                ui_w = uw;
                ui_h = kHudStripH;
                ui_dst_h = (win_h * kHudStripH + uh / 2) / std::max(1, uh);
            } else if (need_full_ui && win_w > 0 && win_h > 0) {
                int uw = 960, uh = 720;
                get_ui_size(uw, uh);
                const std::uint64_t toast_key = trophy_toast ? kdl_toast_key() : 0ull;
                const std::uint64_t mod_hash = show_mod_hud ? hash_mod_hud_state(kdl_mod_engine) : 0ull;
                bool need_redraw = full_ui_cache.force_dirty ||
                                   ui_rgba.size() != static_cast<std::size_t>(uw * uh) ||
                                   full_ui_cache.uw != uw || full_ui_cache.uh != uh ||
                                   full_ui_cache.menu_open != menu_open ||
                                   full_ui_cache.trophy_toast != trophy_toast ||
                                   full_ui_cache.trophy_toast_key != toast_key ||
                                   full_ui_cache.show_photo_bar != show_photo_bar ||
                                   full_ui_cache.photo_free_cam != (photo_freecam.active() ? 2 : 1) ||
                                   full_ui_cache.show_mod_hud != show_mod_hud ||
                                   full_ui_cache.mod_hud_hash != mod_hash ||
                                   full_ui_cache.show_mod_dev != show_mod_dev ||
                                   full_ui_cache.show_coop_ov != show_coop_ov ||
                                   full_ui_cache.show_debug_full != show_debug_full ||
                                   full_ui_cache.toast_active != toast_active ||
                                   full_ui_cache.save_prompt != show_save_prompt ||
                                   full_ui_cache.swap_prompt != show_swap_prompt ||
                                   full_ui_cache.examine_prompt != show_examine_prompt ||
                                   full_ui_cache.item_desc != show_item_desc ||
                                   full_ui_cache.subtitle != show_subtitle ||
                                   (toast_active && full_ui_cache.toast_msg != toast_msg);
                if (!need_redraw && show_coop_ov &&
                    (full_ui_cache.last_draw_t < 0.0 || (now - full_ui_cache.last_draw_t) >= 0.10)) {
                    need_redraw = true;
                }
                if (!need_redraw && ((show_debug_full && !menu_open) || show_mod_dev) &&
                    (full_ui_cache.last_draw_t < 0.0 || (now - full_ui_cache.last_draw_t) >= 0.20)) {
                    need_redraw = true;
                }
                if (need_redraw) {
                    ui_rgba.assign(static_cast<std::size_t>(uw * uh), 0u);
                    ui_draw::Surface ui_surf(ui_rgba.data(), uw, uh);
                    draw_hud_and_toast(ui_surf, !photo_mode && !show_debug_full && (cfg.perf_hud == 1), fps_smooth,
                                       !photo_mode && !show_debug_full && turbo_active, turbo_mul,
                                       sys.cdrom.active_disc(), gpu.scale, toast_msg, toast_until, now,
                                       coop_session.active() ? coop_session.kdl_turn_diag() : std::string());
                    if (show_debug_full) {
                        if (menu_open) {
                            if (!kdl_frozen_debug_valid) {
                                kdl_proc_sampler.sample(now, kdl_cpu_pct, kdl_ram_mb);
                                kdl_frozen_debug_snap = build_psx_debug_hud_snapshot(
                                    win_w, win_h, fps_smooth, kdl_cpu_pct, kdl_ram_mb, kdl_total_frames,
                                    turbo_active, turbo_mul, cfg, vex, sys, gpu, mdec, spu, sound_pipe,
                                    kdl_mod_engine, coop_session, controller, kdl_frame_hist);
                                kdl_frozen_debug_snap.subtitle += "  •  FROZEN";
                                kdl_frozen_debug_hist = kdl_frame_hist;
                                kdl_frozen_debug_valid = true;
                            }
                            debug_hud::draw_full(ui_surf, kdl_frozen_debug_snap, kdl_frozen_debug_hist, 0, &kdl_debug_hud_cache);
                        } else {
                            kdl_frozen_debug_valid = false;
                            kdl_proc_sampler.sample(now, kdl_cpu_pct, kdl_ram_mb);
                            const auto snap = build_psx_debug_hud_snapshot(
                                win_w, win_h, fps_smooth, kdl_cpu_pct, kdl_ram_mb, kdl_total_frames,
                                turbo_active, turbo_mul, cfg, vex, sys, gpu, mdec, spu, sound_pipe,
                                kdl_mod_engine, coop_session, controller, kdl_frame_hist);
                            debug_hud::draw_full(ui_surf, snap, kdl_frame_hist, 0, &kdl_debug_hud_cache);
                        }
                    }
                    if (trophy_toast) kdl_draw_toast(ui_surf);
                    if (show_save_prompt) kdl_save_hint::draw_prompt(ui_surf, kdl_save_prompt);
                    if (show_examine_prompt && win_w > 0 && win_h > 0) {
                        // Lower right corner of the picture: middle at game x 272, y 220, at most 88 game px wide.
                        const int gx = dst.x * uw / win_w, gy = dst.y * uh / win_h, gw = dst.w * uw / win_w, gh = dst.h * uh / win_h;
                        kdl_save_hint::draw_prompt_at(ui_surf, kdl_examine_prompt, gx + gw * 272 / 320, gy + gh * 220 / 240, gw * 88 / 320);
                    }
                    if (show_swap_prompt && win_w > 0 && win_h > 0) {
                        // In the empty space right of the Equip list: game x 236 to 316, middle at y 200.
                        const int gx = dst.x * uw / win_w, gy = dst.y * uh / win_h, gw = dst.w * uw / win_w, gh = dst.h * uh / win_h;
                        kdl_save_hint::draw_prompt_at(ui_surf, kdl_take_prompt, gx + gw * 276 / 320, gy + gh * 200 / 240, gw * 84 / 320);
                    }
                    if (show_item_desc != 0 && win_w > 0 && win_h > 0) {
                        // The game picture's place on the UI surface (the UI covers the whole window).
                        kdl_item_desc::draw(ui_surf, kdl_item_text, kdl_item_sel.where, dst.x * uw / win_w, dst.y * uh / win_h,
                                            dst.w * uw / win_w, dst.h * uh / win_h);
                    }
                    if (show_subtitle && win_w > 0 && win_h > 0) {
                        kdl_subtitles::draw(ui_surf, kdl_subs.text(), dst.x * uw / win_w, dst.y * uh / win_h,
                                            dst.w * uw / win_w, dst.h * uh / win_h);
                    }
                    if (show_photo_bar) {
                        draw_photo_mode_bar(ui_surf, gpu.photo_zoom, gpu.photo_roll_deg,
                                            gpu.photo_pan_x, gpu.photo_pan_y, photo_frozen, gpu.photo_hide_hud,
                                            photo_freecam.active() ? 2 : (cfg.experimental_beta != 0 ? 1 : 0));
                    }
                    if (show_mod_hud) {
                        mod_overlays::draw_canvas_commands(ui_surf, kdl_mod_engine.canvas_cmds());
                        mod_overlays::draw_hud_widgets(ui_surf, kdl_mod_engine.hud_widgets());
                    }
                    if (show_mod_dev) mod_overlays::draw_dev_inspector(ui_surf, kdl_mod_engine, sys.mem.ram, psx::kRamSize);
                    if (show_coop_ov) coop_overlay.draw(ui_surf, coop_session);
                    if (menu_open) {
                        const auto qm_vals = build_qm_values();
                        qm.draw(uw, uh, qm_vals, qm_pic);
                        blit_qm_picture(ui_surf, qm_pic);
                    }
                    full_ui_cache.uw = uw;
                    full_ui_cache.uh = uh;
                    full_ui_cache.menu_open = menu_open;
                    full_ui_cache.trophy_toast = trophy_toast;
                    full_ui_cache.trophy_toast_key = toast_key;
                    full_ui_cache.show_photo_bar = show_photo_bar;
                    full_ui_cache.photo_free_cam = photo_freecam.active() ? 2 : 1;
                    full_ui_cache.show_mod_hud = show_mod_hud;
                    full_ui_cache.mod_hud_hash = mod_hash;
                    full_ui_cache.show_mod_dev = show_mod_dev;
                    full_ui_cache.show_coop_ov = show_coop_ov;
                    full_ui_cache.show_debug_full = show_debug_full;
                    full_ui_cache.toast_active = toast_active;
                    full_ui_cache.save_prompt = show_save_prompt;
                    full_ui_cache.swap_prompt = show_swap_prompt;
                    full_ui_cache.examine_prompt = show_examine_prompt;
                    full_ui_cache.item_desc = show_item_desc;
                    full_ui_cache.subtitle = show_subtitle;
                    full_ui_cache.toast_msg = toast_active ? toast_msg : std::string();
                    full_ui_cache.last_draw_t = now;
                    full_ui_cache.force_dirty = false;
                    ui_dirty = true;
                }
                ui_ptr = ui_rgba.data();
                ui_w = uw;
                ui_h = uh;
                ui_dst_h = win_h;
            } else {
                full_ui_cache.force_dirty = true;
            }
            gpu.present_direct(dst.x, dst.y, dst.w, dst.h, win_w, win_h,
                               cfg.sharp_2d <= 0,
                               static_cast<float>(cfg.brightness) * 0.01f,
                               static_cast<float>(cfg.contrast) * 0.01f,
                               static_cast<float>(cfg.scanlines) * 0.01f,
                               ui_ptr, ui_w, ui_h, ui_dst_h, ui_dirty,
                               hd_fmv_frame ? hd_fmv_frame->rgba.data() : nullptr,
                               hd_fmv_frame ? static_cast<int>(hd_fmv_frame->width) : 0,
                               hd_fmv_frame ? static_cast<int>(hd_fmv_frame->height) : 0,
                               cfg.experimental_beta != 0 && cfg.low_latency != 0);
        } else {
            const bool has_hd_fmv = (hd_fmv_frame && !hd_fmv_frame->rgba.empty() &&
                                     hd_fmv_frame->width > 0 && hd_fmv_frame->height > 0);
            if (!skip_blit) {
                if (has_hd_fmv) {
                    fw = static_cast<int>(hd_fmv_frame->width);
                    fh = static_cast<int>(hd_fmv_frame->height);
                } else {
                    gpu.present_rgba8888(frame_rgba, fw, fh);
                }
            }
            if (!skip_blit && renderer && fw > 0 && fh > 0) {
            if (!has_hd_fmv) apply_post_fx(frame_rgba, fw, fh, cfg);

            if (!tex || tex_w != fw || tex_h != fh || tex_filter_dirty) {
                if (tex) SDL_DestroyTexture(tex);
                tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888,
                                        SDL_TEXTUREACCESS_STREAMING, fw, fh);
                tex_w = fw;
                tex_h = fh;
                tex_filter_dirty = false;
            }
            const void *src_rgba = has_hd_fmv ? static_cast<const void *>(hd_fmv_frame->rgba.data())
                                              : static_cast<const void *>(frame_rgba.data());
            SDL_UpdateTexture(tex, nullptr, src_rgba, fw * static_cast<int>(sizeof(std::uint32_t)));

            int win_w = 0, win_h = 0;
            SDL_GetRendererOutputSize(renderer, &win_w, &win_h);
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderClear(renderer);

            SDL_Rect dst = {0, 0, win_w, win_h};
            if (vex.aspect_mode >= 0 && vex.aspect_mode <= 5 && win_w > 0 && win_h > 0) {
                double target_ar = 4.0 / 3.0;
                if (vex.aspect_mode == 2) target_ar = 16.0 / 10.0;
                else if (vex.aspect_mode == 3) target_ar = 16.0 / 9.0;
                else if (vex.aspect_mode == 4) target_ar = 21.0 / 9.0;
                else if (vex.aspect_mode == 5) target_ar = 32.0 / 9.0;
                const double win_ar = static_cast<double>(win_w) / static_cast<double>(win_h);
                if (win_ar > target_ar) {
                    dst.w = static_cast<int>(win_h * target_ar + 0.5);
                    dst.x = (win_w - dst.w) / 2;
                } else {
                    dst.h = static_cast<int>(win_w / target_ar + 0.5);
                    dst.y = (win_h - dst.h) / 2;
                }
            }
            SDL_RenderCopy(renderer, tex, nullptr, &dst);

            const double now = steady_seconds();
            const bool trophy_toast = !photo_mode && kdl_tick_toast(now);
            const bool show_photo_bar = photo_mode && !menu_open && photo_show_bar;
            const bool show_mod_hud = !photo_mode && !menu_open &&
                (!kdl_mod_engine.hud_widgets().empty() || !kdl_mod_engine.canvas_cmds().empty());
            const bool show_mod_dev = !menu_open && kdl_mod_engine.dev_mode() && kdl_mod_inspector_open;
            const bool show_coop_ov = !photo_mode && !menu_open && coop_overlay.has_visible_content(coop_session);
            const bool show_debug_full = !photo_mode && (cfg.perf_hud == 2);
            const bool toast_active = !toast_msg.empty() && now < toast_until;
            const bool show_save_prompt = kdl_save_prompt_on && !menu_open && !photo_mode;
            const bool show_swap_prompt = kdl_take_prompt_on && !menu_open && !photo_mode;
            const bool show_examine_prompt = kdl_examine_prompt_on && !menu_open && !photo_mode;
            const bool show_subtitle = !kdl_subs.text().empty() && !menu_open && !photo_mode;
            const int show_item_desc = (kdl_item_desc_on && !menu_open && !photo_mode)
                ? (static_cast<int>(kdl_item_sel.where) << 16) | kdl_item_sel.picture : 0;
            const bool need_full_ui = menu_open || trophy_toast || show_photo_bar || show_mod_hud || show_mod_dev || show_coop_ov || show_debug_full || show_save_prompt || show_swap_prompt || show_examine_prompt ||
                                      show_item_desc != 0 || show_subtitle;
            const bool need_hud_strip = !need_full_ui && ((!photo_mode && (cfg.perf_hud == 1 || turbo_active)) || toast_active);
            if (need_hud_strip && win_w > 0 && win_h > 0) {
                int uw = 960, uh = 720;
                get_ui_size(uw, uh);
                if (last_hud_fps_t < 0.0 || (now - last_hud_fps_t) >= 0.20) {
                    hud_fps_tenths = static_cast<int>(std::lround(fps_smooth * 10.0));
                    last_hud_fps_t = now;
                }
                HudCacheKey key;
                key.uw = uw;
                key.show_hud = (!photo_mode && cfg.perf_hud != 0);
                key.turbo = (!photo_mode && turbo_active);
                key.turbo_mul = turbo_mul;
                key.disc = sys.cdrom.active_disc();
                key.scale = gpu.scale;
                key.fps_tenths = hud_fps_tenths;
                if (toast_active) key.toast = toast_msg;

                const bool tex_recreate = (!hud_tex || hud_tex_w != uw);
                if (tex_recreate || !(key == last_hud_key)) {
                    hud_rgba.assign(static_cast<std::size_t>(uw * kHudStripH), 0u);
                    ui_draw::Surface hud_surf(hud_rgba.data(), uw, kHudStripH);
                    draw_hud_and_toast(hud_surf, key.show_hud, static_cast<double>(key.fps_tenths) * 0.1,
                                       key.turbo, key.turbo_mul, key.disc, key.scale,
                                       toast_msg, toast_until, now);
                    if (tex_recreate) {
                        if (hud_tex) SDL_DestroyTexture(hud_tex);
                        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
                        hud_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888,
                                                    SDL_TEXTUREACCESS_STATIC, uw, kHudStripH);
                        if (hud_tex) SDL_SetTextureBlendMode(hud_tex, SDL_BLENDMODE_BLEND);
                        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, cfg.sharp_2d <= 0 ? "linear" : "nearest");
                        hud_tex_w = uw;
                    }
                    if (hud_tex) {
                        SDL_UpdateTexture(hud_tex, nullptr, hud_rgba.data(), uw * static_cast<int>(sizeof(std::uint32_t)));
                    }
                    last_hud_key = std::move(key);
                }
                if (hud_tex) {
                    SDL_Rect hud_dst{0, 0, win_w, (win_h * kHudStripH + uh / 2) / std::max(1, uh)};
                    SDL_RenderCopy(renderer, hud_tex, nullptr, &hud_dst);
                }
            } else if (need_full_ui && win_w > 0 && win_h > 0) {
                int uw = 960, uh = 720;
                get_ui_size(uw, uh);
                const std::uint64_t toast_key = trophy_toast ? kdl_toast_key() : 0ull;
                const std::uint64_t mod_hash = show_mod_hud ? hash_mod_hud_state(kdl_mod_engine) : 0ull;
                bool need_redraw = full_ui_cache.force_dirty ||
                                   ui_rgba.size() != static_cast<std::size_t>(uw * uh) ||
                                   full_ui_cache.uw != uw || full_ui_cache.uh != uh ||
                                   full_ui_cache.menu_open != menu_open ||
                                   full_ui_cache.trophy_toast != trophy_toast ||
                                   full_ui_cache.trophy_toast_key != toast_key ||
                                   full_ui_cache.show_photo_bar != show_photo_bar ||
                                   full_ui_cache.photo_free_cam != (photo_freecam.active() ? 2 : 1) ||
                                   full_ui_cache.show_mod_hud != show_mod_hud ||
                                   full_ui_cache.mod_hud_hash != mod_hash ||
                                   full_ui_cache.show_mod_dev != show_mod_dev ||
                                   full_ui_cache.show_coop_ov != show_coop_ov ||
                                   full_ui_cache.show_debug_full != show_debug_full ||
                                   full_ui_cache.toast_active != toast_active ||
                                   full_ui_cache.save_prompt != show_save_prompt ||
                                   full_ui_cache.swap_prompt != show_swap_prompt ||
                                   full_ui_cache.examine_prompt != show_examine_prompt ||
                                   full_ui_cache.item_desc != show_item_desc ||
                                   full_ui_cache.subtitle != show_subtitle ||
                                   (toast_active && full_ui_cache.toast_msg != toast_msg);
                if (!need_redraw && show_coop_ov &&
                    (full_ui_cache.last_draw_t < 0.0 || (now - full_ui_cache.last_draw_t) >= 0.10)) {
                    need_redraw = true;
                }
                if (!need_redraw && ((show_debug_full && !menu_open) || show_mod_dev) &&
                    (full_ui_cache.last_draw_t < 0.0 || (now - full_ui_cache.last_draw_t) >= 0.20)) {
                    need_redraw = true;
                }
                bool ui_dirty_sdl = false;
                if (need_redraw) {
                    ui_rgba.assign(static_cast<std::size_t>(uw * uh), 0u);
                    ui_draw::Surface ui_surf(ui_rgba.data(), uw, uh);
                    draw_hud_and_toast(ui_surf, !photo_mode && !show_debug_full && (cfg.perf_hud == 1), fps_smooth,
                                       !photo_mode && !show_debug_full && turbo_active, turbo_mul,
                                       sys.cdrom.active_disc(), gpu.scale, toast_msg, toast_until, now,
                                       coop_session.active() ? coop_session.kdl_turn_diag() : std::string());
                    if (show_debug_full) {
                        if (menu_open) {
                            if (!kdl_frozen_debug_valid) {
                                kdl_proc_sampler.sample(now, kdl_cpu_pct, kdl_ram_mb);
                                kdl_frozen_debug_snap = build_psx_debug_hud_snapshot(
                                    win_w, win_h, fps_smooth, kdl_cpu_pct, kdl_ram_mb, kdl_total_frames,
                                    turbo_active, turbo_mul, cfg, vex, sys, gpu, mdec, spu, sound_pipe,
                                    kdl_mod_engine, coop_session, controller, kdl_frame_hist);
                                kdl_frozen_debug_snap.subtitle += "  •  FROZEN";
                                kdl_frozen_debug_hist = kdl_frame_hist;
                                kdl_frozen_debug_valid = true;
                            }
                            debug_hud::draw_full(ui_surf, kdl_frozen_debug_snap, kdl_frozen_debug_hist, 0, &kdl_debug_hud_cache);
                        } else {
                            kdl_frozen_debug_valid = false;
                            kdl_proc_sampler.sample(now, kdl_cpu_pct, kdl_ram_mb);
                            const auto snap = build_psx_debug_hud_snapshot(
                                win_w, win_h, fps_smooth, kdl_cpu_pct, kdl_ram_mb, kdl_total_frames,
                                turbo_active, turbo_mul, cfg, vex, sys, gpu, mdec, spu, sound_pipe,
                                kdl_mod_engine, coop_session, controller, kdl_frame_hist);
                            debug_hud::draw_full(ui_surf, snap, kdl_frame_hist, 0, &kdl_debug_hud_cache);
                        }
                    }
                    if (trophy_toast) kdl_draw_toast(ui_surf);
                    if (show_save_prompt) kdl_save_hint::draw_prompt(ui_surf, kdl_save_prompt);
                    if (show_examine_prompt && win_w > 0 && win_h > 0) {
                        // Lower right corner of the picture: middle at game x 272, y 220, at most 88 game px wide.
                        const int gx = dst.x * uw / win_w, gy = dst.y * uh / win_h, gw = dst.w * uw / win_w, gh = dst.h * uh / win_h;
                        kdl_save_hint::draw_prompt_at(ui_surf, kdl_examine_prompt, gx + gw * 272 / 320, gy + gh * 220 / 240, gw * 88 / 320);
                    }
                    if (show_swap_prompt && win_w > 0 && win_h > 0) {
                        // In the empty space right of the Equip list: game x 236 to 316, middle at y 200.
                        const int gx = dst.x * uw / win_w, gy = dst.y * uh / win_h, gw = dst.w * uw / win_w, gh = dst.h * uh / win_h;
                        kdl_save_hint::draw_prompt_at(ui_surf, kdl_take_prompt, gx + gw * 276 / 320, gy + gh * 200 / 240, gw * 84 / 320);
                    }
                    if (show_item_desc != 0 && win_w > 0 && win_h > 0) {
                        // The game picture's place on the UI surface (the UI covers the whole window).
                        kdl_item_desc::draw(ui_surf, kdl_item_text, kdl_item_sel.where, dst.x * uw / win_w, dst.y * uh / win_h,
                                            dst.w * uw / win_w, dst.h * uh / win_h);
                    }
                    if (show_subtitle && win_w > 0 && win_h > 0) {
                        kdl_subtitles::draw(ui_surf, kdl_subs.text(), dst.x * uw / win_w, dst.y * uh / win_h,
                                            dst.w * uw / win_w, dst.h * uh / win_h);
                    }
                    if (show_photo_bar) {
                        draw_photo_mode_bar(ui_surf, gpu.photo_zoom, gpu.photo_roll_deg,
                                            gpu.photo_pan_x, gpu.photo_pan_y, photo_frozen, gpu.photo_hide_hud,
                                            photo_freecam.active() ? 2 : (cfg.experimental_beta != 0 ? 1 : 0));
                    }
                    if (show_mod_hud) {
                        mod_overlays::draw_canvas_commands(ui_surf, kdl_mod_engine.canvas_cmds());
                        mod_overlays::draw_hud_widgets(ui_surf, kdl_mod_engine.hud_widgets());
                    }
                    if (show_mod_dev) {
                        mod_overlays::draw_dev_inspector(ui_surf, kdl_mod_engine, sys.mem.ram, psx::kRamSize);
                    }
                    if (show_coop_ov) {
                        coop_overlay.draw(ui_surf, coop_session);
                    }
                    if (menu_open) {
                        const auto qm_vals = build_qm_values();
                        qm.draw(uw, uh, qm_vals, qm_pic);
                        blit_qm_picture(ui_surf, qm_pic);
                    }
                    full_ui_cache.uw = uw;
                    full_ui_cache.uh = uh;
                    full_ui_cache.menu_open = menu_open;
                    full_ui_cache.trophy_toast = trophy_toast;
                    full_ui_cache.trophy_toast_key = toast_key;
                    full_ui_cache.show_photo_bar = show_photo_bar;
                    full_ui_cache.photo_free_cam = photo_freecam.active() ? 2 : 1;
                    full_ui_cache.show_mod_hud = show_mod_hud;
                    full_ui_cache.mod_hud_hash = mod_hash;
                    full_ui_cache.show_mod_dev = show_mod_dev;
                    full_ui_cache.show_coop_ov = show_coop_ov;
                    full_ui_cache.show_debug_full = show_debug_full;
                    full_ui_cache.toast_active = toast_active;
                    full_ui_cache.save_prompt = show_save_prompt;
                    full_ui_cache.swap_prompt = show_swap_prompt;
                    full_ui_cache.examine_prompt = show_examine_prompt;
                    full_ui_cache.item_desc = show_item_desc;
                    full_ui_cache.subtitle = show_subtitle;
                    full_ui_cache.toast_msg = toast_active ? toast_msg : std::string();
                    full_ui_cache.last_draw_t = now;
                    full_ui_cache.force_dirty = false;
                    ui_dirty_sdl = true;
                }
                const bool ui_tex_recreated = (!ui_tex || ui_tex_w != uw || ui_tex_h != uh);
                if (ui_tex_recreated) {
                    if (ui_tex) SDL_DestroyTexture(ui_tex);
                    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
                    ui_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888,
                                               SDL_TEXTUREACCESS_STATIC, uw, uh);
                    if (ui_tex) SDL_SetTextureBlendMode(ui_tex, SDL_BLENDMODE_BLEND);
                    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, cfg.sharp_2d <= 0 ? "linear" : "nearest");
                    ui_tex_w = uw;
                    ui_tex_h = uh;
                }
                if (ui_tex) {
                    if (ui_dirty_sdl || ui_tex_recreated) {
                        SDL_UpdateTexture(ui_tex, nullptr, ui_rgba.data(), uw * static_cast<int>(sizeof(std::uint32_t)));
                    }
                    SDL_RenderCopy(renderer, ui_tex, nullptr, nullptr);
                }
            } else {
                full_ui_cache.force_dirty = true;
            }
            SDL_RenderPresent(renderer);
            }
        }

        if (max_frames > 0 && static_cast<int>(sys.frame_count) >= max_frames) {
            if (!dump_frame_path.empty()) {
                if (fw <= 0 || fh <= 0) gpu.present_rgba8888(frame_rgba, fw, fh);
                if (fw > 0 && fh > 0) {
                    screenshot::write_png(dump_frame_path, frame_rgba.data(),
                                          static_cast<std::uint32_t>(fw), static_cast<std::uint32_t>(fh));
                }
            }
            break;
        }

        // Locked native 60.0 Hz NTSC / 50.0 Hz PAL PS1 VBlank pacing (auto-detected via GP1(08) PAL bit)
        // with sub-ms Windows waitable timer + Idle/Minimized Power-Save (minimized = paused 16 ms sleep;
        // unfocused = 15 FPS, blits skipped). Tab Turbo still bypasses pacing for fast-forward.
        const double native_fps = gpu.is_pal() ? 50.0 : 60.0;
        if (idle_minimized) {
            next_frame_deadline = steady_seconds();
            host_pace::sleep_seconds_hires(0.016);
        } else if (turbo_active && !turbo_unlimited) {
            // Fixed fast-forward speeds: turbo_mul frames per loop, one loop per native frame time.
            next_frame_deadline += 1.0 / native_fps;
            const double now_ff = steady_seconds();
            if (now_ff < next_frame_deadline) {
                const double rem = next_frame_deadline - now_ff;
                if (rem > 0.0008) host_pace::sleep_seconds_hires(rem - 0.0005);
                while (steady_seconds() < next_frame_deadline) std::this_thread::yield();
            } else {
                next_frame_deadline = now_ff;  // a slow loop never turns into a catch-up burst
            }
        } else if (!any_turbo_active && (!menu_open || coop_session.active())) {
            const double target_fps = (idle_unfocused && !coop_session.active()) ? 15.0 : native_fps;
            const double wait_t0 = steady_seconds();
            const bool coop_spectator = coop_session.active() && !coop_session.has_authority();
            if (!idle_unfocused && !coop_spectator && !did_coop_catchup && audio_dev != 0) {
                int guard = 0;
                while (sound_pipe.full() && guard++ < 80) {
                    host_pace::sleep_seconds_hires(0.0005);
                }
            }
            const double target_frame_sec = 1.0 / target_fps;
            next_frame_deadline += target_frame_sec;
            const double now_after_audio = steady_seconds();
            if (now_after_audio < next_frame_deadline) {
                const double rem = next_frame_deadline - now_after_audio;
                if (rem > 0.0008) {
                    host_pace::sleep_seconds_hires(rem - 0.0005);
                }
                while (steady_seconds() < next_frame_deadline) {
                    std::this_thread::yield();
                }
            } else {
                // Never accumulate deadline debt across frames: a slow battle frame must not
                // trigger uncapped catch-up bursts (70-100+ FPS) on the following frames.
                next_frame_deadline = now_after_audio;
            }
            sound_pipe.note_wait(steady_seconds() - wait_t0);
        } else {
            next_frame_deadline = steady_seconds();
            if (menu_open && !coop_session.active()) {
                host_pace::sleep_seconds_hires(1.0 / native_fps);
            }
        }
        const double now_t = steady_seconds();
        const double dt = std::max(0.0005, now_t - last_frame_t);
        last_frame_t = now_t;
        ++kdl_total_frames;
        if (debug_hud::frame_counts_for_stats(menu_open || photo_mode,
                                              idle_minimized || (idle_unfocused && !coop_session.active()),  // as the pacing above
                                              any_turbo_active)) {
            const double dt_ms = dt * 1000.0;
            if (dt_ms > 0.05 && dt_ms < 250.0) kdl_frame_hist.push(static_cast<float>(dt_ms));
        }
        dt_smooth = dt_smooth * 0.9 + dt * 0.1;
        fps_smooth = (dt_smooth > 0.0001) ? (1.0 / dt_smooth) : 60.0;
    }

    sys.hw.memcards[0].save();
    if (sys.hw.memcards[1].present) sys.hw.memcards[1].save();
    if (coop_session.active()) {
        coop_session.mirror_memcard_file(active_card_path.string());
        coop_session.drain_memcard_mirror(2500);
        coop_session.stop();
    }
    screenshot::wait_pending();
    fmvplayer::shutdown();
    if (hud_tex) SDL_DestroyTexture(hud_tex);
    if (ui_tex) SDL_DestroyTexture(ui_tex);
    if (tex) SDL_DestroyTexture(tex);
    if (controller) SDL_GameControllerClose(controller);
    if (audio_dev != 0) SDL_CloseAudioDevice(audio_dev);
    if (renderer) SDL_DestroyRenderer(renderer);
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
    if (menu_exit_code == quickmenu::kExitCodeRestart) {
        if (!nocturne::is_launcher_managed()) {
#ifdef _WIN32
            nocturne::relaunch_current_process_fresh();
#endif
            return 0;
        }
        return quickmenu::kExitCodeRestart;
    }
    if (menu_exit_code == quickmenu::kExitCodeExitAll) {
        return quickmenu::kExitCodeExitAll;
    }
    return 0;
}
