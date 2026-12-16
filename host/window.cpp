#include "ui_draw.hpp"
#include "win_perf.hpp"
#include "window.hpp"
#include "window_pad_script.hpp"
#include "hotkeys.hpp"
#include "big_stack_thread.hpp"
#include "coop_overlay.hpp"
#include "coop_session.hpp"
#include "build_stamp.hpp"
#include "debug_hud.hpp"
#include "fmv_player.hpp"
#include "hires_sleep.hpp"
#include "i18n.hpp"
#include "cheat_engine.hpp"
#include "mod_engine.hpp"
#include "mod_overlays.hpp"
#include "nfg_ps2_rtx_bridge.hpp"
#include "ring_detect.hpp"
#include "stick_map.hpp"
#include "turbo_load.hpp"

#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <string_view>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwmapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <timeapi.h>
#endif
#include <SDL.h>
#include <SDL_syswm.h>
#ifdef __APPLE__
#include <SDL_metal.h>
#include <mach/mach.h>
#endif
#ifndef _WIN32
#include <sys/resource.h>
#include <unistd.h>
#endif
#ifdef __linux__
#include <csignal>
#include <cerrno>
#include <cstring>
#include <sys/prctl.h>
#include <sys/syscall.h>
#ifdef __GLIBC__
#include <execinfo.h>
#endif
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "achievements.hpp"
#include "ingame_bug_snapshot.hpp"
#include "npc_duel_prompt.hpp"
#include "game_profile.hpp"
#include "keymap.hpp"
#include "quickmenu.hpp"
#include "ra_engine.hpp"
#include "ra_memory.hpp"
#include "restart_helper.hpp"
#include "screenshot.hpp"
#include "ps2/crash.hpp"
#include "ps2/disc.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/video.hpp"
#include "button_prompts_sdl.hpp"
#include "stretch.hpp"
#include "stutter_log.hpp"
#include "ui_chimes.hpp"
#ifdef PS2_GPU
#include "../runtime/src/gs/gpu/overlay.hpp"  // the quick menu's panel in the WebGPU present pass
#endif

namespace {

enum Button : std::uint16_t {
    kSelect = 1u << 0, kL3 = 1u << 1, kR3 = 1u << 2, kStart = 1u << 3,
    kUp = 1u << 4, kRight = 1u << 5, kDown = 1u << 6, kLeft = 1u << 7,
    kL2 = 1u << 8, kR2 = 1u << 9, kL1 = 1u << 10, kR1 = 1u << 11,
    kTriangle = 1u << 12, kCircle = 1u << 13, kCross = 1u << 14, kSquare = 1u << 15,
};

struct PadBinding {
    SDL_GameControllerButton button;
    std::uint16_t mask;
};

constexpr PadBinding kPadButtons[] = {
    {SDL_CONTROLLER_BUTTON_A, kCross},          {SDL_CONTROLLER_BUTTON_B, kCircle},
    {SDL_CONTROLLER_BUTTON_X, kSquare},         {SDL_CONTROLLER_BUTTON_Y, kTriangle},
    {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, kL1},  {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, kR1},
    {SDL_CONTROLLER_BUTTON_LEFTSTICK, kL3},     {SDL_CONTROLLER_BUTTON_RIGHTSTICK, kR3},
    {SDL_CONTROLLER_BUTTON_BACK, kSelect},      {SDL_CONTROLLER_BUTTON_START, kStart},
    {SDL_CONTROLLER_BUTTON_DPAD_UP, kUp},       {SDL_CONTROLLER_BUTTON_DPAD_DOWN, kDown},
    {SDL_CONTROLLER_BUTTON_DPAD_LEFT, kLeft},   {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, kRight},
};

SDL_Window *g_window = nullptr;
#ifdef __APPLE__
SDL_MetalView g_metal_view = nullptr;
#endif
SDL_Renderer *g_renderer = nullptr;
SDL_Texture *g_texture = nullptr;
std::atomic<SDL_AudioDeviceID> g_audio{0};
ps2sound::SoundPipe *g_pipe = nullptr;  // the game's sound: pushed by the emulation thread, played (and stretched) by the device thread, host/stretch.hpp
// the keyboard drives the first controller port along with the first game controller, a second one is player 2
SDL_GameController *g_pads[2] = {};
// PS2_PAD_LOG=1 prints every change of what the two controller ports send to the game, and every rumble request
bool g_pad_log = false;
std::uint32_t g_tex_w = 0, g_tex_h = 0;
std::atomic<std::uint64_t> g_last{0};
std::atomic<int> g_menu_exit_code{0};
std::vector<std::uint32_t> g_pixels;
bool g_gpu_present = false;

// Where the window thread is in its own loop ("asking the system for events", "drawing") and since when. Always on: two stores per
// step. The Linux watchdog prints it when no frame comes, so a window thread that is stuck in one call names the call (docs/linux.md,
// "The window freeze").
std::atomic<const char *> g_window_stage{nullptr};
std::atomic<std::int64_t> g_window_stage_since_ns{0};
void window_stage(const char *name) {
    g_window_stage_since_ns.store(ps2::hitch::now_ns(), std::memory_order_relaxed);
    g_window_stage.store(name, std::memory_order_release);
}

// --- keyboard and mouse (host/keymap.cpp, docs/keys.md) ---
//
// Which key works which button comes from keys.ini (written with the defaults on the first start, read again when the window
// gets the focus back after the file changed). The arrow keys are the D-pad only: they used to push the left stick as well, and
// a menu that reads both moved two entries for one press.
keymap::Config g_keys = keymap::defaults();
std::string g_keys_path;
std::filesystem::file_time_type g_keys_time{};
int g_mouse_sum_x = 0, g_mouse_sum_y = 0;  // mouse counts since the last sample (only while the mouse pushes a stick)
Uint32 g_mouse_sample = 0;
double g_mouse_vx = 0.0, g_mouse_vy = 0.0;  // counts per millisecond, smoothed
Uint32 g_wheel_up_until = 0, g_wheel_down_until = 0;

// The picture look (F2): how the picture is enlarged and smoothed for the window (display only, the game and the saved pictures do not
// change). The choice sits in keys.ini ('look = ...'); PS2_LOOK=0..5 or a look word overrides it for a run and is not written.
int g_look = keymap::kDefaultLook;
bool g_look_forced = false;

// Clean default window title ("Shadow Hearts: Covenant"); optional live FPS/CPU/audio telemetry when g_title_perf is enabled.
std::string g_speed_title;
std::string g_game_title = "Shadow Hearts: Covenant";  // overridden by PS2_WINDOW_TITLE if set
bool g_title_perf = false;
std::string g_notice_text;
const char *const kStartNotice = "F1 = Menu";  // brief hint in titlebar for the first 30 s
Uint32 g_notice_until = 0;
// A short tone mixed into the game's sound says that a key worked, which the title cannot do in full screen. 0 none, else the kind of
// the message (1 saved, 2 loaded, 3 report written, 4 trouble, 5 achievement, 6-10 menu). PS2_NO_BEEP=1 turns it off.
std::atomic<int> g_beep_request{0};
bool g_beep_on = true;
ui_chimes::ChimeMixer g_ui_chimes;

// The quick menu (F1, the extra menu key of keys.ini (none by default), hold Select then press Start or the Guide button on a controller;
// host/quickmenu.cpp). While it is open the
// emulation thread waits at the end of its frame (on_vblank), so the game stands still and makes no sound, and the window thread keeps
// drawing the last picture with the panel over it. The game's controller ports get nothing while it is open, and after it a port gets
// nothing until its buttons are all let go (the Enter or Cross that chose "Resume" must not reach the game).
quickmenu::Menu g_menu;
std::atomic<bool> g_menu_hold{false};
std::string g_key_note;  // the keys page's message line: what the last change did
bool g_menu_redraw = false;  // show the picture again: the panel changed while the game sends none
quickmenu::Picture g_menu_picture;
SDL_Texture *g_menu_texture = nullptr;  // the panel for the SDL renderer (PS2_SDL_RENDERER=1)
int g_menu_texture_w = 0, g_menu_texture_h = 0;
Uint32 g_menu_opened_ticks = 0;
bool g_block_input[2] = {};
int g_stick_step[2] = {};  // the left stick moving the highlight: -1 up, 1 down, 0 near the middle
// The inner resolution (PS2_SCALE): the one of this run, and the one keys.ini holds for the next start (the menu changes that one).
int g_scale_now = 1, g_scale_next = 1;
bool g_scale_locked = false;  // PS2_SCALE was set before the start: keys.ini does not count
// The filter of upscaled 2D art (PS2_SHARP_2D: 0 soft, 1 sharp, 2 sharpest), the same way: this run's and keys.ini's for the next start.
int g_sharp_now = 0, g_sharp_next = 0;
bool g_sharp_locked = false;
bool g_sharp_3d_now = false, g_sharp_3d_next = false;
int g_preset_index = 0;  // 0 = Nocturne Turbo, 1 = Balanced 1080p, 2 = Authentic PS2, 3 = 4K Ultra, 4 = NFG Hardware (Beta)
// Graphics chip (PS2_GPU_ADAPTER), graphics API (PS2_GPU_BACKEND), and async GPU submit thread (PS2_GPU_SUBMIT_THREAD)
std::string g_gpu_now = "auto", g_gpu_next = "auto";
bool g_gpu_locked = false;
std::string g_gpu_api_now = "auto", g_gpu_api_next = "auto";
bool g_gpu_api_locked = false;
bool g_gpu_submit_on = true;
int g_perf_hud = 0;  // 0 = Off, 1 = Compact Pill, 2 = Full F3-style Debug Overlay
debug_hud::FrameTimeHistory g_debug_frame_hist;
double g_dbg_fps = 60.0;
double g_dbg_total_cpu_pct = 0.0;
double g_dbg_main_cpu_pct = 0.0;
double g_dbg_gpu_pct = 0.0;
double g_dbg_ram_mb = 0.0;
double g_dbg_audio_ms = 0.0;
std::uint64_t g_dbg_total_frames = 0;
std::atomic<double> g_dbg_wait_win_ms{0.0};
std::atomic<double> g_dbg_wait_snd_ms{0.0};
bool g_ring_hud = false;
bool g_strict_ring = false;
std::string g_hud_text;
std::atomic<bool> g_turbo_held{false};
std::atomic<bool> g_turbo_toggled{false};
std::atomic<bool> g_pad_turbo_held{false};
nocturne::hotkeys::HotkeyConfig g_hotkeys{};
std::atomic<int> g_turbo_speed{3};  // 2, 3, 4, or 0 = Max
std::atomic<bool> g_turbo_loads{false};
std::atomic<bool> g_low_latency{false};
std::atomic<bool> g_load_turbo_active{false};
std::atomic<bool> g_turbo_ring_pause{false};
std::atomic<bool> g_experimental_beta{false};
std::atomic<bool> g_ring_active{false};
nocturne::ring::Detector g_ring_detector;
nocturne::ring::DifferentialProbe g_ring_probe;
std::atomic<double> g_emu_cpu_ms{0.0};  // main emulation thread CPU time in ms (for single-core main thread % in the title bar)
// A short note drawn over the picture for a moment after the menu is closed ("Saved", "Loaded"): the menu asked for a quick save or load
bool g_note_wanted = false;  // a save or load was asked by the menu: the next message about it is shown over the picture
std::string g_note_text;  // not empty while the note is up
Uint32 g_note_until = 0;
bool g_overlay_on = false;  // g_menu_picture is laid over the game's picture (the menu, or the note)

// Live Graphics & FPS controls — Pure Stock 1x Baseline
int g_aspect_mode = 0;       // 0 = 4:3 (stock), 1 = 16:9, 2 = Stretch, 3 = Auto, 4 = 16:10, 5 = 21:9, 6 = 32:9
bool g_true_widescreen = false; // Hor+ dynamic 3D camera projection & frustum expansion (opt-in)
bool g_fmv_keep_43 = false;     // [BETA] Keep FMVs 4:3 while gameplay is widescreen (forced OFF when Beta OFF)
bool g_arachnophobia = false;   // [BETA] Blur spider enemies into a blob (forced OFF when Beta OFF)
bool g_foliage_sway = false;    // [BETA] Slow breeze in listed leaf textures (forced OFF when Beta OFF)

void apply_foliage_sway() {
#ifdef PS2_GPU
    ps2::gs::gpu::set_foliage_sway(g_foliage_sway);
#endif
}

void apply_arachnophobia() {
#ifdef PS2_GPU
    ps2::gs::gpu::set_arachnophobia(g_arachnophobia);
#endif
}
int g_fmv_upscale = 0;          // [BETA] 0 = Off, 1 = Standard, 2 = Strong, 3 = Cinema (2-Pass Deblock)
int g_fmv_deblock = 50;         // [BETA] 0..100 MPEG-2 8x8 macroblock deblock strength
int g_fmv_sharpness = 50;       // [BETA] 0..100 clamped zero-halo RCAS edge sharpening
int g_fmv_split_pos = 0;        // [BETA] Session-only split curtain % (0 = Off, 5..95 = Left: Native | Right: Enhanced)
int g_fmv_upscale_env = -1;     // Optional PS2_FMV_UPSCALE runtime override (0..3; never written to keys.ini)
std::atomic<bool> g_gameplay_60fps{false};  // [BETA] 60 FPS gameplay mode (From the New World live; FMV-safe)
bool g_gameplay_60fps_was_on = false;       // Tracks whether SH3 frame divisor was modified so toggling OFF restores 2 (30 FPS)
bool g_force_bilinear_3d = true;  // Force bilinear filtering on 3D triangles (default ON)
bool g_ssaa_downsample = false;   // [BETA] Lanczos-2 SSAA super-res downsample (forced OFF when Beta OFF)
bool g_nfg_hwgs = false;          // [BETA] Standalone NFG-HWGS hardware PS2 GS rasterizer takeover (next start)
int g_nfg_hwgs_msaa = 1;          // [BETA] NFG-HWGS MSAA sample count: 1, 2 or 4 (next start)
int g_rtx_dlss = 0;               // [BETA] 0=Off, 1=DLAA, 2=Quality, 3=Balanced, 4=Performance, 5=UltraPerformance
int g_rtx_nis_sharpen = 0;        // [BETA] 0..100 Streamline NIS sharpen-only after DLSS
int g_rtx_reflex = 0;             // [BETA] 0=Off, 1=On, 2=On+Boost
bool g_rtx_frame_gen = false;     // [BETA] DLSS Frame Generation (RTX 40+, runtime gated)
bool g_rtx_rt_shadows = false;    // [BETA] DXR 1.1 inline RayQuery shadows
bool g_rtx_rt_reflections = false;// [BETA] DXR 1.1 inline RayQuery reflections
bool g_rtx_dlss_rr = false;       // [BETA] Streamline DLSS Ray Reconstruction (sl.dlss_d)
int g_rtx_dlss_env = -1;          // Optional PS2_RTX_DLSS runtime override (never written to keys.ini)
int g_rtx_rt_shadows_env = -1;    // Optional PS2_RTX_RT_SHADOWS runtime override
int g_rtx_rt_reflections_env = -1;// Optional PS2_RTX_RT_REFLECTIONS runtime override
int g_rtx_dlss_rr_env = -1;       // Optional PS2_RTX_DLSS_RR runtime override
std::string g_dc_badge;           // Non-empty when Covenant Director's Cut upgrade is detected
int g_hud_anchor_mode = 0;   // 0 = Off (stock), 1 = Ultrawide Only (21:9/32:9), 2 = All Widescreen (16:10+)
int g_anisotropy = 16;       // 1, 4, 8, 16 (default 16x for crisp 3D textures)
int g_fsr_upscale = 0;       // 0 = Off, 1 = Quality, 2 = Ultra
int g_cas_sharpen = 0;       // 0..100
int g_aa_mode = 0;           // 0 = Off, 1 = FXAA-Fast, 2 = FXAA-Quality
int g_lod_bias = 0;          // -20..+20 (tenths, 0 = 0.0 stock)
int g_color_temp = 0;        // -50..+50
int g_film_grain = 0;        // 0..100
int g_crt_mask = 0;          // 0 = Off, 1 = Aperture, 2 = Shadow Mask
int g_brightness = 0;        // -50..50
int g_contrast = 100;        // 50..150
int g_saturation = 100;      // 0..200
int g_gamma = 100;           // 50..200
int g_scanlines = 0;         // 0..100
bool g_deinterlace = true;
// Wave D: F1 / F4 Photo Mode (Free-Cam)
bool g_photo_mode = false;
// Wave E: Worldwide Native Turn-Authority Party-Split Co-op
coop::LaunchConfig g_coop_launch;
std::string g_coop_game_dir;
coop::CoopSession g_coop;
coop::CoopOverlayState g_coop_overlay;
std::atomic<bool> g_coop_emu_req{false};
std::atomic<bool> g_coop_emu_ack{false};
std::atomic<bool> g_emu_threaded{false};
std::atomic<int> g_coop_quickload_sync_frames{0};
std::mutex g_mod_mutex;
mod_engine::Engine g_mod_engine;
bool g_mod_engine_boot_done = false;
cheat_engine::Engine g_cheat_engine;
bool g_cheat_engine_boot_done = false;
bool g_mod_dev_inspector_open = false;
std::atomic<bool> g_mods_active{false};
std::atomic<std::uint32_t> g_mod_keys_mask{0};
std::atomic<std::uint32_t> g_mod_pad_mask{0};
std::vector<mod_engine::InstalledMod> g_installed_mods;
std::vector<std::string> g_mod_toast_pending;
std::atomic<bool> g_mod_toast_has_pending{false};

struct ScopedCoopEmuPause {
    bool active = false;
    bool ok = true;
    ScopedCoopEmuPause() {
        if (!g_emu_threaded.load(std::memory_order_acquire)) return;
        g_coop_emu_req.store(true, std::memory_order_release);
        active = true;
        ok = false;
        for (int i = 0; i < 750; ++i) {
            if (g_coop_emu_ack.load(std::memory_order_acquire)) {
                ok = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (!ok) {
            std::fprintf(stderr, "[coop] warning: timed out waiting for emulation thread to pause\n");
        }
    }
    bool paused() const { return ok; }
    ~ScopedCoopEmuPause() {
        if (active) g_coop_emu_req.store(false, std::memory_order_release);
    }
};
bool g_photo_frozen = true;
bool g_photo_hide_hud = true;
bool g_photo_show_bar = true;
float g_photo_pan_x = 0.0f;
float g_photo_pan_y = 0.0f;
float g_photo_zoom = 1.0f;
float g_photo_roll_deg = 0.0f;
bool g_photo_drag_l = false;
bool g_photo_drag_r = false;
std::atomic<bool> g_photo_step_once{false};
std::atomic<bool> g_win_minimized{false};
std::atomic<bool> g_win_focused{true};
std::atomic<bool> g_power_save{true};
int g_toast_theme = 0;
std::string g_present_mode = "mailbox";
// Phase 2: Depth-aware lighting & post-processing, GPU tile binning, & Save State Slots (0-9)
int g_ssao = 0;
int g_bloom = 0;
int g_ssgi = 0;
bool g_filmic = false;
int g_vignette = 0;
bool g_gpu_binning_on = true;
bool g_adaptive_scale = false;
int g_adaptive_high_count = 0, g_adaptive_low_count = 0;
bool g_hd_textures_on = false;
bool g_hd_fmv_on = false;
bool g_tex_dump_on = false;
bool g_fmv_dump_on = false;
bool g_fmv_layer_active = false;
int g_save_slot = 0;
bool g_fast_disc = true;
bool g_slot_picker_on_quickkey = false;
std::atomic<bool> g_autosave_on{true};
std::atomic<bool> g_autosave_trigger{false};
std::atomic<std::uint32_t> g_autosave_reset_gen{0};
int g_cached_thumb_slot = -1;
std::vector<std::uint32_t> g_cached_thumb_rgba;
int g_cached_thumb_w = 0, g_cached_thumb_h = 0;

// Live Audio controls
int g_master_vol = 100;
bool g_volume_boost = false;    // Allow Master Volume up to 200% (with soft-limiter)
bool g_muted = false;
std::string g_audio_device;  // empty = System Default
bool g_audio_stretch = true;
std::atomic<int> g_chime_vol{100};
int g_bgm_vol = 100;
int g_sfx_vol = 100;

// Achievement tracker & top-right animated toast
std::mutex g_ach_mutex;
#if defined(PS2_GAME_SH1)
achievements::Manager g_achievements(achievements::CatalogGame::ShadowHearts1);
#elif defined(PS2_GAME_SH3)
achievements::Manager g_achievements(achievements::CatalogGame::FromTheNewWorld);
#else
achievements::Manager g_achievements(achievements::CatalogGame::Covenant);
#endif
// RetroAchievements (casual only, [BETA]): fills g_achievements from RA's set. Created, used and destroyed only on the
// emulation thread (poll_achievements_emulation); the UI thread reads g_achievements under g_ach_mutex.
std::unique_ptr<nocturne::ra::EngineLink> g_ra;
int g_ra_disc = -1;
achievements::ToastPicture g_toast_picture;
SDL_Texture *g_toast_texture = nullptr;
int g_toast_texture_w = 0, g_toast_texture_h = 0;

std::mutex g_emu_notice_mutex;
std::vector<std::string> g_emu_notice_queue;
std::atomic<bool> g_ring_reset_pending{false};
std::atomic<bool> g_mod_reload_pending{false};

void set_notice(const std::string &text);
void enter_photo_mode(const char *why);
void exit_photo_mode(const char *why);
void take_manual_screenshot();

// [BETA] Stutter Log (host/stutter_log.hpp); defined next to FrameLog.
std::atomic<bool> g_stutter_recording{false};
bool stutter_start();
std::filesystem::path stutter_stop();

void queue_emu_notice(std::string text) {
    std::lock_guard<std::mutex> lk(g_emu_notice_mutex);
    if (g_emu_notice_queue.size() < 8) g_emu_notice_queue.push_back(std::move(text));
}

void apply_video_params(bool skip_present = false) {
    const bool beta_on = g_experimental_beta.load(std::memory_order_relaxed);
    ps2::VideoParams vp;
    vp.brightness = static_cast<float>(g_brightness) / 100.0f;
    vp.contrast = static_cast<float>(g_contrast) / 100.0f;
    vp.saturation = static_cast<float>(g_saturation) / 100.0f;
    vp.gamma = static_cast<float>(g_gamma) / 100.0f;
    vp.scanlines = beta_on ? (static_cast<float>(g_scanlines) / 100.0f) : 0.0f;
    vp.aspect_mode = g_aspect_mode;
    if (g_window) {
        int ww = 0, wh = 0;
        SDL_GetWindowSizeInPixels(g_window, &ww, &wh);
        if (ww > 0 && wh > 0) vp.window_aspect = static_cast<float>(ww) / static_cast<float>(wh);
    }
    vp.true_widescreen = g_true_widescreen;
    vp.fmv_keep_43 = beta_on && g_fmv_keep_43;
    vp.fmv_upscale = (g_fmv_upscale_env >= 0) ? g_fmv_upscale_env : (beta_on ? std::clamp(g_fmv_upscale, 0, 3) : 0);
    vp.fmv_deblock = std::clamp(g_fmv_deblock, 0, 100);
    vp.fmv_sharpness = std::clamp(g_fmv_sharpness, 0, 100);
    vp.fmv_split_pos = (vp.fmv_upscale > 0 && g_fmv_split_pos > 0) ? std::clamp(g_fmv_split_pos, 5, 95) : 0;
    vp.hud_anchor_mode = g_hud_anchor_mode;
    vp.deinterlace = g_deinterlace;
    vp.ssao = beta_on ? (static_cast<float>(g_ssao) / 100.0f) : 0.0f;
    vp.bloom = static_cast<float>(g_bloom) / 100.0f;
    vp.ssgi = beta_on ? (static_cast<float>(g_ssgi) / 100.0f) : 0.0f;
    vp.filmic = beta_on && g_filmic;
    vp.vignette = static_cast<float>(g_vignette) / 100.0f;
    vp.anisotropic_filtering = g_anisotropy;
    vp.force_bilinear_3d = g_force_bilinear_3d;
    vp.ssaa_downsample = beta_on && g_ssaa_downsample;
    vp.fsr_upscale = g_fsr_upscale;
    vp.cas_sharpen = static_cast<float>(g_cas_sharpen) / 100.0f;
    vp.aa_mode = g_aa_mode;
    vp.color_temp = static_cast<float>(g_color_temp) / 50.0f;
    vp.film_grain = beta_on ? (static_cast<float>(g_film_grain) / 100.0f) : 0.0f;
    vp.crt_mask = beta_on ? g_crt_mask : 0;
    vp.lod_bias = static_cast<float>(g_lod_bias) * 0.1f;
    vp.skip_present = skip_present;
    vp.photo_mode = g_photo_mode;
    vp.photo_hide_hud = g_photo_mode && g_photo_hide_hud;
    vp.photo_pan_x = g_photo_pan_x;
    vp.photo_pan_y = g_photo_pan_y;
    vp.photo_zoom = g_photo_zoom;
    vp.photo_roll_deg = g_photo_roll_deg;
    ps2::set_video_params(vp);
}

void apply_audio_settings() {
    if (g_pipe) {
        g_pipe->set_volume(static_cast<float>(g_master_vol) / 100.0f);
        g_pipe->set_muted(g_muted);
        g_pipe->set_stretch_enabled(g_audio_stretch);
    }
    ps2::set_audio_channel_gains(static_cast<float>(g_bgm_vol) / 100.0f, static_cast<float>(g_sfx_vol) / 100.0f);
}

bool reopen_audio_device(const std::string &device_name);
double audio_seconds();
double queued_ms();
void audio_callback(void *, Uint8 *stream, int length);
void queue_audio(const std::int16_t *samples, std::size_t frames);
void menu_paint(bool show_again = true);

bool turbo_active_now() {
    if (!g_experimental_beta.load(std::memory_order_relaxed)) return false;
    return nocturne::ring::effective_turbo(
        g_turbo_toggled.load(std::memory_order_relaxed),
        g_turbo_held.load(std::memory_order_relaxed) || g_pad_turbo_held.load(std::memory_order_relaxed),
        g_turbo_ring_pause.load(std::memory_order_relaxed),
        g_ring_active.load(std::memory_order_relaxed),
        ps2::fmv_active(),
        g_coop.active());
}

bool turbo_paused_for_ring_now() {
    if (!g_experimental_beta.load(std::memory_order_relaxed)) return false;
    return nocturne::ring::turbo_paused_for_ring(
        g_turbo_toggled.load(std::memory_order_relaxed),
        g_turbo_held.load(std::memory_order_relaxed) || g_pad_turbo_held.load(std::memory_order_relaxed),
        g_turbo_ring_pause.load(std::memory_order_relaxed),
        g_ring_active.load(std::memory_order_relaxed),
        ps2::fmv_active(),
        g_coop.active());
}

const char *default_game_title() {
    return nocturne::active_ps2_game_title();
}

void refresh_title() {
    if (!g_window) return;
    std::string title = g_game_title.empty() ? std::string(default_game_title()) : g_game_title;
    if (g_title_perf && !g_speed_title.empty()) title += "   |   " + g_speed_title;
    if (!g_notice_text.empty()) title = g_notice_text + "   |   " + title;
    SDL_SetWindowTitle(g_window, title.c_str());
}

bool create_renderer() {
    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED);
    if (!g_renderer) g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    if (!g_renderer) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    return true;
}

#ifdef __APPLE__
void destroy_metal_view() {
    if (!g_metal_view) return;
    SDL_Metal_DestroyView(g_metal_view);
    g_metal_view = nullptr;
}
#endif

bool attach_gpu() {
    if (std::getenv("PS2_SDL_RENDERER")) return false;
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(g_window, &info)) return false;
    ps2::WindowTarget target;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g_window, &w, &h);
    target.width = static_cast<std::uint32_t>(w);
    target.height = static_cast<std::uint32_t>(h);
    switch (info.subsystem) {
#if defined(__APPLE__) && defined(SDL_VIDEO_DRIVER_COCOA)
    case SDL_SYSWM_COCOA:
        g_metal_view = SDL_Metal_CreateView(g_window);
        if (!g_metal_view) return false;
        target.kind = ps2::WindowTarget::Metal;
        target.surface = SDL_Metal_GetLayer(g_metal_view);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_X11)
    case SDL_SYSWM_X11:
        target.kind = ps2::WindowTarget::X11;
        target.display = info.info.x11.display;
        target.window = static_cast<std::uint64_t>(info.info.x11.window);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WAYLAND)
    case SDL_SYSWM_WAYLAND:
        target.kind = ps2::WindowTarget::Wayland;
        target.display = info.info.wl.display;
        target.surface = info.info.wl.surface;
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WINDOWS)
    case SDL_SYSWM_WINDOWS: {
        target.kind = ps2::WindowTarget::Win32;
        target.display = info.info.win.hinstance;
        target.surface = info.info.win.window;
        const bool want_rtx = nfg::ps2_rtx::compiled_with_rtx() &&
                              (g_rtx_dlss > 0 || g_rtx_reflex > 0 || g_rtx_frame_gen ||
                               g_rtx_rt_shadows || g_rtx_rt_reflections || g_rtx_dlss_rr ||
                               std::getenv("NFG_RTX_HEADLESS") != nullptr ||
                               std::getenv("NOCTURNE_RTX_HEADLESS") != nullptr);
        if (want_rtx) {
            nfg::ps2_rtx::Settings rs{};
            rs.dlss_mode = g_rtx_dlss;
            rs.nis_sharpen = g_rtx_nis_sharpen;
            rs.reflex_mode = g_rtx_reflex;
            rs.frame_gen = g_rtx_frame_gen;
            rs.rt_shadows = g_rtx_rt_shadows;
            rs.rt_reflections = g_rtx_rt_reflections;
            rs.dlss_rr = g_rtx_dlss_rr;
            rs.vsync = (g_present_mode == "Fifo");
            if (nfg::ps2_rtx::init(info.info.win.window, target.width, target.height, rs)) {
                return true;
            }
        }
        break;
    }
#endif
    default: return false;
    }
    const bool attached = ps2::attach_window(target);
#ifdef __APPLE__
    if (!attached) destroy_metal_view();
#endif
    return attached;
}

// A controller's stick, stretched from the pad's round gate to the console's square one (host/stick_map.hpp). When the physical
// stick is tilted outside its resting centre, both axes are taken together as a 2D vector; otherwise an axis the keyboard or mouse
// already pushed (not 0x80) is left alone.
void stick(SDL_GameController *pad, SDL_GameControllerAxis ax, SDL_GameControllerAxis ay, std::uint8_t &x, std::uint8_t &y) {
    std::uint8_t px, py;
    stick_map::to_bytes(SDL_GameControllerGetAxis(pad, ax), SDL_GameControllerGetAxis(pad, ay), px, py);
    if (std::abs(static_cast<int>(px) - 0x80) > 16 || std::abs(static_cast<int>(py) - 0x80) > 16) {
        x = px;
        y = py;
    } else {
        if (x == 0x80) x = px;
        if (y == 0x80) y = py;
    }
}

void rumble(int port) {
    static double last_strong[2] = {};
    static bool last_weak[2] = {};
    static Uint32 sent[2] = {};
    SDL_GameController *pad = g_pads[port];
    if (!pad) return;
    const std::uint16_t motors = ps2::pad_rumble(port);
    const double strong = (motors >> 8) < 16 ? 0.0 : std::sqrt((motors >> 8) / 255.0);
    const bool weak = motors & 1u;
    const Uint32 now = SDL_GetTicks();
    if (std::fabs(strong - last_strong[port]) <= 0.08 && weak == last_weak[port] && (!(strong > 0.0 || weak) || now - sent[port] < 100)) return;
    if (g_pad_log && (strong != last_strong[port] || weak != last_weak[port]))
        std::fprintf(stderr, "[pad] frame %llu port %d rumble: large motor %u, small motor %s\n", static_cast<unsigned long long>(ps2::frames_run()), port + 1,
                     motors >> 8, weak ? "on" : "off");
    last_strong[port] = strong;
    last_weak[port] = weak;
    sent[port] = now;
    SDL_GameControllerRumble(pad, static_cast<Uint16>(strong * 65535.0), weak ? 0xFFFF : 0, strong > 0.0 || weak ? 200 : 0);
}

const char *pad_kind(SDL_GameController *pad) {
    switch (SDL_GameControllerGetType(pad)) {
    case SDL_CONTROLLER_TYPE_XBOX360: return "Xbox 360";
    case SDL_CONTROLLER_TYPE_XBOXONE: return "Xbox One/Series";
    case SDL_CONTROLLER_TYPE_PS3: return "DualShock 3";
    case SDL_CONTROLLER_TYPE_PS4: return "DualShock 4";
    case SDL_CONTROLLER_TYPE_PS5: return "DualSense";
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: return "Switch Pro";
    case SDL_CONTROLLER_TYPE_VIRTUAL: return "virtual";
    default: return "generic";
    }
}

const char *or_unknown(const char *name) { return name ? name : "a controller"; }

// a new controller takes the first free port, the second one plugs in player 2
void open_pad(int device) {
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device);
    for (SDL_GameController *pad : g_pads)
        if (pad && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) == id) return;
    for (int port = 0; port < 2; ++port)
        if (!g_pads[port]) {
            g_pads[port] = SDL_GameControllerOpen(device);
            if (g_pads[port]) std::fprintf(stderr, "[pad] %s (%s) in port %d\n", or_unknown(SDL_GameControllerName(g_pads[port])), pad_kind(g_pads[port]), port + 1);
            else std::fprintf(stderr, "[pad] cannot open controller %d: %s\n", device, SDL_GetError());
            return;
        }
    std::fprintf(stderr, "[pad] %s is not used: both ports have a controller\n", or_unknown(SDL_GameControllerNameForIndex(device)));
}

void close_pad(SDL_JoystickID id) {
    for (int port = 0; port < 2; ++port) {
        SDL_GameController *&pad = g_pads[port];
        if (!pad || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) != id) continue;
        std::fprintf(stderr, "[pad] %s unplugged from port %d\n", or_unknown(SDL_GameControllerName(pad)), port + 1);
        SDL_GameControllerClose(pad);
        pad = nullptr;
    }
}

// --- PS2_PAD_SCRIPT: virtual controllers, to test without hardware ---
//
// PS2_PAD_SCRIPT=<file> plugs in virtual game controllers (SDL's virtual joysticks, which go through the same game controller
// code as a real pad) and plays a sequence on them, one step per line, at a video frame of the game:
//   <frame> plug <n>                          plugs in virtual controller n (0 to 3)
//   <frame> unplug <n>                        pulls it out again
//   <frame> button <n> <name> <frames>        holds a button: a b x y back guide start leftstick rightstick leftshoulder
//                                             rightshoulder dpup dpdown dpleft dpright
//   <frame> axis <n> <name> <value> <frames>  holds a stick or a trigger: leftx lefty rightx righty from -32768 to 32767 (0 is
//                                             the middle, negative is left or up), lefttrigger righttrigger from 0 to 32767
// Lines starting with # are comments. Controller input then counts while the window is in the background too, so a test
// does not depend on which window has the focus.
// Virtual controller script playback lives in host/window_pad_script.{hpp,cpp}.

// --- the key file and the key card ---

void apply_mouse_mode() {
    // a mouse that pushes a stick needs the pointer locked in the window, else it runs into the window's edge
    const bool want = g_window && g_keys.mouse_stick != 0 && !g_menu.is_open() && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
    if ((SDL_GetRelativeMouseMode() == SDL_TRUE) != want) SDL_SetRelativeMouseMode(want ? SDL_TRUE : SDL_FALSE);
    g_mouse_sum_x = g_mouse_sum_y = 0;
    g_mouse_vx = g_mouse_vy = 0.0;
}

void remember_keys_time() {
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (!error) g_keys_time = t;
}

// Reads keys.ini; writes it with the defaults when it is missing. A line that cannot be read is logged and ignored.
void load_keys() {
    std::string text;
    bool have = false;
    if (std::FILE *f = ps2::os::open(g_keys_path, "rb")) {
        char buffer[4096];
        std::size_t n;
        while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, n);
        std::fclose(f);
        have = true;
    } else if (std::FILE *out = ps2::os::open(g_keys_path, "w")) {
        const std::string defaults = keymap::default_file_text();
        std::fwrite(defaults.data(), 1, defaults.size(), out);
        std::fclose(out);
        std::fprintf(stderr, "[keys] wrote %s with the default keys\n", g_keys_path.c_str());
    } else {
        std::fprintf(stderr, "[keys] cannot write %s: the default keys are used and cannot be changed\n", g_keys_path.c_str());
    }
    keymap::Config config = keymap::defaults();
    std::vector<std::string> problems;
    if (have) keymap::parse(text, config, problems);
    g_hotkeys = nocturne::hotkeys::HotkeyConfig{};
    if (have) nocturne::hotkeys::parse_ini_text(text, g_hotkeys);
    for (const std::string &p : problems) std::fprintf(stderr, "[keys] %s, %s\n", g_keys_path.c_str(), p.c_str());
    g_keys = config;
    g_menu.set_saved_position(config.menu_pos_x, config.menu_pos_y);
    if (!g_look_forced && config.look >= 0) g_look = config.look;
    g_keys.look = g_look;
    ps2::set_video_options(static_cast<std::uint32_t>(g_look));
    // Hydrate live graphics, FPS, toast, and audio settings from keys.ini
    g_aspect_mode = config.aspect_explicit ? std::clamp(config.aspect, 0, 6) : (ps2::g_options.widescreen ? 1 : 0);
    g_hud_anchor_mode = std::clamp(config.hud_anchor, 0, 2);
    g_anisotropy = (config.anisotropy == 1 || config.anisotropy == 4 || config.anisotropy == 8 || config.anisotropy == 16) ? config.anisotropy : 16;
    g_fsr_upscale = std::clamp(config.fsr_upscale, 0, 2);
    g_cas_sharpen = std::clamp(config.cas_sharpen, 0, 100);
    g_aa_mode = std::clamp(config.aa_mode, 0, 2);
    g_lod_bias = std::clamp(config.lod_bias, -20, 20);
    g_color_temp = std::clamp(config.color_temp, -50, 50);
    const bool beta_on = (config.experimental_beta != 0);
    g_experimental_beta.store(beta_on, std::memory_order_relaxed);
    nocturne::prompts::configure(config.button_icons, beta_on);
    nocturne::prompts::set_bindings(g_hotkeys);
    if (!beta_on) g_turbo_toggled.store(false, std::memory_order_relaxed);
    g_film_grain = beta_on ? std::clamp(config.film_grain, 0, 100) : 0;
    g_crt_mask = beta_on ? std::clamp(config.crt_mask, 0, 2) : 0;
    g_title_perf = config.title_perf != 0;
    g_perf_hud = debug_hud::clamp_mode(config.perf_hud);
    g_ring_hud = config.ring_hud != 0;
    g_strict_ring = config.strict_ring_challenge != 0;
    g_turbo_speed.store((config.turbo_speed == 0 || config.turbo_speed == 15 || config.turbo_speed == 2 || config.turbo_speed == 3 || config.turbo_speed == 4) ? config.turbo_speed : 3, std::memory_order_relaxed);
    const bool prev_low_lat = g_low_latency.load(std::memory_order_relaxed);
    const bool new_low_lat = beta_on && (config.low_latency != 0);
    g_turbo_loads.store(beta_on && (config.turbo_loads != 0), std::memory_order_relaxed);
    g_low_latency.store(new_low_lat, std::memory_order_relaxed);
    g_turbo_ring_pause.store(beta_on && (config.turbo_ring_pause != 0), std::memory_order_relaxed);
#ifdef PS2_GPU
    if (g_gpu_present) ps2::gs::gpu::set_low_latency(new_low_lat);
#endif
    if (g_audio.load(std::memory_order_acquire) != 0 && new_low_lat != prev_low_lat) {
        reopen_audio_device(config.audio_device);
    }
    g_brightness = std::clamp(config.brightness, -50, 50);
    g_contrast = std::clamp(config.contrast, 50, 150);
    g_saturation = std::clamp(config.saturation, 0, 200);
    g_gamma = std::clamp(config.gamma, 50, 200);
    g_scanlines = beta_on ? std::clamp(config.scanlines, 0, 100) : 0;
    g_deinterlace = config.deinterlace != 0;
    g_toast_theme = std::clamp(config.toast_theme, 0, static_cast<int>(achievements::ToastTheme::Count) - 1);
    if (!config.present_mode.empty()) {
        g_present_mode = config.present_mode;
#ifdef PS2_GPU
        if (g_gpu_present) ps2::gs::gpu::set_present_mode(g_present_mode);
#endif
    }
    g_volume_boost = (config.volume_boost != 0);
    g_master_vol = std::clamp(config.master_volume, 0, g_volume_boost ? 200 : 100);
    g_muted = config.mute != 0;
    const std::string prev_audio_device = g_audio_device;
    g_audio_device = config.audio_device;
    if (g_audio.load(std::memory_order_acquire) != 0 && g_audio_device != prev_audio_device) {
        reopen_audio_device(g_audio_device);
    }
    if (config.audio_stretch >= 0) g_audio_stretch = config.audio_stretch != 0;
    g_chime_vol.store(std::clamp(config.chime_volume, 0, 100), std::memory_order_relaxed);
    g_bgm_vol = std::clamp(config.bgm_volume, 0, 100);
    g_sfx_vol = std::clamp(config.sfx_volume, 0, 100);
    g_save_slot = (ps2::g_options.initial_save_slot >= 0) ? std::clamp(ps2::g_options.initial_save_slot, 0, 9) : std::clamp(config.save_slot, 0, 9);
    ps2::quick_set_active_slot(g_save_slot);
    g_fast_disc = config.fast_disc != 0;
    if (const std::string env_fd = ps2::os::env("PS2_FAST_DISC"); !env_fd.empty())
        g_fast_disc = (env_fd != "0" && env_fd != "off" && env_fd != "false");
    ps2::disc::set_fast_loading(g_fast_disc);
    g_slot_picker_on_quickkey = config.slot_picker_on_quickkey != 0;
    g_true_widescreen = config.true_widescreen != 0;
    g_fmv_keep_43 = beta_on && (config.fmv_keep_43 != 0);
    g_arachnophobia = beta_on && (config.arachnophobia != 0);
    apply_arachnophobia();
    g_foliage_sway = beta_on && (config.foliage_sway != 0);
    apply_foliage_sway();
    g_fmv_upscale = beta_on ? std::clamp(config.fmv_upscale, 0, 3) : 0;
    g_fmv_deblock = std::clamp(config.fmv_deblock, 0, 100);
    g_fmv_sharpness = std::clamp(config.fmv_sharpness, 0, 100);
    if (const std::string env_fmv = ps2::os::env("PS2_FMV_UPSCALE"); !env_fmv.empty()) {
        if (env_fmv == "3" || env_fmv == "cinema" || env_fmv == "2pass") g_fmv_upscale_env = 3;
        else if (env_fmv == "2" || env_fmv == "strong" || env_fmv == "high") g_fmv_upscale_env = 2;
        else if (env_fmv == "1" || env_fmv == "standard" || env_fmv == "on") g_fmv_upscale_env = 1;
        else g_fmv_upscale_env = 0;
    }
    if (const std::string env_split = ps2::os::env("PS2_FMV_SPLIT"); !env_split.empty()) {
        if (env_split == "1" || env_split == "on" || env_split == "true") {
            g_fmv_split_pos = 50;
        } else {
            const int pct = std::atoi(env_split.c_str());
            if (pct >= 5 && pct <= 95) g_fmv_split_pos = pct;
        }
    }
    g_gameplay_60fps.store(beta_on && (config.gameplay_60fps != 0), std::memory_order_relaxed);
    g_force_bilinear_3d = (config.force_bilinear_3d != 0);
    g_ssaa_downsample = beta_on && (config.ssaa_downsample != 0);
    g_nfg_hwgs = beta_on && (config.nfg_hwgs != 0);
    g_nfg_hwgs_msaa = (config.nfg_hwgs_msaa == 4 || config.nfg_hwgs_msaa == 2) ? config.nfg_hwgs_msaa : 1;
    if (const std::string env_dlss = ps2::os::env("PS2_RTX_DLSS"); !env_dlss.empty()) {
        std::string lv = env_dlss;
        for (char &ch : lv) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (lv == "dlaa" || lv == "1") g_rtx_dlss_env = 1;
        else if (lv == "quality" || lv == "2") g_rtx_dlss_env = 2;
        else if (lv == "balanced" || lv == "3") g_rtx_dlss_env = 3;
        else if (lv == "performance" || lv == "perf" || lv == "4") g_rtx_dlss_env = 4;
        else if (lv == "ultraperformance" || lv == "ultra" || lv == "5") g_rtx_dlss_env = 5;
        else if (lv == "off" || lv == "0") g_rtx_dlss_env = 0;
        else g_rtx_dlss_env = 2;
    }
    auto parse_rtx_bool_env = [](const char *name) -> int {
        const std::string ev = ps2::os::env(name);
        if (ev.empty()) return -1;
        return (ev == "1" || ev == "on" || ev == "ON" || ev == "true" || ev == "TRUE") ? 1 : 0;
    };
    g_rtx_rt_shadows_env = parse_rtx_bool_env("PS2_RTX_RT_SHADOWS");
    g_rtx_rt_reflections_env = parse_rtx_bool_env("PS2_RTX_RT_REFLECTIONS");
    g_rtx_dlss_rr_env = parse_rtx_bool_env("PS2_RTX_DLSS_RR");
    g_rtx_dlss = (g_rtx_dlss_env >= 0) ? g_rtx_dlss_env : (beta_on ? std::clamp(config.rtx_dlss, 0, 5) : 0);
    g_rtx_nis_sharpen = (beta_on || g_rtx_dlss_env > 0) ? std::clamp(config.rtx_nis_sharpen, 0, 100) : 0;
    g_rtx_reflex = beta_on ? std::clamp(config.rtx_reflex, 0, 2) : 0;
    g_rtx_frame_gen = beta_on && (config.rtx_frame_gen != 0);
    g_rtx_rt_shadows = (g_rtx_rt_shadows_env >= 0) ? (g_rtx_rt_shadows_env != 0) : (beta_on && config.rtx_rt_shadows != 0);
    g_rtx_rt_reflections = (g_rtx_rt_reflections_env >= 0) ? (g_rtx_rt_reflections_env != 0) : (beta_on && config.rtx_rt_reflections != 0);
    g_rtx_dlss_rr = (g_rtx_dlss_rr_env >= 0) ? (g_rtx_dlss_rr_env != 0) : (beta_on && config.rtx_dlss_rr != 0);
    if (g_rtx_dlss > 0) {
        g_nfg_hwgs_msaa = 1;
    }
    g_autosave_on.store(config.autosave != 0, std::memory_order_relaxed);
    g_ssao = beta_on ? std::clamp(config.ssao, 0, 100) : 0;
    g_bloom = std::clamp(config.bloom, 0, 100);
    g_ssgi = beta_on ? std::clamp(config.ssgi, 0, 100) : 0;
    g_filmic = beta_on && (config.filmic != 0);
    g_vignette = std::clamp(config.vignette, 0, 100);
    g_adaptive_scale = config.adaptive_scale != 0;
    g_power_save.store(config.power_save != 0, std::memory_order_relaxed);
    g_hd_textures_on = beta_on && (config.hd_textures != 0);
    g_hd_fmv_on = beta_on && (config.hd_fmv != 0);
    g_tex_dump_on = beta_on && (config.tex_dump != 0);
    g_fmv_dump_on = beta_on && (config.fmv_dump != 0);
    {
        // Resolve mods/ and dumps/ inside the active per-game directory first (games/<slug>/),
        // falling back to the executable directory or working directory.
        std::filesystem::path base_root;
        if (!ps2::g_options.game_dir.empty()) {
            base_root = ps2::os::path(ps2::g_options.game_dir);
        } else if (char *bp = SDL_GetBasePath()) {
            base_root = ps2::os::path(bp);
            SDL_free(bp);
        } else {
            base_root = std::filesystem::current_path();
        }
        std::vector<std::string> pack_order;
        std::size_t pos = 0;
        while (pos < config.texture_packs.size()) {
            const std::size_t comma = config.texture_packs.find(',', pos);
            std::string tok = (comma == std::string::npos) ? config.texture_packs.substr(pos) : config.texture_packs.substr(pos, comma - pos);
            while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.front()))) tok.erase(tok.begin());
            while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.back()))) tok.pop_back();
            if (!tok.empty()) pack_order.push_back(std::move(tok));
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
#ifdef PS2_GPU
        ps2::gs::gpu::configure_tex_packs(ps2::os::utf8(base_root / "mods" / "textures"),
                                          ps2::os::utf8(base_root / "dumps" / "textures"),
                                          pack_order, g_hd_textures_on, g_tex_dump_on);
#endif
        fmvplayer::configure(base_root / "mods" / "fmv", g_hd_fmv_on);
        const std::string fmv_dump_dir = ps2::os::utf8(base_root / "dumps" / "fmv");
        ps2::set_fmv_dump_enabled(g_fmv_dump_on, fmv_dump_dir.c_str());
        // Detect Covenant Director's Cut upgrade marker (or native JP DC SLPS_732.14) so F1 header & boot toast confirm DC is active
        void set_notice(const std::string &text);
        g_dc_badge.clear();
        std::error_code dc_ec;
        const auto dc_json = base_root / "dc_upgrade.json";
        if (std::filesystem::is_regular_file(dc_json, dc_ec)) {
            std::ifstream dcf(dc_json);
            std::string body((std::istreambuf_iterator<char>(dcf)), std::istreambuf_iterator<char>());
            const bool is_off = (body.find("\"edition\": \"off\"") != std::string::npos ||
                                 body.find("\"edition\":\"off\"") != std::string::npos ||
                                 body.find("\"installed\": false") != std::string::npos ||
                                 body.find("\"installed\":false") != std::string::npos);
            if (!is_off) {
                const bool is_undub =
                    (body.find("\"edition\": \"undub\"") != std::string::npos ||
                     body.find("\"edition\":\"undub\"") != std::string::npos ||
                     (body.find("\"available_editions\"") == std::string::npos &&
                      body.find("\"undub\"") != std::string::npos));
                g_dc_badge = is_undub ? "Director's Cut (UnDub)" : "Director's Cut";
                set_notice("Shadow Hearts: Covenant — " + g_dc_badge + " Active");
            }
        } else if (nocturne::active_ps2_game() == nocturne::Ps2GameProfile::Sh2) {
            const std::filesystem::path cnf_cands[] = {
                base_root / "disc1_files" / "layer0" / "SYSTEM.CNF",
                base_root / "disc1_files" / "SYSTEM.CNF",
                base_root / "disc" / "SYSTEM.CNF",
            };
            for (const auto &cnf : cnf_cands) {
                if (!std::filesystem::is_regular_file(cnf, dc_ec)) continue;
                std::ifstream cf(cnf);
                std::string cbody((std::istreambuf_iterator<char>(cf)), std::istreambuf_iterator<char>());
                if (cbody.find("SLPS_732.14") != std::string::npos || cbody.find("SLPS_732.15") != std::string::npos ||
                    cbody.find("SLPM_732.14") != std::string::npos || cbody.find("SLPM_732.15") != std::string::npos ||
                    cbody.find("SLPM_658.88") != std::string::npos) {
                    g_dc_badge = "Director's Cut (JP)";
                    set_notice("Shadow Hearts II: Director's Cut (JP) Active");
                    break;
                }
            }
        }
    }
#ifdef PS2_GPU
    if (config.gpu_binning >= 0) {
        g_gpu_binning_on = config.gpu_binning != 0;
        ps2::gs::gpu::set_gpu_binning_enabled(g_gpu_binning_on);
    }
#endif
    apply_video_params();
    apply_audio_settings();
    remember_keys_time();
    std::fprintf(stderr, "[keys] %s: %s%zu problem%s; mouse stick %s\n", g_keys_path.c_str(), have ? "read, " : "defaults, ", problems.size(),
                 problems.size() == 1 ? "" : "s", g_keys.mouse_stick == 0 ? "off" : g_keys.mouse_stick == 1 ? "left" : "right");
    apply_mouse_mode();
}

// when the window gets the focus back, and when the key card opens: pick up changes the player made to keys.ini
void reload_keys_if_changed() {
    if (g_keys_path.empty()) return;
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (error || t != g_keys_time) load_keys();  // missing: written again with the defaults
}

#ifdef _WIN32
void edit_keys_file() {
    const std::wstring path = ps2::os::path(g_keys_path).wstring();
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}
#endif

// F1 (or the help key, H by default): the key card. A message box of the system. The buttons are the quick save and the quick load,
// for laptops where F5 and F8 need the Fn key.
//
// Windows and macOS: the box blocks the window thread while it is open (Windows keeps answering the window's messages inside the box;
// the game holds: the picture stands, the sound goes quiet, and it goes on where it was when the box closes).
//
// Everywhere else (Linux, the BSDs): the box runs on a thread of its own and the game keeps running behind it. SDL's box there is a
// separate program (zenity) or a window of the compositor, and the window thread must never wait for it: a box that is hidden by the
// compositor, opened on another workspace, or simply not noticed stopped the whole game for as long as it stood (the window thread
// answers the compositor, draws the pictures and takes the emulation's frames; GTA III froze 14 s that way on 2026-10-29,
// docs/linux.md "The window freeze"). The answer is taken in poll(), on the window thread.
#if !defined(_WIN32) && !defined(__APPLE__)
#define PS2_KEY_CARD_ON_A_THREAD 1
#endif

enum KeyCardChoice { kCardClose, kCardSave, kCardLoad, kCardEdit };

struct KeyCard {
    std::string text;
    std::atomic<int> state{0};  // 0 no box, 1 the box is open (its thread is in SDL_ShowMessageBox), 2 closed, the answer waits in poll()
    std::atomic<int> chosen{kCardClose};
    std::atomic<bool> failed{false};
    ps2::hitch::Clock::time_point opened{};
};
// never destroyed: a box that is still open when the program ends must not meet a destroyed object
KeyCard &g_card = *new KeyCard;
Uint32 g_focus_gained_ticks = 0;  // when the window last got the keyboard focus, for the log line when the card opens

void close_menu_if_open(const char *why);

// what happens after the box: the cursor back, the mouse mode again, the button that was chosen
void key_card_answer(int chosen) {
    SDL_ShowCursor(g_menu.is_open() ? SDL_ENABLE : SDL_DISABLE);
    apply_mouse_mode();
    if (chosen == kCardSave || chosen == kCardLoad) {
        close_menu_if_open("a button of the key card");  // the card was opened from the menu, which still holds the game
        g_note_wanted = true;
        ps2::quick_request(chosen == kCardSave ? ps2::QuickKey::save : ps2::QuickKey::load);
    }
#ifdef _WIN32
    else if (chosen == kCardEdit) edit_keys_file();
#endif
}

// the window thread, once per pass of poll(): the box on its thread has closed
void take_key_card_answer() {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 2) return;
    const double seconds = ps2::hitch::ms_since(g_card.opened) / 1000.0;
    if (!g_card.failed.load()) std::fprintf(stderr, "[keys] the key card was closed after %.1f s (the game ran on behind it)\n", seconds);
    const int chosen = g_card.chosen.load();
    g_card.state.store(0, std::memory_order_release);
    key_card_answer(chosen);
#endif
}

// why: the name of the key that opened it, for the log (how a card opens that nobody meant to open is the question this answers)
void show_key_card(const char *why) {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 0) return;  // one box at a time
#endif
    reload_keys_if_changed();
    g_card.text = keymap::card_text(g_keys);
    if (!g_keys_path.empty())
        g_card.text += "\nTo change keys: \"Change keys\" in the quick menu, or edit this file (the game reads it again when you come back):\n" + g_keys_path + "\n";
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    const Uint32 since_focus = SDL_GetTicks() - g_focus_gained_ticks;
    std::fprintf(stderr, "[keys] the key card opens (%s; the window got the keyboard focus %s)\n", why,
                 g_focus_gained_ticks && since_focus < 3000 ? (std::to_string(since_focus) + " ms before").c_str() : "more than 3 s before or never");
    SDL_SetRelativeMouseMode(SDL_FALSE);  // the box needs the pointer
    SDL_ShowCursor(SDL_ENABLE);
    g_card.opened = ps2::hitch::Clock::now();
#ifdef PS2_KEY_CARD_ON_A_THREAD
    g_card.failed.store(false);
    g_card.chosen.store(kCardClose);
    g_card.state.store(1, std::memory_order_release);
    std::thread([] {
        SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
            {0, kCardSave, "Quick save (F5)"},
            {0, kCardLoad, "Quick load (F8)"},
        };
        SDL_MessageBoxData box{};
        box.flags = SDL_MESSAGEBOX_INFORMATION;
        box.window = nullptr;  // the box is not tied to the game window, whose thread is not the one that waits for it
        box.title = "Keys (F1)";
        box.message = g_card.text.c_str();
        box.numbuttons = static_cast<int>(std::size(buttons));
        box.buttons = buttons;
        int chosen = kCardClose;
        if (SDL_ShowMessageBox(&box, &chosen) != 0) {
            std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
            g_card.failed.store(true);
            chosen = kCardClose;
        }
        g_card.chosen.store(chosen);
        g_card.state.store(2, std::memory_order_release);
    }).detach();
#else
    SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
        {0, kCardSave, "Quick save (F5)"},
        {0, kCardLoad, "Quick load (F8)"},
#ifdef _WIN32
        {0, kCardEdit, "Edit keys.ini"},
#endif
    };
    SDL_MessageBoxData box{};
    box.flags = SDL_MESSAGEBOX_INFORMATION;
    box.window = g_window;
    box.title = "Keys (F1)";
    box.message = g_card.text.c_str();
    box.numbuttons = static_cast<int>(std::size(buttons));
    box.buttons = buttons;
    int chosen = kCardClose;
    if (SDL_ShowMessageBox(&box, &chosen) != 0) {
        std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
        chosen = kCardClose;
    }
    key_card_answer(chosen);
#endif
}

// A stick pushed by keys: all the way in a direction; two keys make a diagonal that reaches full run speed even in games that
// subtract a large per-axis box deadzone (Shadow Hearts: Covenant subtracts 48 from each axis before testing >= 0.95 of 80).
void push_stick(int dx, int dy, std::uint8_t &x, std::uint8_t &y) {
    const bool diagonal = dx != 0 && dy != 0;
    if (dx) x = diagonal ? static_cast<std::uint8_t>(0x80 + dx * 108) : (dx < 0 ? 0x00 : 0xFF);
    if (dy) y = diagonal ? static_cast<std::uint8_t>(0x80 + dy * 108) : (dy < 0 ? 0x00 : 0xFF);
}

// the mouse as a stick: how fast it moves, sampled every 16 ms (the window thread runs more often than the game's frames)
void mouse_stick_value(std::uint8_t &x, std::uint8_t &y) {
    const Uint32 now = SDL_GetTicks();
    const Uint32 dt = now - g_mouse_sample;
    if (dt >= 16) {
        g_mouse_vx = g_mouse_vx * 0.5 + 0.5 * g_mouse_sum_x / dt;
        g_mouse_vy = g_mouse_vy * 0.5 + 0.5 * g_mouse_sum_y / dt;
        g_mouse_sum_x = g_mouse_sum_y = 0;
        g_mouse_sample = now;
    }
    const auto level = [&](double v) {
        double d = v * 60.0 * g_keys.mouse_speed;
        // past the game's own dead zone at once, so slow mouse moves still turn the camera
        if (std::abs(d) > 2.0) d += std::copysign(g_keys.mouse_deadzone * 127.0, d);
        return static_cast<std::uint8_t>(std::clamp(128.0 + d, 0.0, 255.0));
    };
    x = level(g_keys.mouse_invert & 1 ? -g_mouse_vx : g_mouse_vx);
    y = level(g_keys.mouse_invert & 2 ? -g_mouse_vy : g_mouse_vy);
}

// the keyboard and the mouse as the first controller
void read_keyboard(std::uint16_t &pressed, std::uint8_t &lx, std::uint8_t &ly, std::uint8_t &rx, std::uint8_t &ry) {
    if (g_coop_overlay.capturing_keyboard()) return;
    static const std::uint16_t kDpad[] = {kUp, kDown, kLeft, kRight};
    const Uint8 *keys = SDL_GetKeyboardState(nullptr);
    // mouse buttons only count while the window is the one in front (a click on another window is not for the game)
    const bool focus = !g_window || (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
    {
        std::uint32_t km = 0u;
        if (focus) {
            const bool shift = (keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]);
            if (keys[SDL_SCANCODE_F5]) km |= mod_engine::mod_input::kKeyF5;
            // Reserve F6 exclusively for Co-op Pass-the-Stick while a co-op session is active
            if (keys[SDL_SCANCODE_F6] && !g_coop.active()) km |= mod_engine::mod_input::kKeyF6;
            if (keys[SDL_SCANCODE_F7]) km |= mod_engine::mod_input::kKeyF7;
            if (keys[SDL_SCANCODE_F8]) km |= mod_engine::mod_input::kKeyF8;
            if (keys[SDL_SCANCODE_1])  km |= mod_engine::mod_input::kKey1;
            if (keys[SDL_SCANCODE_2])  km |= mod_engine::mod_input::kKey2;
            if (keys[SDL_SCANCODE_3])  km |= mod_engine::mod_input::kKey3;
            if (keys[SDL_SCANCODE_4])  km |= mod_engine::mod_input::kKey4;
            if (keys[SDL_SCANCODE_5])  km |= mod_engine::mod_input::kKey5;
            if (keys[SDL_SCANCODE_6])  km |= mod_engine::mod_input::kKey6;
            if (keys[SDL_SCANCODE_7])  km |= mod_engine::mod_input::kKey7;
            if (keys[SDL_SCANCODE_8] && !shift) km |= mod_engine::mod_input::kKey8;
            if (keys[SDL_SCANCODE_9])  km |= mod_engine::mod_input::kKey9;
            if (keys[SDL_SCANCODE_0])  km |= mod_engine::mod_input::kKey0;
            if (shift) km |= mod_engine::mod_input::kKeyShift;
            if (keys[SDL_SCANCODE_LCTRL]  || keys[SDL_SCANCODE_RCTRL])  km |= mod_engine::mod_input::kKeyCtrl;
            if (keys[SDL_SCANCODE_LALT]   || keys[SDL_SCANCODE_RALT])   km |= mod_engine::mod_input::kKeyAlt;
            if (keys[SDL_SCANCODE_KP_MULTIPLY] || (shift && keys[SDL_SCANCODE_8])) {
                km |= mod_engine::mod_input::kKeyAsterisk;
            }
        }
        g_mod_keys_mask.store(km, std::memory_order_relaxed);
    }
    const Uint32 mouse = focus ? SDL_GetMouseState(nullptr, nullptr) : 0;
    const Uint32 now = SDL_GetTicks();
    const auto down = [&](int input) {
        switch (input) {
        case keymap::kMouseLeft: return (mouse & SDL_BUTTON_LMASK) != 0;
        case keymap::kMouseMiddle: return (mouse & SDL_BUTTON_MMASK) != 0;
        case keymap::kMouseRight: return (mouse & SDL_BUTTON_RMASK) != 0;
        case keymap::kMouseX1: return (mouse & SDL_BUTTON_X1MASK) != 0;
        case keymap::kMouseX2: return (mouse & SDL_BUTTON_X2MASK) != 0;
        case keymap::kWheelUp: return static_cast<Sint32>(g_wheel_up_until - now) > 0;
        case keymap::kWheelDown: return static_cast<Sint32>(g_wheel_down_until - now) > 0;
        default:
            if (input == SDL_SCANCODE_RETURN && (keys[SDL_SCANCODE_LALT] || keys[SDL_SCANCODE_RALT])) return false;
            return input > 0 && input < SDL_NUM_SCANCODES && keys[input] != 0;
        }
    };
    const auto any = [&](int action) {
        for (int input : g_keys.inputs[action])
            if (down(input)) return true;
        return false;
    };
    for (int i = 0; i < 4; ++i)
        if (any(keymap::DpadUp + i)) pressed |= kDpad[i];
    static const struct {
        int action;
        std::uint16_t mask;
    } kButtons[] = {
        {keymap::Cross, kCross}, {keymap::Circle, kCircle}, {keymap::Square, kSquare}, {keymap::Triangle, kTriangle},
        {keymap::L1, kL1},       {keymap::R1, kR1},         {keymap::L2, kL2},         {keymap::R2, kR2},
        {keymap::L3, kL3},       {keymap::R3, kR3},         {keymap::Start, kStart},   {keymap::Select, kSelect},
    };
    for (const auto &b : kButtons)
        if (any(b.action)) pressed |= b.mask;
    // two opposite keys together cancel each other
    const int ldx = (any(keymap::LeftRight) ? 1 : 0) - (any(keymap::LeftLeft) ? 1 : 0);
    const int ldy = (any(keymap::LeftDown) ? 1 : 0) - (any(keymap::LeftUp) ? 1 : 0);
    const int rdx = (any(keymap::RightRight) ? 1 : 0) - (any(keymap::RightLeft) ? 1 : 0);
    const int rdy = (any(keymap::RightDown) ? 1 : 0) - (any(keymap::RightUp) ? 1 : 0);
    push_stick(ldx, ldy, lx, ly);
    push_stick(rdx, rdy, rx, ry);
    if (g_keys.mouse_stick) {
        std::uint8_t mx = 0x80, my = 0x80;
        mouse_stick_value(mx, my);
        std::uint8_t &sx = g_keys.mouse_stick == 1 ? lx : rx, &sy = g_keys.mouse_stick == 1 ? ly : ry;
        if (sx == 0x80) sx = mx;
        if (sy == 0x80) sy = my;
    }
}

void open_menu(const char *why);
void close_menu(const char *why);
void do_slot_save(int slot, bool from_menu);
void do_slot_load(int slot, bool from_menu);

void poll_port(int port) {
    static bool plugged[2] = {};
    SDL_GameController *pad = g_pads[port];
    if (port > 0 && plugged[port] != (pad != nullptr)) {
        plugged[port] = pad != nullptr;
        ps2::set_pad_connected(port, plugged[port]);
    }
    std::uint16_t pressed = 0;
    std::uint8_t l2 = 0xFF, r2 = 0xFF;
    std::uint8_t lx = 0x80, ly = 0x80, rx = 0x80, ry = 0x80;
    if (port == 0) read_keyboard(pressed, lx, ly, rx, ry);
    if (pad) {
        const bool default_menu_chord = (g_hotkeys.menu_pad == (kStart | kSelect));
        for (const PadBinding &b : kPadButtons) {
            if (default_menu_chord && b.button == SDL_CONTROLLER_BUTTON_BACK) continue;
            if (SDL_GameControllerGetButton(pad, b.button)) pressed |= b.mask;
        }
        // Select, then Start opens the quick menu, and the game must get neither. So the game gets this Select late: once it has been
        // held for 300 ms without Start, or as a short press when it is let go without Start. (Start first and then Select would
        // already have reached the game: the way is Select first.) A Select of the keyboard (Tab) is not held back.
        static Uint32 select_since[2] = {}, select_tap_until[2] = {};
        static bool select_combo[2] = {};
        static bool ffw_toggle_was[2] = {};
        static bool custom_menu_was[2] = {};
        const bool sel = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK), st = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START);
        const bool l2_held = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 12000;
        const bool r2_held = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 12000;
        std::uint16_t raw_pad = pressed;
        if (sel) raw_pad |= kSelect;
        if (l2_held) raw_pad |= kL2;
        if (r2_held) raw_pad |= kR2;
        std::uint16_t suppressed_mask = 0u;

        // Modular unlimited-length controller chords: default L3 = FFW Toggle, R3 = FFW Hold
        const bool ffw_toggle_now = !g_menu.is_open() && nocturne::hotkeys::pad_chord_active(raw_pad, g_hotkeys.ffw_toggle_pad);
        if (ffw_toggle_now && !ffw_toggle_was[port]) {
            if (!g_experimental_beta.load(std::memory_order_relaxed)) {
                // Turbo is gated behind Experimental / Beta Features
            } else if (g_coop.active()) {
                g_note_text = "Turbo disabled in Co-op";
                g_note_until = SDL_GetTicks() + 1400;
                menu_paint(false);
            } else {
                const bool next = !g_turbo_toggled.load(std::memory_order_relaxed);
                g_turbo_toggled.store(next, std::memory_order_relaxed);
                g_last.store(0, std::memory_order_relaxed);
                if (!g_menu.is_open()) {
                    const int m = g_turbo_speed.load(std::memory_order_relaxed);
                    const std::string spd = m <= 0 ? std::string("Max") : (m == 15 ? std::string("1.5x") : (std::to_string(m) + "x"));
                    g_note_text = next ? ("Fast-Forward ON (" + spd + ")") : "Fast-Forward OFF";
                    g_note_until = SDL_GetTicks() + 1400;
                    menu_paint(false);
                }
            }
        }
        ffw_toggle_was[port] = ffw_toggle_now;
        if (ffw_toggle_now) suppressed_mask |= g_hotkeys.ffw_toggle_pad;

        const bool ffw_hold_now = !g_menu.is_open() && !g_coop.active() && nocturne::hotkeys::pad_chord_active(raw_pad, g_hotkeys.ffw_hold_pad);
        if (port == 0) g_pad_turbo_held.store(ffw_hold_now, std::memory_order_relaxed);
        if (ffw_hold_now) suppressed_mask |= g_hotkeys.ffw_hold_pad;

        // Custom Quick Save / Quick Load controller chords (default unbound = 0)
        static bool qs_pad_was[2] = {false, false};
        static bool ql_pad_was[2] = {false, false};
        if (port == 0 && !g_menu.is_open() && !g_photo_mode) {
            if (g_hotkeys.quicksave_pad != 0u) {
                const bool now_qs = nocturne::hotkeys::pad_chord_active(raw_pad, g_hotkeys.quicksave_pad);
                if (now_qs && !qs_pad_was[port]) do_slot_save(g_save_slot, false);
                qs_pad_was[port] = now_qs;
                if (now_qs) suppressed_mask |= g_hotkeys.quicksave_pad;
            }
            if (g_hotkeys.quickload_pad != 0u) {
                const bool now_ql = nocturne::hotkeys::pad_chord_active(raw_pad, g_hotkeys.quickload_pad);
                if (now_ql && !ql_pad_was[port]) do_slot_load(g_save_slot, false);
                ql_pad_was[port] = now_ql;
                if (now_ql) suppressed_mask |= g_hotkeys.quickload_pad;
            }
        }

        // Photo mode and screenshot controller chords (hotkey_photo_pad, hotkey_screenshot_pad; default unbound = 0)
        static bool photo_pad_was[2] = {false, false};
        static bool shot_pad_was[2] = {false, false};
        if (port == 0 && !g_menu.is_open()) {
            if (g_hotkeys.photo_pad != 0u) {
                const bool now_photo = nocturne::hotkeys::pad_chord_active(raw_pad, g_hotkeys.photo_pad);
                if (now_photo && !photo_pad_was[port]) {
                    if (g_photo_mode) exit_photo_mode("controller shortcut");
                    else enter_photo_mode("controller shortcut");
                }
                photo_pad_was[port] = now_photo;
                if (now_photo) suppressed_mask |= g_hotkeys.photo_pad;
            }
            if (g_hotkeys.screenshot_pad != 0u) {
                const bool now_shot = nocturne::hotkeys::pad_chord_active(raw_pad, g_hotkeys.screenshot_pad);
                if (now_shot && !shot_pad_was[port]) take_manual_screenshot();
                shot_pad_was[port] = now_shot;
                if (now_shot) suppressed_mask |= g_hotkeys.screenshot_pad;
            }
        }

        // Custom Quick Menu chord (when changed from default Start+Select)
        if (g_hotkeys.menu_pad != 0u && !default_menu_chord) {
            const bool cm_now = nocturne::hotkeys::pad_chord_active(raw_pad, g_hotkeys.menu_pad);
            if (cm_now && !custom_menu_was[port]) {
                if (g_menu.is_open()) close_menu("custom controller chord");
                else open_menu("custom controller chord");
            }
            custom_menu_was[port] = cm_now;
            if (cm_now) suppressed_mask |= g_hotkeys.menu_pad;
        }

        if (default_menu_chord) {
            const Uint32 now = SDL_GetTicks();
            bool select_to_game = false;
            if (sel) {
                if (!select_since[port]) select_since[port] = now ? now : 1;
                if (st) select_combo[port] = true;
                select_to_game = !select_combo[port] && now - select_since[port] >= 300;
            } else {
                if (select_since[port] && !select_combo[port]) select_tap_until[port] = now + 80;
                select_since[port] = 0;
                select_combo[port] = false;
            }
            if (select_to_game || static_cast<Sint32>(select_tap_until[port] - now) > 0) pressed |= kSelect;
            if (sel && st) pressed &= ~kStart;
        }
        const auto trigger = [&](SDL_GameControllerAxis a, std::uint16_t bit, std::uint8_t &pressure) {
            const int v = SDL_GameControllerGetAxis(pad, a);
            if (v <= 2000 || (pressed & bit) || (suppressed_mask & bit)) return;
            pressed |= bit;
            pressure = static_cast<std::uint8_t>(std::max(1, v * 255 / 32767));
        };
        trigger(SDL_CONTROLLER_AXIS_TRIGGERLEFT, kL2, l2);
        trigger(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, kR2, r2);
        pressed &= static_cast<std::uint16_t>(~suppressed_mask);
        stick(pad, SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_AXIS_LEFTY, lx, ly);
        stick(pad, SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_AXIS_RIGHTY, rx, ry);
    }
    if (g_menu.is_open()) g_block_input[port] = true;
    if (g_block_input[port]) {
        if (!pressed) g_block_input[port] = false;  // all let go: from the next pass on the game gets this port again
        pressed = 0;
        lx = ly = rx = ry = 0x80;
        l2 = r2 = 0xFF;
    } else {
        rumble(port);  // while the game waits its rumble is not sent again, so it stops after 200 ms
    }
    if (port == 0 && !g_menu.is_open() && g_mods_active.load(std::memory_order_acquire)) {
        static std::uint64_t last_mod_hud_hash = 0;
        static Uint32 last_dev_paint_ms = 0;
        std::uint64_t cur_hash = 14695981039346656037ull;
        auto mix_bytes = [&](const void *p, std::size_t n) {
            const auto *b = static_cast<const std::uint8_t *>(p);
            for (std::size_t i = 0; i < n; ++i) {
                cur_hash ^= b[i];
                cur_hash *= 1099511628211ull;
            }
        };
        auto mix_str = [&](const std::string &s) {
            const std::size_t sz = s.size();
            mix_bytes(&sz, sizeof(sz));
            if (sz > 0) mix_bytes(s.data(), sz);
        };
        bool dev_open = false;
        {
            std::lock_guard<std::mutex> mlk(g_mod_mutex);
            for (const auto &w : g_mod_engine.hud_widgets()) {
                mix_str(w.id);
                mix_str(w.label);
                mix_str(w.value);
                mix_bytes(&w.color_rgb, sizeof(w.color_rgb));
            }
            for (const auto &c : g_mod_engine.canvas_cmds()) {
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
            // What mods do to the controller: a plugin's override first, then Lua pad_press / pad_block.
            static constexpr struct { std::uint32_t mod; std::uint16_t ps2; } kModButtons[] = {
                {NOCTURNE_PAD_CROSS, kCross}, {NOCTURNE_PAD_CIRCLE, kCircle}, {NOCTURNE_PAD_SQUARE, kSquare},
                {NOCTURNE_PAD_TRIANGLE, kTriangle}, {NOCTURNE_PAD_L1, kL1}, {NOCTURNE_PAD_R1, kR1}, {NOCTURNE_PAD_L2, kL2},
                {NOCTURNE_PAD_R2, kR2}, {NOCTURNE_PAD_SELECT, kSelect}, {NOCTURNE_PAD_START, kStart}, {NOCTURNE_PAD_UP, kUp},
                {NOCTURNE_PAD_DOWN, kDown}, {NOCTURNE_PAD_LEFT, kLeft}, {NOCTURNE_PAD_RIGHT, kRight},
            };
            auto to_ps2_mask = [](std::uint32_t m) {
                std::uint16_t r = 0;
                for (const auto &b : kModButtons) if (m & b.mod) r |= b.ps2;
                return r;
            };
            auto &automation = g_mod_engine.automation();
            NocturnePadState player{0, lx, ly, rx, ry};
            for (const auto &b : kModButtons) if (pressed & b.ps2) player.buttons |= b.mod;
            automation.set_player_pad(player);
            if (const NocturnePadState *bot = automation.pad_override()) {
                pressed = to_ps2_mask(bot->buttons);
                lx = bot->lx;
                ly = bot->ly;
                rx = bot->rx;
                ry = bot->ry;
                l2 = r2 = 0xFF;
            }
            pressed &= static_cast<std::uint16_t>(~to_ps2_mask(g_mod_engine.pad_block_mask()));
            pressed |= to_ps2_mask(g_mod_engine.pad_inject_mask());
            dev_open = g_mod_engine.dev_mode() && g_mod_dev_inspector_open;
        }
        const Uint32 now_ms = SDL_GetTicks();
        if (cur_hash != last_mod_hud_hash) {
            last_mod_hud_hash = cur_hash;
            menu_paint(false);
        } else if (dev_open && (now_ms - last_dev_paint_ms) >= 250u) {
            last_dev_paint_ms = now_ms;
            menu_paint(false);
        }
    }
    if (port == 0) {
        std::string emu_notice;
        {
            std::lock_guard<std::mutex> nlk(g_emu_notice_mutex);
            if (!g_emu_notice_queue.empty()) {
                emu_notice = std::move(g_emu_notice_queue.front());
                g_emu_notice_queue.erase(g_emu_notice_queue.begin());
            }
        }
        if (!emu_notice.empty()) set_notice(emu_notice);
    }
    if (port == 0 && g_coop.active()) {
        coop::PadSample local_pad;
        local_pad.frame = static_cast<std::uint32_t>(ps2::frames_run());
        local_pad.buttons = pressed;
        local_pad.lx = lx;
        local_pad.ly = ly;
        local_pad.rx = rx;
        local_pad.ry = ry;
        // Run tick_frame() ONCE per 60 Hz emulated PS2 frame (window poll runs at 250-1000 Hz;
        // running tick_frame() every poll spammed 4x-16x UDP InputFrames and over-drained the jitter buffer).
        static std::uint32_t s_last_coop_frame = ~0u;
        static coop::PadSample s_last_eff_pad{};
        static bool s_have_eff_pad = false;
        if (local_pad.frame != s_last_coop_frame) {
            s_last_coop_frame = local_pad.frame;
            coop::PadSample eff_pad;
            if (g_coop.tick_frame(local_pad.frame, local_pad, eff_pad)) {
                s_last_eff_pad = eff_pad;
                s_have_eff_pad = true;
            } else {
                s_have_eff_pad = false;
            }
        } else {
            g_coop.poll_network();
        }
        if (s_have_eff_pad) {
            pressed = static_cast<std::uint16_t>(s_last_eff_pad.buttons);
            lx = s_last_eff_pad.lx;
            ly = s_last_eff_pad.ly;
            rx = s_last_eff_pad.rx;
            ry = s_last_eff_pad.ry;
        }
        // Keep Turn Spotlight HUD & partner callout banners live: repaint immediately on turn/peer/banner
        // changes, and throttle pure RTT / Sync% text updates to 2 Hz so overlays never churn the GPU.
        struct CoopUrgentSig {
            bool valid = false;
            bool auth = false;
            std::uint8_t owner = 0;
            int peers = 0;
            bool has_banner = false;
            bool operator!=(const CoopUrgentSig &o) const noexcept {
                return valid != o.valid || auth != o.auth || owner != o.owner ||
                       peers != o.peers || has_banner != o.has_banner;
            }
        };
        static CoopUrgentSig last_coop_urgent_sig{};
        static std::string last_coop_banner_title;
        static std::string last_coop_detail_sig;
        static Uint32 last_coop_hud_ms = 0;
        const auto *cb = g_coop.active_banner();
        const CoopUrgentSig cur_urgent{true, g_coop.has_authority(), g_coop.authority_owner(), g_coop.connected_peers(), cb != nullptr};
        const std::string_view cur_banner_title = cb ? std::string_view(cb->title) : std::string_view();
        const Uint32 hud_now_ms = SDL_GetTicks();
        if (!g_menu.is_open() && !g_photo_mode) {
            if (cur_urgent != last_coop_urgent_sig || cur_banner_title != last_coop_banner_title) {
                last_coop_urgent_sig = cur_urgent;
                last_coop_banner_title = cur_banner_title;
                last_coop_detail_sig = g_coop.status_summary();
                last_coop_hud_ms = hud_now_ms;
                menu_paint(false);
            } else if (hud_now_ms - last_coop_hud_ms >= 500u) {
                const std::string detail_sig = g_coop.status_summary();
                if (detail_sig != last_coop_detail_sig) {
                    last_coop_detail_sig = detail_sig;
                    last_coop_hud_ms = hud_now_ms;
                    menu_paint(false);
                }
            }
        }
        // Broadcast synced checkpoint after F8 quick-load finishes on emulation thread
        if (g_coop_quickload_sync_frames.load(std::memory_order_acquire) > 0) {
            if (g_coop_quickload_sync_frames.fetch_sub(1, std::memory_order_acq_rel) == 1 && g_coop.has_authority()) {
                g_coop.broadcast_checkpoint(true);
            }
        }
        // Mid-session auto-mirror isolated Co-op memory card whenever the game saves at a save point
        if (g_coop.has_authority() && !ps2::g_options.memcard_path.empty()) {
            static std::uint64_t last_mc_poll_ms = 0;
            static std::filesystem::file_time_type last_mc_mtime{};
            static bool have_mc_mtime = false;
            const std::uint64_t now_ms = coop::steady_now_ms();
            if (now_ms - last_mc_poll_ms >= 2000) {
                last_mc_poll_ms = now_ms;
                std::error_code ec;
                const auto mt = std::filesystem::last_write_time(ps2::os::path(ps2::g_options.memcard_path), ec);
                if (!ec) {
                    if (have_mc_mtime && mt != last_mc_mtime) {
                        g_coop.mirror_memcard_file(ps2::g_options.memcard_path);
                    }
                    last_mc_mtime = mt;
                    have_mc_mtime = true;
                }
            }
        }
    }
    static std::uint64_t last[2] = {~0ull, ~0ull};
    const std::uint64_t state = pressed | (static_cast<std::uint64_t>(rx) << 16) | (static_cast<std::uint64_t>(ry) << 24) | (static_cast<std::uint64_t>(lx) << 32) |
                                (static_cast<std::uint64_t>(ly) << 40) | (static_cast<std::uint64_t>(l2) << 48) | (static_cast<std::uint64_t>(r2) << 56);
    if (state == last[port]) return;
    last[port] = state;
    if (g_pad_log) {
        static const char *const kNames[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                               "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
        std::string names;
        for (int i = 0; i < 16; ++i)
            if (pressed & (1u << i)) names += std::string(" ") + kNames[i];
        std::fprintf(stderr, "[pad] frame %llu port %d buttons %04X%s, left stick %u %u, right stick %u %u, l2 %u r2 %u\n",
                     static_cast<unsigned long long>(ps2::frames_run()), port + 1, pressed, names.empty() ? " none" : names.c_str(), lx, ly, rx, ry,
                     pressed & kL2 ? l2 : 0, pressed & kR2 ? r2 : 0);
    }
    ps2::set_pad_pressure(8, l2, port);
    ps2::set_pad_pressure(9, r2, port);
    ps2::set_pad_buttons(pressed, port);
    ps2::set_pad_axis(0, rx, port);
    ps2::set_pad_axis(1, ry, port);
    ps2::set_pad_axis(2, lx, port);
    ps2::set_pad_axis(3, ly, port);

    // In-Game Square-to-Challenge NPC Duelist on UI thread — ONLY in mapped NPC hub locations (Soul Tarot [BETA])!
    if (port == 0 && g_experimental_beta.load(std::memory_order_relaxed)) {
        static bool s_ps2_prev_sq = false;
        static std::string s_last_npc_hint_stage;
        cards::SeriesGame sg = cards::SeriesGame::ShadowHearts1;
        if (g_game_title.find("New World") != std::string::npos) sg = cards::SeriesGame::FromTheNewWorld;
        else if (g_game_title.find("Covenant") != std::string::npos) sg = cards::SeriesGame::Covenant;

        // Read live PS2 stage/room code from verified game RAM
        std::string stage_code;
        if (sg == cards::SeriesGame::FromTheNewWorld) {
            if (ps2::ld32(0x00100D40u) == 0x204C5442u && ps2::ld32(0x00100098u) >= 1000u) {
                const std::uint32_t anchor = ps2::ld32(0x003C86E0u);
                if (anchor >= 0x00100030u && anchor < ps2::kRamSize) {
                    const std::uint32_t saddr = anchor - 0x30u;
                    for (int i = 0; i < 16; ++i) {
                        const char c = static_cast<char>(ps2::ld8(saddr + static_cast<std::uint32_t>(i)));
                        if (c == '\0') break;
                        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') stage_code.push_back(c);
                        else break;
                    }
                }
            }
        } else if (sg == cards::SeriesGame::Covenant) {
            if (ps2::ld32(0x001022ECu) == 0x61444C46u) {
                for (int i = 0; i < 16; ++i) {
                    const char c = static_cast<char>(ps2::ld8(0x0010230Cu + static_cast<std::uint32_t>(i)));
                    if (c == '\0') break;
                    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') stage_code.push_back(c);
                    else break;
                }
            }
        }

        const card_game::NpcChallenger *npc = g_coop.active() ? nullptr : card_game::find_npc_for_map(sg, stage_code);
        if (npc && stage_code != s_last_npc_hint_stage) {
            s_last_npc_hint_stage = stage_code;
            // On screen like the other notes (a mod toast reaches only the window title), and in the title too.
            const auto &sq_keys = g_keys.inputs[keymap::Square];
            const std::string sq = nocturne::prompts::game_button(
                nocturne::prompts::Button::X, sq_keys.empty() ? std::string() : keymap::input_name(sq_keys.front()));
            const std::string hint = nocturne::i18n::tr_fmt("prompts.duel.challenge", "{0} Challenge {1} to a Judgment Ring Duel!", {sq, npc->name});
            set_notice(hint);
            if (!g_menu.is_open() && !g_photo_mode) {
                g_note_text = hint;
                g_note_until = SDL_GetTicks() + 4000;
                menu_paint(false);
            }
        } else if (!npc && !stage_code.empty()) {
            s_last_npc_hint_stage.clear();
        }

        const bool sq_now = (!g_menu.is_open()) && ((pressed & kSquare) != 0u);
        if (sq_now && !s_ps2_prev_sq) {
            s_ps2_prev_sq = true;
            if (npc) {
                const std::filesystem::path root = npc_duel::find_nocturne_root();
                cards::Collection col;
                col.load(cards::Collection::default_path_for_root(root));

                // Clear Square button so the RPG doesn't see a stuck press, then freeze PS2 emulation & audio
                ps2::set_pad_buttons(static_cast<std::uint16_t>(pressed & ~kSquare), 0);
                ScopedCoopEmuPause duel_emu_pause;
                const SDL_AudioDeviceID adev = g_audio.load(std::memory_order_acquire);
                if (g_pipe) g_pipe->set_paused(true);
                if (adev != 0) SDL_PauseAudioDevice(adev, 1);

                // Read live in-game Cash from verified PS2 RAM save blocks (SH1 / SH2 / SH3)
                std::uint32_t cash_addr = 0u;
                int player_cash = -1;
                if (sg == cards::SeriesGame::FromTheNewWorld) {
                    // SH3 NTSC-U SLUS-21326: "SH3CMNS" @ 0x0010001D, "BTL " @ 0x00100D40, Cash u32 @ 0x00100D54
                    if (ps2::ld32(0x00100D40u) == 0x204C5442u) {
                        cash_addr = 0x00100D54u;
                        player_cash = static_cast<int>(std::min<std::uint32_t>(ps2::ld32(cash_addr), 999999999u));
                    }
                } else if (sg == cards::SeriesGame::Covenant) {
                    // SH2 NTSC-U SLUS-21041: "BTL0" @ 0x00100120, wallet_idx @ 0x00100132, Cash u32 @ 0x00102D30 + idx*4
                    if (ps2::ld32(0x00100120u) == 0x304C5442u) {
                        const std::uint32_t widx = ps2::ld8(0x00100132u) & 3u;
                        cash_addr = 0x00102D30u + widx * 4u;
                        player_cash = static_cast<int>(std::min<std::uint32_t>(ps2::ld32(cash_addr), 999999999u));
                    }
                } else if (sg == cards::SeriesGame::ShadowHearts1) {
                    // SH1 NTSC-U SLUS-20347 signature: "Changchun" @ 0x004CAE40; Cash u32 @ 0x00100008
                    if (ps2::ld32(0x004CAE40u) == 0x6E616843u && ps2::ld32(0x004CAE44u) == 0x6E756863u) {
                        cash_addr = 0x00100008u;
                        player_cash = static_cast<int>(std::min<std::uint32_t>(ps2::ld32(cash_addr), 999999999u));
                    }
                }

                auto sdl_gp_poll = []() -> std::uint32_t {
                    SDL_GameControllerUpdate();
                    SDL_GameController *pad = g_pads[0] ? g_pads[0] : g_pads[1];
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

                auto res = npc_duel::prompt_and_run_challenge(root, *npc, col, player_cash, sdl_gp_poll);

                // Apply Money Bet win/loss directly to live PS2 RAM Cash!
                if (res.played && res.money_delta != 0 && cash_addr != 0u && player_cash >= 0) {
                    const std::int64_t next_cash = std::clamp<std::int64_t>(
                        static_cast<std::int64_t>(player_cash) + static_cast<std::int64_t>(res.money_delta),
                        0, 999999999);
                    ps2::st32(cash_addr, static_cast<std::uint32_t>(next_cash));
                    res.summary += " (Balance: " + std::to_string(next_cash) + " Cash)";
                }

                if (g_pipe) g_pipe->set_paused(false);
                if (adev != 0) SDL_PauseAudioDevice(adev, 0);

                if (res.played && !res.summary.empty()) {
                    std::lock_guard<std::mutex> lk(g_mod_mutex);
                    if (g_mod_toast_pending.size() < 8) {
                        g_mod_toast_pending.push_back(res.summary);
                        g_mod_toast_has_pending.store(true, std::memory_order_release);
                    }
                }
            }
        } else if (!sq_now) {
            s_ps2_prev_sq = false;
        }
    }
}

// keys.ini with some lines changed (`change` maps the file's text to the new text, e.g. with keymap::with_look), the other lines as they are
void rewrite_keys_file(const std::function<std::string(const std::string &)> &change, const char *what) {
    if (g_keys_path.empty()) return;
    std::string text;
    if (std::FILE *f = ps2::os::open(g_keys_path, "rb")) {
        char buffer[4096];
        std::size_t n;
        while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, n);
        std::fclose(f);
    } else {
        text = keymap::default_file_text();
    }
    text = change(text);
    std::string why;
    if (ps2::os::replace_file(g_keys_path, text.data(), text.size(), &why)) {
        remember_keys_time();
    } else {
        std::fprintf(stderr, "[keys] cannot write %s (%s): the %s is kept until the game closes\n", g_keys_path.c_str(), why.c_str(), what);
    }
}

// F2: the next look (step -1: the one before, from the quick menu). The title says which one, and the choice goes into keys.ini (the
// other lines of the file stay as they are).
void cycle_look(int step = 1) {
    g_look = (g_look + step + keymap::kLookCount) % keymap::kLookCount;
    g_keys.look = g_look;
    ps2::set_video_options(static_cast<std::uint32_t>(g_look));
    g_notice_text = std::string("Picture look (F2): ") + keymap::look_name(g_look);
    g_notice_until = SDL_GetTicks() + 4000;
    refresh_title();
    std::fprintf(stderr, "[video] picture look %d: %s\n", g_look, keymap::look_name(g_look));
    if (g_look_forced) return;
    rewrite_keys_file([](const std::string &t) { return keymap::with_look(t, g_look); }, "look");
}

// --- the quick menu ---

void toggle_fullscreen() {
    const bool full = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) != 0;
    const bool next = !full;
    SDL_SetWindowFullscreen(g_window, next ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    g_keys.fullscreen = next ? 1 : 0;
    rewrite_keys_file([next](const std::string &t) { return keymap::with_setting(t, "fullscreen", next ? "on" : "off"); }, "full screen");
}

void window_pixels(int &w, int &h) {
    w = h = 0;
    if (g_renderer) SDL_GetRendererOutputSize(g_renderer, &w, &h);
    else SDL_GetWindowSizeInPixels(g_window, &w, &h);
}

std::string gpu_adapter_label(const std::string &spec) {
#ifdef PS2_GPU
    const std::string &act = ps2::gs::gpu::active_adapter();
    if (spec.empty() || spec == "auto") return act.empty() ? "Auto" : ("Auto (" + act + ")");
    if (spec == "low_power") return "Integrated / Low power";
    return spec;
#else
    return spec.empty() || spec == "auto" ? "Auto" : spec;
#endif
}

std::string gpu_api_label(const std::string &api) {
    if (api.empty() || api == "auto") return "Auto (VK/DX12)";
    if (api == "vulkan") return "Vulkan";
    if (api == "metal") return "Metal";
    return "Direct3D 12";
}

// Capture the game picture cleanly (NO menu or toast overlays)
bool capture_clean_game_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &w, std::uint32_t &h) {
#ifdef PS2_GPU
    if (g_gpu_present) return ps2::gs::gpu::capture_game_frame(rgba, w, h);
#endif
    if (!g_pixels.empty() && g_tex_w > 0 && g_tex_h > 0) {
        rgba = g_pixels;
        w = g_tex_w;
        h = g_tex_h;
        return true;
    }
    return ps2::copy_frame(rgba, w, h);
}

int max_scale_limit() {
#ifdef PS2_GPU
    return std::clamp(static_cast<int>(ps2::gs::gpu::max_safe_scale()), 1, 64);
#else
    return 8;
#endif
}

std::uint64_t estimate_scale_vram(int scale) {
#ifdef PS2_GPU
    return ps2::gs::gpu::estimate_vram_bytes(static_cast<std::uint32_t>(std::max(1, scale)));
#else
    const std::uint64_t s = static_cast<std::uint64_t>(std::max(1, scale));
    return 8ull * 1024ull * 1024ull * s * s;
#endif
}

const nocturne::build_stamp::HudBuildInfo &ps2_hud_build_info() {
    static const nocturne::build_stamp::HudBuildInfo s_info = []() {
        (void)nocturne::build_stamp::embedded_marker();
        std::error_code ec;
        return nocturne::build_stamp::compute_hud_build_info(std::filesystem::current_path(ec));
    }();
    return s_info;
}

debug_hud::Snapshot build_ps2_debug_hud_snapshot(int win_w, int win_h) {
    debug_hud::Snapshot snap;
    const auto &binfo = ps2_hud_build_info();
    const auto prof = nocturne::active_ps2_game();
    snap.title = std::string(nocturne::active_ps2_game_title()) + " (PS2)";
    const int d_cur = std::max(1, ps2::disc::active_disc() + 1);
    const int d_cnt = std::max(1, ps2::disc::disc_count());
    const char *serial = (prof == nocturne::Ps2GameProfile::Sh1) ? "SLUS-20347"
                       : (prof == nocturne::Ps2GameProfile::Sh3) ? "SLUS-21326"
                                                                 : (d_cur == 2 ? "SLUS-21044" : "SLUS-21041");
    char sub_buf[220];
    std::snprintf(sub_buf, sizeof(sub_buf), "%s  •  Disc %d/%d  •  %s", serial, d_cur, d_cnt, binfo.compact_tag.c_str());
    snap.subtitle = sub_buf;

    const bool turbo_now = turbo_active_now();
    const bool load_turbo_now = !turbo_now && g_load_turbo_active.load(std::memory_order_relaxed);
    const bool turbo_ring_paused = turbo_paused_for_ring_now();
    snap.turbo_active = turbo_now || load_turbo_now || turbo_ring_paused;
    if (turbo_now) {
        const int m = g_turbo_speed.load(std::memory_order_relaxed);
        if (m <= 0) snap.turbo_badge = "TURBO MAX";
        else if (m == 15) snap.turbo_badge = "TURBO 1.5x";
        else snap.turbo_badge = "TURBO " + std::to_string(m) + "x";
    } else if (load_turbo_now) {
        snap.turbo_badge = "TURBO LOAD";
    } else if (turbo_ring_paused) {
        snap.turbo_badge = "TURBO PAUSED";
    }

    const auto fstats = g_debug_frame_hist.compute_stats();
    const double cur_fps = g_dbg_fps > 0.1 ? g_dbg_fps : static_cast<double>(fstats.fps_avg);
    const double cur_ms = cur_fps > 0.1 ? (1000.0 / cur_fps) : static_cast<double>(fstats.avg_ms);

    // ---- LEFT 1: PERFORMANCE & TIMING ----
    {
        debug_hud::Section sec;
        sec.title = "PERFORMANCE & TIMING";
        char buf[128];

        std::snprintf(buf, sizeof(buf), "%.1f FPS  (1%% low %.0f)", cur_fps, fstats.count > 0 ? fstats.fps_1pct_low : cur_fps);
        const debug_hud::Tone fps_tone = turbo_now ? debug_hud::Tone::Accent
                                       : (cur_fps >= 55.0 ? debug_hud::Tone::Good
                                       : (cur_fps >= 30.0 ? debug_hud::Tone::Warn : debug_hud::Tone::Bad));
        sec.rows.push_back({"Frame Rate", buf, fps_tone});

        std::snprintf(buf, sizeof(buf), "%.2f ms  (avg %.1f / max %.1f)", cur_ms, fstats.avg_ms, fstats.max_ms);
        const debug_hud::Tone ms_tone = (cur_ms <= 18.5) ? debug_hud::Tone::Good
                                      : (cur_ms <= 34.0 ? debug_hud::Tone::Warn : debug_hud::Tone::Bad);
        sec.rows.push_back({"Frame Time", buf, ms_tone});

        double sub_ms = 0.0;
        std::uint32_t frame_lat = 2u;
#ifdef PS2_GPU
        if (g_gpu_present) {
            sub_ms = ps2::gs::gpu::recent_submit_ms();
            frame_lat = ps2::gs::gpu::active_frame_latency();
        }
#endif
        std::string bneck = "PACED (60 Hz)";
        debug_hud::Tone bneck_tone = debug_hud::Tone::Good;
        // Same test as pace(): Power-Save holds an unfocused window at 15 FPS (turbo still overrides it).
        const bool psave_throttled = g_power_save.load(std::memory_order_relaxed) && !g_coop.active() &&
                                     !g_win_focused.load(std::memory_order_relaxed);
        if (turbo_now) {
            bneck = "TURBO";
            bneck_tone = debug_hud::Tone::Accent;
        } else if (psave_throttled) {
            bneck = nocturne::i18n::tr("hud.perf.power_save_unfocused", "POWER-SAVE: 15 FPS (window not focused)");
            bneck_tone = debug_hud::Tone::Warn;
        } else if (g_dbg_gpu_pct > 88.0 || sub_ms > 12.0) {
            bneck = "GPU-BOUND";
            bneck_tone = (cur_fps < 50.0) ? debug_hud::Tone::Bad : debug_hud::Tone::Warn;
        } else if (g_dbg_main_cpu_pct > 85.0) {
            bneck = "CPU-BOUND";
            bneck_tone = (cur_fps < 50.0) ? debug_hud::Tone::Bad : debug_hud::Tone::Warn;
        }
        sec.rows.push_back({"Bottleneck", bneck, bneck_tone});

        std::snprintf(buf, sizeof(buf), "%.0f%% total  •  %.0f%% emu", g_dbg_total_cpu_pct, g_dbg_main_cpu_pct);
        sec.rows.push_back({"CPU Load", buf, g_dbg_main_cpu_pct > 88.0 ? debug_hud::Tone::Warn : debug_hud::Tone::Normal});

        std::snprintf(buf, sizeof(buf), "%.0f%% busy  •  %.1f ms submit", g_dbg_gpu_pct, sub_ms);
        sec.rows.push_back({"GPU Load", buf, g_dbg_gpu_pct > 90.0 ? debug_hud::Tone::Warn : debug_hud::Tone::Normal});

        std::snprintf(buf, sizeof(buf), "win %.1fms  •  snd %.1fms  •  VU1i %llu  •  lat %uF",
                      g_dbg_wait_win_ms.load(std::memory_order_relaxed),
                      g_dbg_wait_snd_ms.load(std::memory_order_relaxed),
                      static_cast<unsigned long long>(ps2::vu1_interpreted_calls()),
                      static_cast<unsigned>(frame_lat));
        sec.rows.push_back({"Stage / Wait", buf, debug_hud::Tone::Muted});

        std::snprintf(buf, sizeof(buf), "%.0f MB resident  •  frame #%llu",
                      g_dbg_ram_mb, static_cast<unsigned long long>(g_dbg_total_frames));
        sec.rows.push_back({"Memory / Frame", buf, debug_hud::Tone::Normal});
        const debug_hud::Tone b_tone = binfo.mismatch ? debug_hud::Tone::Bad
                                     : (binfo.is_dev ? debug_hud::Tone::Warn : debug_hud::Tone::Good);
        sec.rows.push_back({"Build / Files", binfo.full_value, b_tone});

        snap.left_sections.push_back(std::move(sec));
    }

    // ---- LEFT 2: CONSOLE & AUDIO INTERNALS ----
    {
        debug_hud::Section sec;
        sec.title = "PS2 CORE & AUDIO";
        char buf[128];

        const bool beta_now_core = g_experimental_beta.load(std::memory_order_relaxed);
        const int eff_fmv_core = (g_fmv_upscale_env >= 0) ? g_fmv_upscale_env : (beta_now_core ? std::clamp(g_fmv_upscale, 0, 3) : 0);
        const auto fmv = ps2::fmv_stream_info();
        if (g_fmv_layer_active && fmv.active) {
            std::snprintf(buf, sizeof(buf), "HD MP4 -> %dx%d @ %.2f fps (#%llu)",
                          win_w, win_h, fmv.fps, static_cast<unsigned long long>(fmv.frame_index));
            sec.rows.push_back({"Video Decoder", buf, debug_hud::Tone::Good});
        } else if (fmv.active) {
            std::string upscaler_tag = "Native";
            if (eff_fmv_core == 3) upscaler_tag = "FMV-2Pass db" + std::to_string(g_fmv_deblock) + "/sh" + std::to_string(g_fmv_sharpness);
            else if (eff_fmv_core == 2) upscaler_tag = "FMV-Strong db" + std::to_string(g_fmv_deblock) + "/sh" + std::to_string(g_fmv_sharpness);
            else if (eff_fmv_core == 1) upscaler_tag = "FMV-Std db" + std::to_string(g_fmv_deblock) + "/sh" + std::to_string(g_fmv_sharpness);
            // FSR is not an FMV setting: it upscales the whole screen, FMVs included, whenever the FMV Enhancer is off.
            else if (g_fsr_upscale == 2) upscaler_tag = nocturne::i18n::tr("hud.video.fsr_ultra_screen", "FSR-Ultra, whole screen");
            else if (g_fsr_upscale == 1) upscaler_tag = nocturne::i18n::tr("hud.video.fsr_quality_screen", "FSR-Qual, whole screen");
            if (eff_fmv_core > 0 && g_fmv_split_pos > 0) {
                upscaler_tag += "+SPLIT " + std::to_string(std::clamp(g_fmv_split_pos, 5, 95)) + "%";
            }
            std::snprintf(buf, sizeof(buf), "IPU %ux%u -> %dx%d @ %.2f fps [%s]",
                          fmv.width, fmv.height, win_w, win_h, fmv.fps, upscaler_tag.c_str());
            sec.rows.push_back({"Video Decoder", buf,
                                (eff_fmv_core > 0 || g_fsr_upscale > 0) ? debug_hud::Tone::Good : debug_hud::Tone::Accent});
        } else {
            const char *enh_lbl = (eff_fmv_core == 3) ? "Cinema 2-Pass"
                                : (eff_fmv_core == 2) ? "Strong"
                                : (eff_fmv_core == 1) ? "Standard" : "Off";
            std::snprintf(buf, sizeof(buf), "Enh: %s  •  HD MP4 %s",
                          enh_lbl, (beta_now_core && g_hd_fmv_on) ? "ON" : "OFF");
            sec.rows.push_back({"FMV Pipeline", buf,
                                (eff_fmv_core > 0 || (beta_now_core && g_hd_fmv_on)) ? debug_hud::Tone::Accent : debug_hud::Tone::Muted});
        }

        std::snprintf(buf, sizeof(buf), "Beta %s  •  60FPS %s  •  LowLat %s  •  FastDisc %s",
                      beta_now_core ? "ON" : "OFF",
                      (beta_now_core && g_gameplay_60fps.load(std::memory_order_relaxed)) ? "ON" : "OFF",
                      (beta_now_core && g_low_latency.load(std::memory_order_relaxed)) ? "ON" : "OFF",
                      g_fast_disc ? "ON" : "OFF");
        sec.rows.push_back({"Runtime Modes", buf, beta_now_core ? debug_hud::Tone::Accent : debug_hud::Tone::Muted});

        const auto ps = g_pipe ? g_pipe->stats() : ps2sound::PipeStats{};
        const double tempo = g_pipe ? g_pipe->tempo() : 1.0;
        const double qms = g_pipe ? g_pipe->queued_ms() : g_dbg_audio_ms;
        std::snprintf(buf, sizeof(buf), "%.0f ms buf  •  tempo %.2fx%s",
                      qms, tempo, g_audio_stretch ? " (stretch)" : "");
        const debug_hud::Tone aud_tone = (qms < 8.0 || qms > 180.0) ? debug_hud::Tone::Warn : debug_hud::Tone::Good;
        sec.rows.push_back({"SPU2 Audio", buf, aud_tone});

        std::snprintf(buf, sizeof(buf), "dry %llu  •  drop %llu  •  vol %s",
                      static_cast<unsigned long long>(ps.dry),
                      static_cast<unsigned long long>(ps.dropped),
                      g_muted ? "MUTED" : (std::to_string(g_master_vol) + "%").c_str());
        sec.rows.push_back({"Audio Health", buf, (ps.dry > 0 || ps.dropped > 0) ? debug_hud::Tone::Warn : debug_hud::Tone::Muted});

        snap.left_sections.push_back(std::move(sec));
    }

    // ---- RIGHT 1: RENDERER & VISUALS ----
    {
        debug_hud::Section sec;
        sec.title = "RENDERER & VISUALS";
        char buf[160];

        std::string adapter = "Software";
        std::string backend = g_gpu_api_now;
        std::string pmode = g_present_mode;
        std::uint64_t vram_mb = 0;
        bool half_res_fx = false;
#ifdef PS2_GPU
        if (g_gpu_present) {
            if (!ps2::gs::gpu::active_adapter().empty()) adapter = ps2::gs::gpu::active_adapter();
            if (!ps2::gs::gpu::active_backend().empty()) backend = ps2::gs::gpu::active_backend();
            if (!ps2::gs::gpu::active_present_mode().empty()) pmode = ps2::gs::gpu::active_present_mode();
            vram_mb = ps2::gs::gpu::estimate_vram_bytes(static_cast<std::uint32_t>(std::max(1, g_scale_now))) / (1024ull * 1024ull);
            half_res_fx = ps2::gs::gpu::half_res_postfx_active();
        }
#endif
        sec.rows.push_back({"GPU Adapter", adapter, debug_hud::Tone::Normal});

        std::snprintf(buf, sizeof(buf), "%s  •  %s  •  Async %s  •  Bin %s",
                      backend.c_str(), pmode.c_str(),
                      g_gpu_submit_on ? "ON" : "OFF", g_gpu_binning_on ? "ON" : "OFF");
        sec.rows.push_back({"API / Sync", buf, debug_hud::Tone::Accent});

        const int int_w = 640 * std::max(1, g_scale_now);
        const int int_h = 448 * std::max(1, g_scale_now);
        std::snprintf(buf, sizeof(buf), "Win %dx%d  •  GS %dx%d (%dx%s)",
                      win_w, win_h, int_w, int_h, g_scale_now, g_adaptive_scale ? " Dyn" : "");
        sec.rows.push_back({"Resolution", buf, debug_hud::Tone::Normal});

        static const char *const kAspectShort[7] = {"4:3", "16:9", "Stretch", "Auto", "16:10", "21:9", "32:9"};
        static const char *const kAnchorShort[3] = {"Off", "UW", "All-WS"};
        std::snprintf(buf, sizeof(buf), "%s  •  Hor+ %s  •  Anchor %s  •  ~%llu MB VRAM",
                      kAspectShort[std::clamp(g_aspect_mode, 0, 6)],
                      g_true_widescreen ? "ON" : "OFF",
                      kAnchorShort[std::clamp(g_hud_anchor_mode, 0, 2)],
                      static_cast<unsigned long long>(vram_mb));
        sec.rows.push_back({"Viewport", buf, debug_hud::Tone::Muted});

        const auto vram = win_perf::query_process_vram_mb(audio_seconds());
        if (vram.valid) {
            std::snprintf(buf, sizeof(buf), "%llu / %llu MB",
                          static_cast<unsigned long long>(vram.used_mb),
                          static_cast<unsigned long long>(vram.budget_mb));
            const bool high_vram = vram.budget_mb > 0 && (vram.used_mb * 100u >= vram.budget_mb * 85u);
            sec.rows.push_back({"VRAM", buf, high_vram ? debug_hud::Tone::Warn : debug_hud::Tone::Normal});
        }

        const bool beta_fx = g_experimental_beta.load(std::memory_order_relaxed);
        std::string fx;
        if (beta_fx && g_ssaa_downsample) fx += "SSAA ";
        if (g_fsr_upscale > 0) fx += (g_fsr_upscale == 2 ? "FSR-Ultra " : "FSR-Qual ");
        if (g_cas_sharpen > 0) fx += "CAS ";
        if (g_aa_mode > 0) fx += (g_aa_mode == 2 ? "FXAA-HQ " : "FXAA ");
        if (beta_fx && g_ssao > 0) fx += "SSAO ";
        if (beta_fx && g_ssgi > 0) fx += "SSGI ";
        if (g_bloom > 0) fx += "Bloom ";
        if (beta_fx && g_filmic) fx += "Filmic ";
        if (beta_fx && g_crt_mask > 0) fx += "CRT ";
        if (g_deinterlace) fx += "Deint ";
        if (half_res_fx) fx += "[Half-Res]";
        if (fx.empty()) fx = "Stock Clean";
        else if (fx.back() == ' ') fx.pop_back();
        sec.rows.push_back({"Post-FX", fx, half_res_fx ? debug_hud::Tone::Good : debug_hud::Tone::Muted});

#ifdef PS2_GPU
        if (g_gpu_present) {
            const auto ts = ps2::gs::gpu::tex_pack_stats();
            std::snprintf(buf, sizeof(buf), "%s  •  %zu packs  •  %zu/%zu res (%.0f MB)",
                          ts.overrides_enabled ? "ON" : "OFF",
                          ts.active_packs, ts.resident_textures, ts.indexed_textures,
                          static_cast<double>(ts.resident_bytes) / (1024.0 * 1024.0));
            sec.rows.push_back({"HD Tex Packs", buf, ts.active_packs > 0 && ts.overrides_enabled ? debug_hud::Tone::Good : debug_hud::Tone::Muted});

            const std::string vbud_env = ps2::os::env("PS2_VRAM_BUDGET_MB");
            const std::string vbud_lbl = vbud_env.empty() ? "Auto" : (vbud_env + "M");
            const bool vguard_off = (ps2::os::env("PS2_VRAM_GUARD") == "0");
            const bool hwdraw_on = (ps2::os::env("PS2_GPU_HW_DRAW") == "1");
            std::snprintf(buf, sizeof(buf), "Pool %s  •  Guard %s  •  HW-Draw %s",
                          vbud_lbl.c_str(),
                          vguard_off ? "OFF" : "Auto(<=10G)",
                          hwdraw_on ? "ON" : "OFF");
            sec.rows.push_back({"VRAM / Cache", buf, debug_hud::Tone::Muted});

            if (!ps2::gs::gpu::hwgs_hud_stats().enabled) {
                sec.rows.push_back({"GS Pipeline", "Compute GS (NFG-HWGS OFF)", debug_hud::Tone::Muted});
            }
        }
#endif
        snap.right_sections.push_back(std::move(sec));
    }

#ifdef PS2_GPU
    // ---- RIGHT 1B: NFG-HWGS LIVE TELEMETRY (when NFG_HWGS=1) ----
    if (const auto hwgs = ps2::gs::gpu::hwgs_hud_stats(); hwgs.enabled) {
        debug_hud::Section sec;
        sec.title = "NFG-HWGS [BETA]";
        char buf[160];

        std::snprintf(buf, sizeof(buf), "%s  •  %ux  •  MSAA %ux  •  %u pipes",
                      hwgs.takeover ? "Takeover" : "Shadow",
                      hwgs.scale, hwgs.msaa, hwgs.compiled_pipelines);
        sec.rows.push_back({"Mode / Pipes", buf, hwgs.active ? debug_hud::Tone::Good : debug_hud::Tone::Warn});

        std::snprintf(buf, sizeof(buf), "%.1f%% HW  •  %llu/%llu batches  •  %llu shapes",
                      hwgs.hw_eligible_pct,
                      static_cast<unsigned long long>(hwgs.batches_hw),
                      static_cast<unsigned long long>(hwgs.batches_total),
                      static_cast<unsigned long long>(hwgs.shapes_hw));
        sec.rows.push_back({"Routing", buf, hwgs.hw_eligible_pct >= 80.0 ? debug_hud::Tone::Good : debug_hud::Tone::Warn});

        std::snprintf(buf, sizeof(buf), "%llu passes  •  %llu draws  •  %llu verts",
                      static_cast<unsigned long long>(hwgs.passes),
                      static_cast<unsigned long long>(hwgs.draws),
                      static_cast<unsigned long long>(hwgs.verts));
        sec.rows.push_back({"GPU Work", buf, debug_hud::Tone::Normal});

        std::snprintf(buf, sizeof(buf), "loads %llu  •  stores %llu  •  disp %llu",
                      static_cast<unsigned long long>(hwgs.loads),
                      static_cast<unsigned long long>(hwgs.stores),
                      static_cast<unsigned long long>(hwgs.displays));
        const debug_hud::Tone sync_tone = (hwgs.stores > hwgs.passes && hwgs.passes > 0) ? debug_hud::Tone::Warn : debug_hud::Tone::Accent;
        sec.rows.push_back({"VRAM Sync", buf, sync_tone});

        std::snprintf(buf, sizeof(buf), "%u targets (~%.1f MB)  •  FB: %s (%llu)",
                      hwgs.target_count, hwgs.target_vram_mb,
                      hwgs.top_fallback_reason, static_cast<unsigned long long>(hwgs.top_fallback_count));
        sec.rows.push_back({"Pool / Fallback", buf, debug_hud::Tone::Muted});

        snap.right_sections.push_back(std::move(sec));
    }
#endif
    if (const auto rtx = nfg::ps2_rtx::hud_stats(); rtx.active) {
        debug_hud::Section sec;
        sec.title = "NFG-RTX (Streamline) [BETA]";
        char buf[160];
        if (rtx.dlss_active) {
            std::snprintf(buf, sizeof(buf), "%s (%s)  |  Req: %s",
                          rtx.dlss_effective_label, rtx.dlss_status, rtx.dlss_requested_label);
        } else {
            std::snprintf(buf, sizeof(buf), "%s  |  Req: %s",
                          rtx.dlss_status, rtx.dlss_requested_label);
        }
        const debug_hud::Tone dlss_tone = rtx.dlss_active ? debug_hud::Tone::Good
            : (rtx.vram_fallback || std::strcmp(rtx.dlss_requested_label, "Off") != 0 ? debug_hud::Tone::Warn : debug_hud::Tone::Muted);
        sec.rows.push_back({"DLSS SR", buf, dlss_tone});

        if (rtx.ngx_max_w > 0) {
            std::snprintf(buf, sizeof(buf), "%ux%u -> %ux%u  |  NGX %ux%u..%ux%u",
                          rtx.render_w, rtx.render_h, rtx.output_w, rtx.output_h,
                          rtx.ngx_min_w, rtx.ngx_min_h, rtx.ngx_max_w, rtx.ngx_max_h);
        } else {
            std::snprintf(buf, sizeof(buf), "%ux%u -> %ux%u  |  Win %ux%u",
                          rtx.render_w, rtx.render_h, rtx.output_w, rtx.output_h,
                          rtx.window_w, rtx.window_h);
        }
        sec.rows.push_back({"Scale / NGX", buf, debug_hud::Tone::Normal});

        if (rtx.has_depth) {
            std::snprintf(buf, sizeof(buf), "Depth %ux%u  |  Cuts %llu  |  dL %.3f",
                          rtx.depth_w, rtx.depth_h,
                          static_cast<unsigned long long>(rtx.cut_reset_count),
                          rtx.mean_luma_delta);
        } else {
            std::snprintf(buf, sizeof(buf), "Depth Flat 0.5  |  Cuts %llu  |  dL %.3f",
                          static_cast<unsigned long long>(rtx.cut_reset_count),
                          rtx.mean_luma_delta);
        }
        sec.rows.push_back({"Depth / MVs", buf, rtx.has_depth ? debug_hud::Tone::Accent : debug_hud::Tone::Muted});

        std::snprintf(buf, sizeof(buf), "NIS %s (%d%%)  |  Reflex %s  |  Bypass %s",
                      rtx.nis_active ? "On" : "Off", rtx.nis_sharpness_pct,
                      rtx.reflex_label, rtx.bypass_fsr_ssaa ? "ON" : "OFF");
        sec.rows.push_back({"NIS / Reflex", buf, debug_hud::Tone::Normal});

        char fg_lbl[64];
        if (rtx.frame_gen_active) {
            std::snprintf(fg_lbl, sizeof(fg_lbl), "%s (%ux)", rtx.frame_gen_status, rtx.frame_gen_presented);
        } else {
            std::snprintf(fg_lbl, sizeof(fg_lbl), "%s", rtx.frame_gen_status);
        }
        const char *dxr_lbl = (rtx.dxr_tier == 11) ? "DXR 1.1" : (rtx.dxr_tier == 10 ? "DXR 1.0" : "No DXR");
        std::snprintf(buf, sizeof(buf), "FG: %s  |  %s", fg_lbl, dxr_lbl);
        sec.rows.push_back({"Frame Gen / DXR", buf, rtx.frame_gen_active ? debug_hud::Tone::Good : debug_hud::Tone::Muted});

        const char *dxr_mode = (rtx.dxr_active && rtx.dxr_triangles > 0)
            ? (rtx.dxr_half_res ? " Half-Res" : " Full-Res")
            : "";
        std::snprintf(buf, sizeof(buf), "%s%s (%u tris)  |  Shdw %s  |  Refl %s  |  RR %s",
                      rtx.dxr_status, dxr_mode, rtx.dxr_triangles,
                      rtx.rt_shadows_on ? "On" : "Off",
                      rtx.rt_reflections_on ? "On" : "Off",
                      rtx.dlss_rr_status);
        const debug_hud::Tone rt_tone = rtx.dlss_rr_active ? debug_hud::Tone::Good
            : (rtx.dxr_active ? debug_hud::Tone::Accent : debug_hud::Tone::Muted);
        sec.rows.push_back({"Ray Tracing / RR", buf, rt_tone});

        std::snprintf(buf, sizeof(buf), "%llu/%llu MB (Cap %llu)  |  %.2f ms (Up %.2f / GPU %.2f)",
                      static_cast<unsigned long long>(rtx.vram_usage_mb),
                      static_cast<unsigned long long>(rtx.vram_budget_mb),
                      static_cast<unsigned long long>(rtx.vram_cap_mb),
                      rtx.present_ms, rtx.upload_ms, rtx.gpu_exec_ms);
        sec.rows.push_back({"VRAM / Time", buf, rtx.vram_fallback ? debug_hud::Tone::Warn : debug_hud::Tone::Accent});
        snap.right_sections.push_back(std::move(sec));
    }

    // ---- RIGHT 2: SESSION, MODS & CO-OP ----
    {
        debug_hud::Section sec;
        sec.title = "SESSION, MODS & CO-OP";
        char buf[160];

        std::size_t mod_cnt = 0;
        bool dev_mode = false;
        {
            std::lock_guard<std::mutex> mlk(g_mod_mutex);
            mod_cnt = g_mod_engine.active_mod_names().size();
            dev_mode = g_mod_engine.dev_mode();
        }
        std::snprintf(buf, sizeof(buf), "%zu loaded%s", mod_cnt, dev_mode ? "  (MOD-DEV: Shift+F10)" : "");
        sec.rows.push_back({"Gameplay Mods", buf, mod_cnt > 0 ? debug_hud::Tone::Accent : debug_hud::Tone::Muted});

        std::string pad_str = "Keyboard";
        if (g_pads[0]) {
            pad_str = std::string("P1: ") + pad_kind(g_pads[0]);
            if (g_pads[1]) pad_str += std::string("  •  P2: ") + pad_kind(g_pads[1]);
        }
        sec.rows.push_back({"Input", pad_str, debug_hud::Tone::Normal});

        if (g_coop.active()) {
            const std::uint32_t rtt = g_coop.max_peer_rtt_ms();
            std::snprintf(buf, sizeof(buf), "%s  •  %s  •  RTT %u ms",
                          g_coop.has_authority() ? "AUTHORITY" : "SPECTATING",
                          g_coop.authority_owner_name().c_str(), rtt);
            const debug_hud::Tone ct = rtt > 140 ? debug_hud::Tone::Bad
                                     : (rtt > 80 ? debug_hud::Tone::Warn : debug_hud::Tone::Good);
            sec.rows.push_back({"Co-op Status", buf, ct});
            if (!g_coop.room_code().empty()) {
                sec.rows.push_back({"Co-op Room", g_coop.room_code() + "  •  " + g_coop.status_summary(), debug_hud::Tone::Accent});
            }
        } else {
            sec.rows.push_back({"Co-op", "Solo Offline", debug_hud::Tone::Muted});
        }

        snap.right_sections.push_back(std::move(sec));
    }

    // ---- RIGHT 3: LIVE GAME STATE (SH2 / SH3 Judgment Ring) ----
    if (prof == nocturne::Ps2GameProfile::Sh2 || prof == nocturne::Ps2GameProfile::Sh3) {
        auto rd32 = [](std::uint32_t addr) -> std::uint32_t {
            std::uint32_t v = 0;
            if (addr + 4u <= ps2::kRamSize) std::memcpy(&v, ps2::g_ram + addr, 4);
            return v;
        };
        std::uint32_t att = 0, hit = 0, perf = 0, miss = 0;
        if (prof == nocturne::Ps2GameProfile::Sh3) {
            att = rd32(0x00338274u); hit = rd32(0x00338278u); perf = rd32(0x0033827Cu); miss = rd32(0x00338284u);
        } else {
            att = rd32(0x002634F8u); hit = rd32(0x002634FCu); perf = rd32(0x00263504u); miss = rd32(0x00263508u);
        }
        if (att <= 1000000u && hit <= att && perf <= att && miss <= att) {
            debug_hud::Section sec;
            sec.title = "LIVE GAME STATE";
            const double pct = att > 0 ? (100.0 * static_cast<double>(hit) / static_cast<double>(att)) : 100.0;
            char buf[128];
            std::snprintf(buf, sizeof(buf), "%u/%u (%.1f%%)  •  %u Perf  •  %u Miss", hit, att, pct, perf, miss);
            sec.rows.push_back({"Judgment Ring", buf, miss == 0 ? debug_hud::Tone::Good : debug_hud::Tone::Accent});
            if (g_strict_ring) {
                sec.rows.push_back({"Strict Ring", miss == 0 ? "UNBROKEN (0 MISS)" : "BROKEN",
                                    miss == 0 ? debug_hud::Tone::Good : debug_hud::Tone::Bad});
            }
            snap.right_sections.push_back(std::move(sec));
        }
    }

    return snap;
}

// Makes the panel (the menu, Photo Mode bar, the note after it, or the compact corner FPS/Turbo HUD) for the window's size and hands it to the one who draws (or takes it away).
void menu_paint(bool show_again) {
    static debug_hud::Snapshot s_frozen_debug_snap;
    static debug_hud::FrameTimeHistory s_frozen_debug_hist;
    static bool s_frozen_debug_valid = false;
    static debug_hud::FullHudCache s_debug_hud_cache;  // F10 Full HUD card backgrounds, reused between redraws
    if (show_again) g_menu_redraw = true;
    const bool photo_bar = g_photo_mode && !g_menu.is_open() && g_photo_show_bar;
    const bool coop_hud = !g_menu.is_open() && !g_photo_mode && g_note_text.empty() && g_coop.active() && g_coop.settings().show_hud;
    const bool coop_ov_want = !g_menu.is_open() && !g_photo_mode && g_coop_overlay.has_visible_content(g_coop);
    const bool debug_full_want = !g_photo_mode && g_note_text.empty() && (g_perf_hud == 2);
    const bool hud_want = !g_menu.is_open() && !g_photo_mode && g_note_text.empty() && !debug_full_want &&
                          ((g_perf_hud == 1) || g_ring_hud || g_strict_ring || turbo_active_now() || turbo_paused_for_ring_now()) && !g_hud_text.empty();
    if (!g_menu.is_open()) {
        s_frozen_debug_valid = false;
    }
    bool mod_hud_want = false;
    bool mod_dev_want = false;
    {
        std::lock_guard<std::mutex> mlk(g_mod_mutex);
        mod_hud_want = !g_menu.is_open() && !g_photo_mode &&
                       (!g_mod_engine.hud_widgets().empty() || !g_mod_engine.canvas_cmds().empty());
        mod_dev_want = !g_menu.is_open() && g_mod_engine.dev_mode() && g_mod_dev_inspector_open;
    }
    g_overlay_on = g_menu.is_open() || photo_bar || !g_note_text.empty() || coop_hud || coop_ov_want || hud_want || debug_full_want || mod_hud_want || mod_dev_want;
    if (!g_overlay_on) {
#ifdef PS2_GPU
        if (g_gpu_present) ps2::gs::gpu::set_overlay(nullptr, 0, 0, 0, 0);
#endif
        return;
    }
    int w = 0, h = 0;
    window_pixels(w, h);
    if (g_menu.is_open()) {
        quickmenu::Values v;
        v.look = keymap::look_name(g_look);
        v.scale_now = g_scale_now;
        v.scale_next = g_scale_next;
#ifdef PS2_GPU
        v.scale_live_limit = g_gpu_present ? std::max(1, static_cast<int>(ps2::gs::gpu::live_scale_limit())) : g_scale_now;
#else
        v.scale_live_limit = g_scale_now;
#endif
        v.scale_max = max_scale_limit();
        v.scale_locked = g_scale_locked;
        v.preset_index = g_preset_index;
        v.vram_bytes_next = estimate_scale_vram(g_scale_next);
        if (g_menu.typing_scale() && !g_menu.scale_input().empty()) {
            const int typed = std::clamp(std::atoi(g_menu.scale_input().c_str()), 1, v.scale_max);
            v.vram_bytes_custom = estimate_scale_vram(typed);
        }
        v.sharp_now = g_sharp_now;
        v.sharp_next = g_sharp_next;
        v.sharp_locked = g_sharp_locked;
        v.sharp_3d_now = g_sharp_3d_now;
        v.sharp_3d_next = g_sharp_3d_next;
#ifdef PS2_GPU
        v.present_mode = g_gpu_present ? ps2::gs::gpu::active_present_mode() : g_present_mode;
        g_gpu_submit_on = ps2::gs::gpu::submit_thread_enabled();
#else
        v.present_mode = g_present_mode;
#endif
        v.aspect_mode = g_aspect_mode;
        v.true_widescreen = g_true_widescreen;
        v.fmv_keep_43 = g_fmv_keep_43;
        v.arachnophobia = g_arachnophobia;
        v.foliage_sway = g_foliage_sway;
    v.fmv_upscale = (g_fmv_upscale_env >= 0) ? g_fmv_upscale_env : g_fmv_upscale;
    v.fmv_deblock = g_fmv_deblock;
    v.fmv_sharpness = g_fmv_sharpness;
    v.fmv_split_pos = g_fmv_split_pos;
        v.gameplay_60fps = g_gameplay_60fps.load(std::memory_order_relaxed);
        v.supports_60fps = (nocturne::active_ps2_game() == nocturne::Ps2GameProfile::Sh2 ||
                            nocturne::active_ps2_game() == nocturne::Ps2GameProfile::Sh3);
        v.supports_ring_hud = (nocturne::active_ps2_game() != nocturne::Ps2GameProfile::Sh1);
        v.hud_anchor_mode = g_hud_anchor_mode;
        v.anisotropy = g_anisotropy;
        v.force_bilinear_3d = g_force_bilinear_3d;
        v.ssaa_downsample = g_ssaa_downsample;
        v.nfg_hwgs = g_nfg_hwgs;
        v.nfg_hwgs_msaa = g_nfg_hwgs_msaa;
        v.rtx_dlss = g_rtx_dlss;
        v.rtx_nis_sharpen = g_rtx_nis_sharpen;
        v.rtx_reflex = g_rtx_reflex;
        v.rtx_frame_gen = g_rtx_frame_gen;
        v.rtx_rt_shadows = g_rtx_rt_shadows;
        v.rtx_rt_reflections = g_rtx_rt_reflections;
        v.rtx_dlss_rr = g_rtx_dlss_rr;
        v.rtx_available = nfg::ps2_rtx::compiled_with_rtx() && nfg::ps2_rtx::hardware_available();
        v.rtx_active = nfg::ps2_rtx::is_active();
        v.fsr_upscale = g_fsr_upscale;
        v.cas_sharpen = g_cas_sharpen;
        v.aa_mode = g_aa_mode;
        v.lod_bias = g_lod_bias;
        v.color_temp = g_color_temp;
        v.film_grain = g_film_grain;
        v.crt_mask = g_crt_mask;
        v.brightness = g_brightness;
        v.contrast = g_contrast;
        v.saturation = g_saturation;
        v.gamma = g_gamma;
        v.scanlines = g_scanlines;
        v.deinterlace = g_deinterlace;
        v.ssao = g_ssao;
        v.bloom = g_bloom;
        v.ssgi = g_ssgi;
        v.filmic = g_filmic;
        v.vignette = g_vignette;
        v.toast_theme = g_toast_theme;
        v.button_icons = g_keys.button_icons;
        v.gpu_adapter = gpu_adapter_label(g_gpu_next);
        v.gpu_adapter_next = g_gpu_next != g_gpu_now;
        v.gpu_adapter_locked = g_gpu_locked;
        v.gpu_api = gpu_api_label(g_gpu_api_next);
        v.gpu_api_next = g_gpu_api_next != g_gpu_api_now;
        v.gpu_api_locked = g_gpu_api_locked;
        v.gpu_submit_on = g_gpu_submit_on;
#ifdef PS2_GPU
        g_gpu_binning_on = ps2::gs::gpu::gpu_binning_enabled();
#endif
        v.gpu_binning_on = g_gpu_binning_on;
        v.experimental_beta = g_experimental_beta.load(std::memory_order_relaxed);
        v.dc_badge = g_dc_badge;
        v.adaptive_scale = g_adaptive_scale;
        v.hd_textures_on = g_hd_textures_on;
        v.hd_fmv_on = g_hd_fmv_on;
        v.tex_dump_on = g_tex_dump_on;
        v.fmv_dump_on = g_fmv_dump_on;
#ifdef PS2_GPU
        {
            const auto ts = ps2::gs::gpu::tex_pack_stats();
            v.tex_dumped_count = ts.dumped_textures;
            if (ts.indexed_textures > 0) {
                char buf[96];
                std::snprintf(buf, sizeof buf, "(%zu/%zu HD, %.0f MiB)",
                              ts.resident_textures, ts.indexed_textures,
                              static_cast<double>(ts.resident_bytes) / (1024.0 * 1024.0));
                v.hd_textures_detail = buf;
            } else {
                v.hd_textures_detail = nocturne::i18n::tr("qm.packs.hd_textures_empty", "(no packs in texture_packs)");
            }
        }
#endif
        {
            const auto fs = fmvplayer::stats();
            if (fs.indexed_videos > 0) {
                v.hd_fmv_detail = "(" + std::to_string(fs.indexed_videos) + " .mp4)";
            } else {
                v.hd_fmv_detail = nocturne::i18n::tr("qm.packs.hd_fmv_empty", "(no .mp4 in video_packs)");
            }
        }
        v.fullscreen = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) != 0;
        v.perf_hud = g_perf_hud;
        v.ring_hud = g_ring_hud;
        v.strict_ring = g_strict_ring;
        v.title_perf = g_title_perf;
        v.active_slot = g_save_slot;
        v.fast_disc = g_fast_disc;
        v.active_disc = ps2::disc::active_disc();
        v.disc_count = ps2::disc::disc_count();
        v.slot_picker_on_quickkey = g_slot_picker_on_quickkey;
        v.autosave = g_autosave_on.load(std::memory_order_relaxed);
        v.turbo_speed = g_turbo_speed.load(std::memory_order_relaxed);
        v.turbo_loads = g_turbo_loads.load(std::memory_order_relaxed);
        v.stutter_log = g_stutter_recording.load(std::memory_order_relaxed);
        v.low_latency = g_low_latency.load(std::memory_order_relaxed);
        v.turbo_ring_pause = g_turbo_ring_pause.load(std::memory_order_relaxed);
        if (g_menu.on_save_states_page()) {
            for (int i = 0; i < 10; ++i) v.slots[i] = ps2::quick_slot_info(i);
            v.autosave_slot = ps2::quick_slot_info(ps2::kAutosaveSlot);
            const int sel = g_menu.selected_slot() >= 0 ? g_menu.selected_slot() : g_save_slot;
            if (sel != g_cached_thumb_slot) {
                g_cached_thumb_slot = sel;
                g_cached_thumb_rgba.clear();
                g_cached_thumb_w = g_cached_thumb_h = 0;
                const bool has_t = (sel == ps2::kAutosaveSlot) ? v.autosave_slot.has_thumb : v.slots[sel].has_thumb;
                if (has_t) ps2::quick_slot_thumbnail(sel, g_cached_thumb_rgba, g_cached_thumb_w, g_cached_thumb_h);
            }
            if (!g_cached_thumb_rgba.empty()) {
                v.slot_thumb_rgba = &g_cached_thumb_rgba;
                v.slot_thumb_w = g_cached_thumb_w;
                v.slot_thumb_h = g_cached_thumb_h;
            }
        }

        v.master_volume = g_master_vol;
    v.volume_boost = g_volume_boost;
        v.muted = g_muted;
        v.audio_device = g_audio_device.empty() ? "System Default" : g_audio_device;
        v.audio_stretch = g_audio_stretch;
        v.chime_volume = g_chime_vol.load(std::memory_order_relaxed);
        v.bgm_volume = g_bgm_vol;
        v.sfx_volume = g_sfx_vol;

        if (g_menu.on_keys_page()) {
            for (int a = 0; a < keymap::kChangeableCount; ++a) v.key_rows.push_back({keymap::action_label(a), keymap::keys_text(g_keys, a)});
            const std::string unbound_lbl = nocturne::i18n::tr("qm.keys.unbound", "Unbound");
            v.key_rows.push_back({nocturne::i18n::tr("qm.keys.quicksave_kb", "Quick Save Hotkey (Optional)"),
                                  g_hotkeys.quicksave_kb.empty() ? unbound_lbl : g_hotkeys.quicksave_kb});
            v.key_rows.push_back({nocturne::i18n::tr("qm.keys.quickload_kb", "Quick Load Hotkey (Optional)"),
                                  g_hotkeys.quickload_kb.empty() ? unbound_lbl : g_hotkeys.quickload_kb});
            v.key_note = g_key_note;
        }
        std::vector<achievements::Entry> ach_snapshot;
        {
            std::lock_guard<std::mutex> lk(g_ach_mutex);
            v.ach_unlocked = g_achievements.unlocked_count();
            v.ach_total = g_achievements.total_count();
            v.ach_points = g_achievements.points_unlocked();
            v.ach_points_total = g_achievements.points_total();
            v.ach_game = g_achievements.game_title();
            v.ach_user = g_achievements.user();
            if (g_menu.on_achievements_page()) ach_snapshot = g_achievements.entries();
        }
        v.ach_ra_on = g_experimental_beta.load(std::memory_order_relaxed) && !g_coop.active();
        if (g_menu.on_achievements_page()) v.ach_entries = &ach_snapshot;
        {
            std::lock_guard<std::mutex> mlk(g_mod_mutex);
            v.active_mod_count = static_cast<int>(g_mod_engine.active_mod_count());
            v.ach_paused = g_mod_engine.achievements_paused() || g_cheat_engine.achievements_paused();
            v.ach_paused_by = g_cheat_engine.achievements_paused()
                ? ("Cheats: " + g_cheat_engine.active_summary())
                : g_mod_engine.achievements_paused_by();
            if (g_menu.on_mods_page()) {
                v.mod_rows.clear();
                v.mod_rows.reserve(g_installed_mods.size());
                for (const auto &m : g_installed_mods) {
                    quickmenu::Values::ModRow mr{};
                    mr.folder = m.folder;
                    mr.name = m.name;
                    mr.version = m.version;
                    mr.author = m.author;
                    mr.description = m.description;
                    mr.enabled = m.enabled;
                    mr.file_count = m.file_count;
                    mr.patch_count = m.patch_count;
                    mr.script_count = m.script_count;
                    mr.settings.reserve(m.settings.size());
                    for (const auto &sd : m.settings) {
                        quickmenu::Values::ModSettingRow sr{};
                        sr.label = sd.label;
                        sr.description = sd.description;
                        sr.value = mod_engine::format_mod_setting_value(sd);
                        mr.settings.push_back(std::move(sr));
                    }
                    v.mod_rows.push_back(std::move(mr));
                }
            }
        }
        v.coop_active = g_coop.active();
        v.coop_is_host = g_coop.is_host();
        v.coop_room_code = coop::format_room_code_pretty(g_coop.room_code());
        v.coop_status = g_coop.status_summary();
        v.coop_slot_owners = g_coop.settings().slot_owner;
        v.coop_auto_turn = g_coop.settings().auto_battle_turn;
        v.coop_relay_combos = g_coop.settings().relay_combos;
        v.coop_show_hud = g_coop.settings().show_hud;
        v.coop_allow_pings = g_coop.settings().allow_pings;
        v.coop_show_chat = g_coop.settings().show_chat;
        v.coop_peer_count = g_coop.connected_peers();
        g_menu.draw(w, h, v, g_menu_picture);
    } else if (!g_note_text.empty()) {
        quickmenu::Menu::draw_note(w, h, g_note_text, g_menu_picture);
    } else if (g_photo_mode && g_photo_show_bar) {
        quickmenu::Menu::draw_photo_mode_bar(w, h, g_photo_zoom, g_photo_roll_deg,
                                             g_photo_pan_x, g_photo_pan_y, g_photo_frozen, g_photo_hide_hud, g_menu_picture);
    } else if (coop_hud) {
        const auto *b = g_coop.active_banner();
        quickmenu::Menu::draw_coop_hud(w, h, g_coop.status_summary(), g_coop.has_authority(),
                                       b ? b->title : std::string(), b ? b->subtitle : std::string(),
                                       b ? b->accent_rgba : 0xD8B458FFu, g_menu_picture);
    } else if (hud_want) {
        quickmenu::Menu::draw_perf_hud(w, h, g_hud_text, turbo_active_now(), g_menu_picture);
    } else {
        g_menu_picture.x = 0;
        g_menu_picture.y = 0;
        g_menu_picture.width = w;
        g_menu_picture.height = h;
        g_menu_picture.rgba.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0u);
    }
    if ((mod_hud_want || mod_dev_want || coop_ov_want || debug_full_want || (coop_hud && hud_want)) &&
        g_menu_picture.width > 0 && g_menu_picture.height > 0) {
        if (g_menu.is_open() && debug_full_want) {
            if (!s_frozen_debug_valid) {
                s_frozen_debug_snap = build_ps2_debug_hud_snapshot(w, h);
                s_frozen_debug_snap.subtitle += "  •  FROZEN";
                s_frozen_debug_hist = g_debug_frame_hist;
                s_frozen_debug_valid = true;
            }
            // Composite the frozen F10 Debug HUD onto the full window first, then blend the centered F1 menu on top
            // so stats stay bright & readable on the sides while F1 controls are never obscured on narrow screens.
            static std::vector<std::uint32_t> s_full_buf;
            s_full_buf.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0u);
            ui_draw::Surface msurf(s_full_buf.data(), w, h);
            debug_hud::draw_full(msurf, s_frozen_debug_snap, s_frozen_debug_hist, 0, &s_debug_hud_cache);
            for (int ry = 0; ry < g_menu_picture.height; ++ry) {
                const int dy = g_menu_picture.y + ry;
                if (dy < 0 || dy >= h) continue;
                for (int rx = 0; rx < g_menu_picture.width; ++rx) {
                    const int dx = g_menu_picture.x + rx;
                    if (dx < 0 || dx >= w) continue;
                    const std::uint32_t px = g_menu_picture.rgba[static_cast<std::size_t>(ry) * static_cast<std::size_t>(g_menu_picture.width) + static_cast<std::size_t>(rx)];
                    if ((px >> 24) != 0u) msurf.blend_px(dx, dy, px);
                }
            }
            g_menu_picture.rgba.swap(s_full_buf);
            g_menu_picture.x = 0;
            g_menu_picture.y = 0;
            g_menu_picture.width = w;
            g_menu_picture.height = h;
        } else {
            if (g_menu_picture.x != 0 || g_menu_picture.y != 0 || g_menu_picture.width != w || g_menu_picture.height != h) {
                static std::vector<std::uint32_t> s_full_buf2;
                s_full_buf2.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0u);
                for (int ry = 0; ry < g_menu_picture.height; ++ry) {
                    const int dy = g_menu_picture.y + ry;
                    if (dy < 0 || dy >= h) continue;
                    for (int rx = 0; rx < g_menu_picture.width; ++rx) {
                        const int dx = g_menu_picture.x + rx;
                        if (dx < 0 || dx >= w) continue;
                        s_full_buf2[static_cast<std::size_t>(dy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(dx)] =
                            g_menu_picture.rgba[static_cast<std::size_t>(ry) * static_cast<std::size_t>(g_menu_picture.width) + static_cast<std::size_t>(rx)];
                    }
                }
                g_menu_picture.rgba.swap(s_full_buf2);
                g_menu_picture.x = 0;
                g_menu_picture.y = 0;
                g_menu_picture.width = w;
                g_menu_picture.height = h;
            }
            ui_draw::Surface msurf(g_menu_picture.rgba.data(), g_menu_picture.width, g_menu_picture.height);
            if (mod_hud_want || mod_dev_want) {
                std::lock_guard<std::mutex> mlk(g_mod_mutex);
                if (mod_hud_want) {
                    mod_overlays::draw_canvas_commands(msurf, g_mod_engine.canvas_cmds());
                    mod_overlays::draw_hud_widgets(msurf, g_mod_engine.hud_widgets());
                }
                if (mod_dev_want) mod_overlays::draw_dev_inspector(msurf, g_mod_engine, ps2::g_ram, ps2::kRamSize);
            }
            if (coop_ov_want) {
                g_coop_overlay.draw(msurf, g_coop);
            }
            if (debug_full_want) {
                const auto snap = build_ps2_debug_hud_snapshot(w, h);
                debug_hud::draw_full(msurf, snap, g_debug_frame_hist, 0, &s_debug_hud_cache);
            } else if (coop_hud && hud_want) {
                quickmenu::Picture pill;
                quickmenu::Menu::draw_perf_hud(w, h, g_hud_text, turbo_active_now(), pill);
                for (int ry = 0; ry < pill.height; ++ry) {
                    const int dy = pill.y + ry;
                    if (dy < 0 || dy >= h) continue;
                    for (int rx = 0; rx < pill.width; ++rx) {
                        const int dx = pill.x + rx;
                        if (dx < 0 || dx >= w) continue;
                        const std::uint32_t px = pill.rgba[static_cast<std::size_t>(ry) * static_cast<std::size_t>(pill.width) + static_cast<std::size_t>(rx)];
                        if ((px >> 24) != 0u) msurf.blend_px(dx, dy, px);
                    }
                }
            }
        }
    }
    const quickmenu::Picture &p = g_menu_picture;
#ifdef PS2_GPU
    if (g_gpu_present) {
        ps2::gs::gpu::set_overlay(p.rgba.data(), static_cast<std::uint32_t>(p.width), static_cast<std::uint32_t>(p.height), static_cast<std::uint32_t>(p.x),
                                  static_cast<std::uint32_t>(p.y));
        return;
    }
#endif
    if (!g_renderer) return;
    if (!g_menu_texture || g_menu_texture_w != p.width || g_menu_texture_h != p.height) {
        if (g_menu_texture) SDL_DestroyTexture(g_menu_texture);
        // ABGR8888 is a packed format: red in the low byte of the 32-bit value, as the panel is made
        g_menu_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, p.width, p.height);
        if (g_menu_texture) SDL_SetTextureBlendMode(g_menu_texture, SDL_BLENDMODE_BLEND);
        g_menu_texture_w = p.width;
        g_menu_texture_h = p.height;
    }
    if (g_menu_texture) SDL_UpdateTexture(g_menu_texture, nullptr, p.rgba.data(), p.width * 4);
}

// the SDL renderer: the panel and toast on top of the game's picture, in window pixels (the game's picture is drawn with a logical size)
void draw_menu_sdl() {
    if ((!g_overlay_on || !g_menu_texture) && (!g_toast_picture.active || !g_toast_texture)) return;
    int lw = 0, lh = 0;
    SDL_RenderGetLogicalSize(g_renderer, &lw, &lh);
    SDL_RenderSetLogicalSize(g_renderer, 0, 0);
    if (g_overlay_on && g_menu_texture) {
        const SDL_Rect place{g_menu_picture.x, g_menu_picture.y, g_menu_picture.width, g_menu_picture.height};
        SDL_RenderCopy(g_renderer, g_menu_texture, nullptr, &place);
    }
    if (g_toast_picture.active && g_toast_texture) {
        const SDL_Rect tplace{static_cast<int>(g_toast_picture.x), static_cast<int>(g_toast_picture.y), static_cast<int>(g_toast_picture.width),
                              static_cast<int>(g_toast_picture.height)};
        SDL_RenderCopy(g_renderer, g_toast_texture, nullptr, &tplace);
    }
    if (lw && lh) SDL_RenderSetLogicalSize(g_renderer, lw, lh);
}

// the last picture once more, with the panel as it is now: the game sends no new ones while it waits
void menu_show_again() {
    g_menu_redraw = false;
#ifdef PS2_GPU
    if (g_gpu_present) {
        ps2::gs::gpu::present_again();
        return;
    }
#endif
    if (!g_renderer || !g_texture) return;
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    draw_menu_sdl();
    SDL_RenderPresent(g_renderer);
}

void open_menu(const char *why) {
    if (g_menu.is_open()) return;
    g_turbo_held.store(false, std::memory_order_relaxed);
    reload_keys_if_changed();
    g_note_text.clear();
    g_key_note.clear();
    g_menu.open();
    g_menu.set_key_rows(keymap::kChangeableCount + 2);
    if (!g_coop.active()) {
        g_menu_hold.store(true, std::memory_order_release);
        if (g_pipe) g_pipe->set_paused(true);
    }
    g_menu_opened_ticks = SDL_GetTicks();
    SDL_SetRelativeMouseMode(SDL_FALSE);  // the pointer can click the entries
    SDL_ShowCursor(SDL_ENABLE);
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    std::fprintf(stderr, "[menu] the quick menu opens (%s) at frame %llu; the game waits\n", why, static_cast<unsigned long long>(ps2::frames_run()));
    if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuOpen);
    menu_paint();
}

void close_menu(const char *why) {
    if (!g_menu.is_open()) return;
    g_menu.close();
    g_block_input[0] = g_block_input[1] = true;
    menu_paint();  // takes the panel away (shown at once, before the game's next picture)
    SDL_ShowCursor(SDL_DISABLE);
    apply_mouse_mode();
    std::fprintf(stderr, "[menu] the quick menu closes (%s) after %.1f s; the game goes on\n", why, (SDL_GetTicks() - g_menu_opened_ticks) / 1000.0);
    if (g_pipe) g_pipe->set_paused(false);
    g_menu_hold.store(false, std::memory_order_release);
    if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuClose);
}

void close_menu_if_open(const char *why) { close_menu(why); }

void enter_photo_mode(const char *why) {
    if (g_photo_mode) return;
    if (g_menu.is_open()) close_menu("Photo Mode");
    g_turbo_held.store(false, std::memory_order_relaxed);
    g_photo_mode = true;
    g_photo_frozen = true;
    g_photo_hide_hud = true;
    g_photo_show_bar = true;
    g_photo_pan_x = 0.0f;
    g_photo_pan_y = 0.0f;
    g_photo_zoom = 1.0f;
    g_photo_roll_deg = 0.0f;
    g_photo_drag_l = false;
    g_photo_drag_r = false;
    g_note_text.clear();
    apply_video_params();
    g_menu_hold.store(true, std::memory_order_release);
    g_photo_step_once.store(true, std::memory_order_release);  // redraw 1 frame immediately with 2D HUD hidden
    if (g_pipe) g_pipe->set_paused(true);
    SDL_SetRelativeMouseMode(SDL_FALSE);
    SDL_ShowCursor(SDL_ENABLE);
    std::fprintf(stderr, "[photo] Photo Mode entered (%s) at frame %llu\n", why, static_cast<unsigned long long>(ps2::frames_run()));
    menu_paint(true);
}

void exit_photo_mode(const char *why) {
    if (!g_photo_mode) return;
    g_photo_mode = false;
    g_photo_frozen = false;
    g_photo_drag_l = false;
    g_photo_drag_r = false;
    g_photo_pan_x = 0.0f;
    g_photo_pan_y = 0.0f;
    g_photo_zoom = 1.0f;
    g_photo_roll_deg = 0.0f;
    g_photo_step_once.store(false, std::memory_order_release);
    g_block_input[0] = g_block_input[1] = true;
    apply_video_params();
    menu_paint(true);
    SDL_ShowCursor(SDL_DISABLE);
    apply_mouse_mode();
    if (g_pipe) g_pipe->set_paused(false);
    g_menu_hold.store(false, std::memory_order_release);
    std::fprintf(stderr, "[photo] Photo Mode exited (%s)\n", why);
}

void set_notice(const std::string &text) {
    g_notice_text = nocturne::prompts::plain(text);  // the window title can't draw button icons
    g_notice_until = SDL_GetTicks() + 5000;
    refresh_title();
}

float active_screenshot_aspect() {
    const ps2::VideoParams vp = ps2::video_params();
    if (vp.aspect_mode == 2) return 0.0f;  // Stretch: keep native aspect
    int ww = 0, wh = 0;
    if (g_window) SDL_GetWindowSizeInPixels(g_window, &ww, &wh);
    const float win_ar = (ww > 0 && wh > 0) ? (static_cast<float>(ww) / static_cast<float>(wh)) : (16.0f / 9.0f);
    return ps2::effective_present_aspect(vp, win_ar);
}

void take_manual_screenshot() {
    std::vector<std::uint32_t> rgba;
    std::uint32_t w = 0, h = 0;
    if (!capture_clean_game_frame(rgba, w, h)) {
        set_notice("Screenshot failed: no game picture yet");
        if (g_beep_on) g_beep_request = 4;
        return;
    }
    std::filesystem::path saved;
    screenshot::save_game_async(std::move(rgba), w, h, &saved, active_screenshot_aspect());
    if (saved.empty()) {
        set_notice("Screenshot failed: could not write PNG");
        if (g_beep_on) g_beep_request = 4;
        return;
    }
    const std::string fname = ps2::os::utf8(saved.filename());
    set_notice("Screenshot saved: " + fname);
    if (g_beep_on) g_beep_request = 1;
    if (!g_menu.is_open()) {
        g_note_text = "Screenshot saved";
        g_note_until = SDL_GetTicks() + 2000;
        menu_paint(false);
    }
}

void poll_autosave_emulation() {
    if (!g_autosave_on.load(std::memory_order_relaxed)) return;
    static std::uint32_t s_frame_div = 0;
    if ((++s_frame_div & 15u) != 0u) return;  // poll every 16 frames (~0.27s) — zero overhead

    static std::string s_committed_map;
    static std::string s_pending_map;
    static int s_pending_ticks = 0;
    static std::uint32_t s_pending_battles = 0;
    static std::uint32_t s_seen_reset_gen = 0;
    static std::chrono::steady_clock::time_point s_last_autosave{};
    static bool s_has_autosaved = false;

    const std::uint32_t gen = g_autosave_reset_gen.load(std::memory_order_acquire);
    if (gen != s_seen_reset_gen) {
        s_seen_reset_gen = gen;
        s_committed_map.clear();
        s_pending_map.clear();
        s_pending_ticks = 0;
    }

    if (ps2::fmv_active()) {
        s_pending_ticks = 0;
        return;
    }

    std::string cur_map;
    std::uint32_t battles_entered = 0;

    const nocturne::Ps2GameProfile prof = nocturne::active_ps2_game();
    if (prof == nocturne::Ps2GameProfile::Sh1) {
        // Shadow Hearts (SLUS-20347): verify NTSC-U signature ("Changchun" @ 0x004CAE40) so JP/PAL never misfire
        if (ps2::ld32(0x004CAE40u) != 0x6E616843u || ps2::ld32(0x004CAE44u) != 0x6E756863u) return;
        // Live save block at 0x00100000: only autosave on field transitions when Yuri joined, playtime >= 2s, not in battle/event
        if ((ps2::ld8(0x00100280u) & 0x40u) == 0u) return;
        const std::uint32_t pt_ms = ps2::ld32(0x0010000Cu);
        if (pt_ms < 2000u || pt_ms > 3600000000u) return;
        if (ps2::ld32(0x004D6BBCu) != 0u || ps2::ld32(0x004D6C50u) != 0u) {
            s_pending_ticks = 0;
            return;
        }
        const std::uint16_t area_id = ps2::ld16(0x00100028u);
        const std::uint16_t submap_id = ps2::ld16(0x00100026u);
        if (area_id == 0u && submap_id == 0u) return;
        char map_key[24];
        std::snprintf(map_key, sizeof map_key, "%u:%u", static_cast<unsigned>(area_id), static_cast<unsigned>(submap_id));
        cur_map = map_key;
        battles_entered = ps2::ld32(0x001014A4u);
    } else if (prof == nocturne::Ps2GameProfile::Sh3) {
        // Shadow Hearts: From the New World (SLUS-21326): verified SH3CMNS + FLDa + BTL  + MENU live save block
        static constexpr char kSh3Magic[8] = {'S', 'H', '3', 'C', 'M', 'N', 'S', '\0'};
        for (int i = 0; i < 8; ++i)
            if (ps2::ld8(0x0010001Du + static_cast<std::uint32_t>(i)) != static_cast<std::uint8_t>(kSh3Magic[i])) return;
        if (ps2::ld32(0x00100100u) != 0x61444C46u || ps2::ld32(0x00100D40u) != 0x204C5442u ||
            ps2::ld32(0x00103B50u) != 0x554E454Du) return;

        const std::uint32_t pt_ms = ps2::ld32(0x00100098u);
        if (pt_ms < 2000u || pt_ms > 3600000000u) return;

        char loc_buf[17] = {};
        const std::uint32_t stage_anchor = ps2::ld32(0x003C86E0u);
        if (stage_anchor >= 0x00100030u && stage_anchor < ps2::kRamSize) {
            const std::uint32_t stage_addr = stage_anchor - 0x30u;
            for (int i = 0; i < 16; ++i) {
                const char c = static_cast<char>(ps2::ld8(stage_addr + static_cast<std::uint32_t>(i)));
                if (c == 0) break;
                if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') loc_buf[i] = c;
                else break;
            }
        }
        cur_map = loc_buf;
        if (cur_map.size() < 3u || cur_map[2] != '_') return;
        if (cur_map.rfind("OP_", 0) == 0 || cur_map.rfind("LP_", 0) == 0 || cur_map.rfind("ZZ_", 0) == 0) return;
        battles_entered = ps2::ld32(0x00102710u);
    } else {
        // Verify NTSC-U SLUS-21041 SSH_SAVE + BTL0 + MENU + FLDa live block before inspecting map ID
        static constexpr char kMagic[8] = {'S', 'S', 'H', '_', 'S', 'A', 'V', 'E'};
        for (int i = 0; i < 8; ++i)
            if (ps2::ld8(0x00100104u + static_cast<std::uint32_t>(i)) != static_cast<std::uint8_t>(kMagic[i])) return;
        if (ps2::ld32(0x00100120u) != 0x304C5442u || ps2::ld32(0x00102D1Cu) != 0x554E454Du ||
            ps2::ld32(0x001022ECu) != 0x61444C46u) return;

        const std::uint32_t pt_bits = ps2::ld32(0x00102300u);
        float playtime_sec = 0.0f;
        std::memcpy(&playtime_sec, &pt_bits, sizeof playtime_sec);
        if (!(playtime_sec >= 2.0f && playtime_sec < 1e8f)) return;

        char map_buf[17] = {};
        for (int i = 0; i < 16; ++i) map_buf[i] = static_cast<char>(ps2::ld8(0x0010230Cu + static_cast<std::uint32_t>(i)));
        cur_map = map_buf;
        if (cur_map.size() < 2 || cur_map[0] < 'A' || cur_map[0] > 'Z' || cur_map[1] < 'A' || cur_map[1] > 'Z') return;
        battles_entered = ps2::ld32(0x001015ECu);
    }

    // First valid map after boot or state load: seed without triggering an immediate overwrite
    if (s_committed_map.empty()) {
        s_committed_map = cur_map;
        s_pending_map.clear();
        s_pending_ticks = 0;
        return;
    }

    if (cur_map == s_committed_map) {
        s_pending_map.clear();
        s_pending_ticks = 0;
        return;
    }

    // Require map to stay stable for 6 polls (~1.6s) with no battle starting (ensures room fade-in is done)
    if (cur_map != s_pending_map || battles_entered != s_pending_battles) {
        s_pending_map = cur_map;
        s_pending_battles = battles_entered;
        s_pending_ticks = 1;
        return;
    }
    if (++s_pending_ticks < 6) return;

    s_committed_map = cur_map;
    s_pending_map.clear();
    s_pending_ticks = 0;

    const auto now = std::chrono::steady_clock::now();
    if (s_has_autosaved && std::chrono::duration_cast<std::chrono::seconds>(now - s_last_autosave).count() < 20) return;
    s_last_autosave = now;
    s_has_autosaved = true;
    g_autosave_trigger.store(true, std::memory_order_release);
}

// RetroAchievements, once per vblank on the emulation thread. On only with [BETA] on and outside co-op (each player's
// unlocks must come from their own play). Rules: .agents/rules/retroachievements-compliance.md.
extern "C" const char nocturne_build_version[];
extern "C" const char nocturne_build_commit[];

namespace {

nocturne::ra::SectorReader ps2_disc_reader() {
    return [](std::uint32_t lba, void *out, std::size_t bytes) -> std::size_t {
        // rcheevos asks for whole 2048-byte sectors (or less of the last one); ps2::disc reads whole sectors.
        std::uint8_t sector[2048];
        if (bytes > sizeof sector || !ps2::disc::read(lba, 1, sector)) return 0;
        std::memcpy(out, sector, bytes);
        return bytes;
    };
}

void ra_frame(bool paused) {
    const bool want = g_experimental_beta.load(std::memory_order_relaxed) && !g_coop.active();
    if (!want) {
        if (g_ra) {
            g_ra.reset();
            std::lock_guard<std::mutex> lk(g_ach_mutex);
            g_achievements.clear_list();
        }
        return;
    }
    if (!g_ra) {
        nocturne::ra::EngineLink::Setup setup;
        setup.console = nocturne::ra::Console::Ps2;
        setup.game = nocturne::active_ps2_game() == nocturne::Ps2GameProfile::Sh1 ? achievements::CatalogGame::ShadowHearts1
                     : nocturne::active_ps2_game() == nocturne::Ps2GameProfile::Sh3 ? achievements::CatalogGame::FromTheNewWorld
                                                                                     : achievements::CatalogGame::Covenant;
        setup.root = npc_duel::find_nocturne_root();
        setup.read_memory = [](std::uint32_t address, std::uint8_t *out, std::uint32_t bytes) -> std::uint32_t {
            return nocturne::ra::copy_ps2(ps2::g_ram, ps2::g_spr, address, out, bytes);
        };
        setup.list = &g_achievements;
        setup.list_mutex = &g_ach_mutex;
        setup.version = nocturne_build_version;
        setup.commit = nocturne_build_commit;
        g_ra = std::make_unique<nocturne::ra::EngineLink>(std::move(setup));
        g_ra_disc = ps2::disc::active_disc();
        if (!g_ra->start(ps2_disc_reader())) {
            // Not logged in from the launcher: keep the (inactive) link so this is not retried every frame.
            return;
        }
    }
    if (!g_ra->active()) return;
    const int disc = ps2::disc::active_disc();
    if (disc != g_ra_disc) {
        g_ra_disc = disc;
        g_ra->change_disc(ps2_disc_reader());
    }
    g_ra->frame(paused, audio_seconds());
}

}  // namespace

void poll_achievements_emulation() {
    bool ach_paused = false;
    {
        std::lock_guard<std::mutex> mlk(g_mod_mutex);
        if (g_mod_engine.active_mod_count() > 0 || g_mod_engine.dev_mode()) {
            g_mod_engine.set_input_state(g_mod_keys_mask.load(std::memory_order_relaxed),
                                         g_mod_pad_mask.load(std::memory_order_relaxed));
            if (!g_mod_engine_boot_done) {
                g_mod_engine_boot_done = true;
                g_mod_engine.on_boot(ps2::g_ram, ps2::kRamSize);
            }
            g_mod_engine.set_coop_gameplay_paused(g_coop.active() && g_coop.mod_mismatch());
            g_mod_engine.automation().set_allowed(!g_coop.active());
            g_mod_engine.on_frame(ps2::g_ram, ps2::kRamSize);
            auto toasts = g_mod_engine.take_toasts();
            for (auto &t : toasts) {
                if (g_mod_toast_pending.size() < 8) {
                    g_mod_toast_pending.push_back(std::move(t));
                    g_mod_toast_has_pending.store(true, std::memory_order_release);
                }
            }
        }
        if (g_cheat_engine.active_cheat_count() > 0) {
            g_cheat_engine.set_coop_paused(g_coop.active());
            const bool boot_pass = !g_cheat_engine_boot_done;
            g_cheat_engine_boot_done = true;
            g_cheat_engine.apply(ps2::g_ram, ps2::kRamSize, boot_pass);
        }
        ach_paused = g_mod_engine.achievements_paused() || g_cheat_engine.achievements_paused();
    }
    ra_frame(ach_paused);
    if (!ach_paused) {
        static std::uint32_t s_ach_poll_div = 0;
        if ((++s_ach_poll_div % 6u) == 0u) {
            const std::vector<std::string> newly_unlocked = g_ra ? g_ra->take_new_unlocks() : std::vector<std::string>{};
            static cards::Collection s_ps2_cards;
            static bool s_ps2_cards_loaded = false;
            static bool s_ps2_bw_seeded = false;
            static std::uint32_t s_ps2_prev_bw = 0u;
            const auto ensure_ps2_cards = [&]() -> bool {
                if (!s_ps2_cards_loaded) {
                    const auto root = npc_duel::find_nocturne_root();
                    s_ps2_cards.load(cards::Collection::default_path_for_root(root));
                    s_ps2_cards_loaded = true;
                }
                return !s_ps2_cards.file_path.empty();
            };
            const cards::SeriesGame sg =
                (g_game_title.find("New World") != std::string::npos) ? cards::SeriesGame::FromTheNewWorld
                : ((g_game_title.find("Covenant") != std::string::npos) ? cards::SeriesGame::Covenant
                                                                        : cards::SeriesGame::ShadowHearts1);

            const bool tarot_beta_on = g_experimental_beta.load(std::memory_order_relaxed);
            for (const auto &u : newly_unlocked) {
                if (tarot_beta_on && ensure_ps2_cards()) {
                    s_ps2_cards.reload_if_changed();
                    const int cat = ((ps2::frames_run() & 1u) == 0u)
                        ? static_cast<int>(cards::CardCategory::MainCharacter)
                        : static_cast<int>(cards::CardCategory::Npc);
                    const auto drop = s_ps2_cards.roll_single_card(sg, 1, "Achievement: " + u, {}, cat, false);
                    if (const auto *def = cards::find_card_def(drop.card_id)) {
                        queue_emu_notice("Soul Tarot Earned! [" + cards::variant_label(drop.rarity, drop.foil) + "] " + def->name);
                    }
                }
            }

            // Automatic Battle Victory Soul Tarot [BETA] Card Drops across SH1, Covenant, and From the New World
            if (tarot_beta_on) {
            std::uint32_t cur_bw = 0u;
            bool bw_valid = false;
            if (sg == cards::SeriesGame::ShadowHearts1) {
                cur_bw = ps2::ld32(0x001014A4u);
                bw_valid = (cur_bw < 100000u && ps2::ld32(0x00100008u) < 999999999u);
            } else if (sg == cards::SeriesGame::Covenant) {
                if (ps2::ld32(0x00100120u) == 0x304C5442u) {
                    cur_bw = ps2::ld32(0x001016E4u);
                    bw_valid = (cur_bw < 100000u);
                }
            } else if (sg == cards::SeriesGame::FromTheNewWorld) {
                if (ps2::ld32(0x00100D40u) == 0x204C5442u) {
                    cur_bw = ps2::ld32(0x00102734u);
                    bw_valid = (cur_bw < 100000u);
                }
            }
            if (bw_valid) {
                if (!s_ps2_bw_seeded) {
                    s_ps2_prev_bw = cur_bw;
                    s_ps2_bw_seeded = true;
                } else if (cur_bw > s_ps2_prev_bw && (cur_bw - s_ps2_prev_bw) <= 4u) {
                    s_ps2_prev_bw = cur_bw;
                    const std::uint32_t roll = static_cast<std::uint32_t>((ps2::frames_run() * 2654435761ull) >> 24) % 100u;
                    if (roll < 35u && ensure_ps2_cards()) {
                        s_ps2_cards.reload_if_changed();
                        const int bcat = ((roll % 5u) == 0u)
                            ? static_cast<int>(cards::CardCategory::MainCharacter)
                            : static_cast<int>(cards::CardCategory::Beast);
                        const auto drop = s_ps2_cards.roll_single_card(sg, 0, "Battle Drop", {}, bcat, false);
                        if (const auto *def = cards::find_card_def(drop.card_id)) {
                            queue_emu_notice("Soul Tarot Drop! [" + cards::variant_label(drop.rarity, drop.foil) + "] " + def->name);
                        }
                    }
                } else if (cur_bw < s_ps2_prev_bw) {
                    s_ps2_prev_bw = cur_bw;  // Save state or new game loaded
                }
            }
            }
        }
    }
    poll_autosave_emulation();
}

struct PendingAchShot {
    std::string title;
    std::vector<std::uint32_t> toast_rgba;
    std::uint32_t toast_w = 0, toast_h = 0, win_w = 0, win_h = 0, toast_x = 0, toast_y = 0;
    bool active = false;
} g_pending_ach_shot;

// PS2_SCALE_SWITCH=<vblank>,<scale>: switch the scale live once at that vblank, to test the live path without the menu.
// Runs from the window's poll and from the headless drawing loop (main.cpp), both on the drawing thread.
void scale_switch_test() {
#ifdef PS2_GPU
    static const auto test_switch = [] {
        unsigned long long at = 0, sc = 0;
        std::sscanf(ps2::os::env("PS2_SCALE_SWITCH").c_str(), "%llu,%llu", &at, &sc);
        return std::pair<unsigned long long, unsigned long long>{at, sc};
    }();
    static bool done = false;
    if (done || !test_switch.first || test_switch.second < 1 || ps2::frame_count() < test_switch.first) return;
    done = true;
    const bool ok = ps2::gs::gpu::set_live_scale(static_cast<std::uint32_t>(test_switch.second));
    g_scale_now = static_cast<int>(ps2::gs::gpu::active_scale());
    g_scale_next = g_scale_now;  // so tick_adaptive_scale does not switch back
    std::fprintf(stderr, "[scale-test] vblank %llu: live switch to %llux %s\n", static_cast<unsigned long long>(ps2::frame_count()),
                 test_switch.second, ok ? "done" : "refused");
#endif
}

void tick_adaptive_scale() {
#ifdef PS2_GPU
    scale_switch_test();
    if (!g_gpu_present || g_menu.is_open()) return;
    if (!g_adaptive_scale) {
        if (g_scale_now != g_scale_next && g_scale_next >= 1 &&
            g_scale_next <= static_cast<int>(ps2::gs::gpu::live_scale_limit())) {
            if (ps2::gs::gpu::set_live_scale(static_cast<std::uint32_t>(g_scale_next)))
                g_scale_now = static_cast<int>(ps2::gs::gpu::active_scale());
        }
        g_adaptive_high_count = g_adaptive_low_count = 0;
        return;
    }
    const int base_scale = std::min(g_scale_next, static_cast<int>(ps2::gs::gpu::live_scale_limit()));
    if (base_scale < 2) return;
    const int min_scale = std::max(1, base_scale - 1);
    const double submit_ms = ps2::gs::gpu::recent_submit_ms();
    const double q_ms = queued_ms();
    if (g_scale_now > min_scale) {
        if (submit_ms > 14.5 || (submit_ms > 11.5 && q_ms > 0.0 && q_ms < 28.0)) {
            if (++g_adaptive_high_count >= 20) {
                const int target = std::max(min_scale, g_scale_now - 1);
                if (ps2::gs::gpu::set_live_scale(static_cast<std::uint32_t>(target))) {
                    g_scale_now = static_cast<int>(ps2::gs::gpu::active_scale());
                    g_adaptive_high_count = g_adaptive_low_count = 0;
                }
            }
        } else if (g_adaptive_high_count > 0) {
            --g_adaptive_high_count;
        }
    } else if (g_scale_now < base_scale) {
        if (submit_ms > 0.0 && submit_ms < 9.5 && (q_ms <= 0.0 || q_ms >= 50.0)) {
            if (++g_adaptive_low_count >= 90) {
                if (ps2::gs::gpu::set_live_scale(static_cast<std::uint32_t>(base_scale))) {
                    g_scale_now = static_cast<int>(ps2::gs::gpu::active_scale());
                    g_adaptive_high_count = g_adaptive_low_count = 0;
                }
            }
        } else {
            g_adaptive_low_count = 0;
        }
    }
#endif
}

void tick_achievement_toast() {
    int w = 0, h = 0;
    window_pixels(w, h);
    if (w <= 0 || h <= 0) return;
#ifdef PS2_GPU
    if (g_gpu_present && g_pending_ach_shot.active) {
        std::vector<std::uint32_t> game_rgba;
        std::uint32_t gw = 0, gh = 0;
        if (ps2::gs::gpu::poll_async_game_frame(game_rgba, gw, gh)) {
            screenshot::save_achievement_async(g_pending_ach_shot.title, std::move(game_rgba), gw, gh, g_pending_ach_shot.toast_rgba,
                                               g_pending_ach_shot.toast_w, g_pending_ach_shot.toast_h, g_pending_ach_shot.win_w,
                                               g_pending_ach_shot.win_h, g_pending_ach_shot.toast_x, g_pending_ach_shot.toast_y,
                                               active_screenshot_aspect());
            g_pending_ach_shot.active = false;
            g_pending_ach_shot.toast_rgba.clear();
        }
    }
#endif
    achievements::ToastRenderSpec spec;
    achievements::ToastTickResult res;
    {
        std::lock_guard<std::mutex> lk(g_ach_mutex);
        res = g_achievements.tick_toast_step(audio_seconds(), w, h, g_toast_theme, spec);
    }
    static std::uint64_t s_toast_serial = 0;
    static int s_toast_theme = -1, s_toast_w = 0, s_toast_h = 0, s_toast_last_x = -99999;
    if (achievements::Manager::apply_toast_render(spec, g_toast_picture, s_toast_serial, s_toast_theme, s_toast_w, s_toast_h, s_toast_last_x))
        res.changed = true;
    if (res.chime && g_beep_on) g_beep_request = 5;
    if (res.changed) {
#ifdef PS2_GPU
        if (g_gpu_present) {
            if (g_toast_picture.active && !g_toast_picture.rgba.empty()) {
                ps2::gs::gpu::set_toast_overlay(g_toast_picture.rgba.data(), g_toast_picture.width, g_toast_picture.height, g_toast_picture.x,
                                                g_toast_picture.y);
            } else {
                ps2::gs::gpu::set_toast_overlay(nullptr, 0, 0, 0, 0);
            }
        }
#endif
        if (g_renderer) {
            if (g_toast_picture.active && !g_toast_picture.rgba.empty()) {
                if (!g_toast_texture || g_toast_texture_w != static_cast<int>(g_toast_picture.width) ||
                    g_toast_texture_h != static_cast<int>(g_toast_picture.height)) {
                    if (g_toast_texture) SDL_DestroyTexture(g_toast_texture);
                    g_toast_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING,
                                                        static_cast<int>(g_toast_picture.width), static_cast<int>(g_toast_picture.height));
                    if (g_toast_texture) SDL_SetTextureBlendMode(g_toast_texture, SDL_BLENDMODE_BLEND);
                    g_toast_texture_w = static_cast<int>(g_toast_picture.width);
                    g_toast_texture_h = static_cast<int>(g_toast_picture.height);
                }
                if (g_toast_texture) SDL_UpdateTexture(g_toast_texture, nullptr, g_toast_picture.rgba.data(), static_cast<int>(g_toast_picture.width * 4));
            }
        }
        if (g_menu.is_open()) g_menu_redraw = true;
    }
    if (res.take_screenshot && g_toast_picture.active && !g_toast_picture.rgba.empty()) {
#ifdef PS2_GPU
        if (g_gpu_present && ps2::gs::gpu::request_async_game_frame()) {
            g_pending_ach_shot.title = res.screenshot_title;
            g_pending_ach_shot.toast_rgba = g_toast_picture.rgba;
            g_pending_ach_shot.toast_w = g_toast_picture.width;
            g_pending_ach_shot.toast_h = g_toast_picture.height;
            g_pending_ach_shot.win_w = static_cast<std::uint32_t>(w);
            g_pending_ach_shot.win_h = static_cast<std::uint32_t>(h);
            g_pending_ach_shot.toast_x = g_toast_picture.x;
            g_pending_ach_shot.toast_y = g_toast_picture.y;
            g_pending_ach_shot.active = true;
            return;
        }
#endif
        std::vector<std::uint32_t> game_rgba;
        std::uint32_t gw = 0, gh = 0;
        if (capture_clean_game_frame(game_rgba, gw, gh)) {
            screenshot::save_achievement_async(res.screenshot_title, std::move(game_rgba), gw, gh, g_toast_picture.rgba, g_toast_picture.width,
                                               g_toast_picture.height, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), g_toast_picture.x,
                                               g_toast_picture.y, active_screenshot_aspect());
        }
    }
}

// the lines of keys.ini for these buttons, written with the keys now in force (comments and every other line stay as they are)
void write_key_lines(const std::vector<int> &actions) {
    if (actions.empty()) return;
    rewrite_keys_file(
        [&](const std::string &text) {
            std::string out = text;
            for (int a : actions) out = keymap::with_inputs(out, a, g_keys.inputs[a]);
            return out;
        },
        "new keys");
}

// the key card's and the menu's idea of a mouse button
int mouse_input(Uint8 button) {
    switch (button) {
    case SDL_BUTTON_LEFT: return keymap::kMouseLeft;
    case SDL_BUTTON_MIDDLE: return keymap::kMouseMiddle;
    case SDL_BUTTON_RIGHT: return keymap::kMouseRight;
    case SDL_BUTTON_X1: return keymap::kMouseX1;
    case SDL_BUTTON_X2: return keymap::kMouseX2;
    default: return 0;
    }
}

// The keys page waits for a key: the next key or mouse button (wheel too) is the highlighted button's new key. Esc or a controller button
// cancels. Always true for the events that belong to input (nothing reaches the game).
void save_setting(const char *key, const std::string &value, const char *what);

bool capture_event(const SDL_Event &e) {
    const int action = g_menu.key_row();
    const bool is_hotkey_row = (action == keymap::kChangeableCount || action == keymap::kChangeableCount + 1);
    if (is_hotkey_row) {
        const bool is_qs = (action == keymap::kChangeableCount);
        const char *ini_key = is_qs ? "hotkey_quicksave_kb" : "hotkey_quickload_kb";
        const char *label = is_qs ? "Quick Save Hotkey" : "Quick Load Hotkey";
        std::string &target = is_qs ? g_hotkeys.quicksave_kb : g_hotkeys.quickload_kb;
        switch (e.type) {
        case SDL_KEYDOWN: {
            if (e.key.repeat) return true;
            const SDL_Scancode sc = e.key.keysym.scancode;
            if (sc == SDL_SCANCODE_ESCAPE) {
                g_menu.stop_capture();
                g_key_note = "Nothing changed.";
                menu_paint();
                return true;
            }
            if (sc == SDL_SCANCODE_BACKSPACE || sc == SDL_SCANCODE_DELETE) {
                target.clear();
                save_setting(ini_key, "none", label);
                g_menu.stop_capture();
                g_key_note = std::string(label) + " cleared (Unbound).";
                menu_paint();
                return true;
            }
            const char *kname = SDL_GetScancodeName(sc);
            if (!kname || !*kname || nocturne::hotkeys::is_modifier_key_name(kname)) {
                return true;  // wait for non-modifier key to complete the chord
            }
            const bool kc = (e.key.keysym.mod & KMOD_CTRL) != 0;
            const bool ks = (e.key.keysym.mod & KMOD_SHIFT) != 0;
            const bool ka = (e.key.keysym.mod & KMOD_ALT) != 0;
            const std::string chord = nocturne::hotkeys::format_kb_chord(kname, kc, ks, ka);
            if (chord.empty()) return true;
            if (nocturne::hotkeys::kb_chord_is_hard_reserved(chord)) {
                g_key_note = "F1 and Escape are reserved for the Quick Menu. Press another key or Esc to cancel.";
                menu_paint();
                return true;
            }
            target = chord;
            save_setting(ini_key, chord, label);
            g_menu.stop_capture();
            g_key_note = std::string(label) + " -> " + chord;
            if (nocturne::hotkeys::kb_chord_overlaps_mod_key(chord)) {
                g_key_note += " (Note: F5-F8 also trigger Lua Mod / Co-op keys)";
            }
            std::fprintf(stderr, "[menu] hotkey: %s\n", g_key_note.c_str());
            menu_paint();
            return true;
        }
        case SDL_CONTROLLERBUTTONDOWN:
            g_menu.stop_capture();
            g_key_note = "Nothing changed.";
            menu_paint();
            return true;
        case SDL_KEYUP: case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: case SDL_MOUSEWHEEL:
        case SDL_MOUSEMOTION: case SDL_CONTROLLERBUTTONUP: case SDL_CONTROLLERAXISMOTION:
            return true;
        default:
            return false;
        }
    }
    int input = 0;
    switch (e.type) {
    case SDL_KEYDOWN:
        if (e.key.repeat) return true;
        if (e.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
            g_menu.stop_capture();
            g_key_note = "Nothing changed.";
            menu_paint();
            return true;
        }
        input = e.key.keysym.scancode;
        break;
    case SDL_MOUSEBUTTONDOWN: input = mouse_input(e.button.button); break;
    case SDL_MOUSEWHEEL: input = e.wheel.y > 0 ? keymap::kWheelUp : e.wheel.y < 0 ? keymap::kWheelDown : 0; break;
    case SDL_CONTROLLERBUTTONDOWN:
        g_menu.stop_capture();
        g_key_note = "Nothing changed.";
        menu_paint();
        return true;
    case SDL_KEYUP: case SDL_MOUSEBUTTONUP: case SDL_MOUSEMOTION: case SDL_CONTROLLERBUTTONUP: case SDL_CONTROLLERAXISMOTION: return true;
    default: return false;
    }
    if (input == 0) return true;
    std::vector<int> changed;
    std::string message;
    if (!keymap::assign_input(g_keys, action, input, changed, message)) {
        g_key_note = message;  // (it stays waiting)
    } else {
        g_menu.stop_capture();
        g_key_note = message;
        write_key_lines(changed);
        std::fprintf(stderr, "[menu] keys: %s\n", message.c_str());
    }
    menu_paint();
    return true;
}

void save_setting(const char *key, const std::string &value, const char *what) {
    rewrite_keys_file([&](const std::string &t) { return keymap::with_setting(t, key, value); }, what);
}

// The game waits while the quick menu is open, so the picture behind it stays the last frame drawn at the old scale
// until the menu closes (#21). One frame on, with the pad held neutral by the menu, draws it again at the new scale,
// the same single step Photo Mode takes when it freezes.
void redraw_behind_menu(int scale_before) {
    if (g_scale_now == scale_before || !g_menu.is_open()) return;
    if (!g_menu_hold.load(std::memory_order_acquire)) return;  // co-op keeps the game running: it redraws anyway
    g_photo_step_once.store(true, std::memory_order_release);
}

void apply_new_scale(int new_scale) {
    const int max_s = max_scale_limit();
    const int scale_before = g_scale_now;
    g_scale_next = std::clamp(new_scale, 1, max_s);
    g_keys.scale = g_scale_next;
    rewrite_keys_file([](const std::string &t) { return keymap::with_scale(t, g_scale_next); }, "resolution");
#ifdef PS2_GPU
    if (g_gpu_present && g_scale_next <= static_cast<int>(ps2::gs::gpu::live_scale_limit())) {
        if (ps2::gs::gpu::set_live_scale(static_cast<std::uint32_t>(g_scale_next)))
            g_scale_now = static_cast<int>(ps2::gs::gpu::active_scale());
    }
#endif
    redraw_behind_menu(scale_before);
    set_notice("Resolution " + std::to_string(g_scale_next) + "x (~" + quickmenu::Menu::format_bytes(estimate_scale_vram(g_scale_next)) + ")" +
               (g_scale_next == g_scale_now ? " (active now)" : " - applies on next start"));
    std::fprintf(stderr, "[menu] resolution %dx (this run: %dx, GPU safe max: %dx)\n", g_scale_next, g_scale_now, max_s);
}

void capture_slot_thumbnail() {
    std::vector<std::uint32_t> rgba;
    std::uint32_t w = 0, h = 0;
    if (capture_clean_game_frame(rgba, w, h)) ps2::quick_set_pending_thumbnail(rgba.data(), w, h);
}

void set_active_save_slot(int slot, bool show_pill) {
    g_save_slot = std::clamp(slot, 0, 9);
    g_keys.save_slot = g_save_slot;
    ps2::quick_set_active_slot(g_save_slot);
    save_setting("save_slot", std::to_string(g_save_slot), "save slot");
    if (show_pill) {
        const ps2::SaveSlotInfo info = ps2::quick_slot_info(g_save_slot);
        std::string msg = "Save Slot " + std::to_string(g_save_slot);
        if (!info.exists) msg += " (Empty)";
        else if (!info.area.empty()) msg += " (" + info.area + (info.max_level > 0 ? (" Lv" + std::to_string(info.max_level)) : "") + ")";
        set_notice(msg);
        if (!g_menu.is_open()) {
            g_note_text = msg;
            g_note_until = SDL_GetTicks() + 1800;
            menu_paint(false);
        }
    }
}

void open_save_picker_menu(quickmenu::SavePickerMode mode, const char *why) {
    if (!g_menu.is_open()) {
        reload_keys_if_changed();
        g_note_text.clear();
        g_key_note.clear();
        g_menu.open_save_picker(mode, g_save_slot);
        g_menu.set_key_rows(keymap::kChangeableCount + 2);
        g_menu_hold.store(true, std::memory_order_release);
        if (g_pipe) g_pipe->set_paused(true);
        g_menu_opened_ticks = SDL_GetTicks();
        SDL_SetRelativeMouseMode(SDL_FALSE);
        SDL_ShowCursor(SDL_ENABLE);
        g_cached_thumb_slot = -1;
        std::fprintf(stderr, "[menu] save picker opens (%s)\n", why);
    } else {
        g_menu.open_save_picker(mode, g_save_slot);
        g_cached_thumb_slot = -1;
    }
    menu_paint();
}

void do_slot_save(int slot, bool from_menu) {
    set_active_save_slot(slot, false);
    capture_slot_thumbnail();
    g_cached_thumb_slot = -1;
    if (from_menu) close_menu("Save Slot");
    g_note_wanted = true;
    ps2::quick_request_slot(ps2::QuickKey::save, g_save_slot);
}

void do_slot_load(int slot, bool from_menu) {
    const bool is_auto = (slot == ps2::kAutosaveSlot);
    if (!is_auto) set_active_save_slot(slot, false);
    if (from_menu) close_menu(is_auto ? "Load Autosave" : "Load Slot");
    g_autosave_reset_gen.fetch_add(1u, std::memory_order_release);
    g_note_wanted = true;
    ps2::quick_request_slot(ps2::QuickKey::load, is_auto ? ps2::kAutosaveSlot : g_save_slot);
    if (g_coop.active() && g_coop.has_authority()) {
        g_coop_quickload_sync_frames.store(3, std::memory_order_release);
    }
}

void apply_graphics_preset(int idx) {
    idx = std::clamp(idx, 0, g_experimental_beta.load(std::memory_order_relaxed) ? 4 : 3);
    g_preset_index = idx;
    struct PresetDef {
        const char *name;
        const char *gpu_api;
        const char *present_mode;
        int scale;
        int aspect;
        bool true_ws;
        int look;        // 0 crisp, 1 crisp_edges, 2 soft, 3 soft_edges, 4 sharp, 5 sharp_edges
        int sharp_2d;    // 0 soft, 1 sharp, 2 sharpest
        bool sharp_3d;
        int ssao;
        int bloom;
        int ssgi;
        bool filmic;
        int vignette;
        int saturation;
        bool adaptive_scale;
        bool perf_hud;
    };
    static constexpr PresetDef kPresets[5] = {
        {"Nocturne Turbo", "auto", "Immediate", 4, 1, true,  5, 2, false, 20,  0, 0, false,  0, 110, true,  true},
        {"Balanced 1080p", "auto", "Mailbox",   3, 1, true,  5, 2, false,  0,  0, 0, false,  0, 100, true,  false},
        {"Authentic PS2",  "auto", "Mailbox",   1, 0, false, 2, 0, false,  0,  0, 0, false,  0, 100, false, false},
        // sharp_3d stays off on every preset: it snaps the games' own bilinear textures to hard texel blocks (#21)
        {"4K Ultra",       "auto", "Mailbox",   6, 1, true,  5, 2, false, 30, 20, 0, true,  15, 105, true,  false},
        // Our Hardware GS at 4x with 4x MSAA; the HWGS, MSAA and post-AA choices are set below (same as the launcher).
        {"NFG Hardware",   "auto", "Mailbox",   4, 1, true,  5, 2, false,  0,  0, 0, false,  0, 100, true,  false},
    };
    const PresetDef &p = kPresets[idx];
    const bool beta_on = g_experimental_beta.load(std::memory_order_relaxed);
    const int target_scale = std::clamp(p.scale, 1, max_scale_limit());
    if (!g_scale_locked) {
        const int scale_before = g_scale_now;
        g_scale_next = target_scale;
        g_keys.scale = g_scale_next;
#ifdef PS2_GPU
        if (g_gpu_present && g_scale_next <= static_cast<int>(ps2::gs::gpu::live_scale_limit())) {
            if (ps2::gs::gpu::set_live_scale(static_cast<std::uint32_t>(g_scale_next)))
                g_scale_now = static_cast<int>(ps2::gs::gpu::active_scale());
        }
#endif
        redraw_behind_menu(scale_before);
    }
    if (!g_gpu_api_locked) {
        g_gpu_api_next = p.gpu_api;
        g_keys.gpu_api = g_gpu_api_next;
    }
    g_present_mode = p.present_mode;
    g_keys.present_mode = g_present_mode;
#ifdef PS2_GPU
    if (g_gpu_present) ps2::gs::gpu::set_present_mode(g_present_mode);
    ps2::gs::gpu::set_gpu_binning_enabled(true);
#endif
    g_gpu_binning_on = true;
    g_keys.gpu_binning = 1;
    g_aspect_mode = p.aspect;
    g_keys.aspect = g_aspect_mode;
    g_true_widescreen = p.true_ws;
    g_keys.true_widescreen = g_true_widescreen ? 1 : 0;
    g_keys.fps_cap = "60";
    g_keys.fps_speed_sync = 1;
    if (!g_look_forced) {
        g_look = p.look;
        g_keys.look = g_look;
        ps2::set_video_options(static_cast<std::uint32_t>(g_look));
    }
    if (!g_sharp_locked) {
        g_sharp_next = p.sharp_2d;
        g_keys.sharp_2d = g_sharp_next;
    }
    g_sharp_3d_next = p.sharp_3d;
    g_keys.sharp_3d = g_sharp_3d_next ? 1 : 0;
    g_ssao = beta_on ? p.ssao : 0;
    g_bloom = p.bloom;
    g_ssgi = beta_on ? p.ssgi : 0;
    g_filmic = beta_on && p.filmic;
    g_vignette = p.vignette;
    g_saturation = p.saturation;
    g_brightness = 0;
    g_contrast = 100;
    g_gamma = 100;
    g_scanlines = 0;
    g_deinterlace = true;
    g_keys.ssao = g_ssao;
    g_keys.bloom = g_bloom;
    g_keys.ssgi = g_ssgi;
    g_keys.filmic = g_filmic ? 1 : 0;
    g_keys.vignette = g_vignette;
    g_keys.saturation = g_saturation;
    g_keys.brightness = g_brightness;
    g_keys.contrast = g_contrast;
    g_keys.gamma = g_gamma;
    g_keys.scanlines = g_scanlines;
    g_keys.deinterlace = 1;
    g_adaptive_scale = p.adaptive_scale;
    g_keys.adaptive_scale = g_adaptive_scale ? 1 : 0;
    g_perf_hud = p.perf_hud ? 1 : 0;
    g_keys.perf_hud = g_perf_hud;
    g_audio_stretch = true;
    g_keys.audio_stretch = 1;
    const bool hwgs_was = g_nfg_hwgs;
    const int msaa_was = g_nfg_hwgs_msaa;
    if (idx == 4) {
        // MSAA smooths the edges, so no FXAA (it blurs text) and no FSR (the picture is already rendered at 4x).
        g_nfg_hwgs = true;
        g_nfg_hwgs_msaa = 4;
        g_keys.nfg_hwgs = 1;
        g_keys.nfg_hwgs_msaa = 4;
        g_fsr_upscale = 0;
        g_cas_sharpen = 25;
        g_aa_mode = 0;
        g_keys.fsr_upscale = 0;
        g_keys.cas_sharpen = 25;
        g_keys.aa_mode = 0;
    }
    apply_video_params();
    apply_audio_settings();
    static const char *const kAspectWords[7] = {"4:3", "16:9", "stretch", "auto", "16:10", "21:9", "32:9"};
    rewrite_keys_file([&](const std::string &t) {
        std::string s = keymap::with_scale(t, g_scale_next);
        s = keymap::with_gpu_api(s, g_gpu_api_next);
        s = keymap::with_look(s, g_look);
        s = keymap::with_sharp_2d(s, g_sharp_next);
        s = keymap::with_setting(s, "sharp_3d", g_sharp_3d_next ? "on" : "off");
        s = keymap::with_setting(s, "present_mode", g_present_mode);
        s = keymap::with_setting(s, "gpu_binning", "on");
        s = keymap::with_setting(s, "aspect", kAspectWords[g_aspect_mode]);
        s = keymap::with_setting(s, "true_widescreen", g_true_widescreen ? "on" : "off");
        s = keymap::with_setting(s, "fps_cap", "60");
        s = keymap::with_setting(s, "fps_speed_sync", "on");
        s = keymap::with_setting(s, "ssao", std::to_string(g_ssao));
        s = keymap::with_setting(s, "bloom", std::to_string(g_bloom));
        s = keymap::with_setting(s, "ssgi", std::to_string(g_ssgi));
        s = keymap::with_setting(s, "filmic", g_filmic ? "on" : "off");
        s = keymap::with_setting(s, "vignette", std::to_string(g_vignette));
        s = keymap::with_setting(s, "saturation", std::to_string(g_saturation));
        s = keymap::with_setting(s, "brightness", "0");
        s = keymap::with_setting(s, "contrast", "100");
        s = keymap::with_setting(s, "gamma", "100");
        s = keymap::with_setting(s, "scanlines", "0");
        s = keymap::with_setting(s, "deinterlace", "on");
        s = keymap::with_setting(s, "adaptive_scale", g_adaptive_scale ? "on" : "off");
        s = keymap::with_setting(s, "perf_hud", debug_hud::mode_config_value(g_perf_hud));
        s = keymap::with_setting(s, "audio_stretch", "on");
        if (idx == 4) {
            s = keymap::with_setting(s, "nfg_hwgs", "on");
            s = keymap::with_setting(s, "nfg_hwgs_msaa", "4");
            s = keymap::with_setting(s, "fsr_upscale", "off");
            s = keymap::with_setting(s, "cas_sharpen", "25");
            s = keymap::with_setting(s, "aa_mode", "off");
        }
        return s;
    }, "performance preset");
    bool hwgs_needs_restart = (g_nfg_hwgs != hwgs_was) || (g_nfg_hwgs_msaa != msaa_was);
#ifdef PS2_GPU
    if (idx == 4 && !ps2::gs::gpu::hwgs_hud_stats().enabled) hwgs_needs_restart = true;  // on in keys.ini, not running yet
#endif
    const bool needs_restart = (g_scale_next != g_scale_now) || (g_gpu_api_next != g_gpu_api_now) ||
                               (g_sharp_next != g_sharp_now) || (g_sharp_3d_next != g_sharp_3d_now) || hwgs_needs_restart;
    set_notice(std::string("Applied preset: ") + p.name + (needs_restart ? " (some options apply on next start)" : " (all active now)"));
    std::fprintf(stderr, "[menu] applied preset %s (scale=%dx, api=%s, present=%s)\n",
                 p.name, g_scale_next, g_gpu_api_next.c_str(), g_present_mode.c_str());
}

// what an entry does; step is -1 or 1 for left and right (Enter and a click pass from_choose = true)
void menu_command(quickmenu::Command c, int step, bool from_choose = false) {
    using quickmenu::Command;
    switch (c) {
    case Command::none: menu_paint(); return;
    case Command::open_settings:
    case Command::open_achievements: menu_paint(); return;
    case Command::open_mods: {
        const std::filesystem::path gdir = ps2::os::path(ps2::g_options.game_dir);
        {
            std::lock_guard<std::mutex> mlk(g_mod_mutex);
            g_installed_mods = mod_engine::Engine::scan_installed_mods(gdir, g_keys.active_mods);
            g_menu.set_mod_rows(static_cast<int>(g_installed_mods.size()));
        }
        menu_paint();
        return;
    }
    case Command::mod_toggle: {
        const int idx = g_menu.selected_mod();
        const std::filesystem::path gdir = ps2::os::path(ps2::g_options.game_dir);
        std::string msg;
        {
            std::lock_guard<std::mutex> mlk(g_mod_mutex);
            if (idx >= 0 && idx < static_cast<int>(g_installed_mods.size())) {
                auto &m = g_installed_mods[static_cast<std::size_t>(idx)];
                m.enabled = !m.enabled;
                g_keys.active_mods = mod_engine::Engine::serialize_active_mods(g_installed_mods);
                g_mod_engine.load_from_game_dir(gdir, g_keys.active_mods, true);
                g_mod_engine_boot_done = false;
                g_mods_active.store(g_mod_engine.active_mod_count() > 0 || g_mod_engine.dev_mode(),
                                    std::memory_order_release);
#ifdef PS2_GPU
                ps2::gs::gpu::set_mod_tex_dirs(g_mod_engine.texture_override_dirs());
#endif
                fmvplayer::set_extra_dirs(g_mod_engine.video_override_dirs());
                if (g_coop.active()) {
                    g_coop.set_local_mod_manifest(g_mod_engine.coop_gameplay_hash(), g_mod_engine.coop_gameplay_summary());
                }
                msg = m.name + (m.enabled ? ": ON" : ": OFF");
                if (m.file_count > 0) msg += " (restart needed for Layer 1 file overrides)";
                else if (m.patch_count > 0 || m.script_count > 0) msg += " (applied live)";
            }
        }
        if (!msg.empty()) {
            save_setting("active_mods", g_keys.active_mods, "gameplay mods");
            set_notice(msg);
            menu_paint();
        }
        return;
    }
    case Command::mod_open_settings: {
        if (step < 0) return;
        const int idx = g_menu.selected_mod();
        int setting_count = 0;
        {
            std::lock_guard<std::mutex> mlk(g_mod_mutex);
            if (idx >= 0 && idx < static_cast<int>(g_installed_mods.size())) {
                setting_count = static_cast<int>(g_installed_mods[static_cast<std::size_t>(idx)].settings.size());
            }
        }
        if (setting_count > 0) {
            g_menu.enter_mod_settings(idx, setting_count);
            menu_paint();
        }
        return;
    }
    case Command::mod_setting_step: {
        const int midx = g_menu.active_mod_settings_index();
        const int sidx = g_menu.selected_mod_setting();
        std::string msg;
        {
            std::lock_guard<std::mutex> mlk(g_mod_mutex);
            if (midx >= 0 && midx < static_cast<int>(g_installed_mods.size())) {
                auto &m = g_installed_mods[static_cast<std::size_t>(midx)];
                if (sidx >= 0 && sidx < static_cast<int>(m.settings.size())) {
                    auto &sd = m.settings[static_cast<std::size_t>(sidx)];
                    mod_engine::step_mod_setting(sd, step == 0 ? 1 : step);
                    g_mod_engine.apply_mod_settings_live(m.folder, m.settings, ps2::g_ram, ps2::kRamSize);
                    msg = sd.label + ": " + mod_engine::format_mod_setting_value(sd);
                }
            }
        }
        if (!msg.empty()) {
            set_notice(msg);
            menu_paint();
        }
        return;
    }
    case Command::mod_settings_reset: {
        const int midx = g_menu.active_mod_settings_index();
        std::string msg;
        {
            std::lock_guard<std::mutex> mlk(g_mod_mutex);
            if (midx >= 0 && midx < static_cast<int>(g_installed_mods.size())) {
                auto &m = g_installed_mods[static_cast<std::size_t>(midx)];
                mod_engine::reset_mod_settings(m.settings);
                g_mod_engine.apply_mod_settings_live(m.folder, m.settings, ps2::g_ram, ps2::kRamSize);
                msg = "Reset " + m.name + " settings to defaults";
            }
        }
        if (!msg.empty()) {
            set_notice(msg);
            menu_paint();
        }
        return;
    }
    case Command::open_save_states:
        g_cached_thumb_slot = -1;
        g_menu.select_slot(g_save_slot);
        menu_paint();
        return;
    case Command::resume: close_menu("Resume"); return;
    case Command::save:
        do_slot_save(g_save_slot, true);
        return;
    case Command::load:
        do_slot_load(g_save_slot, true);
        return;
    case Command::slot_save: {
        const int s = g_menu.selected_slot();
        if (s == ps2::kAutosaveSlot) {
            set_notice("Autosave updates automatically on area transitions (save to Slots 0-9 instead)");
            menu_paint();
            return;
        }
        if (s >= 0) {
            const auto info = ps2::quick_slot_info(s);
            if (info.exists && !g_menu.arm_slot_save()) {
                set_notice(nocturne::i18n::tr_fmt("qm.saves.overwrite_again", "Press {0} again to OVERWRITE this slot!",
                                                  {nocturne::prompts::act(nocturne::prompts::Act::Save)}));
                menu_paint();
                return;
            }
            g_menu.clear_slot_armed();
            do_slot_save(s, true);
        }
        return;
    }
    case Command::slot_load: {
        const int s = g_menu.selected_slot();
        if (s >= 0) {
            const auto info = ps2::quick_slot_info(s);
            if (!info.exists && !(s == 0 && !ps2::quick_newest_state().empty())) {
                set_notice(s == ps2::kAutosaveSlot ? "No area autosave yet" : ("Slot " + std::to_string(s) + " is empty"));
                if (g_beep_on) g_beep_request = 4;
                menu_paint();
                return;
            }
            g_menu.clear_slot_armed();
            do_slot_load(s, true);
        }
        return;
    }
    case Command::slot_delete: {
        const int s = g_menu.selected_slot();
        if (s >= 0) {
            const std::string lbl = (s == ps2::kAutosaveSlot) ? "Autosave" : ("Slot " + std::to_string(s));
            const auto info = ps2::quick_slot_info(s);
            if (!info.exists) {
                set_notice(lbl + " is already empty");
                break;
            }
            if (!g_menu.arm_slot_delete()) {
                set_notice(nocturne::i18n::tr_fmt("qm.saves.delete_again", "Press {0} again to DELETE this slot!",
                                                  {nocturne::prompts::act(nocturne::prompts::Act::Delete)}));
                break;
            }
            if (ps2::quick_delete_slot(s)) {
                g_cached_thumb_slot = -1;
                set_notice("Deleted " + lbl);
                if (g_beep_on) g_beep_request = 3;
            }
        }
        break;
    }
    case Command::photo_mode:
        enter_photo_mode("Quick Menu");
        return;
    case Command::screenshot:
        take_manual_screenshot();
        break;
    case Command::bug_snapshot: {
        const std::filesystem::path gdir = ps2::os::path(ps2::g_options.game_dir);
        const std::filesystem::path bug_dir = ingame_bug::resolve_bug_reports_dir(gdir);
        const std::string slug = gdir.filename().empty() ? "ps2" : ps2::os::utf8(gdir.filename());
        const std::string stem = "ingame_" + slug + "_" + ingame_bug::timestamp_stamp();

        ingame_bug::SnapshotInfo snap;
        snap.game_title = g_game_title;
        snap.game_slug = slug;
        const auto prof = nocturne::active_ps2_game();
        const int d_cur = std::max(1, ps2::disc::active_disc() + 1);
        snap.serial = (prof == nocturne::Ps2GameProfile::Sh1) ? "SLUS-20347"
                    : (prof == nocturne::Ps2GameProfile::Sh3) ? "SLUS-21326"
                                                              : (d_cur == 2 ? "SLUS-21044" : "SLUS-21041");
        snap.disc_label = g_dc_badge.empty() ? ("Disc " + std::to_string(d_cur)) : g_dc_badge;
        snap.frame_count = ps2::frames_run();
        snap.experimental_beta = g_experimental_beta.load(std::memory_order_relaxed);
        snap.coop_active = g_coop.active();
        const auto fstats = g_debug_frame_hist.compute_stats();
        snap.fps = g_dbg_fps > 0.1 ? g_dbg_fps : static_cast<double>(fstats.fps_avg);
        snap.fps_1pct = fstats.count > 0 ? static_cast<double>(fstats.fps_1pct_low) : snap.fps;
        snap.avg_frame_ms = static_cast<double>(fstats.avg_ms);
        snap.max_frame_ms = static_cast<double>(fstats.max_ms);
        snap.api_and_sync = g_gpu_api_now + " / " + g_present_mode + (g_gpu_binning_on ? " / Bin ON" : " / Bin OFF");
        snap.resolution = std::to_string(g_scale_now) + "x";
        static constexpr const char *kAspNames[7] = {"4:3", "16:9", "Stretch", "Auto", "16:10", "21:9", "32:9"};
        snap.aspect_and_ws = std::string(kAspNames[std::clamp(g_aspect_mode, 0, 6)]) + (g_true_widescreen ? " (Hor+ ON)" : " (Hor+ OFF)");
        {
            char gflags[256]{};
            std::snprintf(gflags, sizeof(gflags),
                          "AF %dx | 3D Bilinear %s | Sharp 3D %s | LOD %+.1f | SSAA %s | 60FPS %s | FMV Enh %d | Adaptive Scale %s",
                          g_anisotropy,
                          g_force_bilinear_3d ? "ON" : "OFF",
                          g_sharp_3d_now ? "ON" : "OFF",
                          static_cast<double>(g_lod_bias) * 0.1,
                          (snap.experimental_beta && g_ssaa_downsample) ? "ON" : "OFF",
                          g_gameplay_60fps.load(std::memory_order_relaxed) ? "ON" : "OFF",
                          (g_fmv_upscale_env >= 0) ? g_fmv_upscale_env : (snap.experimental_beta ? g_fmv_upscale : 0),
                          g_adaptive_scale ? "ON" : "OFF");
            snap.extra_graphics = gflags;
            if (const std::string rtx_diag = nfg::ps2_rtx::format_diagnostic_line(); !rtx_diag.empty()) {
                snap.extra_graphics += " | ";
                snap.extra_graphics += rtx_diag;
            }
            static constexpr const char *kEnvKeys[] = {
                "NFG_HWGS", "NFG_HWGS_TAKEOVER", "NFG_HWGS_MSAA",
                "PS2_GPU_HW", "PS2_GPU_HW_DUAL", "PS2_GPU_BACKEND",
                "PS2_GPU_SUBMIT_THREAD", "PS2_GPU_TRUSTED",
                "PS2_VRAM_GUARD", "PS2_VRAM_BUDGET_MB", "PS2_TEX_HOT_RELOAD"
            };
            std::string env_summary;
            for (const char *ek : kEnvKeys) {
                const std::string ev = ps2::os::env(ek);
                if (!ev.empty()) {
                    if (!env_summary.empty()) env_summary += ' ';
                    env_summary += ek;
                    env_summary += '=';
                    env_summary += ev;
                }
            }
            snap.renderer_env = env_summary.empty() ? "default" : env_summary;
            snap.log_dir = gdir / "logs";
        }
#ifdef PS2_GPU
        snap.gpu_adapter = ps2::gs::gpu::active_adapter();
        snap.gpu_diagnostics_md = ps2::gs::gpu::format_diagnostic_markdown();
        if (const std::string rtx_diag = nfg::ps2_rtx::format_diagnostic_line(); !rtx_diag.empty()) {
            if (!snap.gpu_diagnostics_md.empty()) snap.gpu_diagnostics_md += "\n";
            snap.gpu_diagnostics_md += "- " + rtx_diag;
        }
        const auto tps = ps2::gs::gpu::tex_pack_stats();
        snap.hd_tex_packs = g_hd_textures_on
            ? ("ON (" + std::to_string(tps.active_packs) + " packs, " + std::to_string(tps.resident_textures) + "/" + std::to_string(tps.indexed_textures) + " res)")
            : "OFF";
#endif
        snap.hd_fmv_packs = g_hd_fmv_on ? ("ON (" + std::to_string(fmvplayer::stats().indexed_videos) + " videos)") : "OFF";
        {
            std::lock_guard<std::mutex> mlk(g_mod_mutex);
            snap.active_mods = g_mod_engine.active_mod_count() > 0
                ? (std::to_string(g_mod_engine.active_mod_count()) + " loaded")
                : "None";
            snap.active_cheats = g_cheat_engine.active_cheat_count() > 0
                ? (std::to_string(g_cheat_engine.active_cheat_count()) + " active (" + g_cheat_engine.active_summary() + ")")
                : "None";
        }
        if (g_pipe) {
            const auto ps = g_pipe->stats();
            snap.audio_status = std::string(g_audio_stretch ? "Stretch ON" : "Stretch OFF") +
                " | dry " + std::to_string(ps.dry) + " | drop " + std::to_string(ps.dropped);
        }

        // Capture clean PNG right alongside the .md report in bug_reports/
        std::vector<std::uint32_t> rgba;
        std::uint32_t sw = 0, sh = 0;
        if (capture_clean_game_frame(rgba, sw, sh) && sw > 0 && sh > 0) {
            std::error_code ec;
            std::filesystem::create_directories(bug_dir, ec);
            const std::filesystem::path png_path = bug_dir / (stem + ".png");
            if (screenshot::write_png(png_path, rgba.data(), sw, sh)) {
                snap.screenshot_filename = stem + ".png";
            }
        }
        std::filesystem::path md_path;
        std::string md_body;
        if (ingame_bug::write_snapshot_markdown(bug_dir, stem, snap, &md_path, &md_body)) {
            const bool copied = (!md_body.empty() && SDL_SetClipboardText(md_body.c_str()) == 0);
            std::error_code aec;
            const std::filesystem::path abs_md = std::filesystem::absolute(md_path, aec);
            const std::string display_md = ps2::os::utf8(aec ? md_path : abs_md);
            g_menu.open_bug_snapshot_result(true, display_md, snap.screenshot_filename, copied);
            set_notice("Bug Snapshot saved -> bug_reports/" + stem + ".md");
            if (g_beep_on) g_beep_request = 1;
            menu_paint();
        } else {
            g_menu.open_bug_snapshot_result(false, "", "", false,
                "Could not write to bug_reports/ folder — check folder permissions.");
            set_notice("Bug Snapshot failed: could not write to bug_reports/");
            if (g_beep_on) g_beep_request = 4;
            menu_paint();
        }
        break;
    }
    case Command::bug_open_folder: {
        const std::filesystem::path gdir = ps2::os::path(ps2::g_options.game_dir);
        const std::filesystem::path bug_dir = ingame_bug::resolve_bug_reports_dir(gdir);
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
        set_notice("Opened bug_reports/ in Explorer");
        break;
    }
    case Command::bug_open_github: {
        ingame_bug::open_github_bug_form();
        set_notice("Opened GitHub Bug Report form in browser");
        break;
    }
    case Command::experimental_beta: {
        const bool next = !g_experimental_beta.load(std::memory_order_relaxed);
        g_experimental_beta.store(next, std::memory_order_relaxed);
        g_keys.experimental_beta = next ? 1 : 0;
        save_setting("experimental_beta", next ? "on" : "off", "experimental beta");
        if (!next) g_turbo_toggled.store(false, std::memory_order_relaxed);
        g_film_grain = next ? std::clamp(g_keys.film_grain, 0, 100) : 0;
        g_fmv_keep_43 = next && (g_keys.fmv_keep_43 != 0);
        g_arachnophobia = next && (g_keys.arachnophobia != 0);
        apply_arachnophobia();
        g_foliage_sway = next && (g_keys.foliage_sway != 0);
        apply_foliage_sway();
        g_fmv_upscale = next ? std::clamp(g_keys.fmv_upscale, 0, 3) : 0;
        if (!next || g_fmv_upscale == 0) g_fmv_split_pos = 0;
        g_gameplay_60fps.store(next && (g_keys.gameplay_60fps != 0), std::memory_order_relaxed);
        g_ssaa_downsample = next && (g_keys.ssaa_downsample != 0);
        nocturne::prompts::configure(g_keys.button_icons, next);
        g_nfg_hwgs = next && (g_keys.nfg_hwgs != 0);
        g_rtx_dlss = (g_rtx_dlss_env >= 0) ? g_rtx_dlss_env : (next ? std::clamp(g_keys.rtx_dlss, 0, 5) : 0);
        g_rtx_nis_sharpen = (next || g_rtx_dlss_env > 0) ? std::clamp(g_keys.rtx_nis_sharpen, 0, 100) : 0;
        g_rtx_reflex = next ? std::clamp(g_keys.rtx_reflex, 0, 2) : 0;
        g_rtx_frame_gen = next && (g_keys.rtx_frame_gen != 0);
        g_rtx_rt_shadows = (g_rtx_rt_shadows_env >= 0) ? (g_rtx_rt_shadows_env != 0) : (next && g_keys.rtx_rt_shadows != 0);
        g_rtx_rt_reflections = (g_rtx_rt_reflections_env >= 0) ? (g_rtx_rt_reflections_env != 0) : (next && g_keys.rtx_rt_reflections != 0);
        g_rtx_dlss_rr = (g_rtx_dlss_rr_env >= 0) ? (g_rtx_dlss_rr_env != 0) : (next && g_keys.rtx_dlss_rr != 0);
        if (nfg::ps2_rtx::is_active()) {
            nfg::ps2_rtx::Settings rs{g_rtx_dlss, g_rtx_nis_sharpen, g_rtx_reflex, g_rtx_frame_gen,
                                    g_rtx_rt_shadows, g_rtx_rt_reflections, g_rtx_dlss_rr,
                                    g_present_mode == "Fifo"};
            nfg::ps2_rtx::apply_live_settings(rs);
        }
        g_crt_mask = next ? std::clamp(g_keys.crt_mask, 0, 2) : 0;
        g_scanlines = next ? std::clamp(g_keys.scanlines, 0, 100) : 0;
        g_ssao = next ? std::clamp(g_keys.ssao, 0, 100) : 0;
        g_ssgi = next ? std::clamp(g_keys.ssgi, 0, 100) : 0;
        g_filmic = next && (g_keys.filmic != 0);
        g_hd_textures_on = next && (g_keys.hd_textures != 0);
        g_hd_fmv_on = next && (g_keys.hd_fmv != 0);
        g_tex_dump_on = next && (g_keys.tex_dump != 0);
        g_fmv_dump_on = next && (g_keys.fmv_dump != 0);
        const bool prev_low_lat = g_low_latency.load(std::memory_order_relaxed);
        const bool new_low_lat = next && (g_keys.low_latency != 0);
        g_turbo_loads.store(next && (g_keys.turbo_loads != 0), std::memory_order_relaxed);
        if (!next) g_load_turbo_active.store(false, std::memory_order_relaxed);
        if (!next && g_stutter_recording.load(std::memory_order_relaxed)) stutter_stop();  // Beta off: the recording ends with its summary
        g_low_latency.store(new_low_lat, std::memory_order_relaxed);
        g_turbo_ring_pause.store(next && (g_keys.turbo_ring_pause != 0), std::memory_order_relaxed);
#ifdef PS2_GPU
        ps2::gs::gpu::set_tex_overrides_enabled(g_hd_textures_on);
        ps2::gs::gpu::set_tex_dump_enabled(g_tex_dump_on);
        if (g_gpu_present) ps2::gs::gpu::set_low_latency(new_low_lat);
#endif
        if (new_low_lat != prev_low_lat) {
            reopen_audio_device(g_audio_device);
        }
        fmvplayer::set_enabled(g_hd_fmv_on);
        apply_video_params();
        {
            std::lock_guard<std::mutex> mlk(g_mod_mutex);
            g_cheat_engine_boot_done = false;
            const std::filesystem::path gdir = ps2::os::path(ps2::g_options.game_dir);
            g_cheat_engine.load(gdir, /*is_ps1=*/false, g_keys.active_cheats, next && !g_coop.active());
            if (!next) {
                g_mod_engine.clear();
            }
        }
        set_notice(next
            ? nocturne::i18n::tr("qm.beta.toast_on", "Experimental / Beta Features: ON (Use at your own risk)")
            : nocturne::i18n::tr("qm.beta.toast_off", "Experimental / Beta Features: OFF (Safe Greenlit Mode)"));
        break;
    }
    case Command::gfx_preset:
        if (!from_choose) {
            const int n = g_experimental_beta.load(std::memory_order_relaxed) ? 5 : 4;  // NFG Hardware is Beta
            g_preset_index = ((g_preset_index % n) + step % n + n) % n;
            static const char *const kNames[5] = {"Nocturne Turbo", "Balanced 1080p", "Authentic PS2", "4K Ultra", "NFG Hardware"};
            set_notice(nocturne::i18n::tr_fmt("qm.graphics.preset_selected", "Preset selected: {0} (press {1} to apply)",
                                              {kNames[g_preset_index], nocturne::prompts::act(nocturne::prompts::Act::Enter)}));
        } else {
            apply_graphics_preset(g_preset_index);
        }
        break;
    case Command::scale_pow2: {
        if (g_scale_locked) {
            set_notice("The resolution is set by PS2_SCALE; remove it to choose here");
            break;
        }
        const int max_s = max_scale_limit();
        std::vector<int> pows;
        for (int s = 1; s <= max_s && s <= 64; s *= 2) pows.push_back(s);
        if (pows.empty()) pows.push_back(1);
        int idx = 0;
        for (std::size_t i = 0; i < pows.size(); ++i)
            if (pows[i] <= g_scale_next) idx = static_cast<int>(i);
        const int n = static_cast<int>(pows.size());
        idx = (idx + step % n + n) % n;
        apply_new_scale(pows[idx]);
        break;
    }
    case Command::scale_custom_begin:
        if (g_scale_locked) {
            set_notice("The resolution is set by PS2_SCALE; remove it to choose here");
            break;
        }
        g_menu.begin_scale_input(g_scale_next);
        break;
    case Command::adaptive_scale:
        g_adaptive_scale = !g_adaptive_scale;
        g_keys.adaptive_scale = g_adaptive_scale ? 1 : 0;
        save_setting("adaptive_scale", g_adaptive_scale ? "on" : "off", "adaptive battle scale");
        if (!g_adaptive_scale) tick_adaptive_scale();
        set_notice(std::string("Adaptive resolution: ") + (g_adaptive_scale ? "on (auto step-down under heavy GPU load)" : "off"));
        break;
    case Command::present_mode: {
        if (nfg::ps2_rtx::is_active()) {
            g_present_mode = (g_present_mode == "Fifo") ? "Immediate" : "Fifo";
            g_keys.present_mode = g_present_mode;
            nfg::ps2_rtx::Settings rs{g_rtx_dlss, g_rtx_nis_sharpen, g_rtx_reflex, g_rtx_frame_gen,
                                    g_rtx_rt_shadows, g_rtx_rt_reflections, g_rtx_dlss_rr,
                                    g_present_mode == "Fifo"};
            nfg::ps2_rtx::apply_live_settings(rs);
            save_setting("present_mode", g_present_mode, "VSync / Present mode");
            set_notice("VSync / Present mode: " + g_present_mode);
            break;
        }
#ifdef PS2_GPU
        if (g_gpu_present) {
            const auto &modes = ps2::gs::gpu::supported_present_modes();
            if (!modes.empty()) {
                const std::string cur = ps2::gs::gpu::active_present_mode();
                int idx = 0;
                for (std::size_t i = 0; i < modes.size(); ++i)
                    if (modes[i] == cur) idx = static_cast<int>(i);
                const int n = static_cast<int>(modes.size());
                idx = (idx + step % n + n) % n;
                g_present_mode = modes[idx];
                ps2::gs::gpu::set_present_mode(g_present_mode);
                g_keys.present_mode = g_present_mode;
                save_setting("present_mode", g_present_mode, "VSync / Present mode");
                set_notice("VSync / Present mode: " + g_present_mode);
                break;
            }
        }
#endif
        set_notice("VSync / Present mode is only adjustable on WebGPU");
        break;
    }
    case Command::look: cycle_look(step); break;
    case Command::sharp_2d:
        if (g_sharp_locked) {
            set_notice("Text and menus are set by PS2_SHARP_2D; remove it to choose here");
            break;
        }
        g_sharp_next = (g_sharp_next + step + 4) % 4;
        g_keys.sharp_2d = g_sharp_next;
        rewrite_keys_file([](const std::string &t) { return keymap::with_sharp_2d(t, g_sharp_next); }, "2D art filter");
        set_notice(std::string("Text and menus: ") + keymap::sharp_2d_word(g_sharp_next) + (g_sharp_next == g_sharp_now ? "" : ", used when the game starts the next time"));
        std::fprintf(stderr, "[menu] 2D art %s for the next start (this run: %s)\n", keymap::sharp_2d_word(g_sharp_next), keymap::sharp_2d_word(g_sharp_now));
        break;
    case Command::sharp_3d:
        g_sharp_3d_next = !g_sharp_3d_next;
        g_keys.sharp_3d = g_sharp_3d_next ? 1 : 0;
        save_setting("sharp_3d", g_sharp_3d_next ? "on" : "off", "sharp 3D textures");
        set_notice(std::string("Sharp-Bilinear 3D Textures: ") + (g_sharp_3d_next ? "on" : "off") +
                   (g_sharp_3d_next == g_sharp_3d_now ? "" : " (applies on next start)"));
        break;
    case Command::anisotropy: {
        static constexpr int kLevels[4] = {1, 4, 8, 16};
        int idx = 3;
        for (int i = 0; i < 4; ++i)
            if (kLevels[i] == g_anisotropy) idx = i;
        idx = (idx + step % 4 + 4) % 4;
        g_anisotropy = kLevels[idx];
        g_keys.anisotropy = g_anisotropy;
        apply_video_params();
        save_setting("anisotropy", std::to_string(g_anisotropy) + "x", "anisotropic filtering");
        set_notice(g_anisotropy <= 1 ? "Anisotropic Filtering: Off (1x)" : ("Anisotropic Filtering: " + std::to_string(g_anisotropy) + "x"));
        break;
    }
    case Command::fsr_upscale: {
        g_fsr_upscale = (g_fsr_upscale + step % 3 + 3) % 3;
        g_keys.fsr_upscale = g_fsr_upscale;
        apply_video_params();
        static const char *const kW[3] = {"off", "quality", "ultra"};
        save_setting("fsr_upscale", kW[g_fsr_upscale], "AMD FSR 1.0 upscaling");
        set_notice(g_fsr_upscale == 2 ? "AMD FSR 1.0: Ultra (EASU+RCAS)" : (g_fsr_upscale == 1 ? "AMD FSR 1.0: Quality (EASU+RCAS)" : "AMD FSR 1.0: Off"));
        break;
    }
    case Command::cas_sharpen:
        g_cas_sharpen = std::clamp(g_cas_sharpen + step * 5, 0, 100);
        g_keys.cas_sharpen = g_cas_sharpen;
        apply_video_params();
        save_setting("cas_sharpen", std::to_string(g_cas_sharpen), "AMD CAS sharpening");
        break;
    case Command::aa_mode: {
        g_aa_mode = (g_aa_mode + step % 3 + 3) % 3;
        g_keys.aa_mode = g_aa_mode;
        apply_video_params();
        static const char *const kW[3] = {"off", "fast", "quality"};
        save_setting("aa_mode", kW[g_aa_mode], "FXAA anti-aliasing");
        set_notice(g_aa_mode == 2 ? "FXAA Anti-Aliasing: Quality" : (g_aa_mode == 1 ? "FXAA Anti-Aliasing: Fast" : "FXAA Anti-Aliasing: Off"));
        break;
    }
    case Command::lod_bias:
        g_lod_bias = std::clamp(g_lod_bias + step, -20, 20);
        g_keys.lod_bias = g_lod_bias;
        apply_video_params();
        save_setting("lod_bias", std::to_string(g_lod_bias), "mipmap LOD bias");
        break;
    case Command::color_temp:
        g_color_temp = std::clamp(g_color_temp + step * 5, -50, 50);
        g_keys.color_temp = g_color_temp;
        apply_video_params();
        save_setting("color_temp", std::to_string(g_color_temp), "color temperature");
        break;
    case Command::film_grain:
        g_film_grain = std::clamp(g_film_grain + step * 5, 0, 100);
        g_keys.film_grain = g_film_grain;
        apply_video_params();
        save_setting("film_grain", std::to_string(g_film_grain), "film grain");
        break;
    case Command::crt_mask: {
        g_crt_mask = (g_crt_mask + step % 3 + 3) % 3;
        g_keys.crt_mask = g_crt_mask;
        apply_video_params();
        static const char *const kW[3] = {"off", "aperture", "shadow"};
        save_setting("crt_mask", kW[g_crt_mask], "CRT phosphor mask");
        set_notice(g_crt_mask == 2 ? "CRT Mask: Shadow Mask" : (g_crt_mask == 1 ? "CRT Mask: Aperture Grille" : "CRT Mask: Off"));
        break;
    }
    case Command::aspect: {
        static constexpr int kOrder[7] = {3, 0, 4, 1, 5, 6, 2};  // Auto, 4:3, 16:10, 16:9, 21:9, 32:9, Stretch
        static const char *const kWords[7] = {"4:3", "16:9", "stretch", "auto", "16:10", "21:9", "32:9"};
        const int prev_aspect = g_aspect_mode;
        int idx = 3;
        for (int i = 0; i < 7; ++i)
            if (kOrder[i] == g_aspect_mode) idx = i;
        idx = (idx + step % 7 + 7) % 7;
        g_aspect_mode = kOrder[idx];
        g_keys.aspect = g_aspect_mode;
        bool auto_enabled_hor_plus = false;
        if (prev_aspect == 0 && g_aspect_mode != 0 && g_aspect_mode != 2 && !g_true_widescreen) {
            g_true_widescreen = true;
            g_keys.true_widescreen = 1;
            auto_enabled_hor_plus = true;
        }
        apply_video_params();
        save_setting("aspect", kWords[g_aspect_mode], "aspect ratio");
        if (auto_enabled_hor_plus)
            save_setting("true_widescreen", "on", "true Hor+ widescreen camera");
        set_notice(std::string("Aspect ratio: ") + kWords[g_aspect_mode] +
                   (auto_enabled_hor_plus ? " (True Hor+ ON)" : ""));
        break;
    }
    case Command::true_widescreen:
        g_true_widescreen = !g_true_widescreen;
        g_keys.true_widescreen = g_true_widescreen ? 1 : 0;
        apply_video_params();
        save_setting("true_widescreen", g_true_widescreen ? "on" : "off", "true Hor+ widescreen camera");
        set_notice(std::string("True Hor+ Widescreen Camera: ") + (g_true_widescreen ? "ON" : "OFF"));
        break;
    case Command::fmv_keep_43:
        g_fmv_keep_43 = !g_fmv_keep_43;
        g_keys.fmv_keep_43 = g_fmv_keep_43 ? 1 : 0;
        apply_video_params();
        save_setting("fmv_keep_43", g_fmv_keep_43 ? "on" : "off", "keep FMVs 4:3");
        set_notice(std::string("[BETA] Keep FMVs in 4:3: ") + (g_fmv_keep_43 ? "ON" : "OFF"));
        break;
    case Command::arachnophobia:
        g_arachnophobia = !g_arachnophobia;
        g_keys.arachnophobia = g_arachnophobia ? 1 : 0;
        apply_arachnophobia();
        save_setting("arachnophobia", g_arachnophobia ? "on" : "off", "arachnophobia mode");
        set_notice("[BETA] " + nocturne::i18n::tr("launcher.settings.arachnophobia", "Arachnophobia Mode") + ": " +
                   (g_arachnophobia ? nocturne::i18n::tr("qm.common.on", "ON") : nocturne::i18n::tr("qm.common.off", "OFF")));
        break;
    case Command::foliage_sway:
        g_foliage_sway = !g_foliage_sway;
        g_keys.foliage_sway = g_foliage_sway ? 1 : 0;
        apply_foliage_sway();
        save_setting("foliage_sway", g_foliage_sway ? "on" : "off", "foliage sway");
        set_notice("[BETA] " + nocturne::i18n::tr("launcher.settings.foliage_sway", "Foliage Sway") + ": " +
                   (g_foliage_sway ? nocturne::i18n::tr("qm.common.on", "ON") : nocturne::i18n::tr("qm.common.off", "OFF")));
        break;
    case Command::fmv_upscale: {
        static const char *const kFmvKeys[4] = {"off", "standard", "strong", "cinema"};
        static const char *const kFmvLabels[4] = {"Off", "Standard", "Strong", "Cinema (2-Pass)"};
        g_fmv_upscale = (g_fmv_upscale + (step < 0 ? 3 : 1)) % 4;
        g_keys.fmv_upscale = g_fmv_upscale;
        if (g_fmv_upscale == 0) g_fmv_split_pos = 0;
        apply_video_params();
        save_setting("fmv_upscale", kFmvKeys[g_fmv_upscale], "real-time FMV enhancer");
        set_notice(std::string("[BETA] Real-Time FMV Enhancer: ") + kFmvLabels[g_fmv_upscale]);
        break;
    }
    case Command::fmv_deblock:
        g_fmv_deblock = std::clamp(g_fmv_deblock + (step < 0 ? -5 : 5), 0, 100);
        g_keys.fmv_deblock = g_fmv_deblock;
        apply_video_params();
        save_setting("fmv_deblock", std::to_string(g_fmv_deblock), "FMV deblock strength");
        set_notice("[BETA] FMV Deblock Strength: " + std::to_string(g_fmv_deblock) + "%");
        break;
    case Command::fmv_sharpness:
        g_fmv_sharpness = std::clamp(g_fmv_sharpness + (step < 0 ? -5 : 5), 0, 100);
        g_keys.fmv_sharpness = g_fmv_sharpness;
        apply_video_params();
        save_setting("fmv_sharpness", std::to_string(g_fmv_sharpness), "FMV detail sharpness");
        set_notice("[BETA] FMV Detail Sharpness: " + std::to_string(g_fmv_sharpness) + "%");
        break;
    case Command::fmv_split_preview:
        if (g_fmv_upscale <= 0 && g_fmv_upscale_env <= 0) {
            g_fmv_split_pos = 0;
            set_notice("[BETA] Enable Real-Time FMV Enhancer first to use Split-Screen Compare");
        } else {
            if (from_choose) {
                g_fmv_split_pos = (g_fmv_split_pos > 0) ? 0 : 50;
            } else if (step < 0) {
                g_fmv_split_pos = (g_fmv_split_pos <= 5) ? 0 : (g_fmv_split_pos - 5);
            } else {
                g_fmv_split_pos = (g_fmv_split_pos == 0) ? 50 : std::min(g_fmv_split_pos + 5, 95);
            }
            apply_video_params();
            set_notice(g_fmv_split_pos > 0
                ? ("[BETA] FMV Split-Screen Compare: " + std::to_string(g_fmv_split_pos) + "% (Left: Native | Right: Enhanced)")
                : "[BETA] FMV Split-Screen Compare: OFF");
        }
        break;
    case Command::gameplay_60fps: {
        const bool next60 = !g_gameplay_60fps.load(std::memory_order_relaxed);
        g_gameplay_60fps.store(next60, std::memory_order_relaxed);
        g_keys.gameplay_60fps = next60 ? 1 : 0;
        save_setting("gameplay_60fps", next60 ? "on" : "off", "60 FPS gameplay [BETA]");
        const auto prof = nocturne::active_ps2_game();
        if (prof == nocturne::Ps2GameProfile::Sh3) {
            set_notice(std::string("[BETA] 60 FPS Gameplay: ") + (next60 ? "ON (From the New World — FMV-safe)" : "OFF (Stock 30 FPS)"));
        } else if (prof == nocturne::Ps2GameProfile::Sh2) {
            set_notice(std::string("[BETA] 60 FPS Gameplay: ") + (next60 ? "ON (Covenant — FMV-safe)" : "OFF (Stock 30 FPS)"));
        } else {
            set_notice(std::string("[BETA] 60 FPS Gameplay: ") + (next60 ? "ON (Active in Covenant & From the New World)" : "OFF"));
        }
        break;
    }
    case Command::force_bilinear_3d:
        g_force_bilinear_3d = !g_force_bilinear_3d;
        g_keys.force_bilinear_3d = g_force_bilinear_3d ? 1 : 0;
        apply_video_params();
        save_setting("force_bilinear_3d", g_force_bilinear_3d ? "on" : "off", "forced bilinear 3D");
        set_notice(std::string("Forced Bilinear 3D Filtering: ") + (g_force_bilinear_3d ? "ON" : "OFF"));
        break;
    case Command::ssaa_downsample:
        g_ssaa_downsample = !g_ssaa_downsample;
        g_keys.ssaa_downsample = g_ssaa_downsample ? 1 : 0;
        apply_video_params();
        save_setting("ssaa_downsample", g_ssaa_downsample ? "on" : "off", "Lanczos-2 SSAA downsample");
        set_notice(std::string("[BETA] Lanczos-2 SSAA Downsampling: ") + (g_ssaa_downsample ? "ON" : "OFF"));
        break;
    case Command::nfg_hwgs:
        g_nfg_hwgs = !g_nfg_hwgs;
        g_keys.nfg_hwgs = g_nfg_hwgs ? 1 : 0;
        save_setting("nfg_hwgs", g_nfg_hwgs ? "on" : "off", "Hardware GS (NFG-HWGS)");
        set_notice(std::string("[BETA] Hardware GS (NFG-HWGS): ") + (g_nfg_hwgs ? "ON (next start)" : "OFF (next start)"));
        break;
    case Command::nfg_hwgs_msaa:
        g_nfg_hwgs_msaa = (g_nfg_hwgs_msaa == 1) ? 2 : (g_nfg_hwgs_msaa == 2) ? 4 : 1;  // 1x, 2x, 4x
        g_keys.nfg_hwgs_msaa = g_nfg_hwgs_msaa;
        save_setting("nfg_hwgs_msaa", std::to_string(g_nfg_hwgs_msaa), "Hardware GS MSAA");
        set_notice(std::string("[BETA] Hardware GS MSAA: ") + (g_nfg_hwgs_msaa == 4 ? "4x MSAA (next start)" : g_nfg_hwgs_msaa == 2 ? "2x MSAA (next start)" : "1x (next start)"));
        break;
    case Command::rtx_dlss: {
        static const char *const kWords[] = {"off", "dlaa", "quality", "balanced", "performance", "ultra_performance"};
        static const char *const kLabels[] = {"Off", "DLAA", "Quality", "Balanced", "Performance", "Ultra Performance"};
        g_rtx_dlss = (g_rtx_dlss + step % 6 + 6) % 6;
        g_keys.rtx_dlss = g_rtx_dlss;
        if (g_rtx_dlss > 0) {
            g_nfg_hwgs_msaa = 1;
            g_keys.nfg_hwgs_msaa = 1;
        }
        save_setting("rtx_dlss", kWords[g_rtx_dlss], "NVIDIA DLSS Super Resolution");
        const bool live = nfg::ps2_rtx::is_active();
        if (live) {
            nfg::ps2_rtx::Settings rs{g_rtx_dlss, g_rtx_nis_sharpen, g_rtx_reflex, g_rtx_frame_gen,
                                    g_rtx_rt_shadows, g_rtx_rt_reflections, g_rtx_dlss_rr,
                                    g_present_mode == "Fifo"};
            nfg::ps2_rtx::apply_live_settings(rs);
        }
        set_notice(std::string("[BETA] NVIDIA DLSS: ") + kLabels[g_rtx_dlss] + (live ? "" : " (next start)"));
        break;
    }
    case Command::rtx_nis_sharpen: {
        g_rtx_nis_sharpen = std::clamp(g_rtx_nis_sharpen + step * 5, 0, 100);
        g_keys.rtx_nis_sharpen = g_rtx_nis_sharpen;
        save_setting("rtx_nis_sharpen", std::to_string(g_rtx_nis_sharpen), "NVIDIA NIS Sharpening");
        if (nfg::ps2_rtx::is_active()) {
            nfg::ps2_rtx::Settings rs{g_rtx_dlss, g_rtx_nis_sharpen, g_rtx_reflex, g_rtx_frame_gen,
                                    g_rtx_rt_shadows, g_rtx_rt_reflections, g_rtx_dlss_rr,
                                    g_present_mode == "Fifo"};
            nfg::ps2_rtx::apply_live_settings(rs);
        }
        set_notice(std::string("[BETA] NVIDIA NIS Sharpening: ") + (g_rtx_nis_sharpen <= 0 ? "Off" : (std::to_string(g_rtx_nis_sharpen) + "%")));
        break;
    }
    case Command::rtx_reflex: {
        static const char *const kWords[] = {"off", "on", "boost"};
        static const char *const kLabels[] = {"Off", "On", "On + Boost"};
        g_rtx_reflex = (g_rtx_reflex + step % 3 + 3) % 3;
        g_keys.rtx_reflex = g_rtx_reflex;
        save_setting("rtx_reflex", kWords[g_rtx_reflex], "NVIDIA Reflex Low Latency");
        const bool live = nfg::ps2_rtx::is_active();
        if (live) {
            nfg::ps2_rtx::Settings rs{g_rtx_dlss, g_rtx_nis_sharpen, g_rtx_reflex, g_rtx_frame_gen,
                                    g_rtx_rt_shadows, g_rtx_rt_reflections, g_rtx_dlss_rr,
                                    g_present_mode == "Fifo"};
            nfg::ps2_rtx::apply_live_settings(rs);
        }
        set_notice(std::string("[BETA] NVIDIA Reflex: ") + kLabels[g_rtx_reflex] + (live ? "" : " (next start)"));
        break;
    }
    case Command::rtx_frame_gen: {
        g_rtx_frame_gen = !g_rtx_frame_gen;
        g_keys.rtx_frame_gen = g_rtx_frame_gen ? 1 : 0;
        save_setting("rtx_frame_gen", g_rtx_frame_gen ? "on" : "off", "NVIDIA DLSS Frame Generation");
        const bool live = nfg::ps2_rtx::is_active();
        if (live) {
            nfg::ps2_rtx::Settings rs{g_rtx_dlss, g_rtx_nis_sharpen, g_rtx_reflex, g_rtx_frame_gen,
                                    g_rtx_rt_shadows, g_rtx_rt_reflections, g_rtx_dlss_rr,
                                    g_present_mode == "Fifo"};
            nfg::ps2_rtx::apply_live_settings(rs);
        }
        set_notice(std::string("[BETA] NVIDIA Frame Generation: ") + (g_rtx_frame_gen ? (live ? "ON" : "ON (next start)") : "OFF"));
        break;
    }
    case Command::rtx_rt_shadows: {
        g_rtx_rt_shadows = !g_rtx_rt_shadows;
        g_keys.rtx_rt_shadows = g_rtx_rt_shadows ? 1 : 0;
        save_setting("rtx_rt_shadows", g_rtx_rt_shadows ? "on" : "off", "DXR 1.1 Ray-Traced Shadows");
        const bool live = nfg::ps2_rtx::is_active();
        if (live) {
            nfg::ps2_rtx::Settings rs{g_rtx_dlss, g_rtx_nis_sharpen, g_rtx_reflex, g_rtx_frame_gen,
                                    g_rtx_rt_shadows, g_rtx_rt_reflections, g_rtx_dlss_rr,
                                    g_present_mode == "Fifo"};
            nfg::ps2_rtx::apply_live_settings(rs);
        }
        set_notice(std::string("[BETA] DXR 1.1 Shadows: ") + (g_rtx_rt_shadows ? (live ? "ON" : "ON (next start)") : "OFF"));
        break;
    }
    case Command::rtx_rt_reflections: {
        g_rtx_rt_reflections = !g_rtx_rt_reflections;
        g_keys.rtx_rt_reflections = g_rtx_rt_reflections ? 1 : 0;
        save_setting("rtx_rt_reflections", g_rtx_rt_reflections ? "on" : "off", "DXR 1.1 Ray-Traced Reflections");
        const bool live = nfg::ps2_rtx::is_active();
        if (live) {
            nfg::ps2_rtx::Settings rs{g_rtx_dlss, g_rtx_nis_sharpen, g_rtx_reflex, g_rtx_frame_gen,
                                    g_rtx_rt_shadows, g_rtx_rt_reflections, g_rtx_dlss_rr,
                                    g_present_mode == "Fifo"};
            nfg::ps2_rtx::apply_live_settings(rs);
        }
        set_notice(std::string("[BETA] DXR 1.1 Reflections: ") + (g_rtx_rt_reflections ? (live ? "ON" : "ON (next start)") : "OFF"));
        break;
    }
    case Command::rtx_dlss_rr: {
        g_rtx_dlss_rr = !g_rtx_dlss_rr;
        g_keys.rtx_dlss_rr = g_rtx_dlss_rr ? 1 : 0;
        save_setting("rtx_dlss_rr", g_rtx_dlss_rr ? "on" : "off", "NVIDIA DLSS Ray Reconstruction");
        const bool live = nfg::ps2_rtx::is_active();
        if (live) {
            nfg::ps2_rtx::Settings rs{g_rtx_dlss, g_rtx_nis_sharpen, g_rtx_reflex, g_rtx_frame_gen,
                                    g_rtx_rt_shadows, g_rtx_rt_reflections, g_rtx_dlss_rr,
                                    g_present_mode == "Fifo"};
            nfg::ps2_rtx::apply_live_settings(rs);
        }
        set_notice(std::string("[BETA] DLSS Ray Reconstruction: ") + (g_rtx_dlss_rr ? (live ? "ON" : "ON (next start)") : "OFF"));
        break;
    }
    case Command::hud_anchor: {
        static const char *const kWords[3] = {"off", "ultrawide", "on"};
        static const char *const kLabels[3] = {"Off (Stretched HUD)", "Ultrawide Only (21:9 / 32:9)", "All Widescreen (16:10+)"};
        g_hud_anchor_mode = (g_hud_anchor_mode + step % 3 + 3) % 3;
        g_keys.hud_anchor = g_hud_anchor_mode;
        apply_video_params();
        save_setting("hud_anchor", kWords[g_hud_anchor_mode], "2D HUD & Judgment Ring anchor");
        set_notice(std::string("2D HUD & Ring Pillar-Anchor: ") + kLabels[g_hud_anchor_mode]);
        break;
    }
    case Command::brightness:
        g_brightness = std::clamp(g_brightness + step * 5, -50, 50);
        g_keys.brightness = g_brightness;
        apply_video_params();
        save_setting("brightness", std::to_string(g_brightness), "brightness");
        break;
    case Command::contrast:
        g_contrast = std::clamp(g_contrast + step * 5, 50, 150);
        g_keys.contrast = g_contrast;
        apply_video_params();
        save_setting("contrast", std::to_string(g_contrast), "contrast");
        break;
    case Command::saturation:
        g_saturation = std::clamp(g_saturation + step * 5, 0, 200);
        g_keys.saturation = g_saturation;
        apply_video_params();
        save_setting("saturation", std::to_string(g_saturation), "saturation");
        break;
    case Command::gamma:
        g_gamma = std::clamp(g_gamma + step * 5, 50, 200);
        g_keys.gamma = g_gamma;
        apply_video_params();
        save_setting("gamma", std::to_string(g_gamma), "gamma");
        break;
    case Command::scanlines:
        g_scanlines = std::clamp(g_scanlines + step * 10, 0, 100);
        g_keys.scanlines = g_scanlines;
        apply_video_params();
        save_setting("scanlines", std::to_string(g_scanlines), "CRT scanlines");
        break;
    case Command::deinterlace:
        g_deinterlace = !g_deinterlace;
        g_keys.deinterlace = g_deinterlace ? 1 : 0;
        apply_video_params();
        save_setting("deinterlace", g_deinterlace ? "on" : "off", "deinterlacing");
        break;
    case Command::ssao:
        g_ssao = std::clamp(g_ssao + step * 10, 0, 100);
        g_keys.ssao = g_ssao;
        apply_video_params();
        save_setting("ssao", std::to_string(g_ssao), "SSAO");
        break;
    case Command::bloom:
        g_bloom = std::clamp(g_bloom + step * 10, 0, 100);
        g_keys.bloom = g_bloom;
        apply_video_params();
        save_setting("bloom", std::to_string(g_bloom), "Bloom");
        break;
    case Command::ssgi:
        g_ssgi = std::clamp(g_ssgi + step * 10, 0, 100);
        g_keys.ssgi = g_ssgi;
        apply_video_params();
        save_setting("ssgi", std::to_string(g_ssgi), "SSGI");
        break;
    case Command::filmic:
        g_filmic = !g_filmic;
        g_keys.filmic = g_filmic ? 1 : 0;
        apply_video_params();
        save_setting("filmic", g_filmic ? "on" : "off", "Filmic tone map");
        break;
    case Command::vignette:
        g_vignette = std::clamp(g_vignette + step * 10, 0, 100);
        g_keys.vignette = g_vignette;
        apply_video_params();
        save_setting("vignette", std::to_string(g_vignette), "Vignette");
        break;
    case Command::toast_theme: {
        constexpr int kThemes = static_cast<int>(achievements::ToastTheme::Count);
        g_toast_theme = (g_toast_theme + step % kThemes + kThemes) % kThemes;
        g_keys.toast_theme = g_toast_theme;
        save_setting("toast_theme", achievements::toast_theme_word(g_toast_theme), "toast gradient theme");
        set_notice(std::string("Toast gradient: ") + achievements::toast_theme_name(g_toast_theme));
        break;
    }
    case Command::gpu_adapter: {
        if (g_gpu_locked) {
            set_notice("The graphics chip is set by PS2_GPU_ADAPTER; remove it to choose here");
            break;
        }
        std::vector<std::string> choices = {"auto"};
#ifdef PS2_GPU
        for (const std::string &a : ps2::gs::gpu::known_adapters())
            if (!a.empty() && std::find(choices.begin(), choices.end(), a) == choices.end()) choices.push_back(a);
#endif
        choices.push_back("low_power");
        int idx = 0;
        for (std::size_t i = 0; i < choices.size(); ++i)
            if (choices[i] == g_gpu_next) idx = static_cast<int>(i);
        const int n = static_cast<int>(choices.size());
        idx = (idx + step % n + n) % n;
        g_gpu_next = choices[idx];
        g_keys.gpu = g_gpu_next;
        rewrite_keys_file([](const std::string &t) { return keymap::with_gpu(t, g_gpu_next); }, "graphics chip");
        set_notice("Graphics chip: " + gpu_adapter_label(g_gpu_next) + (g_gpu_next == g_gpu_now ? "" : ", used when the game starts the next time"));
        std::fprintf(stderr, "[menu] graphics chip \"%s\" for the next start (this run: \"%s\")\n", g_gpu_next.c_str(), g_gpu_now.c_str());
        break;
    }
    case Command::gpu_api:
        if (g_gpu_api_locked) {
            set_notice("The graphics API is set by PS2_GPU_BACKEND; remove it to choose here");
            break;
        }
#ifdef _WIN32
        g_gpu_api_next = (g_gpu_api_next.empty() || g_gpu_api_next == "auto") ? "vulkan"
                       : (g_gpu_api_next == "vulkan" ? "dx12" : "auto");
        g_keys.gpu_api = g_gpu_api_next;
        rewrite_keys_file([](const std::string &t) { return keymap::with_gpu_api(t, g_gpu_api_next); }, "graphics API");
        set_notice("Graphics API: " + gpu_api_label(g_gpu_api_next) + (g_gpu_api_next == g_gpu_api_now ? "" : ", used when the game starts the next time"));
        std::fprintf(stderr, "[menu] graphics API %s for the next start (this run: %s)\n", gpu_api_label(g_gpu_api_next).c_str(), gpu_api_label(g_gpu_api_now).c_str());
#else
        set_notice("DirectX 12 is Windows-only; using native " + gpu_api_label(g_gpu_api_now));
#endif
        break;
    case Command::gpu_submit:
        g_gpu_submit_on = !g_gpu_submit_on;
        g_keys.gpu_submit_thread = g_gpu_submit_on ? 1 : 0;
#ifdef PS2_GPU
        ps2::gs::gpu::set_submit_thread_enabled(g_gpu_submit_on);
#endif
        rewrite_keys_file([](const std::string &t) { return keymap::with_gpu_submit_thread(t, g_gpu_submit_on); }, "async GPU submit");
        set_notice(std::string("Async GPU submit: ") + (g_gpu_submit_on ? "on" : "off") + " (active now)");
        std::fprintf(stderr, "[menu] async GPU submit thread switched %s live\n", g_gpu_submit_on ? "on" : "off");
        break;
    case Command::gpu_binning:
        g_gpu_binning_on = !g_gpu_binning_on;
        g_keys.gpu_binning = g_gpu_binning_on ? 1 : 0;
#ifdef PS2_GPU
        ps2::gs::gpu::set_gpu_binning_enabled(g_gpu_binning_on);
#endif
        save_setting("gpu_binning", g_gpu_binning_on ? "on" : "off", "GPU tile binning");
        set_notice(std::string("GPU tile binning: ") + (g_gpu_binning_on ? "on" : "off") + " (active now)");
        break;
    case Command::hd_textures:
        g_hd_textures_on = !g_hd_textures_on;
        g_keys.hd_textures = g_hd_textures_on ? 1 : 0;
#ifdef PS2_GPU
        ps2::gs::gpu::set_tex_overrides_enabled(g_hd_textures_on);
#endif
        save_setting("hd_textures", g_hd_textures_on ? "on" : "off", "HD texture packs");
        set_notice(std::string("HD Texture Packs: ") + (g_hd_textures_on ? "on" : "off"));
        break;
    case Command::hd_fmv:
        g_hd_fmv_on = !g_hd_fmv_on;
        g_keys.hd_fmv = g_hd_fmv_on ? 1 : 0;
        fmvplayer::set_enabled(g_hd_fmv_on);
#ifdef PS2_GPU
        if (!g_hd_fmv_on) {
            ps2::gs::gpu::set_fmv_frame(nullptr, 0, 0);
            g_fmv_layer_active = false;
        }
#endif
        save_setting("hd_fmv", g_hd_fmv_on ? "on" : "off", "HD FMV cutscenes");
        set_notice(std::string("HD FMV Cutscenes: ") + (g_hd_fmv_on ? "on" : "off"));
        break;
    case Command::tex_dump:
        g_tex_dump_on = !g_tex_dump_on;
        g_keys.tex_dump = g_tex_dump_on ? 1 : 0;
#ifdef PS2_GPU
        ps2::gs::gpu::set_tex_dump_enabled(g_tex_dump_on);
#endif
        save_setting("tex_dump", g_tex_dump_on ? "on" : "off", "runtime texture dumping");
        set_notice(std::string("Runtime GPU Texture Dumping: ") + (g_tex_dump_on ? "on -> dumps/textures/" : "off"));
        break;
    case Command::fmv_dump:
        g_fmv_dump_on = !g_fmv_dump_on;
        g_keys.fmv_dump = g_fmv_dump_on ? 1 : 0;
        ps2::set_fmv_dump_enabled(g_fmv_dump_on);
        save_setting("fmv_dump", g_fmv_dump_on ? "on" : "off", "FMV stream dumping");
        set_notice(std::string("FMV Stream Dumping: ") + (g_fmv_dump_on ? "on -> dumps/fmv/" : "off"));
        break;
    case Command::reload_packs:
#ifdef PS2_GPU
        ps2::gs::gpu::reload_tex_packs();
#endif
        fmvplayer::reload();
        set_notice("Reloading HD texture & FMV packs from mods/...");
        break;
    case Command::fast_disc:
        g_fast_disc = !g_fast_disc;
        g_keys.fast_disc = g_fast_disc ? 1 : 0;
        ps2::disc::set_fast_loading(g_fast_disc);
        save_setting("fast_disc", g_fast_disc ? "on" : "off", "fast disc loading (SSD)");
        set_notice(std::string("Fast disc loading (SSD): ") + (g_fast_disc ? "on" : "off (PS2 DVD speed)"));
        break;
    case Command::switch_disc: {
        const int count = ps2::disc::disc_count();
        if (count <= 1) {
            set_notice("Only 1 disc image is mounted");
        } else {
            const int cur = ps2::disc::active_disc();
            const int next = (cur + (step % count) + count) % count;
            if (ps2::disc::switch_disc_manual(next)) {
                set_notice("Switched to Disc " + std::to_string(next + 1) + " of " + std::to_string(count));
            } else {
                set_notice("Could not switch to Disc " + std::to_string(next + 1));
            }
        }
        break;
    }
    case Command::autosave: {
        const bool next = !g_autosave_on.load(std::memory_order_relaxed);
        g_autosave_on.store(next, std::memory_order_relaxed);
        g_keys.autosave = next ? 1 : 0;
        save_setting("autosave", next ? "on" : "off", "area-transition autosave");
        set_notice(std::string("Area-Transition Autosave: ") + (next ? "ON" : "OFF"));
        break;
    }
    case Command::turbo_speed: {
        static constexpr int kSpeeds[5] = {15, 2, 3, 4, 0};
        const int cur = g_turbo_speed.load(std::memory_order_relaxed);
        int idx = 2;
        for (int i = 0; i < 5; ++i)
            if (kSpeeds[i] == cur) idx = i;
        idx = (idx + step % 5 + 5) % 5;
        const int next = kSpeeds[idx];
        g_turbo_speed.store(next, std::memory_order_relaxed);
        g_keys.turbo_speed = next;
        const std::string word = next <= 0 ? "max" : (next == 15 ? "1.5x" : (std::to_string(next) + "x"));
        save_setting("turbo_speed", word, "turbo speed");
        set_notice(nocturne::i18n::tr_fmt("qm.controls.turbo_speed_notice", "Fast-Forward Speed ({0} toggles, {1} holds): {2}",
                                          {nocturne::prompts::turbo_toggle(), nocturne::prompts::turbo_hold(), word}));
        break;
    }
    case Command::turbo_loads: {
        const bool next = !g_turbo_loads.load(std::memory_order_relaxed);
        g_turbo_loads.store(next, std::memory_order_relaxed);
        g_keys.turbo_loads = next ? 1 : 0;
        if (!next) g_load_turbo_active.store(false, std::memory_order_relaxed);
        save_setting("turbo_loads", next ? "on" : "off", "turbo load screens");
        set_notice(std::string("[BETA] Turbo Load Screens: ") + (next ? "ON" : "OFF"));
        break;
    }
    case Command::stutter_log: {
        const bool next = !g_stutter_recording.load(std::memory_order_relaxed);
        g_keys.stutter_log = next ? 1 : 0;
        save_setting("stutter_log", next ? "on" : "off", "stutter log");
        if (next) {
            set_notice(stutter_start() ? nocturne::i18n::tr("qm.stutter.started", "Stutter Log is recording. Turn it off here or close the game to write the summary.")
                                       : nocturne::i18n::tr("qm.stutter.failed", "Stutter Log could not create its file in the stutter folder."));
        } else {
            const std::filesystem::path txt = stutter_stop();
            set_notice(txt.empty() ? nocturne::i18n::tr("qm.stutter.failed", "Stutter Log could not create its file in the stutter folder.")
                                   : nocturne::i18n::tr_fmt("qm.stutter.saved", "Stutter Log saved: {0} (in the stutter folder next to your logs)",
                                                            {ps2::os::utf8(txt.filename())}));
        }
        break;
    }
    case Command::low_latency: {
        const bool next = !g_low_latency.load(std::memory_order_relaxed);
        g_low_latency.store(next, std::memory_order_relaxed);
        g_keys.low_latency = next ? 1 : 0;
#ifdef PS2_GPU
        if (g_gpu_present) ps2::gs::gpu::set_low_latency(next);
#endif
        reopen_audio_device(g_audio_device);
        save_setting("low_latency", next ? "on" : "off", "low-latency ring pro");
        set_notice(std::string("[BETA] Low-Latency / Ring Pro: ") + (next ? "ON" : "OFF"));
        break;
    }
    case Command::button_icons: {
        constexpr int n = nocturne::prompts::kModeCount;
        g_keys.button_icons = (std::clamp(g_keys.button_icons, 0, n - 1) + (step < 0 ? n - 1 : 1)) % n;
        nocturne::prompts::configure(g_keys.button_icons, g_experimental_beta.load(std::memory_order_relaxed));
        save_setting("button_icons", nocturne::prompts::mode_word(g_keys.button_icons), "button icons");
        break;
    }
    case Command::turbo_ring_pause: {
        const bool next = !g_turbo_ring_pause.load(std::memory_order_relaxed);
        g_turbo_ring_pause.store(next, std::memory_order_relaxed);
        g_keys.turbo_ring_pause = next ? 1 : 0;
        if (!next) {
            g_ring_reset_pending.store(true, std::memory_order_release);
            g_ring_active.store(false, std::memory_order_relaxed);
        }
        save_setting("turbo_ring_pause", next ? "on" : "off", "auto-pause turbo on Judgment Ring");
        set_notice(std::string("Auto-Pause Turbo on Judgment Ring: ") + (next ? "ON" : "OFF"));
        break;
    }
    case Command::fullscreen: toggle_fullscreen(); break;
    case Command::perf_hud:
        g_perf_hud = debug_hud::next_mode(g_perf_hud, step);
        g_keys.perf_hud = g_perf_hud;
        if (g_coop.active()) g_coop.set_debug_telemetry(g_perf_hud != 0);
        save_setting("perf_hud", debug_hud::mode_config_value(g_perf_hud), "debug & performance HUD");
        set_notice(std::string("Debug HUD (F10): ") + debug_hud::mode_label_en(g_perf_hud));
        break;
    case Command::ring_hud:
        g_ring_hud = !g_ring_hud;
        g_keys.ring_hud = g_ring_hud ? 1 : 0;
        save_setting("ring_hud", g_ring_hud ? "on" : "off", "battle Judgment Ring HUD");
        set_notice(std::string("Battle Judgment Ring Streak HUD: ") + (g_ring_hud ? "ON" : "OFF"));
        break;
    case Command::strict_ring:
        g_strict_ring = !g_strict_ring;
        g_keys.strict_ring_challenge = g_strict_ring ? 1 : 0;
        save_setting("strict_ring_challenge", g_strict_ring ? "on" : "off", "strict ring challenge");
        set_notice(std::string("Strict Ring Challenge Badge: ") + (g_strict_ring ? "ON" : "OFF"));
        break;
    case Command::title_perf:
        g_title_perf = !g_title_perf;
        g_keys.title_perf = g_title_perf ? 1 : 0;
        save_setting("title_perf", g_title_perf ? "on" : "off", "titlebar FPS/perf");
        refresh_title();
        set_notice(std::string("Titlebar FPS/perf: ") + (g_title_perf ? "on" : "off"));
        break;
    case Command::reset_graphics: {
        g_experimental_beta.store(false, std::memory_order_relaxed);
        g_keys.experimental_beta = 0;
        g_keys.button_icons = static_cast<int>(nocturne::prompts::Mode::Auto);
        nocturne::prompts::configure(0, false);
        g_turbo_toggled.store(false, std::memory_order_relaxed);
        g_turbo_loads.store(false, std::memory_order_relaxed);
        g_load_turbo_active.store(false, std::memory_order_relaxed);
        g_keys.turbo_loads = 0;
        if (g_stutter_recording.load(std::memory_order_relaxed)) stutter_stop();
        g_keys.stutter_log = 0;
        const bool was_low_lat = g_low_latency.exchange(false, std::memory_order_relaxed);
        g_keys.low_latency = 0;
        g_turbo_ring_pause.store(false, std::memory_order_relaxed);
        g_keys.turbo_ring_pause = 0;
        g_aspect_mode = 0;
        g_true_widescreen = false;
        g_fmv_keep_43 = false;
        g_keys.fmv_keep_43 = 0;
        g_foliage_sway = false;
        g_keys.foliage_sway = 0;
        apply_foliage_sway();
        g_fmv_upscale = 0;
        g_keys.fmv_upscale = 0;
        g_fmv_deblock = 50;
        g_keys.fmv_deblock = 50;
        g_fmv_sharpness = 50;
        g_keys.fmv_sharpness = 50;
        g_fmv_split_pos = 0;
        g_hd_textures_on = false;
        g_keys.hd_textures = 0;
        g_tex_dump_on = false;
        g_keys.tex_dump = 0;
        g_fmv_dump_on = false;
        g_keys.fmv_dump = 0;
#ifdef PS2_GPU
        ps2::gs::gpu::set_tex_overrides_enabled(false);
        ps2::gs::gpu::set_tex_dump_enabled(false);
        if (g_gpu_present) ps2::gs::gpu::set_low_latency(false);
#endif
        if (was_low_lat) reopen_audio_device(g_audio_device);
        g_hd_fmv_on = false;
        g_keys.hd_fmv = 0;
        fmvplayer::set_enabled(false);
        g_gameplay_60fps.store(false, std::memory_order_relaxed);
        g_keys.gameplay_60fps = 0;
        g_force_bilinear_3d = true;
        g_keys.force_bilinear_3d = 1;
        g_ssaa_downsample = false;
        g_keys.ssaa_downsample = 0;
        g_nfg_hwgs = false;
        g_keys.nfg_hwgs = 0;
        g_nfg_hwgs_msaa = 1;
        g_keys.nfg_hwgs_msaa = 1;
        g_rtx_dlss = 0;
        g_keys.rtx_dlss = 0;
        g_rtx_nis_sharpen = 0;
        g_keys.rtx_nis_sharpen = 0;
        g_rtx_reflex = 0;
        g_keys.rtx_reflex = 0;
        g_rtx_frame_gen = false;
        g_keys.rtx_frame_gen = 0;
        g_rtx_rt_shadows = false;
        g_keys.rtx_rt_shadows = 0;
        g_rtx_rt_reflections = false;
        g_keys.rtx_rt_reflections = 0;
        g_rtx_dlss_rr = false;
        g_keys.rtx_dlss_rr = 0;
        if (nfg::ps2_rtx::is_active()) {
            nfg::ps2_rtx::Settings rs{};
            rs.vsync = (g_present_mode == "Fifo");
            nfg::ps2_rtx::apply_live_settings(rs);
        }
        g_hud_anchor_mode = 0;
        g_anisotropy = 16;
        g_fsr_upscale = 0;
        g_cas_sharpen = 0;
        g_aa_mode = 0;
        g_lod_bias = 0;
        g_color_temp = 0;
        g_film_grain = 0;
        g_keys.film_grain = 0;
        g_crt_mask = 0;
        g_keys.crt_mask = 0;
        g_brightness = 0;
        g_contrast = 100;
        g_saturation = 100;
        g_gamma = 100;
        g_scanlines = 0;
        g_keys.scanlines = 0;
        g_deinterlace = true;
        g_ssao = 0;
        g_keys.ssao = 0;
        g_bloom = 0;
        g_ssgi = 0;
        g_keys.ssgi = 0;
        g_filmic = false;
        g_keys.filmic = 0;
        g_vignette = 0;
        {
            std::lock_guard<std::mutex> mlk(g_mod_mutex);
            g_mod_engine.clear();
            g_cheat_engine_boot_done = false;
            const std::filesystem::path gdir = ps2::os::path(ps2::g_options.game_dir);
            g_cheat_engine.load(gdir, /*is_ps1=*/false, g_keys.active_cheats, false);
        }
        g_menu.reset_position();
        g_keys.menu_pos_x = -1;
        g_keys.menu_pos_y = -1;
        apply_video_params();
        rewrite_keys_file([](const std::string &t) {
            std::string s = keymap::with_setting(t, "experimental_beta", "off");
            s = keymap::with_setting(s, "menu_pos_x", "-1");
            s = keymap::with_setting(s, "menu_pos_y", "-1");
            s = keymap::with_setting(s, "aspect", "4:3");
            s = keymap::with_setting(s, "true_widescreen", "off");
            s = keymap::with_setting(s, "fmv_keep_43", "off");
            s = keymap::with_setting(s, "foliage_sway", "off");
            s = keymap::with_setting(s, "fmv_upscale", "off");
            s = keymap::with_setting(s, "fmv_deblock", "50");
            s = keymap::with_setting(s, "fmv_sharpness", "50");
            s = keymap::with_setting(s, "hd_textures", "off");
            s = keymap::with_setting(s, "tex_dump", "off");
            s = keymap::with_setting(s, "fmv_dump", "off");
            s = keymap::with_setting(s, "hd_fmv", "off");
            s = keymap::with_setting(s, "gameplay_60fps", "off");
            s = keymap::with_setting(s, "turbo_loads", "off");
            s = keymap::with_setting(s, "stutter_log", "off");
            s = keymap::with_setting(s, "low_latency", "off");
            s = keymap::with_setting(s, "button_icons", "auto");
            s = keymap::with_setting(s, "turbo_ring_pause", "off");
            s = keymap::with_setting(s, "force_bilinear_3d", "on");
            s = keymap::with_setting(s, "ssaa_downsample", "off");
            s = keymap::with_setting(s, "nfg_hwgs", "off");
            s = keymap::with_setting(s, "nfg_hwgs_msaa", "1");
            s = keymap::with_setting(s, "rtx_dlss", "off");
            s = keymap::with_setting(s, "rtx_nis_sharpen", "0");
            s = keymap::with_setting(s, "rtx_reflex", "off");
            s = keymap::with_setting(s, "rtx_frame_gen", "off");
            s = keymap::with_setting(s, "hud_anchor", "off");
            s = keymap::with_setting(s, "anisotropy", "16");
            s = keymap::with_setting(s, "fsr_upscale", "off");
            s = keymap::with_setting(s, "cas_sharpen", "0");
            s = keymap::with_setting(s, "aa_mode", "off");
            s = keymap::with_setting(s, "lod_bias", "0");
            s = keymap::with_setting(s, "color_temp", "0");
            s = keymap::with_setting(s, "film_grain", "0");
            s = keymap::with_setting(s, "crt_mask", "off");
            s = keymap::with_setting(s, "brightness", "0");
            s = keymap::with_setting(s, "contrast", "100");
            s = keymap::with_setting(s, "saturation", "100");
            s = keymap::with_setting(s, "gamma", "100");
            s = keymap::with_setting(s, "scanlines", "0");
            s = keymap::with_setting(s, "deinterlace", "on");
            s = keymap::with_setting(s, "ssao", "0");
            s = keymap::with_setting(s, "bloom", "0");
            s = keymap::with_setting(s, "ssgi", "0");
            s = keymap::with_setting(s, "filmic", "off");
            s = keymap::with_setting(s, "vignette", "0");
            return s;
        }, "reset graphics");
        set_notice("Image adjustments & lighting reset to defaults");
        break;
    }
    case Command::master_volume:
        g_master_vol = std::clamp(g_master_vol + step * 5, 0, g_volume_boost ? 200 : 100);
        g_keys.master_volume = g_master_vol;
        apply_audio_settings();
        save_setting("master_volume", std::to_string(g_master_vol), "master volume");
        break;
    case Command::volume_boost:
        g_volume_boost = !g_volume_boost;
        g_keys.volume_boost = g_volume_boost ? 1 : 0;
        if (!g_volume_boost && g_master_vol > 100) {
            g_master_vol = 100;
            g_keys.master_volume = 100;
            save_setting("master_volume", "100", "master volume");
        }
        apply_audio_settings();
        save_setting("volume_boost", g_volume_boost ? "on" : "off", "volume boost");
        set_notice(std::string("Volume Boost (up to 200%): ") + (g_volume_boost ? "ON" : "OFF"));
        break;
    case Command::mute:
        g_muted = !g_muted;
        g_keys.mute = g_muted ? 1 : 0;
        apply_audio_settings();
        save_setting("mute", g_muted ? "on" : "off", "mute");
        break;
    case Command::audio_device: {
        std::vector<std::string> devs = {""};
        const int count = SDL_GetNumAudioDevices(0);
        for (int i = 0; i < count; ++i) {
            if (const char *name = SDL_GetAudioDeviceName(i, 0))
                if (*name && std::find(devs.begin(), devs.end(), name) == devs.end()) devs.emplace_back(name);
        }
        int idx = 0;
        for (std::size_t i = 0; i < devs.size(); ++i)
            if (devs[i] == g_audio_device) idx = static_cast<int>(i);
        const int n = static_cast<int>(devs.size());
        idx = (idx + step % n + n) % n;
        g_audio_device = devs[idx];
        g_keys.audio_device = g_audio_device;
        reopen_audio_device(g_audio_device);
        save_setting("audio_device", g_audio_device.empty() ? "default" : g_audio_device, "audio device");
        set_notice("Audio output: " + (g_audio_device.empty() ? std::string("System Default") : g_audio_device));
        break;
    }
    case Command::audio_stretch:
        g_audio_stretch = !g_audio_stretch;
        g_keys.audio_stretch = g_audio_stretch ? 1 : 0;
        apply_audio_settings();
        save_setting("audio_stretch", g_audio_stretch ? "on" : "off", "audio time-stretch");
        break;
    case Command::chime_volume: {
        const int next = std::clamp(g_chime_vol.load(std::memory_order_relaxed) + step * 5, 0, 100);
        g_chime_vol.store(next, std::memory_order_relaxed);
        g_keys.chime_volume = next;
        save_setting("chime_volume", std::to_string(next), "chime volume");
        if (g_beep_on && next > 0) g_beep_request = 1;
        break;
    }
    case Command::bgm_volume:
        g_bgm_vol = std::clamp(g_bgm_vol + step * 5, 0, 100);
        g_keys.bgm_volume = g_bgm_vol;
        apply_audio_settings();
        save_setting("bgm_volume", std::to_string(g_bgm_vol), "music & voices volume");
        break;
    case Command::sfx_volume:
        g_sfx_vol = std::clamp(g_sfx_vol + step * 5, 0, 100);
        g_keys.sfx_volume = g_sfx_vol;
        apply_audio_settings();
        save_setting("sfx_volume", std::to_string(g_sfx_vol), "sound effects volume");
        break;
    case Command::change_keys: g_key_note.clear(); break;  // (the menu has switched to its keys page)
    case Command::key_edit: g_key_note.clear(); break;     // (the highlighted line waits for a key now)
    case Command::key_defaults: {
        std::vector<int> changed;
        keymap::restore_default_inputs(g_keys, changed);
        write_key_lines(changed);
        bool hk_changed = false;
        if (!g_hotkeys.quicksave_kb.empty()) {
            g_hotkeys.quicksave_kb.clear();
            save_setting("hotkey_quicksave_kb", "none", "Quick Save Hotkey");
            hk_changed = true;
        }
        if (!g_hotkeys.quickload_kb.empty()) {
            g_hotkeys.quickload_kb.clear();
            save_setting("hotkey_quickload_kb", "none", "Quick Load Hotkey");
            hk_changed = true;
        }
        g_key_note = (changed.empty() && !hk_changed) ? "These are the default keys already." : "The default keys are back.";
        std::fprintf(stderr, "[menu] the default keys are back (%zu button%s changed)\n", changed.size(), changed.size() == 1 ? "" : "s");
        break;
    }
    case Command::keys:
        // the menu stays open behind the card (the game keeps holding); the card's own buttons close it when they save or load
        show_key_card("Keys in the quick menu");
        break;
    case Command::coop_pass_control:
        if (g_coop.active()) g_coop.pass_authority_next(coop::AuthorityReason::ManualF6);
        break;
    case Command::coop_resync:
        if (g_coop.active()) {
            if (g_coop.has_authority()) g_coop.broadcast_checkpoint(false);
            else g_coop.request_resync();
        }
        break;
    case Command::coop_slot_1:
    case Command::coop_slot_2:
    case Command::coop_slot_3:
    case Command::coop_slot_4: {
        const int slot = static_cast<int>(c) - static_cast<int>(Command::coop_slot_1);
        const std::uint8_t cur = g_coop.settings().slot_owner[slot];
        g_coop.set_slot_owner(slot, static_cast<std::uint8_t>((cur + (step < 0 ? 3 : 1)) & 3u));
        break;
    }
    case Command::coop_auto_turn:
        g_coop.set_auto_battle_turn(!g_coop.settings().auto_battle_turn);
        break;
    case Command::coop_relay_combos:
        g_coop.set_relay_combos(!g_coop.settings().relay_combos);
        break;
    case Command::coop_hud_toggle:
        g_coop.set_show_hud(!g_coop.settings().show_hud);
        break;
    case Command::coop_ping_toggle:
        g_coop.set_allow_pings(!g_coop.settings().allow_pings);
        break;
    case Command::coop_chat_toggle:
        g_coop.set_show_chat(!g_coop.settings().show_chat);
        break;
    case Command::quit:
        std::fprintf(stderr, "[menu] Return to Launcher: the memory card is written, the game ends\n");
        g_menu_exit_code.store(0, std::memory_order_relaxed);
        ps2::flush_memory_card();  // right away, as when the window is closed
        ps2::halt("quit from the quick menu");
        close_menu("Return to Launcher");  // a game that waits for the menu must go on to see the halt
        return;
    case Command::restart_game:
        std::fprintf(stderr, "[menu] Restart Game: the memory card is written, restarting cleanly\n");
        g_menu_exit_code.store(quickmenu::kExitCodeRestart, std::memory_order_relaxed);
        ps2::flush_memory_card();
        ps2::halt("restart from the quick menu");
        close_menu("Restart Game");
        return;
    case Command::exit_all:
        std::fprintf(stderr, "[menu] Exit Everything: the memory card is written, closing game and launcher\n");
        g_menu_exit_code.store(quickmenu::kExitCodeExitAll, std::memory_order_relaxed);
        ps2::flush_memory_card();
        ps2::halt("exit all from the quick menu");
        close_menu("Exit Everything");
        return;
    default:
        break;
    }
    menu_paint();
}

bool is_help_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Help];
    return std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

bool is_menu_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Menu];
    return k == SDL_SCANCODE_F1 || std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

// the pointer in window pixels (events can be in the SDL renderer's logical units; the mouse state is not)
void menu_pointer_pixels(int &px, int &py) {
    int x = 0, y = 0, ww = 1, wh = 1, pw = 0, ph = 0;
    SDL_GetMouseState(&x, &y);
    SDL_GetWindowSize(g_window, &ww, &wh);
    window_pixels(pw, ph);
    px = x * pw / std::max(ww, 1);
    py = y * ph / std::max(wh, 1);
}

bool menu_pointer_select() {
    int px = 0, py = 0;
    menu_pointer_pixels(px, py);
    return g_menu.select_at(px, py);
}

// Keys, buttons and the mouse for the menu. True when the event was the menu's (while it is open every key and button is).
bool menu_event(const SDL_Event &e) {
    using quickmenu::Command;
    if (!g_menu.is_open()) {
        if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.scancode == SDL_SCANCODE_F12) {
            take_manual_screenshot();
            return true;
        }
        if (e.type == SDL_KEYDOWN && !e.key.repeat && is_menu_key(e.key.keysym.scancode)) {
            open_menu((std::string("key ") + SDL_GetScancodeName(e.key.keysym.scancode)).c_str());
            return true;
        }
        if (e.type == SDL_CONTROLLERBUTTONDOWN) {
            SDL_GameController *pad = SDL_GameControllerFromInstanceID(e.cbutton.which);
            const int b = e.cbutton.button;
            const bool default_menu_chord = (g_hotkeys.menu_pad == (kStart | kSelect));
            const bool both = default_menu_chord && pad &&
                              ((b == SDL_CONTROLLER_BUTTON_START && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK)) ||
                               (b == SDL_CONTROLLER_BUTTON_BACK && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START)));
            if (b == SDL_CONTROLLER_BUTTON_GUIDE || both) {
                open_menu(b == SDL_CONTROLLER_BUTTON_GUIDE ? "the controller's Guide button" : "Select + Start on the controller");
                return true;
            }
        }
        return false;
    }
    const auto side = [](int step) {
        if (g_menu.on_achievements_page()) {
            g_menu.cycle_ach_status(step);
            if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuMove);
            menu_paint();
            return;
        }
        const Command c = g_menu.side();
        menu_command(c, step);
        if (g_beep_on && c != Command::none && g_beep_request.load(std::memory_order_relaxed) == 0) {
            g_ui_chimes.trigger(ui_chimes::Kind::MenuSelect);
        }
    };
    const auto move = [](int step) {
        g_menu.move(step);
        if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuMove);
        menu_paint();
    };
    // Esc, Circle, the right mouse button: one page back on sub-pages, else the menu closes
    const auto back = [](const char *why) {
        if (g_menu.back()) {
            if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuBack);
            menu_paint();
        } else {
            close_menu(why);
        }
    };
    if (g_menu.capturing()) return capture_event(e);
    if (g_menu.typing_scale()) {
        if (e.type == SDL_KEYDOWN) {
            const SDL_Scancode k = e.key.keysym.scancode;
            if (k == SDL_SCANCODE_ESCAPE) {
                g_menu.cancel_scale_input();
                menu_paint();
            } else if (k == SDL_SCANCODE_BACKSPACE) {
                g_menu.backspace_scale_digit();
                menu_paint();
            } else if (k == SDL_SCANCODE_RETURN || k == SDL_SCANCODE_KP_ENTER) {
                const int val = g_menu.finish_scale_input(1, max_scale_limit());
                apply_new_scale(val);
                menu_paint();
            } else if (k >= SDL_SCANCODE_1 && k <= SDL_SCANCODE_9) {
                g_menu.push_scale_digit(static_cast<char>('1' + (k - SDL_SCANCODE_1)));
                menu_paint();
            } else if (k == SDL_SCANCODE_0 || k == SDL_SCANCODE_KP_0) {
                g_menu.push_scale_digit('0');
                menu_paint();
            } else if (k >= SDL_SCANCODE_KP_1 && k <= SDL_SCANCODE_KP_9) {
                g_menu.push_scale_digit(static_cast<char>('1' + (k - SDL_SCANCODE_KP_1)));
                menu_paint();
            }
            return true;
        }
        if (e.type == SDL_CONTROLLERBUTTONDOWN) {
            if (e.cbutton.button == SDL_CONTROLLER_BUTTON_B) {
                g_menu.cancel_scale_input();
                menu_paint();
            } else if (e.cbutton.button == SDL_CONTROLLER_BUTTON_A) {
                const int val = g_menu.finish_scale_input(1, max_scale_limit());
                apply_new_scale(val);
                menu_paint();
            }
            return true;
        }
        if (e.type == SDL_KEYUP || e.type == SDL_CONTROLLERBUTTONUP || e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) return true;
        return false;
    }
    switch (e.type) {
    case SDL_KEYDOWN: {
        const SDL_Scancode k = e.key.keysym.scancode;
        if (!e.key.repeat && is_menu_key(k)) {
            close_menu("its key");
            return true;
        }
        switch (k) {
        case SDL_SCANCODE_UP: case SDL_SCANCODE_W: move(-1); break;
        case SDL_SCANCODE_DOWN: case SDL_SCANCODE_S: move(1); break;
        case SDL_SCANCODE_PAGEUP:
            g_menu.page_move(-1);
            if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuMove);
            menu_paint();
            break;
        case SDL_SCANCODE_PAGEDOWN:
            g_menu.page_move(1);
            if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuMove);
            menu_paint();
            break;
        case SDL_SCANCODE_X:
            if (!e.key.repeat && g_menu.on_save_states_page()) menu_command(Command::slot_save, 1);
            break;
        case SDL_SCANCODE_L:
            if (!e.key.repeat && g_menu.on_save_states_page()) menu_command(Command::slot_load, 1);
            break;
        case SDL_SCANCODE_DELETE:
            if (!e.key.repeat && g_menu.on_save_states_page()) menu_command(Command::slot_delete, 1);
            break;
        case SDL_SCANCODE_LEFT: case SDL_SCANCODE_A: side(-1); break;
        case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_D: side(1); break;
        case SDL_SCANCODE_Q:
            if (g_menu.on_settings_page()) {
                g_menu.switch_tab(-1);
                if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuMove);
                menu_paint();
            } else if (g_menu.on_achievements_page()) {
                g_menu.cycle_ach_tier(-1);
                if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuMove);
                menu_paint();
            }
            break;
        case SDL_SCANCODE_E:
            if (g_menu.on_settings_page()) {
                g_menu.switch_tab(1);
                if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuMove);
                menu_paint();
            } else if (g_menu.on_achievements_page()) {
                g_menu.cycle_ach_tier(1);
                if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuMove);
                menu_paint();
            }
            break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE:
            if (!e.key.repeat) {
                const Command c = g_menu.choose();
                menu_command(c, 1, true);
                if (g_beep_on && c != Command::none && c != Command::resume && g_beep_request.load(std::memory_order_relaxed) == 0) {
                    g_ui_chimes.trigger(ui_chimes::Kind::MenuSelect);
                }
            }
            break;
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE:
            if (!e.key.repeat) back(k == SDL_SCANCODE_ESCAPE ? "Esc" : "Backspace");
            break;
        // the program's keys keep working; those that need the game running close the menu first
        case SDL_SCANCODE_F2: if (!e.key.repeat) menu_command(Command::look, 1); break;
        case SDL_SCANCODE_F5:
            if (!e.key.repeat &&
                (g_menu.on_save_states_page() ||
                 nocturne::hotkeys::kb_chord_matches(g_hotkeys.quicksave_kb, "F5", false, false, false))) {
                menu_command(g_menu.on_save_states_page() ? Command::slot_save : Command::save, 1);
            }
            break;
        case SDL_SCANCODE_F6:
            if (!e.key.repeat) {
                set_active_save_slot((g_save_slot + 9) % 10, false);
                if (g_menu.on_save_states_page()) g_menu.select_slot(g_save_slot);
                menu_paint();
            }
            break;
        case SDL_SCANCODE_F7:
            if (!e.key.repeat) {
                set_active_save_slot((g_save_slot + 1) % 10, false);
                if (g_menu.on_save_states_page()) g_menu.select_slot(g_save_slot);
                menu_paint();
            }
            break;
        case SDL_SCANCODE_F8:
            if (!e.key.repeat &&
                (g_menu.on_save_states_page() ||
                 nocturne::hotkeys::kb_chord_matches(g_hotkeys.quickload_kb, "F8", false, false, false))) {
                menu_command(g_menu.on_save_states_page() ? Command::slot_load : Command::load, 1);
            }
            break;
        case SDL_SCANCODE_F9:
            if (!e.key.repeat) {
                close_menu("F9");
                ps2::quick_request(ps2::QuickKey::report);
            }
            break;
        case SDL_SCANCODE_F11: if (!e.key.repeat) menu_command(Command::fullscreen, 1); break;
        case SDL_SCANCODE_F12: if (!e.key.repeat) take_manual_screenshot(); break;
        default:
            if (!e.key.repeat && g_menu.on_save_states_page()) {
                int digit = -1;
                if (k >= SDL_SCANCODE_1 && k <= SDL_SCANCODE_9) digit = 1 + (k - SDL_SCANCODE_1);
                else if (k == SDL_SCANCODE_0 || k == SDL_SCANCODE_KP_0) digit = 0;
                else if (k >= SDL_SCANCODE_KP_1 && k <= SDL_SCANCODE_KP_9) digit = 1 + (k - SDL_SCANCODE_KP_1);
                if (digit >= 0) {
                    g_menu.select_slot(digit);
                    if (g_menu.save_picker_mode() == quickmenu::SavePickerMode::save_pick) menu_command(Command::slot_save, 1);
                    else if (g_menu.save_picker_mode() == quickmenu::SavePickerMode::load_pick) menu_command(Command::slot_load, 1);
                    else menu_paint();
                    break;
                }
            }
            if (!e.key.repeat && is_help_key(k)) menu_command(Command::keys, 1);
            break;
        }
        return true;
    }
    case SDL_KEYUP: return true;
    case SDL_CONTROLLERBUTTONDOWN:
        switch (e.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: move(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: move(1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: side(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: side(1); break;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
            if (g_menu.on_settings_page()) {
                g_menu.switch_tab(-1);
                if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuMove);
                menu_paint();
            } else if (g_menu.on_achievements_page()) {
                g_menu.cycle_ach_tier(-1);
                if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuMove);
                menu_paint();
            }
            break;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
            if (g_menu.on_settings_page()) {
                g_menu.switch_tab(1);
                if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuMove);
                menu_paint();
            } else if (g_menu.on_achievements_page()) {
                g_menu.cycle_ach_tier(1);
                if (g_beep_on) g_ui_chimes.trigger(ui_chimes::Kind::MenuMove);
                menu_paint();
            }
            break;
        case SDL_CONTROLLER_BUTTON_X:
            if (g_menu.on_save_states_page()) menu_command(Command::slot_save, 1);
            break;
        case SDL_CONTROLLER_BUTTON_Y:
            if (g_menu.on_save_states_page()) {
                menu_command(Command::slot_delete, 1);
            }
            break;
        case SDL_CONTROLLER_BUTTON_A: {
            const Command c = g_menu.choose();
            menu_command(c, 1, true);
            if (g_beep_on && c != Command::none && c != Command::resume && g_beep_request.load(std::memory_order_relaxed) == 0) {
                g_ui_chimes.trigger(ui_chimes::Kind::MenuSelect);
            }
            break;
        }  // Cross (the bottom button)
        case SDL_CONTROLLER_BUTTON_B: back("Circle"); break;              // Circle (the right one)
        case SDL_CONTROLLER_BUTTON_GUIDE: close_menu("the Guide button"); break;
        case SDL_CONTROLLER_BUTTON_START: close_menu("Start"); break;
        default: break;
        }
        return true;
    case SDL_CONTROLLERBUTTONUP: return true;
    case SDL_CONTROLLERAXISMOTION:
        if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
            // the left stick moves the highlight once per push
            int &was = g_stick_step[g_pads[1] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[1])) == e.caxis.which ? 1 : 0];
            const int now = e.caxis.value < -20000 ? -1 : e.caxis.value > 20000 ? 1 : (std::abs(e.caxis.value) < 8000 ? 0 : was);
            if (now && now != was) move(now);
            was = now;
        }
        return true;
    case SDL_MOUSEMOTION:
        if (g_menu.dragging_window()) {
            int px = 0, py = 0;
            menu_pointer_pixels(px, py);
            if (g_menu.update_drag(px, py)) menu_paint();
            return true;
        }
        if ((e.motion.xrel || e.motion.yrel) && menu_pointer_select()) menu_paint();  // only a pointer that moved (not one that the window moved under)
        return true;
    case SDL_MOUSEBUTTONDOWN:
        if (e.button.button == SDL_BUTTON_LEFT) {
            int px = 0, py = 0;
            menu_pointer_pixels(px, py);
            if (g_menu.begin_drag_at(px, py)) {
                menu_paint();
                return true;
            }
            Command cmd = Command::none;
            if (g_menu.click_at(px, py, cmd)) {
                menu_command(cmd, 1, true);
                if (g_beep_on && cmd != Command::none && cmd != Command::resume && g_beep_request.load(std::memory_order_relaxed) == 0) {
                    g_ui_chimes.trigger(ui_chimes::Kind::MenuSelect);
                }
            }
        } else if (e.button.button == SDL_BUTTON_RIGHT) {
            back("the right mouse button");
        }
        return true;
    case SDL_MOUSEBUTTONUP:
        if (e.button.button == SDL_BUTTON_LEFT && g_menu.end_drag()) {
            if (g_menu.has_custom_position()) {
                const int mx = g_menu.custom_x();
                const int my = g_menu.custom_y();
                g_keys.menu_pos_x = mx;
                g_keys.menu_pos_y = my;
                rewrite_keys_file([mx, my](const std::string &t) {
                    std::string s = keymap::with_setting(t, "menu_pos_x", std::to_string(mx));
                    return keymap::with_setting(s, "menu_pos_y", std::to_string(my));
                }, "menu position");
            }
            menu_paint();
        }
        return true;
    case SDL_MOUSEWHEEL:
        if (e.wheel.y) {
            int mx = 0, my = 0;
            SDL_GetMouseState(&mx, &my);
            int px = mx, py = my;
            menu_pointer_pixels(px, py);
            Command cmd = Command::none;
            if (g_menu.wheel_at(px, py, cmd) && cmd != Command::none) {
                menu_command(cmd, e.wheel.y > 0 ? 1 : -1, false);
                if (g_beep_on && g_beep_request.load(std::memory_order_relaxed) == 0) {
                    g_ui_chimes.trigger(ui_chimes::Kind::MenuMove);
                }
            } else {
                move(e.wheel.y > 0 ? -1 : 1);
            }
        }
        return true;
    default: return false;
    }
}

void show_notice() {
    if (g_autosave_trigger.exchange(false, std::memory_order_acq_rel)) {
        if (!g_menu.is_open() && g_autosave_on.load(std::memory_order_relaxed)) {
            capture_slot_thumbnail();
            g_cached_thumb_slot = -1;
            g_note_wanted = true;
            ps2::quick_request_slot(ps2::QuickKey::save, ps2::kAutosaveSlot);
        }
    }
    ps2::QuickNotice n;
    if (ps2::quick_notice(n)) {
        g_notice_text = n.text;
        g_notice_until = SDL_GetTicks() + (n.kind == 0 ? 5000u : 6000u);
        if (g_note_wanted && n.kind > 0) {  // the answer to a save or load that the menu asked for: shown over the picture for a moment
            g_note_wanted = false;
            if (!g_menu.is_open()) {
                g_note_text = n.text;
                g_note_until = SDL_GetTicks() + 2500;
                menu_paint(false);
            }
        }
        if (n.kind == 2 && g_pipe) g_pipe->flush();  // the sound from before the load (the tone comes on top of the game's sound, so it stays)
        if (g_beep_on && n.kind > 0) g_beep_request = n.kind;
        refresh_title();
    } else if (!g_notice_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_notice_until) >= 0) {
        g_notice_text.clear();
        refresh_title();
    }
    if (!g_note_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_note_until) >= 0) {
        g_note_text.clear();
        if (!g_menu.is_open()) menu_paint(false);
    }
    ps2::MemcardAlertKind mc_alert = ps2::MemcardAlertKind::none;
    std::string mc_detail;
    int mc_slot = 0;
    std::string mc_all;  // both slots can have an alert at start; they are shown together
    while (ps2::take_memory_card_alert(mc_alert, mc_detail, &mc_slot)) {
        std::string msg;
        if (mc_slot == 1) {
            // The card in slot 2 (--memcard2); the slot 1 texts below name slot 1 and memcard.fresh.ps2.
            switch (mc_alert) {
            case ps2::MemcardAlertKind::locked_busy:
                msg = nocturne::i18n::tr("mc.alert.slot2.locked_busy",
                    "Memory Card 2 is in use by another window, so Slot 2 is empty this run");
                break;
            case ps2::MemcardAlertKind::restored_backup:
                msg = nocturne::i18n::tr("mc.alert.slot2.restored_backup",
                    "Memory Card 2 was damaged and has been restored from its backups (the damaged copy is kept)");
                break;
            case ps2::MemcardAlertKind::damaged_kept:
                msg = nocturne::i18n::tr("mc.alert.slot2.damaged_kept",
                    "Memory Card 2 has damaged pages; a copy was saved as *.damaged-*.ps2");
                break;
            case ps2::MemcardAlertKind::fallback_fresh:
                msg = nocturne::i18n::tr("mc.alert.slot2.fallback_fresh",
                    "Memory Card 2 can't be read. It is left as it is, and this run saves to a fresh card beside it");
                break;
            case ps2::MemcardAlertKind::unusable_none:
                msg = nocturne::i18n::tr("mc.alert.slot2.unusable_none",
                    "Memory Card 2 can't be read, so Slot 2 is empty this run to protect your files");
                break;
            default:
                break;
            }
            mc_alert = ps2::MemcardAlertKind::none;
        }
        switch (mc_alert) {
        case ps2::MemcardAlertKind::locked_busy:
            msg = nocturne::i18n::tr("mc.alert.locked_busy",
                "Memory Card in use by another window — Slot 1 disabled this run");
            break;
        case ps2::MemcardAlertKind::restored_backup:
            msg = nocturne::i18n::tr("mc.alert.restored_backup",
                "Damaged Memory Card detected — auto-restored from .backups/ (old copy saved)");
            break;
        case ps2::MemcardAlertKind::damaged_kept:
            msg = nocturne::i18n::tr("mc.alert.damaged_kept",
                "Memory Card ECC warning — backup copy saved as *.damaged-*.ps2");
            break;
        case ps2::MemcardAlertKind::fallback_fresh:
            msg = nocturne::i18n::tr("mc.alert.fallback_fresh",
                "Memory Card unreadable — original kept safe; using memcard.fresh.ps2");
            break;
        case ps2::MemcardAlertKind::unusable_none:
            msg = nocturne::i18n::tr("mc.alert.unusable_none",
                "Memory Card unreadable — Slot 1 disabled to protect your files");
            break;
        default:
            break;
        }
        if (!msg.empty()) mc_all += (mc_all.empty() ? "" : "  |  ") + msg;
    }
    if (!mc_all.empty()) {
        g_notice_text = mc_all;
        g_notice_until = SDL_GetTicks() + 7000u;
        g_note_text = mc_all;
        g_note_until = SDL_GetTicks() + 7000u;
        if (!g_menu.is_open()) menu_paint(false);
        refresh_title();
    }
}

// PS2_HITCH_LOG=<ms>: SDL_PollEvent also pumps the system's messages and looks for controllers; say when it, or the handling of
// one event, took long (docs/hitches.md).
bool timed_poll_event(SDL_Event &e) {
    window_stage("asking the system for window events (SDL_PollEvent)");
    if (!ps2::hitch::on()) return SDL_PollEvent(&e) != 0;
    const auto t0 = ps2::hitch::Clock::now();
    const bool got = SDL_PollEvent(&e) != 0;
    const double ms = ps2::hitch::ms_since(t0);
    if (ms > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] SDL_PollEvent took %.1f ms (it returned %s, event type 0x%x)%s", ms, got ? "an event" : "nothing", got ? e.type : 0u, "\n");
    return got;
}

struct EventTimer {
    Uint32 type;
    ps2::hitch::Clock::time_point t0 = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
    ~EventTimer() {
        if (!ps2::hitch::on()) return;
        const double ms = ps2::hitch::ms_since(t0);
        if (ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] handling the event of type 0x%x took %.1f ms%s", type, ms, "\n");
    }
};

bool photo_mode_event(const SDL_Event &e) {
    if (!g_photo_mode) return false;
    if (e.type == SDL_KEYDOWN) {
        const SDL_Scancode k = e.key.keysym.scancode;
        if (!e.key.repeat) {
            if (k == SDL_SCANCODE_ESCAPE || k == SDL_SCANCODE_F4) {
                exit_photo_mode(k == SDL_SCANCODE_F4 ? "F4" : "Esc");
                return true;
            }
            if (k == SDL_SCANCODE_F1) {
                exit_photo_mode("F1");
                open_menu("F1");
                return true;
            }
            if (k == SDL_SCANCODE_SPACE) {
                g_photo_frozen = true;
                g_menu_hold.store(true, std::memory_order_release);
                if (g_pipe) g_pipe->set_paused(true);
                g_photo_step_once.store(true, std::memory_order_release);
                menu_paint(true);
                return true;
            }
            if (k == SDL_SCANCODE_P) {
                g_photo_frozen = !g_photo_frozen;
                g_menu_hold.store(g_photo_frozen, std::memory_order_release);
                if (g_pipe) g_pipe->set_paused(g_photo_frozen);
                menu_paint(true);
                return true;
            }
            if (k == SDL_SCANCODE_TAB) {
                g_photo_hide_hud = !g_photo_hide_hud;
                apply_video_params();
                if (g_photo_frozen) g_photo_step_once.store(true, std::memory_order_release);
                menu_paint(true);
                return true;
            }
            if (k == SDL_SCANCODE_R) {
                g_photo_pan_x = 0.0f;
                g_photo_pan_y = 0.0f;
                g_photo_zoom = 1.0f;
                g_photo_roll_deg = 0.0f;
                apply_video_params();
                menu_paint(true);
                return true;
            }
            if (k == SDL_SCANCODE_H) {
                g_photo_show_bar = !g_photo_show_bar;
                menu_paint(true);
                return true;
            }
            if (k == SDL_SCANCODE_F12 || k == SDL_SCANCODE_RETURN || k == SDL_SCANCODE_KP_ENTER) {
                take_manual_screenshot();
                return true;
            }
            if (k == SDL_SCANCODE_F11) {
                toggle_fullscreen();
                return true;
            }
        }
        return true;
    }
    if (e.type == SDL_KEYUP) return true;
    if (e.type == SDL_MOUSEWHEEL) {
        g_photo_zoom = std::clamp(g_photo_zoom + static_cast<float>(e.wheel.y) * 0.10f, 0.50f, 3.00f);
        apply_video_params();
        menu_paint(true);
        return true;
    }
    if (e.type == SDL_MOUSEBUTTONDOWN) {
        if (e.button.button == SDL_BUTTON_LEFT) g_photo_drag_l = true;
        if (e.button.button == SDL_BUTTON_RIGHT) g_photo_drag_r = true;
        return true;
    }
    if (e.type == SDL_MOUSEBUTTONUP) {
        if (e.button.button == SDL_BUTTON_LEFT) g_photo_drag_l = false;
        if (e.button.button == SDL_BUTTON_RIGHT) g_photo_drag_r = false;
        return true;
    }
    if (e.type == SDL_MOUSEMOTION) {
        bool changed = false;
        if (g_photo_drag_l) {
            g_photo_pan_x = std::clamp(g_photo_pan_x + static_cast<float>(e.motion.xrel) * 0.0012f / std::max(g_photo_zoom, 0.5f), -0.45f, 0.45f);
            g_photo_pan_y = std::clamp(g_photo_pan_y + static_cast<float>(e.motion.yrel) * 0.0012f / std::max(g_photo_zoom, 0.5f), -0.45f, 0.45f);
            changed = true;
        }
        if (g_photo_drag_r) {
            g_photo_roll_deg = std::clamp(g_photo_roll_deg + static_cast<float>(e.motion.xrel) * 0.25f, -45.0f, 45.0f);
            changed = true;
        }
        if (changed) {
            apply_video_params();
            menu_paint(true);
        }
        return true;
    }
    if (e.type == SDL_CONTROLLERBUTTONDOWN) {
        switch (e.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_B: exit_photo_mode("Circle"); break;
        case SDL_CONTROLLER_BUTTON_A: take_manual_screenshot(); break;
        case SDL_CONTROLLER_BUTTON_X:
            g_photo_hide_hud = !g_photo_hide_hud;
            apply_video_params();
            if (g_photo_frozen) g_photo_step_once.store(true, std::memory_order_release);
            menu_paint(true);
            break;
        case SDL_CONTROLLER_BUTTON_Y:
            g_photo_show_bar = !g_photo_show_bar;
            menu_paint(true);
            break;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
            g_photo_frozen = true;
            g_menu_hold.store(true, std::memory_order_release);
            if (g_pipe) g_pipe->set_paused(true);
            g_photo_step_once.store(true, std::memory_order_release);
            menu_paint(true);
            break;
        case SDL_CONTROLLER_BUTTON_START:
            g_photo_frozen = !g_photo_frozen;
            g_menu_hold.store(g_photo_frozen, std::memory_order_release);
            if (g_pipe) g_pipe->set_paused(g_photo_frozen);
            menu_paint(true);
            break;
        case SDL_CONTROLLER_BUTTON_LEFTSTICK:
            g_photo_pan_x = 0.0f;
            g_photo_pan_y = 0.0f;
            g_photo_zoom = 1.0f;
            g_photo_roll_deg = 0.0f;
            apply_video_params();
            menu_paint(true);
            break;
        default: break;
        }
        return true;
    }
    if (e.type == SDL_CONTROLLERBUTTONUP || e.type == SDL_CONTROLLERAXISMOTION) return true;
    return false;
}

void tick_photo_mode_camera() {
    if (!g_photo_mode) return;
    static Uint32 last_ms = 0;
    const Uint32 now = SDL_GetTicks();
    const float dt = last_ms ? std::clamp(static_cast<float>(now - last_ms) / 1000.0f, 0.001f, 0.05f) : 0.016f;
    last_ms = now;
    const Uint8 *keys = SDL_GetKeyboardState(nullptr);
    float dx = 0.0f, dy = 0.0f, dz = 0.0f, dr = 0.0f;
    if (keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT])  dx += 1.0f;
    if (keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT]) dx -= 1.0f;
    if (keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP])    dy += 1.0f;
    if (keys[SDL_SCANCODE_S] || keys[SDL_SCANCODE_DOWN])  dy -= 1.0f;
    if (keys[SDL_SCANCODE_EQUALS] || keys[SDL_SCANCODE_KP_PLUS])  dz += 1.0f;
    if (keys[SDL_SCANCODE_MINUS]  || keys[SDL_SCANCODE_KP_MINUS]) dz -= 1.0f;
    if (keys[SDL_SCANCODE_Q]) dr -= 1.0f;
    if (keys[SDL_SCANCODE_E]) dr += 1.0f;
    if (SDL_GameController *pad = g_pads[0]) {
        const auto norm = [](Sint16 v) {
            const float f = static_cast<float>(v) / 32767.0f;
            return std::abs(f) < 0.18f ? 0.0f : f;
        };
        dx -= norm(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX));
        dy -= norm(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY));
        dr += norm(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX));
        const float l2 = static_cast<float>(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT)) / 32767.0f;
        const float r2 = static_cast<float>(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) / 32767.0f;
        if (r2 > 0.12f) dz += r2;
        if (l2 > 0.12f) dz -= l2;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) dr -= 1.0f;
    }
    if (std::abs(dx) > 0.001f || std::abs(dy) > 0.001f || std::abs(dz) > 0.001f || std::abs(dr) > 0.001f) {
        const float pan_speed = 0.35f / std::max(g_photo_zoom, 0.5f);
        g_photo_pan_x = std::clamp(g_photo_pan_x + dx * pan_speed * dt, -0.45f, 0.45f);
        g_photo_pan_y = std::clamp(g_photo_pan_y + dy * pan_speed * dt, -0.45f, 0.45f);
        g_photo_zoom = std::clamp(g_photo_zoom + dz * 1.15f * dt, 0.50f, 3.00f);
        g_photo_roll_deg = std::clamp(g_photo_roll_deg + dr * 38.0f * dt, -45.0f, 45.0f);
        apply_video_params();
        menu_paint(true);
    }
}

void poll() {
    window_stage("window thread: starting a pass of poll()");
    if (ps2_pad_script::active()) ps2_pad_script::tick(g_menu.is_open());
    ps2::quick_watchdog();
    take_key_card_answer();
    if (g_coop.active() && g_coop.host_disconnected()) {
        static bool coop_host_exit_shown = false;
        if (!coop_host_exit_shown) {
            coop_host_exit_shown = true;
            SDL_ShowSimpleMessageBox(
                SDL_MESSAGEBOX_INFORMATION,
                "Co-op Session Ended",
                "Host ended the co-op session.\nReturning to the Shadow Hearts: Nocturne Launcher.",
                g_window);
            ps2::flush_memory_card();
            ps2::halt("host ended co-op session");
            exit_photo_mode("host ended co-op session");
            close_menu("host ended co-op session");
            g_coop.stop();
        }
    }
    static Uint32 s_last_shift_up_ms = 0;
    SDL_Event e;
    while (timed_poll_event(e)) {
        window_stage("handling a window event");
        const EventTimer event_timer{e.type};
        if (e.type == SDL_KEYUP &&
            (e.key.keysym.scancode == SDL_SCANCODE_LSHIFT || e.key.keysym.scancode == SDL_SCANCODE_RSHIFT)) {
            s_last_shift_up_ms = e.key.timestamp;
        }
        if (e.type == SDL_QUIT) {
            ps2::flush_memory_card();  // right away: a save made a moment ago must not wait for the emulation to wind down
            ps2::halt("window closed");
            exit_photo_mode("window closed");
            close_menu("the window was closed");  // a game that waits for the menu must go on to see the halt
        }
        if (nocturne::prompts::note_event(e) && (g_menu.is_open() || g_photo_mode)) menu_paint();
        if (photo_mode_event(e)) continue;
        if (menu_event(e)) continue;
        {
            bool coop_ov_dirty = false;
            if (g_coop_overlay.handle_sdl_event(e, g_coop, g_menu.is_open(), coop_ov_dirty)) {
                if (coop_ov_dirty) menu_paint(false);
                continue;
            }
        }
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_TAB && !e.key.repeat) {
            g_turbo_held.store(true, std::memory_order_relaxed);
            g_last.store(0, std::memory_order_relaxed);
        }
        if (e.type == SDL_KEYUP && e.key.keysym.scancode == SDL_SCANCODE_TAB) {
            g_turbo_held.store(false, std::memory_order_relaxed);
            g_last.store(0, std::memory_order_relaxed);
        }
        if (e.type == SDL_KEYDOWN && !e.key.repeat &&
            (e.key.keysym.scancode == SDL_SCANCODE_F11 ||
             (e.key.keysym.scancode == SDL_SCANCODE_RETURN && (e.key.keysym.mod & KMOD_ALT)))) {
            toggle_fullscreen();
        }
        // F1 the quick menu (menu_event), F3 toggle Turbo, Numpad 0-9 quick save / Shift+Numpad 0-9 quick load, F9 report, F10 corner FPS HUD
        if (e.type == SDL_KEYDOWN && !e.key.repeat) {
            if (is_help_key(e.key.keysym.scancode))
                show_key_card((std::string("key ") + SDL_GetScancodeName(e.key.keysym.scancode) + " went down").c_str());
            // Custom Quick Save / Quick Load keyboard chords (default unbound; configured via keys.ini / Hotkeys).
            // Return/skip built-in function keys when a user-bound chord matches so overlapping keys never double-trigger.
            bool custom_hotkey_handled = false;
            if (!g_hotkeys.quicksave_kb.empty() || !g_hotkeys.quickload_kb.empty()) {
                const char *kname = SDL_GetScancodeName(e.key.keysym.scancode);
                const bool kc = (e.key.keysym.mod & KMOD_CTRL) != 0;
                const bool ks = (e.key.keysym.mod & KMOD_SHIFT) != 0;
                const bool ka = (e.key.keysym.mod & KMOD_ALT) != 0;
                if (kname && *kname) {
                    if (nocturne::hotkeys::kb_chord_matches(g_hotkeys.quicksave_kb, kname, kc, ks, ka)) {
                        do_slot_save(g_save_slot, false);
                        custom_hotkey_handled = true;
                    } else if (nocturne::hotkeys::kb_chord_matches(g_hotkeys.quickload_kb, kname, kc, ks, ka)) {
                        do_slot_load(g_save_slot, false);
                        custom_hotkey_handled = true;
                    }
                }
            }
            if (custom_hotkey_handled) continue;
            if (e.key.keysym.scancode == SDL_SCANCODE_F2) cycle_look();
            if (e.key.keysym.scancode == SDL_SCANCODE_F3) {
                if ((e.key.keysym.mod & KMOD_CTRL) && nocturne::ring::probe_enabled()) {
                    const std::string msg = g_ring_probe.step(ps2::g_ram, ps2::kRamSize, nocturne::active_ps2_game_slug());
                    set_notice(msg);
                    g_note_text = msg;
                    g_note_until = SDL_GetTicks() + 2600;
                    menu_paint(false);
                } else if (!g_experimental_beta.load(std::memory_order_relaxed)) {
                    // Turbo is gated behind Experimental / Beta Features
                } else if (g_coop.active()) {
                    const std::string msg = "Turbo disabled in Co-op";
                    set_notice(msg);
                    g_note_text = msg;
                    g_note_until = SDL_GetTicks() + 1400;
                    menu_paint(false);
                } else {
                    const bool next = !g_turbo_toggled.load(std::memory_order_relaxed);
                    g_turbo_toggled.store(next, std::memory_order_relaxed);
                    g_last.store(0, std::memory_order_relaxed);
                    const int m = g_turbo_speed.load(std::memory_order_relaxed);
                    const std::string spd = m <= 0 ? std::string("Max") : (m == 15 ? std::string("1.5x") : (std::to_string(m) + "x"));
                    const std::string msg = next ? ("Turbo ON (" + spd + ")") : "Turbo OFF";
                    set_notice(msg);
                    g_note_text = msg;
                    g_note_until = SDL_GetTicks() + 1400;
                    menu_paint(false);
                }
            } else if (e.key.keysym.scancode == SDL_SCANCODE_F4) {
                enter_photo_mode("F4");
            } else if (e.key.keysym.scancode == SDL_SCANCODE_F6) {
                if (g_coop.active()) {
                    g_coop.pass_authority_next(coop::AuthorityReason::ManualF6);
                    menu_paint(true);
                }
            } else if (e.key.keysym.scancode == SDL_SCANCODE_F7) {
                if (g_coop.active()) {
                    g_coop.cycle_emote_ping();
                    menu_paint(true);
                }
            } else if ((e.key.keysym.scancode >= SDL_SCANCODE_KP_1 && e.key.keysym.scancode <= SDL_SCANCODE_KP_9) ||
                       e.key.keysym.scancode == SDL_SCANCODE_KP_0) {
                const int kp_slot = (e.key.keysym.scancode == SDL_SCANCODE_KP_0)
                    ? 0
                    : (1 + static_cast<int>(e.key.keysym.scancode - SDL_SCANCODE_KP_1));
                bool ctrl_held = ((e.key.keysym.mod & KMOD_CTRL) != 0) ||
                                 ((SDL_GetModState() & KMOD_CTRL) != 0);
                bool shift_held = ((e.key.keysym.mod & KMOD_SHIFT) != 0) ||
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
                    const bool numlock_on = ((e.key.keysym.mod & KMOD_NUM) != 0) ||
                                            ((GetKeyState(VK_NUMLOCK) & 1) != 0);
                    const bool synth_shift_up = numlock_on && (s_last_shift_up_ms != 0) &&
                                                (e.key.timestamp >= s_last_shift_up_ms) &&
                                                ((e.key.timestamp - s_last_shift_up_ms) <= 50u);
                    shift_held = win_shift || synth_shift_up;
                }
#endif
                if (shift_held && !ctrl_held) {
                    set_active_save_slot(kp_slot, false);
                    do_slot_load(kp_slot, false);
                } else if (ctrl_held && !shift_held) {
                    set_active_save_slot(kp_slot, false);
                    do_slot_save(kp_slot, false);
                }
            } else if (e.key.keysym.scancode == SDL_SCANCODE_F9) {
                bool handled_dev = false;
                {
                    std::lock_guard<std::mutex> mlk(g_mod_mutex);
                    if (g_mod_engine.dev_mode()) {
                        g_mod_reload_pending.store(true, std::memory_order_release);
                        handled_dev = true;
                    }
                }
                if (handled_dev) {
                    set_notice("Mod Dev: Reloading active mods (F9)...");
                    menu_paint(false);
                } else {
                    ps2::quick_request(ps2::QuickKey::report);
                }
            } else if (e.key.keysym.scancode == SDL_SCANCODE_F10) {
                bool is_dev = false;
                {
                    std::lock_guard<std::mutex> mlk(g_mod_mutex);
                    is_dev = g_mod_engine.dev_mode();
                }
                const bool shift_held = (e.key.keysym.mod & KMOD_SHIFT) != 0;
                if (is_dev && shift_held) {
                    g_mod_dev_inspector_open = !g_mod_dev_inspector_open;
                    set_notice(std::string("Mod Dev Inspector (Shift+F10): ") + (g_mod_dev_inspector_open ? "ON" : "OFF"));
                    menu_paint(true);
                } else {
                    g_perf_hud = debug_hud::next_mode(g_perf_hud, 1);
                    g_keys.perf_hud = g_perf_hud;
                    if (g_coop.active()) g_coop.set_debug_telemetry(g_perf_hud != 0);
                    save_setting("perf_hud", debug_hud::mode_config_value(g_perf_hud), "debug & performance HUD");
                    set_notice(std::string("Debug HUD (F10): ") + debug_hud::mode_label_en(g_perf_hud));
                    menu_paint(false);
                }
            }
        }
        if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
            int w = 0, h = 0;
            SDL_GetWindowSizeInPixels(g_window, &w, &h);
            if (g_gpu_present) ps2::resize_window(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
            apply_video_params();  // refresh window_aspect for Auto (Match Window) Hor+
        }
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_EXPOSED) && g_overlay_on)
            menu_paint();  // the panel for the new size
        if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_MINIMIZED) {
            g_win_minimized.store(true, std::memory_order_relaxed);
            g_turbo_held.store(false, std::memory_order_relaxed);
        }
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_RESTORED || e.window.event == SDL_WINDOWEVENT_MAXIMIZED)) {
            g_win_minimized.store(false, std::memory_order_relaxed);
        }
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED || e.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) {
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                g_win_focused.store(true, std::memory_order_relaxed);
                g_win_minimized.store(false, std::memory_order_relaxed);
                g_focus_gained_ticks = SDL_GetTicks();
                reload_keys_if_changed();
            } else {
                g_win_focused.store(false, std::memory_order_relaxed);
                g_turbo_held.store(false, std::memory_order_relaxed);
            }
            apply_mouse_mode();
        }
        if (e.type == SDL_MOUSEMOTION && g_keys.mouse_stick) {
            g_mouse_sum_x += e.motion.xrel;
            g_mouse_sum_y += e.motion.yrel;
        }
        if (e.type == SDL_MOUSEWHEEL) {
            // a turn of the wheel is a press of about a tenth of a second, which the game sees for a few frames
            (e.wheel.y > 0 ? g_wheel_up_until : g_wheel_down_until) = SDL_GetTicks() + 100;
        }
        if (e.type == SDL_CONTROLLERDEVICEADDED) open_pad(e.cdevice.which);
        if (e.type == SDL_CONTROLLERDEVICEREMOVED) close_pad(e.cdevice.which);
        if (e.type == SDL_JOYDEVICEADDED && !SDL_IsGameController(e.jdevice.which))
            std::fprintf(stderr, "[pad] %s is not used: SDL knows no button layout for it (docs/sound-pad.md: gamecontrollerdb.txt)\n",
                         or_unknown(SDL_JoystickNameForIndex(e.jdevice.which)));
    }
    window_stage("reading the controllers");
    if (g_low_latency.load(std::memory_order_relaxed)) {
        SDL_GameControllerUpdate();
    }
    const auto after_events = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
    if (g_photo_mode) {
        tick_photo_mode_camera();
    } else {
        poll_port(0);
        poll_port(1);
    }
    show_notice();
    tick_achievement_toast();
    tick_adaptive_scale();
    if (g_menu_redraw) menu_show_again();
    if (ps2::hitch::on() && ps2::hitch::ms_since(after_events) > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] reading the controllers and the notice took %.1f ms%s", ps2::hitch::ms_since(after_events), "\n");
}

void show_pixels(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h) {
    static int s_last_aspect = -1;
    if (w != g_tex_w || h != g_tex_h || g_aspect_mode != s_last_aspect) {
        if (w != g_tex_w || h != g_tex_h) {
            if (g_texture) SDL_DestroyTexture(g_texture);
            g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, static_cast<int>(w), static_cast<int>(h));
            g_tex_w = w;
            g_tex_h = h;
        }
        if (g_aspect_mode == 2) {
            SDL_RenderSetLogicalSize(g_renderer, 0, 0);
        } else {
            int ww = 0, wh = 0;
            SDL_GetWindowSizeInPixels(g_window, &ww, &wh);
            const float win_a = (wh > 0) ? (static_cast<float>(ww) / static_cast<float>(wh)) : (16.0f / 9.0f);
            ps2::VideoParams vp = ps2::video_params();
            vp.aspect_mode = g_aspect_mode;
            vp.window_aspect = win_a;
            const float aspect = ps2::effective_target_aspect(vp, win_a);
            const int log_h = std::max(1, static_cast<int>(static_cast<float>(w) / aspect + 0.5f));
            SDL_RenderSetLogicalSize(g_renderer, static_cast<int>(w), log_h);
        }
        s_last_aspect = g_aspect_mode;
    }
    SDL_UpdateTexture(g_texture, nullptr, rgba, static_cast<int>(w * 4));
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    draw_menu_sdl();
    SDL_RenderPresent(g_renderer);
}

void tick_fmv_player() {
#ifdef PS2_GPU
    static std::shared_ptr<const fmvplayer::VideoFrame> s_last_uploaded;
    if (!g_gpu_present) return;
    if (!g_hd_fmv_on) {
        if (g_fmv_layer_active) {
            ps2::gs::gpu::set_fmv_frame(nullptr, 0, 0);
            g_fmv_layer_active = false;
            s_last_uploaded.reset();
        }
        return;
    }
    const ps2::FmvStreamInfo info = ps2::fmv_stream_info();
    auto frame = fmvplayer::poll_frame(info);
    if (frame && !frame->rgba.empty() && frame->width > 0 && frame->height > 0) {
        // Avoid redundant GPU uploads when the same 29.97 fps video frame spans multiple 60 Hz refreshes
        // or when single-threaded mode invokes both show_speed() and present() in one vblank.
        if (frame.get() != s_last_uploaded.get() || !g_fmv_layer_active) {
            ps2::gs::gpu::set_fmv_frame(frame->rgba.data(), frame->width, frame->height, 1.0f);
            s_last_uploaded = std::move(frame);
            g_fmv_layer_active = true;
        }
    } else if (g_fmv_layer_active) {
        ps2::gs::gpu::set_fmv_frame(nullptr, 0, 0);
        g_fmv_layer_active = false;
        s_last_uploaded.reset();
    }
#endif
}

void present() {
    // Power-save: skip GPU blits while minimized or unfocused (when enabled; never during online co-op or open F1 menu).
    if (g_power_save.load(std::memory_order_relaxed) && !g_coop.active() && !g_menu.is_open() &&
        (g_win_minimized.load(std::memory_order_relaxed) || !g_win_focused.load(std::memory_order_relaxed))) {
        return;
    }
    if (g_gpu_present) {
        tick_fmv_player();
        ps2::present_frame();
        return;
    }
    std::uint32_t w = 0, h = 0;
    if (ps2::display_frame(g_pixels, w, h)) show_pixels(g_pixels.data(), w, h);
}

double audio_seconds() { return static_cast<double>(SDL_GetPerformanceCounter()) / static_cast<double>(SDL_GetPerformanceFrequency()); }

double queued_ms() { return g_pipe ? g_pipe->queued_ms() : 0.0; }  // the game's sound waiting for the device, in milliseconds of game time

void write_audio_dumps();
void note_audio();

// PS2_NO_LIMIT=1 (docs/speed.md): a window run goes as fast as it can, with no wait for the sound device and no wait for the clock, to
// measure what the processor threads and the graphics chip can do. The sound plays out of step (it is dropped when it runs too far
// behind). Off unless set; "0" counts as off.
bool no_limit() {
    static const bool on = [] {
        const std::string value = ps2::os::env("PS2_NO_LIMIT");
        const bool set = !value.empty() && value != "0";
        if (set) std::fprintf(stderr, "[pace] PS2_NO_LIMIT is set: the game runs with no speed limit; the sound plays out of step\n");
        return set;
    }();
    return on;
}

// PS2_PACE=audio: the sound device paces the game (the game waits while more than ~80 ms of sound is waiting), as before. A device
// that takes its sound in large blocks (wireless headsets over WASAPI) then makes the frames uneven: seven of 20 ms, one of 30 ms, one
// of 3 ms, about six times a second (measured with Urban Reign and a Corsair HS80), which shows as judder in every camera pan even
// at a steady 50 fps. By default the clock paces the game instead, one frame every 1/50 or 1/60 s, and the sound only steers that
// clock: frames up to 1% longer while more sound than kSteerMs is waiting, up to 1% shorter while less. The sound stretcher still
// covers a game that runs slow.
bool audio_paced() {
    static const bool on = ps2::os::env("PS2_PACE") == "audio";
    return on;
}

constexpr double kDefaultSteerMs = 40.0;  // standard audio buffer target
constexpr double kLowLatSteerMs = 20.0;   // Low-Latency / Ring Pro audio buffer target

double active_steer_ms() {
    return g_low_latency.load(std::memory_order_relaxed) ? kLowLatSteerMs : kDefaultSteerMs;
}

// Waits until the performance counter reaches `target`. On Windows 10 1803+, uses a high-resolution waitable timer
// down to 0.35 ms before the deadline so the EE thread sleeps cleanly instead of burning CPU in a 2 ms yield loop.
void wait_until(std::uint64_t target) {
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    for (;;) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        if (now >= target) return;
        const double left_ms = static_cast<double>(target - now) * 1000.0 / static_cast<double>(frequency);
        if (left_ms > 0.55) {
            host_pace::sleep_seconds_hires((left_ms - 0.35) * 0.001);
        } else {
            std::this_thread::yield();
        }
    }
}

void pace() {
    if (no_limit()) return;
    // Idle/Minimized Power-Save: pause emulation completely while minimized (0% GPU / near-0% CPU),
    // and throttle to 15 FPS while unfocused. Disabled during online co-op so peers never desync.
    const bool psave_on = g_power_save.load(std::memory_order_relaxed) && !g_coop.active();
    if (psave_on && g_win_minimized.load(std::memory_order_relaxed)) {
        if (const SDL_AudioDeviceID dev = g_audio.load(std::memory_order_acquire); dev != 0) SDL_PauseAudioDevice(dev, 1);
        while (g_win_minimized.load(std::memory_order_relaxed) && g_power_save.load(std::memory_order_relaxed) && !ps2::halted() && !g_coop.active()) {
            host_pace::sleep_seconds_hires(0.016);
        }
        if (const SDL_AudioDeviceID dev = g_audio.load(std::memory_order_acquire); dev != 0) SDL_PauseAudioDevice(dev, 0);
        g_last.store(0, std::memory_order_relaxed);
        return;
    }
    const bool idle_unfocused = psave_on && !g_win_focused.load(std::memory_order_relaxed);
    if (g_ring_reset_pending.exchange(false, std::memory_order_acquire)) {
        g_ring_detector.reset();
        g_ring_active.store(false, std::memory_order_relaxed);
    }
    if (g_experimental_beta.load(std::memory_order_relaxed) &&
        g_turbo_toggled.load(std::memory_order_relaxed) &&
        g_turbo_ring_pause.load(std::memory_order_relaxed)) {
        static nocturne::ring::Sh1Tracker s_sh1_tracker;
        const bool raw_ring = nocturne::ring::probe_ram(nocturne::active_ps2_game(), ps2::g_ram, ps2::kRamSize, &s_sh1_tracker);
        g_ring_active.store(g_ring_detector.update(raw_ring), std::memory_order_relaxed);
    } else if (g_ring_active.load(std::memory_order_relaxed)) {
        g_ring_detector.reset();
        g_ring_active.store(false, std::memory_order_relaxed);
    }
    const double base_hz = ps2::g_options.pal ? 50.0 : 60.0;
    double target_hz = idle_unfocused ? 15.0 : base_hz;

    static std::uint64_t s_prev_disc_bytes = 0;
    static nocturne::turbo_load::Detector s_load_detector;  // waits for sustained loading, not gameplay streaming
    const std::uint64_t cur_disc = ps2::disc::read_bytes_total();
    const std::uint64_t delta_disc = (cur_disc >= s_prev_disc_bytes) ? (cur_disc - s_prev_disc_bytes) : 0;
    s_prev_disc_bytes = cur_disc;
    bool load_turbo = false;
    if (g_experimental_beta.load(std::memory_order_relaxed) &&
        g_turbo_loads.load(std::memory_order_relaxed) &&
        !g_coop.active() && !ps2::fmv_active() &&
        !g_ring_active.load(std::memory_order_relaxed) &&
        !g_menu.is_open() && !g_photo_mode && !idle_unfocused) {
        load_turbo = s_load_detector.update(delta_disc);
    } else {
        s_load_detector.reset();
    }
    g_load_turbo_active.store(load_turbo, std::memory_order_relaxed);

    const bool manual_turbo = turbo_active_now();
    const bool turbo = manual_turbo || load_turbo;
    static bool s_prev_turbo = false;
    if (turbo != s_prev_turbo) {
        s_prev_turbo = turbo;
        g_last.store(0, std::memory_order_relaxed);
    }
    if (manual_turbo) {
        const int mult = g_turbo_speed.load(std::memory_order_relaxed);
        const double scale = (mult == 15) ? 1.5 : static_cast<double>(mult);
        target_hz = (mult <= 0) ? 0.0 : base_hz * scale;
    } else if (load_turbo) {
        target_hz = 0.0;
    }
    const bool audio_on = g_audio.load(std::memory_order_acquire) != 0;
    // Always hold native 60/50 Hz during FMV cutscenes even if Turbo fast-forward is active.
    if ((target_hz <= 0.0 || target_hz > base_hz) && ps2::fmv_active()) {
        target_hz = base_hz;
    }
    if (target_hz <= 0.0) {  // Unlimited FPS or Turbo Max: still keep audio pipe & stats updated
        if (audio_on && g_pipe) {
            g_pipe->frame(audio_seconds());
            note_audio();
        }
        return;
    }
    // Only apply real-time audio buffer backpressure at <= native 60/50 Hz; above native speed,
    // SPU2 produces audio faster than 1x and fighting the audio ceiling creates severe frame-time spikes.
    const bool keep_audio_sync = !turbo && target_hz <= base_hz + 1.0;

    static bool stuck = false;  // the device took no sound for a second; the clock paces the game until it takes some again
    if (audio_on && !audio_paced() && !stuck) {
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        const double frequency = static_cast<double>(SDL_GetPerformanceFrequency());
        const double steer_ms = active_steer_ms();
        const double steer = (keep_audio_sync && g_pipe->tempo() >= 0.99)
            ? std::clamp((g_pipe->queued_ms() - steer_ms) / steer_ms * 0.02, -0.01, 0.01)
            : 0.0;
        const auto period = static_cast<std::uint64_t>(frequency / target_hz * (1.0 + steer));
        const std::uint64_t now = SDL_GetPerformanceCounter();
        std::uint64_t last = g_last.load(std::memory_order_relaxed);
        // Never accumulate deadline debt across slow frames: reset to now so a slow frame
        // does not trigger multi-frame catch-up bursts (70-80+ FPS) on the following frames.
        const std::uint64_t next = last + period;
        if (last && now < next) {
            g_last.store(next, std::memory_order_relaxed);
            wait_until(next);
        } else {
            g_last.store(now, std::memory_order_relaxed);
        }
        // a device that takes far less than the game makes (or none at all) must still hold the game: the old wait, as a ceiling
        const double hold = audio_seconds();
        if (keep_audio_sync) {
            while (g_pipe->full() && audio_seconds() - hold < 1.0) host_pace::sleep_seconds_hires(0.0005);
        }
        const double snd_hold_ms = (audio_seconds() - hold) * 1000.0;
        const double prev_snd = g_dbg_wait_snd_ms.load(std::memory_order_relaxed);
        g_dbg_wait_snd_ms.store(prev_snd * 0.85 + snd_hold_ms * 0.15, std::memory_order_relaxed);
        const double waited = audio_seconds() - started;
        g_pipe->note_wait(waited);
        note_audio();
        if (keep_audio_sync && audio_seconds() - hold >= 1.0) {
            std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
            stuck = true;
        }
        return;
    }
    if (audio_on && keep_audio_sync && !(stuck && g_pipe->full())) {
        // The audio device clock paces emulation: wait while more than ~80 ms of sound is waiting. The pipe times the game between
        // the frames (how much it slows down decides how much the sound is stretched) and does not count this wait as slowness.
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        while (g_pipe->full() && audio_seconds() - started < 1.0) host_pace::sleep_seconds_hires(0.0005);  // at most a second: a stopped device must not hold the game
        const double waited = audio_seconds() - started;
        const double prev_snd = g_dbg_wait_snd_ms.load(std::memory_order_relaxed);
        g_dbg_wait_snd_ms.store(prev_snd * 0.85 + (waited * 1000.0) * 0.15, std::memory_order_relaxed);
        g_pipe->note_wait(waited);
        note_audio();
        if (!stuck && waited >= 1.0) std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
        stuck = waited >= 1.0;
        return;
    }
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    const auto period = static_cast<std::uint64_t>(static_cast<double>(frequency) / target_hz);
    const std::uint64_t now = SDL_GetPerformanceCounter();
    std::uint64_t last = g_last.load(std::memory_order_relaxed);
    const std::uint64_t next = last + period;
    if (last && now < next) {
        g_last.store(next, std::memory_order_relaxed);
        wait_until(next);
    } else {
        g_last.store(now, std::memory_order_relaxed);
    }
}

double process_cpu_seconds() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks = [](const FILETIME &t) { return static_cast<double>((static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) / 1e7;
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return static_cast<double>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + static_cast<double>(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
#endif
}

double resident_mb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters);
    return static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS) return 0.0;
    return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
#else
    long pages = 0, resident = 0;
    if (std::FILE *f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

void show_speed() {
    tick_fmv_player();
    static std::uint64_t start = 0, frames = 0;
    static std::uint64_t hud_start = 0, hud_frames = 0, prev_frame_counter = 0;
    static bool hud_was_visible = false;
    static double cpu_start = 0.0, emu_start = 0.0, gpu_start = 0.0;
    static const double logical_cores = static_cast<double>(std::max(1u, std::thread::hardware_concurrency()));
    const std::uint64_t now = SDL_GetPerformanceCounter();
    const double freq = static_cast<double>(SDL_GetPerformanceFrequency());
    if (!start) {
        start = hud_start = prev_frame_counter = now;
        cpu_start = process_cpu_seconds();
        emu_start = g_emu_cpu_ms.load(std::memory_order_relaxed);
        gpu_start = ps2::gpu_busy_ms();
    } else if (debug_hud::frame_counts_for_stats(
                   g_menu.is_open() || g_photo_mode,
                   // the test pace() uses for the 15 FPS hold and the minimized pause
                   g_power_save.load(std::memory_order_relaxed) && !g_coop.active() &&
                       (!g_win_focused.load(std::memory_order_relaxed) || g_win_minimized.load(std::memory_order_relaxed)),
                   turbo_active_now() || g_load_turbo_active.load(std::memory_order_relaxed))) {
        const double dt_ms = static_cast<double>(now - prev_frame_counter) * 1000.0 / freq;
        if (dt_ms > 0.05 && dt_ms < 250.0) g_debug_frame_hist.push(static_cast<float>(dt_ms));
    }
    prev_frame_counter = now;
    ++frames;
    ++hud_frames;
    ++g_dbg_total_frames;
    if (g_mod_toast_has_pending.load(std::memory_order_acquire)) {
        std::string mod_toast;
        {
            std::lock_guard<std::mutex> mlk(g_mod_mutex);
            if (!g_mod_toast_pending.empty()) {
                mod_toast = std::move(g_mod_toast_pending.front());
                g_mod_toast_pending.erase(g_mod_toast_pending.begin());
            }
            g_mod_toast_has_pending.store(!g_mod_toast_pending.empty(), std::memory_order_release);
        }
        if (!mod_toast.empty()) {
            set_notice(mod_toast);
        }
    }
    const double hud_sec = static_cast<double>(now - hud_start) / freq;
    const bool turbo_now = turbo_active_now();
    const bool load_turbo_now = !turbo_now && g_load_turbo_active.load(std::memory_order_relaxed);
    const bool turbo_ring_paused = turbo_paused_for_ring_now();
    const bool want_hud = !g_menu.is_open() && g_note_text.empty() &&
                          ((g_perf_hud != 0) || g_ring_hud || g_strict_ring || turbo_now || load_turbo_now || turbo_ring_paused || g_coop_overlay.has_visible_content(g_coop));
    const double hud_interval = (g_perf_hud == 2) ? 0.20 : 0.25;
    if (hud_sec >= hud_interval || (want_hud && !hud_was_visible)) {
        const double fps = hud_sec > 0.01 ? (static_cast<double>(hud_frames) / hud_sec) : 60.0;
        if (hud_sec >= 0.05) g_dbg_fps = fps;
        const double ms = fps > 0.1 ? (1000.0 / fps) : 0.0;
        const char *api_short = g_gpu_api_now == "vulkan" ? "VK" : (g_gpu_api_now == "metal" ? "MTL" : "DX12");
        char hbuf[192];
        if (turbo_now) {
            const int m = g_turbo_speed.load(std::memory_order_relaxed);
            if (m <= 0)
                std::snprintf(hbuf, sizeof hbuf, "TURBO MAX  |  %.0f FPS  |  %.1f ms  |  %dx %s", fps, ms, g_scale_now, api_short);
            else if (m == 15)
                std::snprintf(hbuf, sizeof hbuf, "TURBO 1.5x  |  %.0f FPS  |  %.1f ms  |  %dx %s", fps, ms, g_scale_now, api_short);
            else
                std::snprintf(hbuf, sizeof hbuf, "TURBO %dx  |  %.0f FPS  |  %.1f ms  |  %dx %s", m, fps, ms, g_scale_now, api_short);
        } else if (load_turbo_now) {
            std::snprintf(hbuf, sizeof hbuf, "TURBO LOAD  |  %.0f FPS  |  %.1f ms  |  %dx %s", fps, ms, g_scale_now, api_short);
        } else if (turbo_ring_paused) {
            std::snprintf(hbuf, sizeof hbuf, "TURBO PAUSED (RING)  |  %.1f FPS  |  %dx %s", fps, g_scale_now, api_short);
        } else if (g_perf_hud) {
            std::snprintf(hbuf, sizeof hbuf, "%.1f FPS  |  %.1f ms  |  %dx %s", fps, ms, g_scale_now, api_short);
        } else {
            hbuf[0] = '\0';
        }
        if (const auto rtx = nfg::ps2_rtx::hud_stats(); rtx.active && hbuf[0] != '\0') {
            char rtxbuf[128];
            if (rtx.dlss_active) {
                std::snprintf(rtxbuf, sizeof rtxbuf, "  |  DLSS %s %ux%u->%ux%u%s%s",
                              rtx.dlss_effective_label, rtx.render_w, rtx.render_h, rtx.output_w, rtx.output_h,
                              rtx.nis_active ? " +NIS" : "",
                              rtx.reflex_active ? " +Reflex" : "");
            } else if (rtx.vram_fallback) {
                std::snprintf(rtxbuf, sizeof rtxbuf, "  |  NFG-RTX [VRAM CAP]");
            } else {
                std::snprintf(rtxbuf, sizeof rtxbuf, "  |  NFG-RTX (%s)", rtx.dlss_status);
            }
            std::strncat(hbuf, rtxbuf, sizeof(hbuf) - std::strlen(hbuf) - 1);
        }
        // Wave F: Optional live SH2 / SH3 Judgment Ring Streak & Strict Ring Challenge telemetry pill
        if (g_ring_hud || g_strict_ring) {
            const auto rs = nocturne::ring::read_ps2_ring_stats(ps2::g_ram, ps2::kRamSize, nocturne::active_ps2_game());
            if (rs.valid) {
                const std::uint32_t att = rs.attempts, hit = rs.hits, perf = rs.perfects, miss = rs.misses;
                const double pct = att > 0 ? (100.0 * static_cast<double>(hit) / static_cast<double>(att)) : 100.0;
                char rbuf[96];
                if (g_strict_ring) {
                    if (miss == 0)
                        std::snprintf(rbuf, sizeof rbuf, "STRICT RING: %u/%u (0 MISS | %u PERF)", hit, att, perf);
                    else
                        std::snprintf(rbuf, sizeof rbuf, "STRICT RING: %u MISS (%u/%u | %.0f%%)", miss, hit, att, pct);
                } else {
                    std::snprintf(rbuf, sizeof rbuf, "RING: %u/%u (%.0f%%)  |  %u PERF", hit, att, pct, perf);
                }
                if (hbuf[0] != '\0') {
                    std::strncat(hbuf, "  |  ", sizeof(hbuf) - std::strlen(hbuf) - 1);
                }
                std::strncat(hbuf, rbuf, sizeof(hbuf) - std::strlen(hbuf) - 1);
            }
        }
        if (hbuf[0] != '\0') {
            const auto &binfo = ps2_hud_build_info();
            if (!binfo.compact_tag.empty()) {
                std::strncat(hbuf, "  |  ", sizeof(hbuf) - std::strlen(hbuf) - 1);
                std::strncat(hbuf, binfo.compact_tag.c_str(), sizeof(hbuf) - std::strlen(hbuf) - 1);
            }
        }
        g_hud_text = hbuf;
        if (hud_sec >= hud_interval) {
            hud_start = now;
            hud_frames = 0;
        }
        if (want_hud) {
            menu_paint(false);
            hud_was_visible = true;
        } else if (hud_was_visible) {
            menu_paint(false);
            hud_was_visible = false;
        }
    } else if (!want_hud && hud_was_visible) {
        menu_paint(false);
        hud_was_visible = false;
    }
    const double seconds = static_cast<double>(now - start) / freq;
    if (seconds < 1.0) return;
    const double cpu = process_cpu_seconds(), emu = g_emu_cpu_ms.load(std::memory_order_relaxed), gpu = ps2::gpu_busy_ms();
    const double total_cpu_pct = std::clamp((cpu - cpu_start) / seconds * 100.0 / logical_cores, 0.0, 100.0);
    const double main_cpu_pct = std::clamp((emu - emu_start) / (seconds * 10.0), 0.0, 100.0);
    const double gpu_pct = std::clamp((gpu - gpu_start) / (seconds * 10.0), 0.0, 100.0);
    const double ram_mb = resident_mb();
    char title[224];
    const double queued = queued_ms();
    g_dbg_total_cpu_pct = total_cpu_pct;
    g_dbg_main_cpu_pct = main_cpu_pct;
    g_dbg_gpu_pct = gpu_pct;
    g_dbg_ram_mb = ram_mb;
    g_dbg_audio_ms = queued;
    char stretched[40] = "";  // "audio 62 ms" is the game's sound waiting; when it is played slower, by how much
    if (g_pipe && g_pipe->tempo() < 0.995) std::snprintf(stretched, sizeof stretched, ", stretched x%.1f", 1.0 / g_pipe->tempo());
    std::snprintf(title, sizeof title, "%.1f fps  CPU %.0f%% (main %.0f%%)  GPU %.0f%%  RAM %.0f MB  audio %.0f ms%s",
                  static_cast<double>(frames) / seconds, total_cpu_pct, main_cpu_pct, gpu_pct, ram_mb, queued, stretched);
    g_speed_title = title;
    if (g_coop.active() && g_perf_hud != 0) {
        const auto ps = g_pipe ? g_pipe->stats() : ps2sound::PipeStats{};
        char ebuf[256];
        std::snprintf(ebuf, sizeof ebuf,
                      "fps=%.1f cpu=%.0f%% main=%.0f%% gpu=%.0f%% ram=%.0fMB audio=%.0fms tempo=%.2f dry=%llu drop=%llu",
                      static_cast<double>(frames) / seconds, total_cpu_pct, main_cpu_pct,
                      (gpu - gpu_start) / (seconds * 10.0), resident_mb(), queued,
                      g_pipe ? g_pipe->tempo() : 1.0,
                      static_cast<unsigned long long>(ps.dry),
                      static_cast<unsigned long long>(ps.dropped));
        g_coop.set_engine_telemetry(ebuf);
    }
    if (g_title_perf) refresh_title();
    start = now;
    frames = 0;
    cpu_start = cpu;
    emu_start = emu;
    gpu_start = gpu;
}

// PS2_PRESENT_LOG=1: once a second, how long the emulation thread waited per frame for the window thread (post_present: the
// window thread is two pictures behind) and for the sound (pace), and how the window thread's time was spent (docs/speed.md).
struct WaitLog {
    using Clock = std::chrono::steady_clock;
    bool on = std::getenv("PS2_PRESENT_LOG") != nullptr;
    Clock::time_point since = Clock::now();
    double post = 0, sound = 0, seen_working = 0, seen_idle = 0;
    std::atomic<double> working{0}, idle{0};  // written by the window thread, read by the emulation thread
    std::uint32_t frames = 0;
    static double ms(Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }
    void emulation_frame() {
        if (++frames < 60) return;
        const double seconds = std::chrono::duration<double>(Clock::now() - since).count();
        std::fprintf(stderr, "[waits] %.1f frames/s; emulation thread per frame: waiting for the window thread %.2f ms, for the sound %.2f ms; window thread per second: rendering %.0f ms, no work %.0f ms\n",
                     frames / seconds, post / frames, sound / frames, (working.load() - seen_working) / seconds, (idle.load() - seen_idle) / seconds);
        since = Clock::now();
        post = sound = 0;
        seen_working = working.load();
        seen_idle = idle.load();
        frames = 0;
    }
};
WaitLog g_waits;

// PS2_FRAME_LOG=<file>: one line per emulated frame, to find what happens when a scene suddenly gets slow (docs/speed.md, the arena).
// Columns: frame number, milliseconds since the previous frame, CPU milliseconds all the threads used meanwhile, milliseconds the emulation
// thread waited for the window thread and for the sound, shapes drawn, vector programs run by the slow interpreter, sound queued (ms).
struct FrameLog {
    std::FILE *file = nullptr;
    std::uint64_t last_counter = 0, last_prims = 0, last_interpreted = 0;
    double last_cpu = 0;
    FrameLog() {
        const std::string path = ps2::os::env("PS2_FRAME_LOG");
        if (!path.empty()) {
            file = ps2::os::open(path, "w");
            if (file) std::fprintf(file, "frame wall_ms cpu_ms wait_window_ms wait_sound_ms shapes interpreted audio_ms\n");
        }
    }
    void frame(double wait_window_ms, double wait_sound_ms, double queued_ms) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        const double cpu = process_cpu_seconds();
        const std::uint64_t prims = ps2::primitives_drawn(), interpreted = ps2::vu1_interpreted_calls();
        if (last_counter)
            std::fprintf(file, "%llu %.2f %.2f %.2f %.2f %llu %llu %.0f\n", static_cast<unsigned long long>(ps2::frames_run()),
                         static_cast<double>(now - last_counter) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency()), (cpu - last_cpu) * 1000.0,
                         wait_window_ms, wait_sound_ms, static_cast<unsigned long long>(prims - last_prims), static_cast<unsigned long long>(interpreted - last_interpreted), queued_ms);
        last_counter = now;
        last_cpu = cpu;
        last_prims = prims;
        last_interpreted = interpreted;
        if (ps2::frames_run() % 60 == 0) std::fflush(file);
    }
};
FrameLog g_frame_log;

// [BETA] Stutter Log (host/stutter_log.hpp). The window thread reports each picture through ps2::hitch::picture_hook; the emulation
// thread reports how long each emulated frame's own work took (from the end of one vblank's host work to the start of the next).
nocturne::stutter::Recorder g_stutter;
std::chrono::steady_clock::time_point g_stutter_emu_end{}, g_stutter_emu_begin{};  // emulation thread only

void stutter_picture(const ps2::hitch::PictureReport &r) {
    nocturne::stutter::PictureIn in;
    in.frame = r.frame;
    in.gap_ms = r.gap_ms;
    in.gif_ms = r.gif_ms;
    in.gif_msgs = r.gif_msgs;
    in.other_ms = r.other_ms;
    in.flush_ms = r.hand_over.flush;
    in.acquire_ms = r.hand_over.acquire;
    in.submit_ms = r.hand_over.submit;
    in.present_ms = r.hand_over.present;
    in.totals.disc_bytes = ps2::disc::read_bytes_total();
#ifdef PS2_GPU
    if (g_gpu_present) {
        const ps2::gs::gpu::StutterCounters c = ps2::gs::gpu::stutter_counters();
        in.totals.hwgs_batches_hw = c.hwgs_batches_hw;
        in.totals.hwgs_batches_fallback = c.hwgs_batches_fallback;
        in.totals.pipelines_waited = c.pipelines_waited;
        in.totals.pipeline_wait_us = c.pipeline_wait_us;
        in.totals.surfaces_made = c.surfaces_made;
        in.totals.surface_make_us = c.surface_make_us;
        in.totals.downloads_waited = c.downloads_waited;
        in.totals.download_wait_us = c.download_wait_us;
        if (c.hwgs_active) in.flags |= nocturne::stutter::kHwgs;
    }
#endif
    if (g_menu.is_open() || (g_photo_mode && g_photo_frozen)) in.flags |= nocturne::stutter::kMenu;
    if (turbo_active_now()) in.flags |= nocturne::stutter::kFastForward;
    if (g_load_turbo_active.load(std::memory_order_relaxed)) in.flags |= nocturne::stutter::kTurboLoad;
    // the same test pace() makes: Power-Save holds an unfocused window at 15 FPS and a minimized one still
    if (g_power_save.load(std::memory_order_relaxed) && !g_coop.active() &&
        (!g_win_focused.load(std::memory_order_relaxed) || g_win_minimized.load(std::memory_order_relaxed)))
        in.flags |= nocturne::stutter::kThrottled;
    if (ps2::gameplay_60fps_active()) in.flags |= nocturne::stutter::kFps60;
    if (ps2::fmv_active() || fmvplayer::stats().playing) in.flags |= nocturne::stutter::kFmv;
    g_stutter.picture(in);
}

std::string stutter_header() {
    std::string h;
    char line[320];
    const std::string title = ps2::os::env("PS2_WINDOW_TITLE");
    h += "Game: " + (title.empty() ? std::string("unknown") : title) + "\n";
    h += "Build: " + nocturne::build_stamp::current_branch() + " @ " + nocturne::build_stamp::short_sha(nocturne::build_stamp::current_commit()) + "\n";
    std::string adapter = "Software", backend = g_gpu_api_now, pmode = g_present_mode;
    unsigned msaa = 1;
    bool hwgs = false;
#ifdef PS2_GPU
    if (g_gpu_present) {
        if (!ps2::gs::gpu::active_adapter().empty()) adapter = ps2::gs::gpu::active_adapter();
        if (!ps2::gs::gpu::active_backend().empty()) backend = ps2::gs::gpu::active_backend();
        if (!ps2::gs::gpu::active_present_mode().empty()) pmode = ps2::gs::gpu::active_present_mode();
        const auto hw = ps2::gs::gpu::hwgs_hud_stats();
        hwgs = hw.enabled && hw.takeover;
        msaa = hw.msaa;
    }
#endif
    h += "GPU: " + adapter + ", " + backend + ", present mode " + pmode + "\n";
    int win_w = 0, win_h = 0;
    if (g_window) SDL_GetWindowSize(g_window, &win_w, &win_h);
    std::snprintf(line, sizeof line, "Internal resolution: %dx%s, window %dx%d\n", g_scale_now, g_adaptive_scale ? " (adaptive)" : "", win_w, win_h);
    h += line;
    std::snprintf(line, sizeof line, "Hardware GS: %s (MSAA %ux); 60 FPS Gameplay: %s; Low-Latency: %s; Turbo Load Screens: %s\n", hwgs ? "on" : "off", msaa,
                  g_gameplay_60fps.load(std::memory_order_relaxed) ? "on" : "off", g_low_latency.load(std::memory_order_relaxed) ? "on" : "off",
                  g_turbo_loads.load(std::memory_order_relaxed) ? "on" : "off");
    h += line;
    std::snprintf(line, sizeof line, "Started at emulated frame %llu (%s)\n", static_cast<unsigned long long>(ps2::frames_run()), nocturne::stutter::stamp_name().c_str() + 8);
    h += line;
    return h;
}

bool stutter_start() {
    if (g_stutter_recording.load(std::memory_order_relaxed)) return true;
    if (!g_stutter.start(ps2::os::path(ps2::quick_folder("stutter")), stutter_header())) return false;
    g_stutter_recording.store(true, std::memory_order_release);
    ps2::hitch::picture_hook().store(&stutter_picture, std::memory_order_release);
    std::fprintf(stderr, "[stutter] recording into %s\n", ps2::os::utf8(g_stutter.folder()).c_str());
    return true;
}

std::filesystem::path stutter_stop() {
    ps2::hitch::picture_hook().store(nullptr, std::memory_order_release);
    g_stutter_recording.store(false, std::memory_order_release);
    const std::filesystem::path txt = g_stutter.stop();
    if (!txt.empty()) std::fprintf(stderr, "[stutter] summary written to %s\n", ps2::os::utf8(txt).c_str());
    return txt;
}

// Emulation thread, at the start and at the end of the host's work for one vblank. The emulated frame's own work is the time
// from the end of one vblank's host work to the start of the next; "held" is the host work itself after the hand-over of the
// picture (frame pacing, the menu hold), so a frame that comes late because the pacer held it is told from a slow one.
void stutter_emu_begin() {
    if (!g_stutter_recording.load(std::memory_order_relaxed)) {
        g_stutter_emu_end = {};
        return;
    }
    g_stutter_emu_begin = std::chrono::steady_clock::now();
}
void stutter_emu_end(double hand_over_ms) {
    if (!g_stutter_recording.load(std::memory_order_relaxed)) return;
    const auto now = std::chrono::steady_clock::now();
    if (g_stutter_emu_end != std::chrono::steady_clock::time_point{} && g_stutter_emu_begin != std::chrono::steady_clock::time_point{}) {
        const double work = std::chrono::duration<double, std::milli>(g_stutter_emu_begin - g_stutter_emu_end).count();
        const double held = std::chrono::duration<double, std::milli>(now - g_stutter_emu_begin).count() - hand_over_ms;
        g_stutter.emu_frame(work > 0 ? work : 0, held > 0 ? held : 0);
    }
    g_stutter_emu_end = now;
}

// Unlimited fast-forward (Max, turbo load screens) shows at most one frame per 60th of a second, picked by the clock,
// so the speed is never tied to a fixed 1-in-4 ratio or to how fast the screen refreshes (systems/fast-forward-speed.md).
bool skip_present_by_clock() {
    static std::uint64_t last_shown = 0;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    const std::uint64_t period = SDL_GetPerformanceFrequency() / 60u;
    if (last_shown != 0 && now - last_shown < period) return true;
    last_shown = now;
    return false;
}

bool should_skip_turbo_present(std::uint64_t frame) {
    if (g_menu.is_open() || g_photo_mode) return false;
    if (!turbo_active_now()) {
        if (g_load_turbo_active.load(std::memory_order_relaxed)) return skip_present_by_clock();
        return false;
    }
    const int mult = g_turbo_speed.load(std::memory_order_relaxed);
    if (mult <= 0) return skip_present_by_clock();  // Max: unlimited speed
    if (mult == 15) return (frame % 3u) == 1u;      // 1.5x: display 2 of every 3 frames
    if (mult == 2)  return (frame % 2u) != 0u;      // 2x:   display 1 of every 2 frames
    if (mult == 3)  return (frame % 3u) != 0u;      // 3x:   display 1 of every 3 frames
    return (frame % 4u) != 0u;                      // 4x: display 1 of every 4 frames
}

void set_turbo_skip_flag(bool skip) {
    static bool last_skip = false;
    if (skip == last_skip) return;
    last_skip = skip;
    ps2::set_video_skip_present(skip);
}

void apply_gameplay_60fps_vblank() {
    const bool want60 = g_experimental_beta.load(std::memory_order_relaxed) &&
                        g_gameplay_60fps.load(std::memory_order_relaxed) &&
                        !g_coop.active();
    const bool fmv_now_global = ps2::fmv_active() || fmvplayer::stats().playing;
    ps2::set_gameplay_60fps_active(want60 && !fmv_now_global);

    if (nocturne::active_ps2_game() != nocturne::Ps2GameProfile::Sh3) return;
    // Guard NTSC-U SLUS-21326 RAM signature ("BTL " @ 0x00100D40 & "FLDa" @ 0x00100100) so PAL SLES-54711
    // and early pre-ELF boot RAM are never corrupted by NTSC-U 60 FPS addresses.
    auto rd32_ram = [](std::uint32_t a) -> std::uint32_t {
        std::uint32_t v = 0;
        if (a + 4u <= ps2::kRamSize) std::memcpy(&v, ps2::g_ram + a, 4);
        return v;
    };
    if (rd32_ram(0x00100D40u) != 0x204C5442u || rd32_ram(0x00100100u) != 0x61444C46u) return;
    constexpr std::uint32_t kSh3DivisorAddr = 0x003C842Cu;
    constexpr std::uint32_t kSh3FmvFlagAddr = 0x003C85B4u;
    constexpr std::uint32_t kSh3JohnnyFixAddr = 0x00B4A2D0u;
    static std::uint32_t s_sh3_johnny_orig = 0u;
    static bool s_sh3_johnny_patched = false;
    if (kSh3JohnnyFixAddr + 4u > ps2::kRamSize) return;
    if (want60) {
        const bool fmv_now = (ps2::g_ram[kSh3FmvFlagAddr] == 1u) || fmv_now_global;
        ps2::g_ram[kSh3DivisorAddr] = fmv_now ? 2u : 1u;
        std::uint32_t cur_word = 0u;
        std::memcpy(&cur_word, ps2::g_ram + kSh3JohnnyFixAddr, 4);
        if ((cur_word & 0xFFFFu) == 0xC5E6u) {
            s_sh3_johnny_orig = cur_word;
            s_sh3_johnny_patched = true;
            const std::uint32_t fix_val = 0xC1DF23A4u;
            std::memcpy(ps2::g_ram + kSh3JohnnyFixAddr, &fix_val, 4);
        }
        g_gameplay_60fps_was_on = true;
    } else if (g_gameplay_60fps_was_on) {
        ps2::g_ram[kSh3DivisorAddr] = 2u;
        if (s_sh3_johnny_patched) {
            std::uint32_t cur_word = 0u;
            std::memcpy(&cur_word, ps2::g_ram + kSh3JohnnyFixAddr, 4);
            if (cur_word == 0xC1DF23A4u) {
                std::memcpy(ps2::g_ram + kSh3JohnnyFixAddr, &s_sh3_johnny_orig, 4);
            }
            s_sh3_johnny_patched = false;
        }
        g_gameplay_60fps_was_on = false;
    }
}

void on_vblank() {
    g_emu_cpu_ms.store(ps2::hitch::thread_cpu_ms(), std::memory_order_relaxed);
    if (g_mod_reload_pending.exchange(false, std::memory_order_acquire)) {
        std::lock_guard<std::mutex> mlk(g_mod_mutex);
        if (g_mod_engine.dev_mode()) {
            g_mod_engine.manual_reload(ps2::g_ram, ps2::kRamSize, false);
            queue_emu_notice("Mod Dev: Reloaded all active mods (F9)");
        }
    }
    apply_gameplay_60fps_vblank();
    poll_achievements_emulation();
    show_speed();
    poll();
    set_turbo_skip_flag(should_skip_turbo_present(ps2::frames_run()));
    present();
    pace();
    if (g_frame_log.file) g_frame_log.frame(0.0, 0.0, queued_ms());
    if (g_menu.is_open() || (g_photo_mode && g_photo_frozen)) {  // the quick menu or frozen Photo Mode
        const double since = audio_seconds();
        while (g_menu.is_open() || (g_photo_mode && g_photo_frozen)) {
            if (g_photo_step_once.exchange(false, std::memory_order_acq_rel)) break;
            poll();
            SDL_Delay(10);
        }
        if (g_pipe) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
        g_last.store(0, std::memory_order_relaxed);
    }
}

// The quick menu / Photo Mode with threads: the emulation thread waits here, at the end of its frame, until resumed or +1 frame stepped.
void hold_for_menu() {
    if (g_coop_emu_req.load(std::memory_order_acquire)) {
        const double since = audio_seconds();
        g_coop_emu_ack.store(true, std::memory_order_release);
        while (g_coop_emu_req.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        g_coop_emu_ack.store(false, std::memory_order_release);
        if (g_pipe) g_pipe->note_wait(audio_seconds() - since);
        g_last.store(0, std::memory_order_relaxed);
    }
    if (!g_menu_hold.load(std::memory_order_acquire)) return;
    if (g_photo_step_once.exchange(false, std::memory_order_acq_rel)) return;
    const double since = audio_seconds();
    while (g_menu_hold.load(std::memory_order_acquire)) {
        if (g_photo_step_once.exchange(false, std::memory_order_acq_rel)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (g_pipe) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
    g_last.store(0, std::memory_order_relaxed);
}

// PS2_AUDIO_DUMP=<file.wav>: the sound exactly as the stretcher hands it to the sound device (no silence where it ran short),
// PS2_AUDIO_HEARD=<file.wav>: what the speaker got, silence included. 48000 Hz 16-bit stereo. The header is brought up to date
// about once a second, so a run that is killed keeps a file that plays up to there.
class WavOut {
public:
    ~WavOut() { close(); }
    bool open(const std::string &path) {
        file_ = ps2::os::open(path, "wb");
        if (!file_) std::fprintf(stderr, "[audio] cannot write %s\n", path.c_str());
        path_ = path;
        if (file_) header();
        return file_ != nullptr;
    }
    void write(const std::int16_t *samples, std::size_t frames) {
        if (!file_ || frames_ + frames > (0xFFFFFFFFull - 36) / 4) return;
        std::fwrite(samples, 4, frames, file_);
        frames_ += frames;
        if (frames_ - synced_ >= 48000) header();
    }
    void close() {
        if (!file_) return;
        header();
        std::fclose(file_);
        file_ = nullptr;
        std::fprintf(stderr, "[audio] wrote %llu samples (%.2f s) to %s\n", static_cast<unsigned long long>(frames_), static_cast<double>(frames_) / 48000.0, path_.c_str());
    }

private:
    void header() {
        const std::uint32_t bytes = static_cast<std::uint32_t>(frames_ * 4);
        const std::uint32_t words[] = {0x46464952u, 36 + bytes, 0x45564157u, 0x20746D66u, 16, 0x00020001u, 48000, 48000 * 4, 0x00100004u, 0x61746164u, bytes};
        std::fseek(file_, 0, SEEK_SET);
        std::fwrite(words, 4, sizeof words / 4, file_);
        std::fseek(file_, 0, SEEK_END);
        std::fflush(file_);
        synced_ = frames_;
    }
    std::FILE *file_ = nullptr;
    std::string path_;
    std::uint64_t frames_ = 0, synced_ = 0;
};

WavOut g_dump, g_heard;

// PS2_AUDIO_PUSHLOG=<file>: when the sound chip pushed its sound and when each video frame ended (time in seconds, kind and size, waiting
// ms, frame), written at the end. tests/stretch_test.cpp replay <file> runs the sound pipe on the real timing (docs/sound.md).
struct PushLog {
    struct Row {
        double time;
        int kind, frames;
        float waiting;
        unsigned frame;
    };
    std::vector<Row> rows;
    std::string path = ps2::os::env("PS2_AUDIO_PUSHLOG");
    void add(int kind, int frames, double now) {
        if (!path.empty()) rows.push_back({now, kind, frames, static_cast<float>(queued_ms()), static_cast<unsigned>(ps2::frames_run())});
    }
    void write() {
        if (path.empty()) return;
        if (std::FILE *f = ps2::os::open(path, "w")) {
            for (const Row &r : rows) std::fprintf(f, "%.6f %d %.1f %u\n", r.time, r.kind * 100000 + r.frames, static_cast<double>(r.waiting), r.frame);
            std::fclose(f);
        }
        path.clear();
    }
};
PushLog g_pushlog;

// Adds the harmonic UI chime that was asked for to the game's sound (48000 Hz stereo), in place. Runs on the sound device's thread.
void mix_beep(std::int16_t *samples, std::size_t frames) {
    g_ui_chimes.set_enabled(g_beep_on);
    g_ui_chimes.set_volume(g_chime_vol.load(std::memory_order_relaxed));
    if (const int kind = g_beep_request.exchange(0, std::memory_order_relaxed)) {
        g_ui_chimes.trigger_raw(kind);
    }
    g_ui_chimes.mix(samples, frames);
}

bool reopen_audio_device(const std::string &device_name) {
    if (const SDL_AudioDeviceID old = g_audio.exchange(0, std::memory_order_acq_rel)) {
        SDL_CloseAudioDevice(old);
    }
    SDL_AudioSpec want{}, have{};
    want.freq = 48000;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = g_low_latency.load(std::memory_order_relaxed) ? 256 : 512;
    want.callback = audio_callback;
    const char *dev = device_name.empty() ? nullptr : device_name.c_str();
    SDL_AudioDeviceID opened = SDL_OpenAudioDevice(dev, 0, &want, &have, 0);
    bool fell_back = false;
    if (!opened && dev) {
        std::fprintf(stderr, "[audio] could not open \"%s\" (%s); falling back to System Default\n", dev, SDL_GetError());
        opened = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
        if (opened) {
            fell_back = true;
            g_audio_device.clear();
            g_keys.audio_device.clear();
        }
    }
    if (!opened) {
        std::fprintf(stderr, "[audio] no sound device: %s\n", SDL_GetError());
        return false;
    }
    g_audio.store(opened, std::memory_order_release);
    if (g_pipe) g_pipe->flush();
    SDL_PauseAudioDevice(opened, 0);
    ps2::set_audio_sink(queue_audio);
    std::fprintf(stderr, "[audio] active output device: %s\n", (fell_back || device_name.empty()) ? "System Default" : device_name.c_str());
    return true;
}

// The sound chip's batches of 32 frames arrive here on the emulation thread.
void queue_audio(const std::int16_t *samples, std::size_t frames) {
    if ((turbo_active_now() || g_load_turbo_active.load(std::memory_order_relaxed)) &&
        g_pipe && g_pipe->queued_ms() > 95.0) return;
    const double now = audio_seconds();
    g_pushlog.add(0, static_cast<int>(frames), now);
    g_pipe->push(samples, frames, now);
}

// The sound device asks for its next block (its own thread): the pipe hands over the game's sound, stretched when the game is slow,
// and the tone for F5, F8 and F9 is mixed on top.
void audio_callback(void *, Uint8 *stream, int length) {
    static thread_local bool named = false;  // the sound device's own thread
    if (!named) {
        named = true;
        ps2::crash::enter_thread(ps2::crash::Thread::Sound);
    }
    ps2::crash::test_poll(ps2::crash::Thread::Sound);
    g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, audio_seconds(), mix_beep);
}

void write_audio_dumps() {
    static std::vector<std::int16_t> chunk;
    if (g_pipe->device_tap.on) {
        chunk.clear();
        g_pipe->device_tap.take(chunk);
        g_dump.write(chunk.data(), chunk.size() / 2);
    }
    if (g_pipe->heard_tap.on) {
        chunk.clear();
        g_pipe->heard_tap.take(chunk);
        g_heard.write(chunk.data(), chunk.size() / 2);
    }
}

// once per video frame (from pace): the dump files, and a line when the sound had to stop for lack of sound
void note_audio() {
    static std::uint64_t seen = 0, last_report = 0;
    write_audio_dumps();
    g_pushlog.add(1, 0, audio_seconds());
    const std::uint64_t dry = g_pipe->stats().dry;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (dry > seen && (!last_report || now - last_report > 5 * SDL_GetPerformanceFrequency())) {
        std::fprintf(stderr, "[audio] the sound ran dry at frame %llu (%llu times so far): the game runs slower than real time%s\n", static_cast<unsigned long long>(ps2::frames_run()),
                     static_cast<unsigned long long>(dry), g_pipe->config().stretch ? " than the sound can be stretched to" : "");
        last_report = now;
    }
    seen = dry;
}

// at the end of a window run: how much sound the game made, how it was played, and how much silence there was
void finish_audio() {
    const SDL_AudioDeviceID dev = g_audio.exchange(0, std::memory_order_acq_rel);
    if (dev && g_pipe) {
        SDL_CloseAudioDevice(dev);  // the device thread stops here
        write_audio_dumps();
        const ps2sound::PipeStats s = g_pipe->stats();
        const double wall = s.first >= 0.0 ? s.last - s.first : 0.0;
        std::fprintf(stderr, "[audio] the device got %.2f s of sound in %.2f s; the queue ran dry %llu times (about %.2f s of silence in between), %llu samples dropped\n",
                     static_cast<double>(s.pushed) / 48000.0, wall, static_cast<unsigned long long>(s.dry), static_cast<double>(s.silence) / 48000.0,
                     static_cast<unsigned long long>(s.dropped));
        if (g_pipe->config().stretch)
            std::fprintf(stderr, "[audio] stretching: %.2f s of game sound played as %.2f s, %.2f s of that stretched (slowest tempo x%.2f; %.2f s at the limit of x%.1f, where it runs dry like without stretching)\n",
                         s.consumed / 48000.0, static_cast<double>(s.played) / 48000.0, static_cast<double>(s.stretched) / 48000.0, 1.0 / s.slowest,
                         static_cast<double>(s.at_cap) / 48000.0, g_pipe->config().max_ratio);
        else
            std::fprintf(stderr, "[audio] stretching is off (PS2_AUDIO_STRETCH=0)\n");
        g_pushlog.write();
        g_dump.close();
        g_heard.close();
    }
}

}

void poll_input() { poll(); }
void scale_switch_test_tick() { scale_switch_test(); }

bool open_window(bool fullscreen) {
    const std::string script = ps2::os::env("PS2_PAD_SCRIPT"), pad_log = ps2::os::env("PS2_PAD_LOG"), no_beep = ps2::os::env("PS2_NO_BEEP");
    g_beep_on = no_beep.empty() || no_beep == "0";
    g_pad_log = !pad_log.empty() && pad_log != "0";
    if (!script.empty()) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    // button layouts for pads SDL does not know by itself: a gamecontrollerdb.txt next to ps2run (SDL_GAMECONTROLLERCONFIG_FILE
    // and SDL_GAMECONTROLLERCONFIG work too)
    if (char *base = SDL_GetBasePath()) {
        const std::string db = std::string(base) + "gamecontrollerdb.txt";
        SDL_free(base);
        if (SDL_RWops *file = SDL_RWFromFile(db.c_str(), "rb")) std::fprintf(stderr, "[pad] %d button layouts from %s\n", SDL_GameControllerAddMappingsFromRW(file, 1), db.c_str());
    }
    if (!script.empty()) ps2_pad_script::load(script);
    g_keys_path = ps2::os::env("PS2_KEYS");
    if (g_keys_path.empty()) g_keys_path = ps2::quick_folder("keys.ini");  // next to the memory card, like the quick saves
    if (const std::string word = ps2::os::env("PS2_LOOK"); !word.empty()) {
        for (int i = 0; i < keymap::kLookCount; ++i)
            if (word == keymap::look_word(i) || word == std::to_string(i)) g_look = i, g_look_forced = true;
        if (!g_look_forced) std::fprintf(stderr, "[video] PS2_LOOK=%s is not crisp, crisp_edges, soft, soft_edges, sharp, sharp_edges or 0 to 5, ignored\n", word.c_str());
    }
    load_keys();
    // The inner resolution: PS2_SCALE when it is set, else the 'scale' line of keys.ini (the quick menu writes it), else 1. It is read
    // when the graphics start (run_window, after this), so setting it here is in time.
    g_scale_locked = !ps2::os::env("PS2_SCALE").empty();
    if (!g_scale_locked && g_keys.scale >= 1 && g_keys.scale <= 64) {
        ps2::os::set_env("PS2_SCALE", std::to_string(g_keys.scale));
        std::fprintf(stderr, "[video] resolution %dx from %s (scale = %d)\n", g_keys.scale, g_keys_path.c_str(), g_keys.scale);
    }
    // The picture pace (ps2/pace.hpp): the 'pace' line of keys.ini, unless PS2_PACE is set. The runtime reads it at boot, after this.
    if (!g_keys.pace.empty() && ps2::os::env("PS2_PACE").empty()) {
        ps2::os::set_env("PS2_PACE", g_keys.pace);
        ps2::os::set_env("PS2_PACE_FROM", g_keys_path);
    }
    g_scale_now = std::clamp(std::atoi(ps2::os::env("PS2_SCALE").c_str()), 1, 64);
    g_scale_next = g_scale_locked ? g_scale_now : (g_keys.scale >= 1 ? g_keys.scale : g_scale_now);
    // the 2D art filter the same way: PS2_SHARP_2D, else the 'sharp_2d' line of keys.ini, else sharp (gpu.cpp reads it at its start)
    g_sharp_locked = !ps2::os::env("PS2_SHARP_2D").empty();
    if (!g_sharp_locked && g_keys.sharp_2d >= 0) ps2::os::set_env("PS2_SHARP_2D", std::to_string(g_keys.sharp_2d));
    g_sharp_now = ps2::os::env("PS2_SHARP_2D").empty() ? 1 : std::clamp(std::atoi(ps2::os::env("PS2_SHARP_2D").c_str()), 0, 3);
    g_sharp_next = g_sharp_locked ? g_sharp_now : (g_keys.sharp_2d >= 0 ? g_keys.sharp_2d : g_sharp_now);
    if (ps2::os::env("PS2_SHARP_3D").empty() && g_keys.sharp_3d >= 0) {
        ps2::os::set_env("PS2_SHARP_3D", g_keys.sharp_3d ? "1" : "0");
    }
    {
        const std::string s3d = ps2::os::env("PS2_SHARP_3D");
        g_sharp_3d_now = (!s3d.empty() && s3d != "0" && s3d != "off" && s3d != "false");
        g_sharp_3d_next = g_keys.sharp_3d > 0 || (g_keys.sharp_3d < 0 && g_sharp_3d_now);
    }
    // Graphics chip (PS2_GPU_ADAPTER), graphics API (PS2_GPU_BACKEND), and async GPU submit thread (PS2_GPU_SUBMIT_THREAD)
    g_gpu_locked = !ps2::os::env("PS2_GPU_ADAPTER").empty() || !ps2::os::env("PS2_GPU_LOW_POWER").empty();
    if (!g_gpu_locked && !g_keys.gpu.empty() && g_keys.gpu != "auto") {
        ps2::os::set_env("PS2_GPU_ADAPTER", g_keys.gpu);
        std::fprintf(stderr, "[video] graphics chip \"%s\" from %s (gpu = %s)\n", g_keys.gpu.c_str(), g_keys_path.c_str(), g_keys.gpu.c_str());
    }
    g_gpu_now = !ps2::os::env("PS2_GPU_ADAPTER").empty() ? ps2::os::env("PS2_GPU_ADAPTER") : (!ps2::os::env("PS2_GPU_LOW_POWER").empty() ? "low_power" : "auto");
    g_gpu_next = g_gpu_locked ? g_gpu_now : (!g_keys.gpu.empty() ? g_keys.gpu : g_gpu_now);
    g_gpu_api_locked = !ps2::os::env("PS2_GPU_BACKEND").empty();
    if (!g_gpu_api_locked && !g_keys.gpu_api.empty() && g_keys.gpu_api != "auto") {
        ps2::os::set_env("PS2_GPU_BACKEND", g_keys.gpu_api);
        std::fprintf(stderr, "[video] graphics API %s from %s (gpu_api = %s)\n", g_keys.gpu_api.c_str(), g_keys_path.c_str(), g_keys.gpu_api.c_str());
    }
    {
        std::string api = ps2::os::env("PS2_GPU_BACKEND");
        for (char &c : api) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        g_gpu_api_now = (api == "dx12" || api == "d3d12") ? "dx12" : (api == "vulkan" ? "vulkan" : "auto");
        g_gpu_api_next = g_gpu_api_locked ? g_gpu_api_now : (!g_keys.gpu_api.empty() ? g_keys.gpu_api : std::string("auto"));
    }
    if (ps2::os::env("PS2_GPU_SUBMIT_THREAD").empty() && g_keys.gpu_submit_thread >= 0) {
        ps2::os::set_env("PS2_GPU_SUBMIT_THREAD", g_keys.gpu_submit_thread ? "1" : "0");
    }
#ifdef PS2_GPU
    g_gpu_submit_on = ps2::gs::gpu::submit_thread_enabled();
    if (g_keys.gpu_submit_thread >= 0) {
        g_gpu_submit_on = g_keys.gpu_submit_thread != 0;
        ps2::gs::gpu::set_submit_thread_enabled(g_gpu_submit_on);
    }
#endif
    const bool start_full = fullscreen || (g_keys.fullscreen != 0);
    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (start_full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0u);
#ifdef __APPLE__
    if (!std::getenv("PS2_SDL_RENDERER")) flags |= SDL_WINDOW_METAL;
#endif
    if (const std::string env_title = ps2::os::env("PS2_WINDOW_TITLE"); !env_title.empty()) g_game_title = env_title;
    const std::string initial_title = g_game_title.empty() ? std::string(default_game_title()) : g_game_title;
    g_window = SDL_CreateWindow(initial_title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, g_aspect_mode == 1 ? 1280 : 960, 720, flags);
    if (!g_window) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    SDL_ShowWindow(g_window);
    SDL_RaiseWindow(g_window);
    apply_video_params();
#ifdef _WIN32
    SDL_SysWMinfo wm_info;
    SDL_VERSION(&wm_info.version);
    if (SDL_GetWindowWMInfo(g_window, &wm_info) && wm_info.subsystem == SDL_SYSWM_WINDOWS) {
        HWND hwnd = static_cast<HWND>(wm_info.info.win.window);
        // Commercial Windows 10/11 Dark Titlebar (DWMWA_USE_IMMERSIVE_DARK_MODE = 20, fallback 19 on Win10 1903)
        BOOL dark_mode = TRUE;
        if (FAILED(DwmSetWindowAttribute(hwnd, 20, &dark_mode, sizeof dark_mode)))
            DwmSetWindowAttribute(hwnd, 19, &dark_mode, sizeof dark_mode);
        ShowWindow(hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(hwnd);
    }
#endif
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    // PS2_AUDIO_STRETCH=0 plays the sound as it comes (silence where it runs short); PS2_AUDIO_STRETCH_MAX=<ratio> changes the limit
    static ps2sound::PipeConfig config;
    const std::string stretch = ps2::os::env("PS2_AUDIO_STRETCH"), stretch_max = ps2::os::env("PS2_AUDIO_STRETCH_MAX");
    if (!stretch.empty()) g_audio_stretch = (stretch != "0");
    config.stretch = g_audio_stretch;
    if (const double limit = std::atof(stretch_max.c_str()); limit >= 1.5 && limit <= 20.0) config.max_ratio = limit;
    static ps2sound::SoundPipe pipe(config);
    g_pipe = &pipe;
    apply_audio_settings();
    if (reopen_audio_device(g_audio_device)) {
        // SDL converts the 48000 Hz stereo queue to whatever the device itself runs at
        SDL_AudioSpec device{};
        char *name = nullptr;
        if (SDL_GetDefaultAudioInfo(&name, &device, 0) == 0)
            std::fprintf(stderr, "[audio] sound device %s (%s): %d Hz, %d channels; the game's sound is 48000 Hz stereo\n", name ? name : "?",
                         SDL_GetCurrentAudioDriver(), device.freq, device.channels);
        SDL_free(name);
        const std::string dump = ps2::os::env("PS2_AUDIO_DUMP");
        if (!dump.empty() && g_dump.open(dump)) {
            g_pipe->device_tap.on = true;
            std::fprintf(stderr, "[audio] writing the sound that goes to the device to %s\n", dump.c_str());
        }
        const std::string heard = ps2::os::env("PS2_AUDIO_HEARD");
        if (!heard.empty() && g_heard.open(heard)) {
            g_pipe->heard_tap.on = true;
            std::fprintf(stderr, "[audio] writing what the speaker plays (silence included) to %s\n", heard.c_str());
        }
        std::fprintf(stderr, "[audio] %s\n", g_audio_stretch ? "when the game runs slower than real time its sound is played slower, with the same pitch (PS2_AUDIO_STRETCH=0 switches that off)"
                                                             : "stretching is off: the sound is played as it comes, with silence where the game was too slow");
    }
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i)) open_pad(i);
    SDL_ShowCursor(SDL_DISABLE);  // no pointer over the game (the title bar and the window's edge still show it)
    g_notice_text = kStartNotice;
    std::fprintf(stderr, "[menu] the quick menu: F1%s on the keyboard, hold Select then press Start (or Guide) on a controller\n",
                 g_keys.inputs[keymap::Menu].empty() ? "" : (" or " + keymap::input_name(g_keys.inputs[keymap::Menu][0])).c_str());
    g_notice_until = SDL_GetTicks() + 30000;
    refresh_title();
    apply_mouse_mode();
    return true;
}

#ifdef __linux__
// A window run whose game stops (no new frame) used to stay silent: the owner closed the window, nothing answered, the compositor's
// "not responding" window killed the process, and the log ended without a word about where the threads were. This watches the frame
// counter; after kWatchdogSeconds without a new frame it writes one line and the stack of every thread (each thread is sent SIGUSR2 and
// writes its own, which is what the unwinder needs), once per stall. Nothing here touches the game.
namespace {
constexpr int kWatchdogSeconds = 10;
std::atomic<int> g_stack_done{0};

void write_number(long long value) {
    char digits[24];
    int n = 0;
    unsigned long long v = value < 0 ? 0ull : static_cast<unsigned long long>(value);
    do digits[n++] = static_cast<char>('0' + v % 10);
    while ((v /= 10) && n < 23);
    char text[24];
    for (int i = 0; i < n; ++i) text[i] = digits[n - 1 - i];
    ssize_t ignored = write(2, text, static_cast<std::size_t>(n));
    (void)ignored;
}

void on_stack_request(int) {
    const int saved = errno;
    char name[32] = {};
    prctl(PR_GET_NAME, name, 0, 0, 0);
    ssize_t ignored = write(2, "[watchdog] thread ", 18);
    write_number(syscall(SYS_gettid));
    ignored = write(2, " (", 2);
    ignored = write(2, name, std::strlen(name));
    ignored = write(2, "):\n", 3);
    (void)ignored;
#ifdef __GLIBC__
    void *frames[48];
    const int count = backtrace(frames, 48);
    backtrace_symbols_fd(frames, count, 2);
#endif
    g_stack_done.fetch_add(1);
    errno = saved;
}

void report_threads(std::uint64_t frame, int stalled_seconds) {
    std::fprintf(stderr, "[watchdog] no new frame for %d s (stuck at frame %llu); the stack of every thread, as addresses in ps2run (addr2line -f -C -e ps2run <address>):\n", stalled_seconds,
                 static_cast<unsigned long long>(frame));
    {
        const ps2::hitch::PresentStage &stage = ps2::hitch::present_stage();
        const char *where = stage.name.load(std::memory_order_acquire);
        if (where)
            std::fprintf(stderr, "[watchdog] the window thread has been in \"%s\" for %.1f s\n", where,
                         static_cast<double>(ps2::hitch::now_ns() - stage.since_ns.load(std::memory_order_relaxed)) / 1e9);
        else
            std::fprintf(stderr, "[watchdog] the window thread is not in the hand-over of a picture to the screen\n");
        const char *loop = g_window_stage.load(std::memory_order_acquire);
        if (loop)
            std::fprintf(stderr, "[watchdog] the window thread's loop has been in \"%s\" for %.1f s\n", loop,
                         static_cast<double>(ps2::hitch::now_ns() - g_window_stage_since_ns.load(std::memory_order_relaxed)) / 1e9);
        if (g_card.state.load() == 1) std::fprintf(stderr, "[watchdog] the key card is open (its box runs on a thread of its own)\n");
    }
    std::fflush(stderr);
    const pid_t self = getpid();
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator("/proc/self/task", error)) {
        const long tid = std::strtol(entry.path().filename().string().c_str(), nullptr, 10);
        if (tid <= 0 || tid == syscall(SYS_gettid)) continue;
        const int before = g_stack_done.load();
        if (syscall(SYS_tgkill, self, tid, SIGUSR2) != 0) continue;
        for (int waited = 0; g_stack_done.load() == before && waited < 500; ++waited) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (g_stack_done.load() == before) std::fprintf(stderr, "[watchdog] thread %ld did not answer in 1 s (blocked inside the kernel)\n", tid);
    }
}

void watchdog() {
    ps2::crash::enter_thread(ps2::crash::Thread::Watchdog);
    std::signal(SIGUSR2, on_stack_request);
#ifdef __GLIBC__
    void *warm[2];
    backtrace(warm, 2);  // loads the unwinder now, not inside the handler
#endif
    std::uint64_t seen = ps2::frames_run();
    auto since = std::chrono::steady_clock::now();
    bool reported = false;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const std::uint64_t frame = ps2::frames_run();
        const auto now = std::chrono::steady_clock::now();
        const int stalled = static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(now - since).count());
        if (g_menu_hold.load()) since = now;  // the game waits for the quick menu: no stall
        if (frame != seen) {
            if (reported) std::fprintf(stderr, "[watchdog] the game runs again at frame %llu after %d s\n", static_cast<unsigned long long>(frame), stalled);
            seen = frame;
            since = now;
            reported = false;
        } else if (!reported && stalled >= kWatchdogSeconds) {
            reported = true;
            report_threads(frame, stalled);
        }
    }
}
}  // namespace
#endif

void configure_coop(const coop::LaunchConfig &cfg, const std::string &game_root_dir) {
    g_coop_launch = cfg;
    g_coop_game_dir = game_root_dir;
}

namespace {
std::string g_run_log_path;

// The game stopped without the player asking (ps2::halt_fault: code that is not there, an instruction the build cannot run, every
// thread waiting forever). Without this the window just closed and the launcher came back, which looks like the program crashed
// with nothing to report. Shown after the memory card is written, with the window hidden so a fullscreen window can't cover it.
void show_game_stopped_box() {
    const std::string frame = std::to_string(ps2::frame_count());
    const std::string log = g_run_log_path.empty() ? nocturne::i18n::tr("qm.stopped.no_log", "(no log file was kept for this run)") : g_run_log_path;
    const std::string text = nocturne::i18n::tr_fmt("qm.stopped.body",
        "The game reached something the engine can't run past, so it stopped here. Your memory card was saved first.\n\n"
        "What happened: {0}\nFrame: {1}\n\nThe log of this run:\n{2}\n\n"
        "If it happens again at the same spot, the launcher's Collect Stats & Report Bug (GitHub) button gathers that log for a report.",
        {ps2::halt_reason(), frame, log});
    const std::string title = nocturne::i18n::tr("qm.stopped.title", "The game stopped");
#ifdef _WIN32
    // SDL draws the text with a Windows static control, which reads one & as an underline marker ("Collect Stats & Report Bug").
    std::string shown;
    for (const char ch : text) { shown += ch; if (ch == '&') shown += '&'; }
#else
    const std::string &shown = text;
#endif
    if (g_window) SDL_HideWindow(g_window);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), shown.c_str(), nullptr);
}

// After the emulation ended: true (and the player told) when the game stopped on its own rather than by a close or a menu choice.
bool tell_if_game_stopped() {
    if (!ps2::halt_was_fault() || g_menu_exit_code.load(std::memory_order_relaxed) != 0) return false;
    std::fprintf(stderr, "[window] the game stopped on its own (%s): telling the player\n", ps2::halt_reason().c_str());
    show_game_stopped_box();
    return true;
}
}  // namespace

void set_run_log_path(const std::string &path) { g_run_log_path = path; }

int run_window(const std::function<int()> &emulate) {
    if (g_coop_launch.enabled) {
        coop::SessionHooks hooks;
        hooks.save_state_mem = [](std::vector<std::uint8_t> &out) {
            ScopedCoopEmuPause pause;
            if (!pause.paused()) return false;
            return ps2::save_state_to_memory(out);
        };
        hooks.load_state_mem = [](const std::uint8_t *data, std::size_t size) {
            ScopedCoopEmuPause pause;
            if (!pause.paused()) return false;
            return ps2::load_state(data, size);
        };
        hooks.compute_ram_hash = []() -> std::uint64_t {
            // Hash 64 KiB of active battle/party EE RAM region (fast <20 us)
            return coop::fnv1a_64(ps2::g_ram + 0x00260000u, 0x10000u);
        };
        hooks.read_ram_u32 = [](std::uint32_t addr) -> std::uint32_t {
            if (addr + 4u > ps2::kRamSize) return 0u;
            std::uint32_t v = 0;
            std::memcpy(&v, ps2::g_ram + addr, 4);
            return v;
        };
        g_coop.start(g_coop_launch, g_coop_game_dir, std::move(hooks));
        if (!ps2::g_options.memcard_path.empty()) g_coop.set_memcard_path(ps2::g_options.memcard_path);
        g_coop.set_debug_telemetry(g_perf_hud != 0);
    }
    // Wave C+: Load enabled Gameplay Mods (Layer 1-4 + optional --mod-dev hot-reload & F10 Inspector)
    if (!ps2::g_options.game_dir.empty()) {
        std::lock_guard<std::mutex> mlk(g_mod_mutex);
        g_mod_engine_boot_done = false;
        const std::string env_dev = ps2::os::env("PS2_MOD_DEV");
        const bool dev_on = (g_keys.mod_dev_mode != 0) || (env_dev == "1" || env_dev == "true" || env_dev == "on");
        g_mod_engine.set_dev_mode(dev_on);
        g_mod_engine.set_allow_native_plugins(g_keys.allow_native_plugins != 0);
        const std::string env_mods = ps2::os::env("PS2_ACTIVE_MODS");
        const std::string mods_spec = env_mods.empty() ? g_keys.active_mods : env_mods;
        const std::filesystem::path gdir = ps2::os::path(ps2::g_options.game_dir);
        g_installed_mods = mod_engine::Engine::scan_installed_mods(gdir, mods_spec);
        if (g_experimental_beta.load(std::memory_order_relaxed) || dev_on) {
            g_mod_engine.load_from_game_dir(gdir, mods_spec, true);
        }
        g_cheat_engine_boot_done = false;
        g_cheat_engine.load(gdir, /*is_ps1=*/false, g_keys.active_cheats,
                            g_experimental_beta.load(std::memory_order_relaxed) && !g_coop.active());
        if (g_cheat_engine.active_cheat_count() > 0) {
            std::fprintf(stderr, "[cheats] loaded %zu active cheat(s) (%s) — achievements paused\n",
                         g_cheat_engine.active_cheat_count(), g_cheat_engine.active_summary().c_str());
        }
#ifdef PS2_GPU
        ps2::gs::gpu::set_mod_tex_dirs(g_mod_engine.texture_override_dirs());
#endif
        fmvplayer::set_extra_dirs(g_mod_engine.video_override_dirs());
        if (g_coop.active()) {
            g_coop.set_local_mod_manifest(g_mod_engine.coop_gameplay_hash(), g_mod_engine.coop_gameplay_summary());
        }
        g_mods_active.store(g_mod_engine.active_mod_count() > 0 || dev_on, std::memory_order_release);
        if (dev_on) {
            std::fprintf(stderr, "[mods] DEV MODE ACTIVE (auto hot-reload ON | F9 reload | F10 inspector)\n");
        }
        if (g_mod_engine.active_mod_count() > 0) {
            std::fprintf(stderr, "[mods] loaded %zu mod(s): %zu .pnach patch(es), %zu Lua hook(s), %zu plugin(s), %zu conflict(s)\n",
                         g_mod_engine.active_mod_count(), g_mod_engine.patch_count(), g_mod_engine.script_op_count(),
                         g_mod_engine.loaded_plugin_count(), g_mod_engine.conflicts().size());
        }
        // Brief ~3s Boot Status Banner so players immediately see active HD packs, mods, and cheats before the intro FMV starts
        {
            std::string boot_banner = g_game_title.empty() ? "Shadow Hearts: Nocturne" : g_game_title;
            if (!g_dc_badge.empty()) boot_banner += " (" + g_dc_badge + ")";
#ifdef PS2_GPU
            const auto tps = ps2::gs::gpu::tex_pack_stats();
            if (g_hd_textures_on && tps.active_packs > 0) {
                boot_banner += "  •  HD Tex (" + std::to_string(tps.active_packs) + ")";
            }
#endif
            if (g_hd_fmv_on && fmvplayer::stats().indexed_videos > 0) {
                boot_banner += "  •  HD FMV";
            }
            if (g_mod_engine.active_mod_count() > 0) {
                boot_banner += "  •  Mods (" + std::to_string(g_mod_engine.active_mod_count()) + ")";
            }
            if (g_cheat_engine.active_cheat_count() > 0) {
                boot_banner += "  •  Cheats (" + std::to_string(g_cheat_engine.active_cheat_count()) + ") [Trophies Paused]";
            }
            boot_banner += "  •  F1 Menu";
            set_notice(boot_banner);
        }
    }
    ps2::init_graphics();
#ifdef PS2_GPU
    if (!ps2::gs::gpu::active_backend().empty()) {
        g_gpu_api_now = ps2::gs::gpu::active_backend();
        if (!g_gpu_api_locked && g_keys.gpu_api.empty()) g_gpu_api_next = g_gpu_api_now;
    }
    g_scale_now = static_cast<int>(ps2::gs::gpu::active_scale());
    if (!g_scale_locked && g_keys.scale <= 0) g_scale_next = g_scale_now;
    g_gpu_submit_on = ps2::gs::gpu::submit_thread_enabled();
#endif
    g_gpu_present = attach_gpu();
#ifdef PS2_GPU
    if (g_gpu_present) {
        if (!nfg::ps2_rtx::is_active()) {
            if (!g_keys.present_mode.empty()) ps2::gs::gpu::set_present_mode(g_keys.present_mode);
            g_present_mode = ps2::gs::gpu::active_present_mode();
        } else if (g_keys.present_mode == "Fifo" || g_keys.present_mode == "fifo") {
            g_present_mode = "Fifo";
        } else {
            g_present_mode = "Immediate";
        }
        ps2::gs::gpu::set_low_latency(g_low_latency.load(std::memory_order_relaxed));
    }
#endif
    std::fprintf(stderr, "[window] %s\n",
                 nfg::ps2_rtx::is_active() ? "presenting through NFG-RTX (D3D12 + NVIDIA Streamline)"
                 : (g_gpu_present ? "presenting through WebGPU" : "presenting through SDL"));
    if (!g_gpu_present && !create_renderer()) return 1;
    if (g_experimental_beta.load(std::memory_order_relaxed) && g_keys.stutter_log != 0 && !stutter_start())
        std::fprintf(stderr, "[stutter] could not open a file in the stutter folder\n");
    const bool threads = !std::getenv("PS2_ONE_THREAD") && !std::getenv("PS2_TIME") && ps2::g_options.frames_dir.empty();
    g_emu_threaded.store(threads, std::memory_order_release);
    if (!threads) {
        ps2::g_options.on_vblank = on_vblank;
        // The game runs on this thread, so while it waits for a live translation (15 to 35 s) it must still take the window's messages, or
        // Windows marks the window "not responding" and ends the program when it is clicked (ee_live.cpp, while_pumping).
        ps2::g_options.keep_alive = [] { poll(); };
        const int result = emulate();
        if (g_stutter_recording.load(std::memory_order_relaxed)) stutter_stop();
        fmvplayer::shutdown();
        g_achievements.flush();
        screenshot::wait_pending();
        finish_audio();
        ps2::flush_memory_card();
        const bool stopped = tell_if_game_stopped();
#ifdef __APPLE__
        destroy_metal_view();
#endif
        return stopped ? quickmenu::kExitCodeGameStopped : result;
    }
    ps2::g_options.on_vblank = [] {
        stutter_emu_begin();
        g_emu_cpu_ms.store(ps2::hitch::thread_cpu_ms(), std::memory_order_relaxed);
        apply_gameplay_60fps_vblank();
        poll_achievements_emulation();
        set_turbo_skip_flag(should_skip_turbo_present(ps2::frames_run()));
        const auto t0 = WaitLog::Clock::now();
        ps2::post_present();
        const auto t1 = WaitLog::Clock::now();
        const double win_wait_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        const double prev_win = g_dbg_wait_win_ms.load(std::memory_order_relaxed);
        g_dbg_wait_win_ms.store(prev_win * 0.85 + win_wait_ms * 0.15, std::memory_order_relaxed);
        pace();
        hold_for_menu();
        if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: a frame of the emulation thread that took long, and what it waited for (docs/hitches.md)
            static auto last = WaitLog::Clock::now();
            static double last_cpu = ps2::hitch::thread_cpu_ms();
            const auto now = WaitLog::Clock::now();
            const double frame_ms = std::chrono::duration<double, std::milli>(now - last).count(), cpu = ps2::hitch::thread_cpu_ms();
            if (frame_ms > ps2::hitch::threshold_ms())
                std::fprintf(stderr, "[hitch] frame %llu took %.1f ms: waited for the window thread %.1f ms, for the sound %.1f ms; the emulation thread itself used %.1f ms of CPU; sound queued %.0f ms\n",
                             static_cast<unsigned long long>(ps2::frames_run()), frame_ms, std::chrono::duration<double, std::milli>(t1 - t0).count(), WaitLog::ms(t1), cpu - last_cpu, queued_ms());
            last = now;
            last_cpu = cpu;
        }
        if (g_frame_log.file)
            g_frame_log.frame(std::chrono::duration<double, std::milli>(t1 - t0).count(), WaitLog::ms(t1), queued_ms());
        if (g_waits.on) {
            g_waits.post += std::chrono::duration<double, std::milli>(t1 - t0).count();
            g_waits.sound += WaitLog::ms(t1);
            g_waits.emulation_frame();
        }
        stutter_emu_end(std::chrono::duration<double, std::milli>(t1 - t0).count());
    };
    ps2::start_render_thread();
    if (!std::getenv("PS2_NO_VU_THREAD")) {
        ps2::start_vu_thread();
        std::thread(ps2::run_vu_thread).detach();
    }
#ifdef __linux__
    if (!std::getenv("PS2_NO_WATCHDOG")) std::thread(watchdog).detach();
#endif
    std::atomic<bool> done{false};
    int result = 0;
    ps2::host::BigStackThread emulation([&] {
        result = emulate();
        done.store(true);
        ps2::wake_render_thread();
    });
    const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> copy = show_pixels, none;
    while (!done.load()) {
        if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: the window's own event handling
            const auto p0 = WaitLog::Clock::now();
            poll();
            const double p_ms = WaitLog::ms(p0);
            if (p_ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] window event polling took %.1f ms (around frame %llu)\n", p_ms, static_cast<unsigned long long>(ps2::frames_run()));
        } else {
            poll();
        }
        window_stage("drawing the pictures of the emulation (render_pending)");
        if (!g_waits.on) {
            if (ps2::render_pending(g_gpu_present, g_gpu_present ? none : copy, show_speed, 8.0) == ps2::Rendered::idle) {
                window_stage("waiting for the emulation to post work (wait_render_work)");
                ps2::wait_render_work(g_low_latency.load(std::memory_order_relaxed) ? 1 : 4);
            }
            continue;
        }
        const auto t0 = WaitLog::Clock::now();
        const bool idle = ps2::render_pending(g_gpu_present, g_gpu_present ? none : copy, show_speed, 8.0) == ps2::Rendered::idle;
        const auto t1 = WaitLog::Clock::now();
        if (idle) {
            window_stage("waiting for the emulation to post work (wait_render_work)");
            ps2::wait_render_work(g_low_latency.load(std::memory_order_relaxed) ? 1 : 4);
        }
        g_waits.working.store(g_waits.working.load() + std::chrono::duration<double, std::milli>(t1 - t0).count());
        if (idle) g_waits.idle.store(g_waits.idle.load() + WaitLog::ms(t1));
    }
    emulation.join();
    if (g_stutter_recording.load(std::memory_order_relaxed)) stutter_stop();
    fmvplayer::shutdown();
    g_achievements.flush();
    screenshot::wait_pending();
    ps2::flush_memory_card();
    if (g_coop.active()) {
        g_coop.mirror_memcard_file(ps2::g_options.memcard_path);
        g_coop.drain_memcard_mirror(2500);
        g_coop.stop();
    }
    finish_audio();
    nfg::ps2_rtx::shutdown();
    const bool game_stopped = tell_if_game_stopped();
#ifdef __APPLE__
    destroy_metal_view();
#endif
    if (g_card.state.load() == 0) SDL_Quit();  // a key card still open is on a thread inside SDL: the program ends without taking SDL down under it
    if (ps2::g_options.on_exit) ps2::g_options.on_exit();  // the host's log copy hands over the last lines before the process ends
    std::fflush(nullptr);
#ifdef _WIN32
    timeEndPeriod(1);
#endif
    const int menu_exit = g_menu_exit_code.load(std::memory_order_relaxed);
    if (menu_exit == quickmenu::kExitCodeRestart) {
        if (!nocturne::is_launcher_managed()) {
#ifdef _WIN32
            nocturne::relaunch_current_process_fresh();
#endif
            std::_Exit(0);
        }
        std::_Exit(quickmenu::kExitCodeRestart);
    }
    if (menu_exit == quickmenu::kExitCodeExitAll) {
        std::_Exit(quickmenu::kExitCodeExitAll);
    }
    std::_Exit(game_stopped ? quickmenu::kExitCodeGameStopped : result);
}
