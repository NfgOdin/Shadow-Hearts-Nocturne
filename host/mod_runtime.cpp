// Written by NFG.
// Shadow Hearts: Nocturne - Mod Engine Runtime (Lifecycle, Lua 5.4 Dispatch, Hotkeys & Inspector)
#include "mod_internal.hpp"

namespace mod_engine {

void Engine::on_boot(std::uint8_t *ram, std::size_t ram_size) noexcept {
    if (!coop_gameplay_paused_) apply_patches(ram, ram_size, /*boot_pass=*/true);
    run_script_event(ScriptHookEvent::OnBoot, ram, ram_size);
    if (!coop_gameplay_paused_) dispatch_native_boot(ram, ram_size);
}

bool Engine::poll_hot_reload(std::uint8_t *ram, std::size_t ram_size) {
    if (!dev_mode_ || loaded_game_dir_.empty() || watch_files_.empty()) return false;
    std::error_code ec;
    bool changed = false;
    for (const auto &wf : watch_files_) {
        if (!std::filesystem::is_regular_file(wf.path, ec)) { changed = true; break; }
        if (std::filesystem::last_write_time(wf.path, ec) != wf.mtime) { changed = true; break; }
    }
    if (!changed) return false;
    return manual_reload(ram, ram_size, /*is_auto=*/true);
}

// Live in-place settings update: updates Lua settings_store & string_settings_store without
// resetting runtime globals, and invokes optional on_setting_changed(key, value) hooks.
bool Engine::apply_mod_settings_live(const std::string &mod_folder,
                             const std::vector<ModSettingDef> &settings,
                             std::uint8_t *ram, std::size_t ram_size) {
    if (loaded_game_dir_.empty() || mod_folder.empty()) return false;
    const auto dit = mod_dirs_.find(mod_folder);
    const std::filesystem::path mdir = (dit != mod_dirs_.end()) ? dit->second : (loaded_game_dir_ / "mods" / mod_folder);
    const auto cit = mod_config_paths_.find(mod_folder);
    const std::filesystem::path cfg_path = (cit != mod_config_paths_.end()) ? cit->second : (mdir / "mod_config.ini");
    save_mod_settings(mdir, settings, cfg_path);

    // Keep dev-mode file watcher in sync so our own save doesn't trigger a redundant full reload
    std::error_code ec;
    if (std::filesystem::is_regular_file(cfg_path, ec)) {
        const auto mt = std::filesystem::last_write_time(cfg_path, ec);
        if (!ec) {
            for (auto &wf : watch_files_) {
                if (wf.path == cfg_path) wf.mtime = mt;
            }
        }
    }

    detail::ScriptHostCtx ctx = make_script_ctx(ram, ram_size);
    bool updated_any = false;
    for (auto &sc : scripts_) {
        if (!sc || sc->mod_folder != mod_folder) continue;
        updated_any = true;
        for (const auto &sd : settings) {
            const auto prev_num_it = sc->settings_store.find(sd.key);
            const auto prev_str_it = sc->string_settings_store.find(sd.key);
            const bool changed = (sd.type == "hotkey")
                ? (prev_str_it == sc->string_settings_store.end() || prev_str_it->second != sd.current_str)
                : (prev_num_it == sc->settings_store.end() || std::abs(prev_num_it->second - sd.current_val) > 1e-9);
            sc->settings_store[sd.key] = sd.current_val;
            if (!sd.current_str.empty()) {
                sc->string_settings_store[sd.key] = sd.current_str;
            } else {
                sc->string_settings_store.erase(sd.key);
            }
            if (changed && sc->has_hook("on_setting_changed") && (!coop_gameplay_paused_ || sc->coop_safe)) {
                const detail::Val v = (sd.type == "hotkey")
                    ? detail::Val::string(sd.current_str)
                    : detail::Val::number(sd.current_val);
                sc->call_hook("on_setting_changed", ctx, {detail::Val::string(sd.key), v});
            }
        }
    }
    note_gameplay_changes();
    return updated_any;
}

bool Engine::manual_reload(std::uint8_t *ram, std::size_t ram_size, bool is_auto) {
    if (loaded_game_dir_.empty()) return false;
    const std::filesystem::path gdir = loaded_game_dir_;
    const std::string spec = loaded_mods_spec_;
    const bool en = loaded_enabled_;
    load_from_game_dir(gdir, spec, en);
    if (ram && ram_size > 0) on_boot(ram, ram_size);
    const std::string msg = std::string(is_auto ? "[MOD DEV] Auto hot-reloaded " : "[MOD DEV] Reloaded ") +
                            std::to_string(active_mod_names_.size()) + " mod(s)";
    push_log(msg);
    if (toast_queue_.size() < 8) toast_queue_.push_back(msg);
    return true;
}

void Engine::on_frame(std::uint8_t *ram, std::size_t ram_size) noexcept {
    try {
        ++frame_counter_;
        canvas_cmds_.clear();
        pad_inject_ = 0;
        pad_block_ = 0;
        if (dev_mode_ && (frame_counter_ % 30u) == 0u) {
            poll_hot_reload(ram, ram_size);
        }
        if (!coop_gameplay_paused_ && !patches_.empty()) apply_patches(ram, ram_size, /*boot_pass=*/false);
        if (has_on_hotkey_hook_ && (keys_pressed_ != 0u || pad_pressed_ != 0u)) {
            dispatch_hotkeys(ram, ram_size);
        }
        if (has_on_frame_hook_) {
            run_script_event(ScriptHookEvent::OnFrame, ram, ram_size);
        }
        if (!coop_gameplay_paused_ && !native_plugins_.empty()) dispatch_native_frame(ram, ram_size);
        if ((has_semantic_hooks_ || !native_plugins_.empty()) && ram && ram_size > 0 && (frame_counter_ % 6u) == 0u) {
            poll_semantic_events(ram, ram_size);
        }
        keys_pressed_ = 0;
        pad_pressed_ = 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[mod] exception in on_frame: %s\n", e.what());
    } catch (...) {
        std::fprintf(stderr, "[mod] unknown exception in on_frame\n");
    }
}

LiveInspectorSnapshot Engine::capture_inspector_snapshot(const std::uint8_t *ram, std::size_t ram_size) const {
    LiveInspectorSnapshot snap{};
    snap.game_slug = game_slug_;
    snap.hit_streak = ev_hit_streak_;
    snap.perf_streak = ev_perf_streak_;
    if (!ram || ram_size == 0) return snap;
    auto rd8 = [&](std::uint32_t a) -> std::uint8_t {
        const std::size_t o = static_cast<std::size_t>(a) & (ram_size - 1u);
        return (o < ram_size) ? ram[o] : 0u;
    };
    auto rd16 = [&](std::uint32_t a) -> std::uint16_t {
        const std::size_t o = static_cast<std::size_t>(a) & (ram_size - 1u);
        std::uint16_t v = 0;
        if (o + 2 <= ram_size) std::memcpy(&v, ram + o, 2);
        return v;
    };
    auto rd32 = [&](std::uint32_t a) -> std::uint32_t {
        const std::size_t o = static_cast<std::size_t>(a) & (ram_size - 1u);
        std::uint32_t v = 0;
        if (o + 4 <= ram_size) std::memcpy(&v, ram + o, 4);
        return v;
    };
    int kind = 0;
    if (ram_size >= 0x00500000u) {
        if (rd8(0x004CAE40u) == 0x43u && rd8(0x004CAE41u) == 0x68u &&
            (rd8(0x00100280u) & 0x40u) != 0u && rd32(0x0010000Cu) >= 1000u) kind = 1;
        else if (rd8(0x00100000u) == 0x53u && rd8(0x00100001u) == 0x53u && rd8(0x00100002u) == 0x48u) {
            const std::uint32_t raw = rd32(0x00102300u);
            float pt = 0.0f; std::memcpy(&pt, &raw, 4);
            if (pt >= 1.0f && pt < 1e8f) kind = 2;
        } else if (rd8(0x0010001Du) == 0x53u && rd8(0x0010001Eu) == 0x48u && rd8(0x0010001Fu) == 0x33u &&
                   rd32(0x00100098u) >= 1000u) kind = 3;
    } else if (ram_size == 0x00200000u) {
        kind = detail::SemanticRam::detect_active_game(ram, ram_size);
    }
    snap.detected_game = kind;
    snap.in_game = (kind != 0);
    if (kind == 1) {
        snap.cash = rd32(0x00100008u);
        snap.battles_won = rd32(0x001014A4u);
        snap.ring_attempts = rd32(0x001014ACu); snap.ring_successes = rd32(0x001014B0u); snap.ring_perfects = rd32(0x001014B4u);
        for (int i = 0; i < 6; ++i) {
            const std::uint32_t b = 0x00100280u + static_cast<std::uint32_t>(i) * 0x50u;
            const bool j = (rd8(b) & 0x40u) != 0u;
            const int lv = rd8(b + 0x03u);
            if (j && lv > snap.max_level) snap.max_level = lv;
            snap.heroes.push_back({i, j, lv, rd16(b + 0x10u), rd16(b + 0x14u), rd16(b + 0x12u), rd16(b + 0x16u), rd32(b + 0x04u)});
        }
    } else if (kind == 2) {
        snap.cash = rd32(0x00102D30u + (rd8(0x00100132u) & 3u) * 4u);
        snap.battles_won = rd32(0x001016E4u);
        snap.ring_attempts = rd32(0x001017C8u); snap.ring_successes = rd32(0x001017CCu); snap.ring_perfects = rd32(0x001017D0u);
        for (int i = 0; i < 8; ++i) {
            const std::uint32_t b = 0x00100250u + static_cast<std::uint32_t>(i) * 0x90u;
            const bool j = rd8(b + 0x16u) != 0u;
            const int lv = rd8(b + 0x0Fu);
            if (j && lv > snap.max_level) snap.max_level = lv;
            snap.heroes.push_back({i, j, lv, rd16(b + 0x2Au), rd16(b + 0x28u), rd16(b + 0x2Eu), rd16(b + 0x2Cu), rd32(b + 0x10u)});
        }
    } else if (kind == 3) {
        snap.cash = rd32(0x00100D54u);
        snap.battles_won = rd32(0x00102734u);
        for (int i = 0; i < 7; ++i) {
            const std::uint32_t rb = 0x00102778u + static_cast<std::uint32_t>(i) * 0x90u;
            snap.ring_attempts += rd32(rb + 0x0Cu); snap.ring_successes += rd32(rb + 0x18u); snap.ring_perfects += rd32(rb + 0x1Cu);
            const std::uint32_t b = 0x00100D70u + static_cast<std::uint32_t>(i) * 0x84u;
            const bool j = rd8(b + 0x0Au) != 0u;
            const int lv = rd8(b + 0x03u);
            if (j && lv > snap.max_level) snap.max_level = lv;
            snap.heroes.push_back({i, j, lv, rd16(b + 0x1Cu), rd16(b + 0x1Eu), rd16(b + 0x20u), rd16(b + 0x22u), rd32(b + 0x04u)});
        }
    } else if (kind == 4) {
        for (int i = 0; i < 3; ++i) {
            const std::uint32_t p = detail::SemanticRam::kdl_actor_ptr(ram, ram_size, i);
            if (p < 0x80010000u || p >= 0x801FE000u) continue;
            const bool j = rd8(p + 0x4BAu) != 0u;
            const int lv = rd16(p + 0x2D8u);
            if (j && lv > snap.max_level) snap.max_level = lv;
            snap.heroes.push_back({i, j, lv, rd16(p + 0x410u), rd16(p + 0x412u), rd16(p + 0x420u), rd16(p + 0x422u), rd32(p + 0x2DCu)});
        }
    }
    return snap;
}

void Engine::on_event(ScriptHookEvent ev, std::uint8_t *ram, std::size_t ram_size) noexcept {
    run_script_event(ev, ram, ram_size);
}

std::vector<std::string> Engine::take_toasts() {
    std::vector<std::string> out;
    out.swap(toast_queue_);
    return out;
}

std::size_t Engine::script_op_count() const noexcept {
    std::size_t total = 0;
    for (const auto &sc : scripts_) if (sc) total += sc->hook_count();
    return total;
}

void Engine::push_log(const std::string &line) {
    log_ring_.push_back(line);
    if (log_ring_.size() > 80) log_ring_.pop_front();
    if (dev_mode_ && !loaded_game_dir_.empty()) {
        std::ofstream lfs(loaded_game_dir_ / "mods.log", std::ios::app);
        if (lfs) lfs << "[f" << frame_counter_ << "] " << line << "\n";
    }
}

detail::ScriptHostCtx Engine::make_script_ctx(std::uint8_t *ram, std::size_t ram_size) noexcept {
    detail::ScriptHostCtx ctx{};
    ctx.ram = ram;
    ctx.ram_size = ram_size;
    ctx.frame_index = frame_counter_;
    ctx.game_slug = game_slug_;
    ctx.toast_queue = &toast_queue_;
    ctx.rng_state = &rng_state_;
    ctx.keys_down = keys_down_;
    ctx.keys_pressed = keys_pressed_;
    ctx.pad_down = pad_down_;
    ctx.pad_pressed = pad_pressed_;
    ctx.hud_widgets = &hud_widgets_;
    ctx.canvas_cmds = &canvas_cmds_;
    ctx.pad_inject = &pad_inject_;
    ctx.pad_block = &pad_block_;
    ctx.log_ring = &log_ring_;
    ctx.item_glow_strength = &item_glow_strength_;
    ctx.item_glow_rgb = &item_glow_rgb_;
    ctx.item_glow_pulse_speed = &item_glow_pulse_speed_;
    if (dev_mode_ && !loaded_game_dir_.empty()) {
        ctx.dev_log_path = loaded_game_dir_ / "mods.log";
    }
    return ctx;
}

void Engine::call_named_hook(const char *hname, std::uint8_t *ram, std::size_t ram_size) noexcept {
    static const std::vector<detail::Val> kEmpty;
    call_named_hook(hname, ram, ram_size, kEmpty);
}

void Engine::call_named_hook(const char *hname, std::uint8_t *ram, std::size_t ram_size,
                             const std::vector<detail::Val> &args) noexcept {
    if (scripts_.empty()) return;
    detail::ScriptHostCtx ctx = make_script_ctx(ram, ram_size);
    for (auto &sc : scripts_) {
        if (!sc || (coop_gameplay_paused_ && !sc->coop_safe)) continue;
        if (sc->has_hook(hname)) sc->call_hook(hname, ctx, args);
    }
    note_gameplay_changes();
}

void Engine::dispatch_hotkeys(std::uint8_t *ram, std::size_t ram_size) noexcept {
    if (scripts_.empty() || (keys_pressed_ == 0u && pad_pressed_ == 0u)) return;
    struct KeyNameBit { std::uint32_t bit; const char *name; };
    static constexpr KeyNameBit kKeyMap[] = {
        {mod_input::kKeyF5, "F5"}, {mod_input::kKeyF6, "F6"},
        {mod_input::kKeyF7, "F7"}, {mod_input::kKeyF8, "F8"},
        {mod_input::kKey1, "1"}, {mod_input::kKey2, "2"}, {mod_input::kKey3, "3"},
        {mod_input::kKey4, "4"}, {mod_input::kKey5, "5"}, {mod_input::kKey6, "6"},
        {mod_input::kKey7, "7"}, {mod_input::kKey8, "8"}, {mod_input::kKey9, "9"},
        {mod_input::kKey0, "0"}, {mod_input::kKeyAsterisk, "*"},
    };
    for (const auto &kn : kKeyMap) {
        if ((keys_pressed_ & kn.bit) != 0u) {
            call_named_hook("on_hotkey", ram, ram_size, {detail::Val::string(kn.name)});
        }
    }
}

void Engine::dispatch_native_boot(std::uint8_t *ram, std::size_t ram_size) noexcept {
    if (native_plugins_.empty()) return;
    NocturneModApiV1 api = make_c_api(game_slug_.c_str(), ram, static_cast<std::uint32_t>(ram_size));
    for (const auto &pl : native_plugins_) {
        if (pl.callbacks.on_boot) pl.callbacks.on_boot(&api);
    }
}

void Engine::dispatch_native_frame(std::uint8_t *ram, std::size_t ram_size) noexcept {
    if (native_plugins_.empty()) return;
    NocturneModApiV1 api = make_c_api(game_slug_.c_str(), ram, static_cast<std::uint32_t>(ram_size));
    for (const auto &pl : native_plugins_) {
        if (pl.callbacks.on_frame) pl.callbacks.on_frame(&api, frame_counter_);
    }
}

void Engine::dispatch_native_battle_start(std::uint8_t *ram, std::size_t ram_size, std::uint32_t battle_id) noexcept {
    if (coop_gameplay_paused_ || native_plugins_.empty()) return;
    NocturneModApiV1 api = make_c_api(game_slug_.c_str(), ram, static_cast<std::uint32_t>(ram_size));
    for (const auto &pl : native_plugins_) {
        if (pl.callbacks.on_battle_start) pl.callbacks.on_battle_start(&api, battle_id);
    }
}

void Engine::dispatch_native_turn_begin(std::uint8_t *ram, std::size_t ram_size, std::uint32_t actor_slot) noexcept {
    if (coop_gameplay_paused_ || native_plugins_.empty()) return;
    NocturneModApiV1 api = make_c_api(game_slug_.c_str(), ram, static_cast<std::uint32_t>(ram_size));
    for (const auto &pl : native_plugins_) {
        if (pl.callbacks.on_turn_begin) pl.callbacks.on_turn_begin(&api, actor_slot);
    }
}

void Engine::dispatch_native_ring_result(std::uint8_t *ram, std::size_t ram_size,
                                 std::uint32_t actor_slot, std::uint32_t hits, std::uint32_t perfects) noexcept {
    if (coop_gameplay_paused_ || native_plugins_.empty()) return;
    NocturneModApiV1 api = make_c_api(game_slug_.c_str(), ram, static_cast<std::uint32_t>(ram_size));
    for (const auto &pl : native_plugins_) {
        if (pl.callbacks.on_ring_result) pl.callbacks.on_ring_result(&api, actor_slot, hits, perfects);
    }
}

void Engine::dispatch_native_area_load(std::uint8_t *ram, std::size_t ram_size, const char *area_code) noexcept {
    if (coop_gameplay_paused_ || native_plugins_.empty()) return;
    NocturneModApiV1 api = make_c_api(game_slug_.c_str(), ram, static_cast<std::uint32_t>(ram_size));
    for (const auto &pl : native_plugins_) {
        if (pl.callbacks.on_area_load) pl.callbacks.on_area_load(&api, area_code);
    }
}

void Engine::poll_semantic_events(std::uint8_t *ram, std::size_t ram_size) noexcept {
    auto rd8 = [&](std::uint32_t a) -> std::uint8_t {
        const std::size_t o = static_cast<std::size_t>(a) & (ram_size - 1u);
        return (o < ram_size) ? ram[o] : 0u;
    };
    auto rd32 = [&](std::uint32_t a) -> std::uint32_t {
        const std::size_t o = static_cast<std::size_t>(a) & (ram_size - 1u);
        std::uint32_t v = 0;
        if (o + 4 <= ram_size) std::memcpy(&v, ram + o, 4);
        return v;
    };
    int kind = 0;
    if (ram_size >= 0x00500000u) {
        if (rd8(0x004CAE40u) == 0x43u && rd8(0x004CAE41u) == 0x68u &&
            (rd8(0x00100280u) & 0x40u) != 0u && rd32(0x0010000Cu) >= 1000u) kind = 1;
        else if (rd8(0x00100000u) == 0x53u && rd8(0x00100001u) == 0x53u && rd8(0x00100002u) == 0x48u) {
            const std::uint32_t raw = rd32(0x00102300u);
            float pt = 0.0f; std::memcpy(&pt, &raw, 4);
            if (pt >= 1.0f && pt < 1e8f) kind = 2;
        } else if (rd8(0x0010001Du) == 0x53u && rd8(0x0010001Eu) == 0x48u && rd8(0x0010001Fu) == 0x33u &&
                   rd32(0x00100098u) >= 1000u) kind = 3;
    } else if (ram_size == 0x00200000u) {
        kind = detail::SemanticRam::detect_active_game(ram, ram_size);
    }
    if (kind == 0) return;

    std::uint32_t battles = 0, att = 0, suc = 0, prf = 0;
    if (kind == 1) {
        battles = rd32(0x001014A4u); att = rd32(0x001014ACu); suc = rd32(0x001014B0u); prf = rd32(0x001014B4u);
    } else if (kind == 2) {
        battles = rd32(0x001016E4u); att = rd32(0x001017C8u); suc = rd32(0x001017CCu); prf = rd32(0x001017D0u);
    } else if (kind == 3) {
        battles = rd32(0x00102734u);
        for (int i = 0; i < 7; ++i) {
            const std::uint32_t b = 0x00102778u + static_cast<std::uint32_t>(i) * 0x90u;
            att += rd32(b + 0x0Cu); suc += rd32(b + 0x18u); prf += rd32(b + 0x1Cu);
        }
    }

    if (!ev_initialized_ || kind != ev_game_kind_ || att < ev_prev_att_ || battles < ev_prev_battles_) {
        ev_initialized_ = true;
        ev_game_kind_ = kind;
        ev_prev_battles_ = battles;
        ev_prev_att_ = att;
        ev_prev_suc_ = suc;
        ev_prev_prf_ = prf;
        ev_hit_streak_ = 0;
        ev_perf_streak_ = 0;
        if (kind == 4) {
            const std::uint32_t init_room = rd32(0x000B6B08u);
            if (init_room != 0u && init_room < 0x400u) ev_area_id_ = init_room;
        }
        call_named_hook("on_game_ready", ram, ram_size);
        return;
    }

    if (att > ev_prev_att_) {
        const std::uint32_t da = att - ev_prev_att_;
        const std::uint32_t ds = (suc >= ev_prev_suc_) ? (suc - ev_prev_suc_) : 0u;
        const std::uint32_t dp = (prf >= ev_prev_prf_) ? (prf - ev_prev_prf_) : 0u;
        ev_prev_att_ = att; ev_prev_suc_ = suc; ev_prev_prf_ = prf;
        if (ds < da) {
            const int prev_s = ev_hit_streak_;
            ev_hit_streak_ = 0;
            ev_perf_streak_ = 0;
            call_named_hook("on_ring_miss", ram, ram_size, {detail::Val::number(static_cast<double>(prev_s))});
            call_named_hook("on_ring_result", ram, ram_size, {detail::Val::string("miss"), detail::Val::number(0.0)});
            dispatch_native_ring_result(ram, ram_size, 0u, 0u, 0u);
        } else {
            ev_hit_streak_ += static_cast<int>(ds);
            if (dp >= da) {
                ev_perf_streak_ += static_cast<int>(dp);
                call_named_hook("on_ring_perfect", ram, ram_size, {detail::Val::number(static_cast<double>(ev_perf_streak_))});
                call_named_hook("on_ring_result", ram, ram_size, {detail::Val::string("perfect"), detail::Val::number(static_cast<double>(ev_perf_streak_))});
            } else {
                ev_perf_streak_ = 0;
                call_named_hook("on_ring_hit", ram, ram_size, {detail::Val::number(static_cast<double>(ev_hit_streak_))});
                call_named_hook("on_ring_result", ram, ram_size, {detail::Val::string("hit"), detail::Val::number(static_cast<double>(ev_hit_streak_))});
            }
            dispatch_native_ring_result(ram, ram_size, 0u, ds, dp);
        }
    }

    if (battles > ev_prev_battles_) {
        ev_prev_battles_ = battles;
        call_named_hook("on_battle_win", ram, ram_size, {detail::Val::number(static_cast<double>(battles))});
        if (kind != 4) {
            call_named_hook("on_battle_end", ram, ram_size);
        }
    }

    // Koudelka (PS1) live lifecycle hooks: on_area_load, on_battle_start/end, on_turn_begin, on_level_up
    if (kind == 4) {
        const std::uint32_t room_id = rd32(0x000B6B08u);
        if (room_id != 0u && room_id < 0x400u) {
            if (ev_area_id_ == 0xFFFFFFFFu) {
                ev_area_id_ = room_id;
            } else if (room_id != ev_area_id_) {
                ev_area_id_ = room_id;
                call_named_hook("on_area_load", ram, ram_size, {detail::Val::number(static_cast<double>(room_id))});
                char rbuf[24];
                std::snprintf(rbuf, sizeof(rbuf), "ROOM_%03u", room_id);
                dispatch_native_area_load(ram, ram_size, rbuf);
            }
        }
        const std::uint32_t gm = rd32(0x000AF470u);
        if (gm >= 0x80010000u && gm < 0x801FF000u) {
            const std::uint32_t gm_off = gm - 0x80000000u;
            const bool in_b = (rd32(gm_off + 0x36Cu) == 1u);
            if (in_b && !ev_in_battle_) {
                ev_in_battle_ = true;
                ev_battle_char_ = 0xFFu;
                call_named_hook("on_battle_start", ram, ram_size);
                dispatch_native_battle_start(ram, ram_size, ev_area_id_);
            } else if (!in_b && ev_in_battle_) {
                ev_in_battle_ = false;
                ev_battle_char_ = 0xFFu;
                call_named_hook("on_battle_end", ram, ram_size);
            }
            if (in_b) {
                std::uint32_t cid = rd32(0x000B4D5Cu);
                const std::uint32_t scene = rd32(gm_off + 0x32Cu);
                if (scene >= 0x80010000u && scene < 0x801FF000u) {
                    const std::uint32_t actor = rd32((scene - 0x80000000u) + 0xA0u);
                    if (actor >= 0x80010000u && actor < 0x801FF000u) {
                        const std::uint32_t ac = rd8((actor - 0x80000000u) + 0x4BCu);
                        if (ac < 3u) cid = ac;
                    }
                }
                if (cid < 3u && cid != ev_battle_char_) {
                    ev_battle_char_ = cid;
                    call_named_hook("on_turn_begin", ram, ram_size, {detail::Val::number(static_cast<double>(cid))});
                    dispatch_native_turn_begin(ram, ram_size, cid);
                }
            }
            const std::uint32_t lvlup = rd32(gm_off + 0x358u);
            const bool in_lu = (lvlup >= 0x80010000u && lvlup < 0x801FF000u);
            if (in_lu) {
                const std::uint32_t cid = rd32(0x000B4D5Cu);
                if (!ev_lvlup_active_ || (cid < 3u && cid != ev_lvlup_char_)) {
                    ev_lvlup_active_ = true;
                    ev_lvlup_char_ = cid;
                    call_named_hook("on_level_up", ram, ram_size, {detail::Val::number(static_cast<double>(cid < 3u ? cid : 0u))});
                }
            } else {
                ev_lvlup_active_ = false;
                ev_lvlup_char_ = 0xFFu;
            }
        }
    }
}

const char *Engine::hook_name(ScriptHookEvent ev) noexcept {
    switch (ev) {
    case ScriptHookEvent::OnBoot:        return "on_boot";
    case ScriptHookEvent::OnFrame:       return "on_frame";
    case ScriptHookEvent::OnBattleStart: return "on_battle_start";
    case ScriptHookEvent::OnBattleEnd:   return "on_battle_end";
    case ScriptHookEvent::OnTurnBegin:   return "on_turn_begin";
    case ScriptHookEvent::OnRingResult:  return "on_ring_result";
    case ScriptHookEvent::OnAreaLoad:    return "on_area_load";
    }
    return "on_frame";
}

void Engine::run_script_event(ScriptHookEvent ev, std::uint8_t *ram, std::size_t ram_size) noexcept {
    if (scripts_.empty() || !ram || ram_size == 0) return;
    detail::ScriptHostCtx ctx = make_script_ctx(ram, ram_size);
    const char *hname = hook_name(ev);
    for (auto &sc : scripts_) {
        if (!sc || (coop_gameplay_paused_ && !sc->coop_safe)) continue;
        sc->call_hook(hname, ctx);
    }
    note_gameplay_changes();
}

}  // namespace mod_engine
