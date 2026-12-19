// Written by NFG.
#include "coop_session.hpp"
#include "i18n.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace coop {

namespace {

std::string sanitize_campaign(const std::string &in) {
    std::string out;
    for (char c : in) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') {
            out.push_back(c);
            if (out.size() >= 32) break;
        } else if (c == ' ') {
            out.push_back('_');
        }
    }
    return out.empty() ? "nocturne_coop" : out;
}

using nocturne::i18n::tr;
using nocturne::i18n::tr_fmt;

std::string emote_label(EmoteKind e) {
    switch (e) {
    case EmoteKind::Nice:      return tr("coop.emote.nice", "NICE!");
    case EmoteKind::Heal:      return tr("coop.emote.heal", "HEAL UP!");
    case EmoteKind::Combo:     return tr("coop.emote.combo", "CHAIN COMBO!");
    case EmoteKind::PassStick: return tr("coop.emote.pass", "PASS THE STICK!");
    }
    return "PING!";
}

const char *reason_label(AuthorityReason r) {
    switch (r) {
    case AuthorityReason::BattleTurn:  return "BATTLE TURN";
    case AuthorityReason::RelayCombo:  return "RELAY COMBO!";
    case AuthorityReason::PassStick:   return "PASS THE STICK";
    case AuthorityReason::ManualF6:    return "HANDOFF";
    case AuthorityReason::Initial:     return "SESSION START";
    case AuthorityReason::LevelUp:     return "LEVEL UP!";
    case AuthorityReason::FieldReturn: return "EXPLORATION";
    }
    return "TURN";
}

// The same in the player's language, for the banners. The log keeps the English words.
std::string reason_text(AuthorityReason r) {
    switch (r) {
    case AuthorityReason::BattleTurn:  return tr("coop.reason.battle", "BATTLE TURN");
    case AuthorityReason::RelayCombo:  return tr("coop.reason.relay", "RELAY COMBO!");
    case AuthorityReason::PassStick:   return tr("coop.reason.pass", "PASS THE STICK");
    case AuthorityReason::ManualF6:    return tr("coop.reason.handoff", "HANDOFF");
    case AuthorityReason::Initial:     return tr("coop.reason.start", "SESSION START");
    case AuthorityReason::LevelUp:     return tr("coop.reason.level_up", "LEVEL UP!");
    case AuthorityReason::FieldReturn: return tr("coop.reason.field", "EXPLORATION");
    }
    return reason_label(r);
}

const char *koudelka_char_name(std::uint8_t slot) {
    switch (slot) {
    case 0: return "Koudelka";
    case 1: return "Edward";
    case 2: return "James";
    default: return "Party";
    }
}

} // namespace

bool CoopSession::start(const LaunchConfig &cfg, const std::string &game_root_dir, SessionHooks hooks) {
    stop();
    if (!cfg.enabled) return false;

    launch_ = cfg;
    settings_ = cfg.settings;
    hooks_ = std::move(hooks);
    settings_.campaign_name = sanitize_campaign(settings_.campaign_name);

    // Prepare isolated co-op save & state directories (never touch solo saves)
    std::filesystem::path base = game_root_dir.empty() ? std::filesystem::current_path()
                                                       : std::filesystem::path(game_root_dir);
    std::filesystem::path cdir = base / "coop_saves" / settings_.campaign_name;
    std::error_code ec;
    std::filesystem::create_directories(cdir / "states", ec);
    coop_save_dir_ = cdir.string();

    setup_callbacks();

    const std::uint16_t bind_port = cfg.is_host ? (cfg.local_port ? cfg.local_port : kDefaultGamePort) : 0;
    if (!transport_.open(bind_port, cfg.is_host)) {
        if (bind_port == 0 || !transport_.open(0, cfg.is_host)) {
            std::fprintf(stderr, "[coop] failed to open UDP socket on port %u\n", bind_port);
            return false;
        }
        std::fprintf(stderr, "[coop] UDP port %u busy; fell back to ephemeral port %u\n",
                     bind_port, transport_.local_port());
    }

    bool ok = false;
    if (cfg.is_host) {
        ok = transport_.host_room(cfg.player_name, settings_, cfg.relay_addr);
        authority_owner_ = 0;
    } else if (!cfg.room_code.empty() && !cfg.relay_addr.empty()) {
        ok = transport_.join_by_code(cfg.player_name, cfg.room_code, cfg.relay_addr);
        authority_owner_ = 0;
    } else {
        ok = transport_.join_direct(cfg.player_name, cfg.direct_addr);
        authority_owner_ = 0;
    }

    if (!ok) {
        transport_.close();
        return false;
    }

    active_.store(true, std::memory_order_release);
    mod_mismatch_.store(false, std::memory_order_release);
    peer_mod_mismatch_.fill(false);
    mod_mismatch_detail_.clear();
    for (auto &s : remote_telemetry_) s.clear();
    remote_telemetry_ms_.fill(0);
    host_disconnected_.store(false, std::memory_order_release);
    authority_epoch_ = 1;
    active_party_slot_ = 0;
    observer_primed_ = false;
    sync_mismatch_streak_ = 0;
    hash_desync_count_ = 0;
    last_hash_resync_ms_ = 0;
    reset_sync_hashes();
    last_auto_checkpoint_ms_ = 0;
    last_init_resync_ms_ = 0;
    last_lockstep_resync_ms_ = 0;
    prev_authority_buttons_ = 0;
    prev_authority_buttons_valid_ = false;
    kdl_observer_primed_ = false;
    kdl_return_host_on_field_ = false;
    kdl_post_battle_levelup_ = false;
    kdl_phase_ = KdlPhase::Unknown;
    kdl_char_ = 0xFFu;
    kdl_room_id_ = 0u;
    kdl_pending_phase_ = KdlPhase::Unknown;
    kdl_pending_char_ = 0xFFu;
    kdl_pending_frames_ = 0;
    auto_switch_cooldown_ = 0;
    kdl_last_diag_sig_ = 0;
    pending_grant_active_ = false;
    pending_grant_started_ms_ = 0;
    jitter_.reset(0);
    push_banner(cfg.is_host ? tr("coop.banner.hosted", "CO-OP ROOM HOSTED") : tr("coop.banner.connecting", "CONNECTING TO CO-OP..."),
                cfg.is_host ? tr_fmt("coop.banner.campaign", "Campaign: {0}", {settings_.campaign_name}) : tr("coop.banner.syncing", "Syncing with the host..."),
                0xD8B458FFu, 3200);

    // When launched by the Launcher in Relay mode (--coop-code-file), immediately pump the
    // transport for up to 3s so RelayRoomCreated arrives and writes the live room code BEFORE
    // heavy GPU/wgpu/disc initialization begins (prevents PS2 Launcher handoff timeouts).
    if (cfg.is_host && !cfg.code_out_file.empty() && !cfg.relay_addr.empty() && transport_.room_code().empty()) {
        const std::uint64_t deadline = steady_now_ms() + 3000;
        while (transport_.room_code().empty() && steady_now_ms() < deadline) {
            transport_.poll();
            if (!transport_.room_code().empty()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    return true;
}

void CoopSession::stop() {
    wait_compress_idle();
    if (!active_.load(std::memory_order_acquire)) return;
    transport_.close();
    state_baseline_.clear();
    host_disconnected_.store(false, std::memory_order_release);
    active_.store(false, std::memory_order_release);
    mod_mismatch_.store(false, std::memory_order_release);
    peer_mod_mismatch_.fill(false);
    {
        std::lock_guard<std::mutex> lk(chat_mtx_);
        chat_log_.clear();
    }
}

void CoopSession::wait_compress_idle() {
    if (compress_thread_.joinable()) compress_thread_.join();
    compress_busy_.store(false, std::memory_order_release);
    compress_ready_.store(false, std::memory_order_release);
}

void CoopSession::pump_compressed_blob() {
    if (!compress_ready_.load(std::memory_order_acquire)) return;
    if (compress_thread_.joinable()) compress_thread_.join();
    PendingCompressedBlob ready;
    {
        std::lock_guard<std::mutex> lk(compress_mtx_);
        ready = std::move(compress_out_);
    }
    compress_ready_.store(false, std::memory_order_release);
    compress_busy_.store(false, std::memory_order_release);
    if (active_.load(std::memory_order_acquire) && !ready.payload.empty()) {
        log_debug_event("CKPT_TX comp=" + std::to_string(ready.payload.size() / 1024u) +
                        "KB target=" + (ready.target_slot == 0xFF ? "ALL" : ("P" + std::to_string(unsigned(ready.target_slot) + 1u))));
        transport_.send_state_blob(ready.payload, ready.flags, ready.target_slot);
    }
}

bool is_whole_memcard(GameKind game, const std::vector<std::uint8_t> &raw) {
    if (game == GameKind::Koudelka) {
        return raw.size() == 131072u && raw[0] == 'M' && raw[1] == 'C';
    }
    static constexpr char kPs2Magic[] = "Sony PS2 Memory Card Format ";
    constexpr std::size_t kPs2MagicLen = sizeof(kPs2Magic) - 1u;
    return raw.size() == 8650752u && std::memcmp(raw.data(), kPs2Magic, kPs2MagicLen) == 0;
}

std::string CoopSession::coop_memcard_path(const std::string &filename) const {
    if (coop_save_dir_.empty()) return filename;
    return (std::filesystem::path(coop_save_dir_) / filename).string();
}

std::string CoopSession::coop_state_dir() const {
    if (coop_save_dir_.empty()) return "";
    return (std::filesystem::path(coop_save_dir_) / "states").string();
}

void CoopSession::setup_callbacks() {
    TransportCallbacks cb;

    cb.on_room_created = [this](const std::string &code, std::uint32_t) {
        if (!launch_.code_out_file.empty() && !code.empty()) {
            const std::filesystem::path dst(launch_.code_out_file);
            const std::filesystem::path tmp = dst.string() + ".tmp";
            std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
            if (ofs.is_open()) {
                ofs.write(code.data(), static_cast<std::streamsize>(code.size()));
                ofs.flush();
                ofs.close();
                std::error_code ec;
                std::filesystem::rename(tmp, dst, ec);
                if (ec) {
                    std::ofstream direct(dst, std::ios::binary | std::ios::trunc);
                    if (direct.is_open()) {
                        direct.write(code.data(), static_cast<std::streamsize>(code.size()));
                    }
                    std::filesystem::remove(tmp, ec);
                }
            }
        }
        push_banner(tr("coop.banner.ready", "CO-OP ROOM READY"), tr_fmt("coop.banner.code", "Code: {0}", {format_room_code_pretty(code)}), 0xD8B458FFu, 4500);
    };

    cb.on_joined_room = [this](std::uint8_t slot, std::uint32_t) {
        push_banner(tr("coop.banner.connected", "CONNECTED TO CO-OP"),
                    tr_fmt("coop.banner.joined_as", "Joined as P{0}, waiting for the host", {std::to_string(unsigned(slot) + 1u)}), 0x70D898FFu, 3200);
        transport_.send_mod_manifest(local_mod_hash_, local_mod_summary_);
        transport_.send_resync_request(true);
    };

    cb.on_error = [this](const std::string &reason) {
        push_banner(tr("coop.banner.notice", "CO-OP NOTICE"), reason, 0xE05050FFu, 4000);
    };

    cb.on_peer_joined = [this](std::uint8_t slot, const PeerInfo &peer) {
        push_banner(tr("coop.banner.partner_joined", "PARTNER JOINED"), peer.name + " (P" + std::to_string(unsigned(slot) + 1u) + ")", 0x70D898FFu, 3000);
        transport_.send_mod_manifest(local_mod_hash_, local_mod_summary_);
        // Send initial full keyframe so the new peer immediately matches our frame.
        // In 2P sessions, broadcast (0xFF) so Host & Guest lock onto the exact same delta baseline.
        // In 3-4P sessions, invalidate the shared baseline so the next broadcast re-locks ALL peers together.
        if (has_authority()) {
            if (connected_peers() <= 2) {
                broadcast_checkpoint(false, 0xFFu, true);
            } else {
                state_baseline_.clear();
                broadcast_checkpoint(false, slot, true);
            }
        }
    };

    cb.on_peer_left = [this](std::uint8_t slot) {
        if (slot < kMaxPlayers) {
            remote_telemetry_[slot].clear();
            remote_telemetry_ms_[slot] = 0;
            peer_mod_mismatch_[slot] = false;
            bool any_mismatch = false;
            for (int i = 0; i < kMaxPlayers; ++i) {
                if (peer_mod_mismatch_[i]) { any_mismatch = true; break; }
            }
            mod_mismatch_.store(any_mismatch, std::memory_order_release);
            if (!any_mismatch) mod_mismatch_detail_.clear();
        }
        if (!is_host() && slot == 0) {
            // The Host ended the co-op session (Leave packet or heartbeat timeout)
            host_disconnected_.store(true, std::memory_order_release);
            push_banner(tr("coop.banner.host_ended", "HOST ENDED THE SESSION"), tr("coop.banner.to_launcher", "Returning to the Launcher..."), 0xE05050FFu, 4000);
            return;
        }
        push_banner(tr("coop.banner.partner_left", "PARTNER DISCONNECTED"), tr_fmt("coop.banner.left", "{0} left the session", {"P" + std::to_string(unsigned(slot) + 1u)}), 0xE07050FFu, 3000);
        if (pending_grant_active_ && pending_grant_target_ == slot) {
            pending_grant_active_ = false;
        }
        // If the disconnected peer held authority, reclaim to host (P1) immediately
        if (authority_owner_ == slot && is_host()) {
            grant_authority_to(0, active_party_slot_, AuthorityReason::PassStick);
        }
    };

    cb.on_lobby_config = [this](const LobbySettings &cfg) {
        const bool local_hud = settings_.show_hud;
        settings_ = cfg;
        settings_.show_hud = local_hud;
    };

    cb.on_input_frame = [this](std::uint8_t sender, const PadSample &sample, std::uint16_t epoch) {
        if (sender != authority_owner_ || epoch < authority_epoch_) return;
        last_remote_input_ms_ = steady_now_ms();
        jitter_.push(sample);
    };

    cb.on_authority_grant = [this](std::uint8_t new_owner, std::uint8_t party_slot,
                                   AuthorityReason reason, std::uint16_t epoch) {
        if (new_owner >= kMaxPlayers || party_slot >= 4u) return;
        if (epoch < authority_epoch_) return;
        pending_grant_active_ = false;
        authority_epoch_ = epoch;
        authority_owner_ = new_owner;
        active_party_slot_ = party_slot;
        last_remote_input_ms_ = steady_now_ms();
        lockstep_wait_start_ms_ = 0;
        last_lockstep_resync_ms_ = last_remote_input_ms_;
        reset_sync_hashes();
        jitter_.reset(0);
        auto_switch_cooldown_ = 30;
        kdl_pending_frames_ = 0;

        if (settings_.game == GameKind::Koudelka) {
            if (reason == AuthorityReason::BattleTurn) {
                kdl_observer_primed_ = true;
                kdl_phase_ = KdlPhase::Battle;
                kdl_char_ = party_slot;
                kdl_return_host_on_field_ = true;
                kdl_post_battle_levelup_ = false;
                kdl_synced_this_battle_ = true;
            } else if (reason == AuthorityReason::LevelUp) {
                kdl_observer_primed_ = true;
                kdl_phase_ = KdlPhase::LevelUp;
                kdl_char_ = party_slot;
                kdl_return_host_on_field_ = true;
                kdl_post_battle_levelup_ = true;
                kdl_synced_this_battle_ = true;
            } else if (reason == AuthorityReason::FieldReturn) {
                kdl_observer_primed_ = true;
                kdl_phase_ = KdlPhase::Field;
                // Adopt live 0x800B4D5C (may still hold last battle actor until next battle starts)
                const std::uint32_t live_c = hooks_.read_ram_u32 ? hooks_.read_ram_u32(0x0B4D5Cu) : 0u;
                kdl_char_ = (live_c < 3u) ? static_cast<std::uint8_t>(live_c) : party_slot;
                kdl_return_host_on_field_ = false;
                kdl_post_battle_levelup_ = false;
                kdl_synced_this_battle_ = false;
                kdl_leveled_mask_ = 0u;
            } else if (reason == AuthorityReason::ManualF6 || reason == AuthorityReason::PassStick) {
                // Adopt live 0x800B4D5C and clear stale battle-sync flags so manual F6 / Pass-the-Stick
                // on the overworld is never immediately bounced back to the previous battle actor.
                kdl_observer_primed_ = true;
                const std::uint32_t live_c = hooks_.read_ram_u32 ? hooks_.read_ram_u32(0x0B4D5Cu) : 0u;
                kdl_char_ = (live_c < 3u) ? static_cast<std::uint8_t>(live_c) : party_slot;
                kdl_return_host_on_field_ = false;
                kdl_post_battle_levelup_ = false;
                kdl_synced_this_battle_ = false;
            }
        }

        const bool is_local = (new_owner == transport_.local_slot());
        if (settings_.game == GameKind::Koudelka) {
            const std::string cname = koudelka_char_name(party_slot);
            if (reason == AuthorityReason::LevelUp) {
                if (is_local) {
                    push_banner(tr_fmt("coop.banner.level_up", "LEVEL UP: {0}!", {cname}), tr("coop.banner.bonus", "Hand out the Bonus Points"), 0xFFE060FFu, 3200);
                } else {
                    push_banner(tr_fmt("coop.banner.their_level_up", "{0}: LEVEL UP ({1})", {authority_owner_name(), cname}), tr("coop.banner.bonus", "Hand out the Bonus Points"), 0x8AA8E0FFu, 2400);
                }
            } else if (reason == AuthorityReason::FieldReturn) {
                if (is_local) {
                    push_banner(tr("coop.banner.field", "FIELD EXPLORATION"), tr("coop.banner.host_controls", "The host has control again"), 0x70D898FFu, 2200);
                } else {
                    push_banner(tr("coop.banner.field", "FIELD EXPLORATION"), tr_fmt("coop.banner.controls", "{0} has control", {authority_owner_name()}), 0x8AA8E0FFu, 2000);
                }
            } else if (reason == AuthorityReason::BattleTurn) {
                if (is_local) {
                    push_banner(tr_fmt("coop.banner.your_turn_name", "YOUR TURN: {0}", {cname}), tr("coop.reason.battle", "BATTLE TURN"), 0xF0C850FFu, 2600);
                } else {
                    push_banner(tr_fmt("coop.banner.their_turn_name", "{0}'S TURN: {1}", {authority_owner_name(), cname}), tr("coop.reason.battle", "BATTLE TURN"), 0x8AA8E0FFu, 2000);
                }
            } else if (is_local) {
                push_banner(tr("coop.banner.your_turn", "YOUR TURN!"), reason_text(reason), 0xF0C850FFu, 2600);
            } else {
                push_banner(tr_fmt("coop.banner.their_turn", "{0}'S TURN", {authority_owner_name()}), reason_text(reason), 0x8AA8E0FFu, 2000);
            }
        } else if (is_local) {
            push_banner(tr("coop.banner.ring_ready", "YOUR TURN: RING READY!"),
                        reason_text(reason) + "  (" + tr_fmt("coop.banner.slot", "Slot {0}", {std::to_string(unsigned(party_slot) + 1u)}) + ")",
                        0xF0C850FFu, 2800);
        } else {
            push_banner(tr_fmt("coop.banner.their_turn", "{0}'S TURN", {authority_owner_name()}),
                        reason_text(reason), 0x8AA8E0FFu, 2000);
        }
    };

    cb.on_authority_request = [this](std::uint8_t requester, std::uint8_t desired_owner, AuthorityReason reason) {
        if (!has_authority()) return;
        const std::uint8_t target = (desired_owner < kMaxPlayers) ? desired_owner : requester;
        grant_authority_to(target, active_party_slot_, reason);
    };

    cb.on_state_blob = [this](std::uint8_t sender, std::uint32_t, const std::vector<std::uint8_t> &blob, std::uint8_t flags) {
        if (sender == transport_.local_slot() || !hooks_.load_state_mem) return;
        const bool is_quickload = (flags & 0x02u) != 0;
        // Hard safety guard: never let a late/in-flight checkpoint roll back the active controller owner!
        if (has_authority() && !is_quickload) return;
        std::vector<std::uint8_t> full;
        const std::vector<std::uint8_t> empty_base;
        const bool is_delta = (flags & 0x01u) != 0;
        if (!decompress_delta(blob, is_delta ? state_baseline_ : empty_base, full)) {
            // Baseline mismatch: request a full keyframe from authority
            request_resync(true);
            return;
        }
        const std::uint64_t t0 = steady_now_ms();
        if (hooks_.load_state_mem(full.data(), full.size())) {
            const std::uint64_t load_ms = steady_now_ms() - t0;
            last_ckpt_load_ms_ = static_cast<std::uint32_t>(load_ms);
            const bool is_targeted = (flags & 0x08u) != 0;
            if (!is_targeted || state_baseline_.empty()) {
                state_baseline_ = std::move(full);
            }
            ++checkpoints_recv_;
            log_debug_event("CKPT_RX bytes=" + std::to_string(blob.size()) +
                            " load=" + std::to_string(load_ms) + "ms delta=" +
                            (is_delta ? "1" : "0"));
            sync_mismatch_streak_ = 0;
            reset_sync_hashes();
            last_ckpt_rx_frame_ = last_frame_;
            last_auto_checkpoint_ms_ = steady_now_ms();
            just_loaded_checkpoint_ = true;
            // On Koudelka (exact frame-locked pop_exact), preserve buffered InputFrames that arrived
            // while this checkpoint was in flight so the spectator can replay F_ckpt..live bit-exact!
            // Only wipe jitter_ on PS2 (monotonic pop_next) or quick-loads jumping to a different timeline.
            if (is_quickload || settings_.game != GameKind::Koudelka) {
                jitter_.reset(0);
            }
            if (is_quickload) {
                push_banner(tr("coop.banner.quickload", "QUICK LOAD SYNCED"), tr("coop.banner.quickload_sub", "Loaded your partner's quick save"), 0x80C8F0FFu, 2200);
            } else if ((flags & 0x04u) == 0) {
                push_banner(tr("coop.banner.synced", "CO-OP SYNCED"), tr("coop.banner.synced_sub", "Your game matches the host"), 0x70D898FFu, 2000);
            }
        }
    };

    cb.on_sync_hash = [this](std::uint8_t sender, std::uint32_t frame, std::uint64_t remote_hash) {
        // Exact frame-matched desync detection (Koudelka PS1 exact frame-N lockstep):
        // compares remote_hash(frame) ONLY against the spectator's own hash captured at that
        // EXACT same frame N (never against a frame-skewed live RAM snapshot) -> 0 false positives.
        if (settings_.game != GameKind::Koudelka) return;
        if (has_authority() || sender != authority_owner_) return;
        if (state_baseline_.empty() || transport_.state_transfer_active()) return;
        record_remote_sync_hash(frame, remote_hash);
    };

    cb.on_resync_request = [this](std::uint8_t sender, bool force_full) {
        if (!has_authority() || compress_busy_.load(std::memory_order_acquire) || transport_.state_transfer_active()) return;
        // In 2-player sessions, broadcast (0xFF) so Host and Guest update state_baseline_ identically
        // and all future battle handoffs / resyncs stay tiny ~100-180 KB deltas instead of 1.7 MB full blasts.
        // In 3-4P sessions, send a targeted keyframe (flag 0x08) so other peers' shared baseline is preserved.
        const std::uint8_t dest = (connected_peers() <= 2) ? 0xFFu : sender;
        broadcast_checkpoint(false, dest, force_full, !force_full);
    };

    cb.on_memcard_mirror = [this](std::uint8_t sender, const std::vector<std::uint8_t> &compressed_mc) {
        if (sender == transport_.local_slot() || !settings_.mirror_memcard || memcard_path_.empty()) return;
        std::vector<std::uint8_t> raw;
        if (!decompress_delta(compressed_mc, {}, raw)) return;
        if (!is_whole_memcard(settings_.game, raw)) {
            log_debug_event("MC_MIRROR_REJECT bytes=" + std::to_string(raw.size()));
            return;
        }
        const std::filesystem::path dst(memcard_path_);
        const std::filesystem::path tmp = dst.string() + ".tmp";
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (ofs.is_open()) {
            ofs.write(reinterpret_cast<const char *>(raw.data()), static_cast<std::streamsize>(raw.size()));
            ofs.flush();
            const bool write_ok = ofs.good();
            ofs.close();
            if (write_ok) {
                bool replaced = false;
#ifdef _WIN32
                replaced = MoveFileExW(tmp.wstring().c_str(), dst.wstring().c_str(),
                                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
                std::error_code ec;
                std::filesystem::rename(tmp, dst, ec);
                replaced = !ec;
#endif
                if (replaced) {
                    push_banner(tr("coop.banner.mirrored", "CO-OP SAVE COPIED"), tr("coop.banner.mirrored_sub", "The co-op memory card is also saved on this PC"), 0x70D898FFu, 2400);
                    if (hooks_.on_memcard_mirrored) hooks_.on_memcard_mirrored(memcard_path_);
                }
            }
        }
    };

    cb.on_ring_callout = [this](std::uint8_t sender, RingOutcome outcome, std::uint8_t combo_count,
                                const std::string &char_name) {
        const std::string who = (sender < kMaxPlayers && !transport_.peers()[sender].name.empty())
                                    ? transport_.peers()[sender].name
                                    : ("P" + std::to_string(unsigned(sender) + 1u));
        std::string title;
        std::uint32_t col = 0xD8B458FFu;
        switch (outcome) {
        case RingOutcome::Perfect:    title = who + ": " + tr("launcher.dojo.perfect", "PERFECT STRIKE!"); col = 0xFFE060FFu; break;
        case RingOutcome::Strike:     title = who + ": " + tr("launcher.duel.strike", "STRIKE!");         col = 0x70E098FFu; break;
        case RingOutcome::Miss:       title = who + ": " + tr("launcher.dojo.miss", "RING MISS");      col = 0xE05858FFu; break;
        case RingOutcome::RelayCombo: title = who + ": " + tr_fmt("coop.banner.relay_x", "RELAY COMBO x{0}!", {std::to_string(combo_count)}); col = 0xFF9840FFu; break;
        case RingOutcome::Hit:        title = who + ": " + tr("coop.banner.ring_hit", "RING HIT!");       col = 0xB8D0F0FFu; break;
        }
        push_banner(title, char_name.empty() ? tr("coop.banner.ring", "Judgment Ring") : char_name, col, 2200);
    };

    cb.on_trophy_share = [this](std::uint8_t sender, const std::string &tid, const std::string &tname) {
        if (!settings_.share_trophies) return;
        const std::string who = (sender < kMaxPlayers && !transport_.peers()[sender].name.empty())
                                    ? transport_.peers()[sender].name
                                    : ("P" + std::to_string(unsigned(sender) + 1u));
        push_banner(tr("coop.banner.trophy", "SHARED TROPHY UNLOCKED"), tname + " (" + who + ")", 0xF0C850FFu, 3600);
        if (hooks_.on_shared_trophy) hooks_.on_shared_trophy(tid, tname);
    };

    cb.on_emote_ping = [this](std::uint8_t sender, EmoteKind emote) {
        if (!settings_.allow_pings) return;
        const std::string who = (sender < kMaxPlayers && !transport_.peers()[sender].name.empty())
                                    ? transport_.peers()[sender].name
                                    : ("P" + std::to_string(unsigned(sender) + 1u));
        push_banner(who + ": " + emote_label(emote), tr("coop.banner.ping", "Message from your partner"), 0x98C8FFFFu, 2000);
    };

    cb.on_chat_message = [this](std::uint8_t sender, const std::string &sender_name, const std::string &text) {
        if (text.empty()) return;
        ChatLine line;
        line.sender_slot = sender;
        line.sender_name = sender_name.empty() ? ("P" + std::to_string(unsigned(sender) + 1u)) : sender_name;
        line.text = text;
        line.received_ms = steady_now_ms();
        std::lock_guard<std::mutex> lk(chat_mtx_);
        chat_log_.push_back(std::move(line));
        while (chat_log_.size() > 32u) chat_log_.pop_front();
    };

    cb.on_mod_manifest = [this](std::uint8_t sender, std::uint64_t remote_hash, const std::string &remote_summary) {
        const bool mismatch = (remote_hash != local_mod_hash_);
        if (sender < kMaxPlayers) peer_mod_mismatch_[sender] = mismatch;
        bool any_mismatch = mismatch;
        for (int i = 0; i < kMaxPlayers; ++i) {
            if (peer_mod_mismatch_[i]) { any_mismatch = true; break; }
        }
        const bool was_mismatch = mod_mismatch_.load(std::memory_order_acquire);
        if (mismatch) {
            mod_mismatch_.store(true, std::memory_order_release);
            const std::string who = (sender < kMaxPlayers && !transport_.peers()[sender].name.empty())
                                        ? transport_.peers()[sender].name
                                        : ("P" + std::to_string(unsigned(sender) + 1u));
            mod_mismatch_detail_ = "Local: " + local_mod_summary_ + " | " + who + ": " +
                                   (remote_summary.empty() ? std::string("-") : remote_summary);
            push_banner(tr("coop.banner.mods_differ", "DIFFERENT MODS: GAMEPLAY MODS PAUSED"),
                        tr("coop.banner.mods_differ_sub", "Mods marked Co-op Safe stay on") + " (" + mod_mismatch_detail_ + ")",
                        0xE8A848FFu, 5200);
            log_debug_event("MOD_MISMATCH " + mod_mismatch_detail_);
        } else if (!any_mismatch && was_mismatch) {
            mod_mismatch_.store(false, std::memory_order_release);
            mod_mismatch_detail_.clear();
            push_banner(tr("coop.banner.mods_match", "MODS MATCH"), tr("coop.banner.mods_match_sub", "Gameplay mods are on again"), 0x70D898FFu, 2600);
        }
    };

    cb.on_peer_telemetry = [this](std::uint8_t sender, const std::string &snapshot) {
        if (!is_host() || sender >= kMaxPlayers || sender == local_slot()) return;
        remote_telemetry_[sender] = snapshot;
        remote_telemetry_ms_[sender] = steady_now_ms();
    };

    transport_.set_callbacks(std::move(cb));
}

void CoopSession::poll_network() {
    if (!active_) return;
    pump_compressed_blob();
    transport_.poll();
}

bool CoopSession::tick_frame(std::uint32_t frame, const PadSample &local_pad, PadSample &effective_pad) {
    hold_frame_ = false;
    if (!active_) {
        effective_pad = local_pad;
        return false;
    }

    const std::uint64_t tick_now = steady_now_ms();
    if (last_tick_wall_ms_ != 0 && tick_now >= last_tick_wall_ms_) {
        const std::uint32_t dt_ms = static_cast<std::uint32_t>(tick_now - last_tick_wall_ms_);
        if (dt_ms > max_frame_ms_) max_frame_ms_ = dt_ms;
        if (dt_ms >= 28u && dt_ms < 5000u) {
            ++hitch_count_;
            log_debug_event("HITCH dt=" + std::to_string(dt_ms) + "ms owner=P" +
                            std::to_string(unsigned(authority_owner_) + 1u) +
                            " jb=" + std::to_string(jitter_.buffered_count()));
        }
    }
    last_tick_wall_ms_ = tick_now;
    last_frame_ = frame;
    pump_compressed_blob();
    transport_.poll();

    // If transport_.poll() just loaded a checkpoint, sys.frame_count was rewound to F_ckpt while
    // our parameter `frame` still holds the pre-load frame number. Hold this tick so the caller
    // re-enters tick_frame() on the next iteration with the exact restored sys.frame_count!
    if (just_loaded_checkpoint_) {
        just_loaded_checkpoint_ = false;
        hold_frame_ = true;
        const bool active_low = (settings_.game == GameKind::Koudelka);
        effective_pad = PadSample{};
        effective_pad.buttons = active_low ? 0xFFFFu : 0x0000u;
        effective_pad.frame = frame;
        return true;
    }

    // Complete an ordered authority handoff the instant all peers have ACKed the pre-handoff checkpoint
    if (pending_grant_active_) {
        const std::uint64_t elapsed = steady_now_ms() - pending_grant_started_ms_;
        if ((!compress_busy_.load(std::memory_order_acquire) && !transport_.state_transfer_active()) || elapsed >= 6000) {
            const std::uint8_t tgt = pending_grant_target_;
            const std::uint8_t pty = pending_grant_party_;
            const AuthorityReason rsn = pending_grant_reason_;
            pending_grant_active_ = false;
            commit_authority_grant(tgt, pty, rsn);
        } else {
            // Hold emulation at the exact captured snapshot frame while the pre-handoff checkpoint
            // finishes ACKing so both Host and Guest resume from the EXACT same sys.frame_count!
            hold_frame_ = true;
            const bool active_low = (settings_.game == GameKind::Koudelka);
            effective_pad = PadSample{};
            effective_pad.buttons = active_low ? 0xFFFFu : 0x0000u;
            effective_pad.frame = frame;
            return true;
        }
    }

    if (settings_.game == GameKind::Koudelka) {
        observe_koudelka_levels();
    }

    if (has_authority()) {
        // Zero-lag local authority: execute immediately on local machine and stream to peers
        effective_pad = local_pad;
        effective_pad.frame = frame;
        transport_.send_input_frame(effective_pad, authority_epoch_);

        // Koudelka exact-frame SyncHash beacon (every 30 frames = 0.5s, 12 bytes)
        if (settings_.game == GameKind::Koudelka && hooks_.compute_ram_hash &&
            connected_peers() > 1 && !transport_.state_transfer_active() &&
            (frame % kSyncHashInterval) == 0u && frame != last_sent_hash_frame_) {
            last_sent_hash_frame_ = frame;
            transport_.send_sync_hash(frame, hooks_.compute_ram_hash());
        }

        // Observe SH2/SH3 Judgment Ring & Combo RAM or Koudelka Battle/Level-Up RAM
        observe_battle_ram();
        write_live_telemetry_if_due();
        return true;
    }

    write_live_telemetry_if_due();

    // Spectator: if we're connected to the host but haven't received the initial keyframe yet,
    // politely re-request it every 4s until loaded in (never triggers once loaded in).
    if (state_baseline_.empty() && connected_peers() > 1 && !transport_.state_transfer_active()) {
        const std::uint64_t now = steady_now_ms();
        if (last_init_resync_ms_ == 0) {
            last_init_resync_ms_ = now;
        } else if (now - last_init_resync_ms_ >= 4000) {
            last_init_resync_ms_ = now;
            request_resync(true);
        }
    }

    // Split-brain self-heal: if Host handed off authority to a peer but hasn't received a single
    // InputFrame from them for >=2.5s (e.g. AuthorityGrant was dropped during congestion),
    // re-broadcast the current AuthorityGrant every 2s until their input stream resumes.
    if (is_host() && authority_owner_ != 0 && connected_peers() > 1 && !transport_.state_transfer_active()) {
        const std::uint64_t now = steady_now_ms();
        if (last_remote_input_ms_ != 0 && now - last_remote_input_ms_ >= 2500 &&
            now - last_authority_nudge_ms_ >= 2000) {
            last_authority_nudge_ms_ = now;
            transport_.send_authority_grant(authority_owner_, active_party_slot_,
                                            AuthorityReason::PassStick, authority_epoch_);
            log_debug_event("AUTHORITY_NUDGE -> P" + std::to_string(unsigned(authority_owner_) + 1u) +
                            " ep=" + std::to_string(authority_epoch_));
        }
    }

    // Spectator playout:
    //  - Koudelka (PS1): Exact frame-locked playout (`pop_exact(frame)`) once initial keyframe is loaded,
    //    so every single RNG tick, crit, miss, and damage number matches 100% bit-for-bit on both PCs!
    //    If `frame` hasn't arrived yet, hold emulation for up to 400ms (never deadlocks if peer drops).
    //  - PS2 Shadow Hearts: Monotonic 3-frame jitter-buffered playout (`pop_next`).
    const bool active_low = (settings_.game == GameKind::Koudelka);
    const bool hold_on_stall = (settings_.game != GameKind::Koudelka);
    if (settings_.game == GameKind::Koudelka && !state_baseline_.empty() && connected_peers() > 1) {
        if (jitter_.pop_exact(frame, effective_pad)) {
            lockstep_wait_start_ms_ = 0;
            if (hooks_.compute_ram_hash && (frame % kSyncHashInterval) == 0u) {
                record_local_sync_hash(frame, hooks_.compute_ram_hash());
            }
            return true;
        }
        const std::uint64_t now = steady_now_ms();
        if (lockstep_wait_start_ms_ == 0) lockstep_wait_start_ms_ = now;
        if (now - lockstep_wait_start_ms_ < 1200u) {
            hold_frame_ = true;
            effective_pad = PadSample{};
            effective_pad.buttons = 0xFFFFu;
            effective_pad.frame = frame;
            return true;
        }
        // Safety fallback after 400ms wait: we just broke exact lockstep (likely UDP burst loss),
        // so request a fast delta resync from authority (rate-limited to every 3s) and fall back
        // to monotonic pop_next so UI/audio never freezes.
        if (now - last_lockstep_resync_ms_ >= 3000u && !transport_.state_transfer_active()) {
            last_lockstep_resync_ms_ = now;
            log_debug_event("LOCKSTEP_MISS f=" + std::to_string(frame) + " -> auto_resync");
            request_resync(false);
        }
        if (jitter_.pop_next(effective_pad, true, false, 1)) {
            lockstep_wait_start_ms_ = 0;
            return true;
        }
        effective_pad = PadSample{};
        effective_pad.buttons = 0xFFFFu;
        effective_pad.frame = frame;
        return true;
    }
    if (!jitter_.pop_next(effective_pad, active_low, hold_on_stall, /*min_start_buffer=*/3)) {
        effective_pad = PadSample{};
        // PS1 (Koudelka) uses active-low buttons (0xFFFF = released); PS2 uses active-high (0x0000 = released)
        effective_pad.buttons = active_low ? 0xFFFFu : 0x0000u;
        effective_pad.frame = frame;
    }
    return true;
}

void CoopSession::observe_battle_ram() {
    if (!hooks_.read_ram_u32 || !has_authority()) return;

    if (settings_.game == GameKind::Koudelka) {
        observe_koudelka_ram();
        return;
    }

    std::uint32_t addr_att = 0, addr_hit = 0, addr_perf = 0, addr_miss = 0, addr_combo = 0;
    if (settings_.game == GameKind::SH2) {
        addr_att = 0x002634F8u;
        addr_hit = 0x002634FCu;
        addr_combo = 0x00263500u;
        addr_perf = 0x00263504u;
        addr_miss = 0x00263508u;
    } else if (settings_.game == GameKind::SH3) {
        addr_att = 0x00338274u;
        addr_hit = 0x00338278u;
        addr_perf = 0x0033827Cu;
        addr_miss = 0x00338284u;
        addr_combo = 0x00338294u;
    } else {
        return;
    }

    const std::uint32_t att = hooks_.read_ram_u32(addr_att);
    const std::uint32_t hit = hooks_.read_ram_u32(addr_hit);
    const std::uint32_t perf = hooks_.read_ram_u32(addr_perf);
    const std::uint32_t miss = hooks_.read_ram_u32(addr_miss);
    const std::uint32_t combo = hooks_.read_ram_u32(addr_combo);

    if (!observer_primed_) {
        prev_ring_attempts_ = att;
        prev_ring_hits_ = hit;
        prev_ring_perfects_ = perf;
        prev_ring_misses_ = miss;
        prev_combo_hits_ = combo;
        observer_primed_ = true;
        return;
    }

    // Sanity bound against uninitialized RAM or title-screen resets
    const auto delta_ok = [](std::uint32_t cur, std::uint32_t prev) {
        return cur > prev && (cur - prev) <= 8u;
    };

    const bool is_relay_combo = settings_.relay_combos && delta_ok(combo, prev_combo_hits_) && combo >= 2;
    if (is_relay_combo && (delta_ok(perf, prev_ring_perfects_) || delta_ok(hit, prev_ring_hits_))) {
        transport_.send_ring_callout(RingOutcome::RelayCombo, static_cast<std::uint8_t>(std::min<std::uint32_t>(combo, 99u)), "");
        // Relay Combo baton pass to the next party slot owner!
        const std::uint8_t next_party = static_cast<std::uint8_t>((active_party_slot_ + 1u) % 4u);
        const std::uint8_t next_owner = settings_.slot_owner[next_party];
        if (next_owner < kMaxPlayers && next_owner != authority_owner_ && transport_.peers()[next_owner].connected) {
            grant_authority_to(next_owner, next_party, AuthorityReason::RelayCombo);
        }
    } else if (delta_ok(perf, prev_ring_perfects_)) {
        transport_.send_ring_callout(RingOutcome::Perfect, static_cast<std::uint8_t>(std::min<std::uint32_t>(combo, 99u)), "");
    } else if (delta_ok(miss, prev_ring_misses_)) {
        transport_.send_ring_callout(RingOutcome::Miss, 0, "");
    } else if (delta_ok(hit, prev_ring_hits_) && delta_ok(att, prev_ring_attempts_)) {
        transport_.send_ring_callout(RingOutcome::Strike, 1, "");
    }

    prev_ring_attempts_ = att;
    prev_ring_hits_ = hit;
    prev_ring_perfects_ = perf;
    prev_ring_misses_ = miss;
    prev_combo_hits_ = combo;
}

void CoopSession::observe_koudelka_levels() {
    if (!hooks_.read_ram_u32) return;
    if (hooks_.read_ram_u32(0x01705Cu) != 0x64756F4Bu) {
        kdl_levels_primed_ = false;
        kdl_char_level_ = {0u, 0u, 0u};
        kdl_char_stat_sum_ = {0u, 0u, 0u};
        kdl_leveled_mask_ = 0u;
        kdl_active_lvlup_char_ = 0xFFu;
        kdl_lvlup_screen_open_ = false;
        return;
    }

    // Fixed global party root pointer at 0x800B4100 -> actor structs at [root-0x54, -0x50, -0x4C]
    // Each party actor stores canonical char_id (0..2) at +0x4BC, level (1..99) at +0x2D8,
    // and 8 base attributes (STR..LUC) at +0x424..+0x42B.
    const std::uint32_t root = hooks_.read_ram_u32(0x0B4100u);
    if (root < 0x80010100u || root >= 0x801FF000u) return;
    const std::uint32_t root_off = root - 0x80000000u;

    const auto read_stat_sum = [&](std::uint32_t aoff) -> std::uint32_t {
        const std::uint32_t w0 = hooks_.read_ram_u32(aoff + 0x424u);
        const std::uint32_t w1 = hooks_.read_ram_u32(aoff + 0x428u);
        return (w0 & 0xFFu) + ((w0 >> 8) & 0xFFu) + ((w0 >> 16) & 0xFFu) + ((w0 >> 24) & 0xFFu) +
               (w1 & 0xFFu) + ((w1 >> 8) & 0xFFu) + ((w1 >> 16) & 0xFFu) + ((w1 >> 24) & 0xFFu);
    };

    static constexpr std::uint32_t kPtrOffsets[3] = {0x54u, 0x50u, 0x4Cu};
    bool any_valid = false;
    std::array<std::uint32_t, 3> cur_stat_sum{0u, 0u, 0u};
    for (int i = 0; i < 3; ++i) {
        const std::uint32_t actor = hooks_.read_ram_u32(root_off - kPtrOffsets[i]);
        if (actor < 0x80010000u || actor >= 0x801FE000u) continue;
        const std::uint32_t aoff = actor - 0x80000000u;
        const std::uint32_t cid = hooks_.read_ram_u32(aoff + 0x4BCu) & 0xFFu;
        if (cid != static_cast<std::uint32_t>(i)) continue;
        const std::uint32_t lv = hooks_.read_ram_u32(aoff + 0x2D8u);
        if (lv == 0u || lv > 99u) continue;

        any_valid = true;
        cur_stat_sum[i] = read_stat_sum(aoff);
        if (!kdl_levels_primed_ || kdl_char_level_[i] == 0u) {
            kdl_char_level_[i] = lv;
            kdl_char_stat_sum_[i] = cur_stat_sum[i];
        } else if (lv > kdl_char_level_[i]) {
            if (lv - kdl_char_level_[i] <= 10u) {
                kdl_leveled_mask_ |= static_cast<std::uint8_t>(1u << i);
                kdl_char_stat_sum_[i] = cur_stat_sum[i];
            }
            kdl_char_level_[i] = lv;
        } else if (lv < kdl_char_level_[i]) {
            // Save-state load / rollback: reset baseline cleanly
            kdl_char_level_[i] = lv;
            kdl_char_stat_sum_[i] = cur_stat_sum[i];
            kdl_leveled_mask_ = 0u;
            kdl_active_lvlup_char_ = 0xFFu;
            kdl_lvlup_screen_open_ = false;
        }
    }
    if (any_valid && kdl_char_level_[0] >= 1u) {
        kdl_levels_primed_ = true;
    }

    // Track LevelUpBonusScreen open->close transitions on BOTH Host and Guest so that in
    // multi-character level-ups (e.g. Koudelka then Edward), confirming char 0 clears its bit
    // and immediately advances control to the next character in kdl_leveled_mask_.
    const std::uint32_t gm = hooks_.read_ram_u32(0x0AF470u);
    if (gm >= 0x80010000u && gm < 0x801FF000u) {
        const std::uint32_t lvlup_ptr = hooks_.read_ram_u32((gm - 0x80000000u) + 0x358u);
        const bool screen_open = (lvlup_ptr >= 0x80010000u && lvlup_ptr < 0x801FF000u);
        if (screen_open) {
            if (!kdl_lvlup_screen_open_ && kdl_leveled_mask_ != 0u) {
                for (std::uint8_t c = 0; c < 3u; ++c) {
                    if (kdl_leveled_mask_ & (1u << c)) {
                        kdl_active_lvlup_char_ = c;
                        break;
                    }
                }
            }
            kdl_lvlup_screen_open_ = true;
        } else if (kdl_lvlup_screen_open_) {
            kdl_lvlup_screen_open_ = false;
            if (kdl_active_lvlup_char_ < 3u) {
                const std::uint8_t c = kdl_active_lvlup_char_;
                kdl_leveled_mask_ &= static_cast<std::uint8_t>(~(1u << c));
                kdl_char_stat_sum_[c] = cur_stat_sum[c];
                kdl_active_lvlup_char_ = 0xFFu;
            }
        }
    }
}

void CoopSession::observe_koudelka_ram() {
    if (!hooks_.read_ram_u32 || !has_authority()) return;

    // Verify Koudelka (SLUS_010.51..54) main PS1 EXE signature at 0x8001705C ("Koud")
    if (hooks_.read_ram_u32(0x01705Cu) != 0x64756F4Bu) {
        kdl_observer_primed_ = false;
        kdl_pending_frames_ = 0;
        return;
    }

    // Global GameManager pointer at 0x800AF470
    const std::uint32_t gm = hooks_.read_ram_u32(0x0AF470u);
    if (gm < 0x80010000u || gm >= 0x801FF000u) return;
    const std::uint32_t gm_off = gm - 0x80000000u;

    const auto is_ps1_ptr = [](std::uint32_t p) {
        return p >= 0x80010000u && p < 0x801FF000u;
    };

    if (!settings_.auto_battle_turn) return;
    if (pending_grant_active_) return;
    if (auto_switch_cooldown_ > 0) {
        --auto_switch_cooldown_;
        return;
    }

    // Canonical Koudelka SLUS_010.51..54 state markers verified from MIPS disassembly:
    //  - *(gm + 0x358): LevelUpBonusScreen* (non-null ONLY while Level-Up Bonus Points screen is open)
    //  - *(gm + 0x36C): canonical is_in_battle flag (1 = Battle set by 0x800CECC4, 0 = Field set by 0x8007CA0C)
    //  - *(gm + 0x378): scene mode (1 = Menu/Level-Up overlay, 2 = Field/Battle)
    //  - *(gm + 0x32C): active scene object; in Battle, *(scene + 0xA0) is the active turn actor pointer
    //                   whose byte at +0x4BC is char_id (0=Koudelka, 1=Edward, 2=James, >=3=Enemy)
    //  - 0x800B6DF0: active overlay ID (4 = Menu/Level-Up, 5 = Field/Battle)
    //  - 0x800D5DAC: sub-overlay marker (9 = Battle EFFECT.BIN, 10 = Field)
    //  - 0x800B4D5C: active player character index (0..2), written by 0x800538B4 on Battle turns & Level-Up
    const std::uint32_t ovl_id = hooks_.read_ram_u32(0x0B6DF0u);
    const std::uint32_t sub_ovl = hooks_.read_ram_u32(0x0D5DACu);
    const std::uint32_t scene_ptr = hooks_.read_ram_u32(gm_off + 0x32Cu);
    const std::uint32_t lvlup_ptr = hooks_.read_ram_u32(gm_off + 0x358u);
    const std::uint32_t battle_flag = hooks_.read_ram_u32(gm_off + 0x36Cu);
    const std::uint32_t scene_mode = hooks_.read_ram_u32(gm_off + 0x378u);
    const std::uint32_t active_char_u32 = hooks_.read_ram_u32(0x0B4D5Cu);

    std::uint8_t verified_lvlup_char = 0xFFu;
    if (kdl_levels_primed_ && kdl_leveled_mask_ != 0u) {
        if (kdl_active_lvlup_char_ < 3u && (kdl_leveled_mask_ & (1u << kdl_active_lvlup_char_)) != 0u) {
            verified_lvlup_char = kdl_active_lvlup_char_;
        } else {
            for (std::uint8_t c = 0; c < 3u; ++c) {
                if (kdl_leveled_mask_ & (1u << c)) {
                    verified_lvlup_char = c;
                    break;
                }
            }
        }
    }

    KdlPhase phase = KdlPhase::Other;
    const bool was_post_battle_levelup = kdl_post_battle_levelup_;
    if (is_ps1_ptr(lvlup_ptr)) {
        // Use verified party level-ups (0x800B4100 -> s[i]+0x2D8) instead of 0x800B4D5C:
        // live telemetry proved 0x800B4D5C often stays stuck on the last battle actor (e.g. Edward=1
        // while Koudelka is allocating points, or Koudelka=0 while Edward is allocating points).
        if (!kdl_levels_primed_ || verified_lvlup_char < 3u) {
            phase = KdlPhase::LevelUp;
            kdl_post_battle_levelup_ = true;
        } else {
            phase = KdlPhase::Other;
        }
    } else if (battle_flag == 1u || (ovl_id == 5u && sub_ovl == 9u)) {
        // Once post-battle Level-Up has started, Koudelka never returns to the same Battle;
        // ignore lingering battle_flag==1 frames during the post-level-up fade so we NEVER
        // falsely hand control to whoever took the last turn before the enemy died.
        phase = kdl_post_battle_levelup_ ? KdlPhase::Other : KdlPhase::Battle;
    } else if (battle_flag == 0u && ((ovl_id == 5u && (sub_ovl == 10u || scene_mode == 2u)) ||
                                     (ovl_id == 4u && scene_mode == 2u))) {
        phase = KdlPhase::Field;
    }

    // Cutscene / FMV sync (ov=7) & real Field map/door transfer sync (scene_ptr change in Field only)
    if (kdl_observer_primed_) {
        if (ovl_id < 16u && ovl_id != kdl_last_ovl_id_) {
            const bool cutscene_edge = (ovl_id == 7u && kdl_last_ovl_id_ != 0xFFFFFFFFu) ||
                                       (kdl_last_ovl_id_ == 7u && ovl_id == 5u);
            kdl_last_ovl_id_ = ovl_id;
            if (cutscene_edge) maybe_auto_checkpoint();
        }
        if (phase == KdlPhase::Field && battle_flag == 0u && is_ps1_ptr(scene_ptr)) {
            if (kdl_field_scene_ptr_ != 0u && scene_ptr != kdl_field_scene_ptr_) {
                maybe_auto_checkpoint();
            }
            kdl_field_scene_ptr_ = scene_ptr;
        }
    } else {
        if (ovl_id < 16u) kdl_last_ovl_id_ = ovl_id;
        if (phase == KdlPhase::Field && battle_flag == 0u && is_ps1_ptr(scene_ptr)) {
            kdl_field_scene_ptr_ = scene_ptr;
        }
    }

    std::uint8_t active_char = (active_char_u32 < 3u) ? static_cast<std::uint8_t>(active_char_u32) : 0xFFu;
    if (phase == KdlPhase::LevelUp && kdl_levels_primed_ && verified_lvlup_char < 3u) {
        active_char = verified_lvlup_char;
    }
    std::uint32_t diag_cid = 0xFFu;
    if (phase == KdlPhase::Battle && is_ps1_ptr(scene_ptr)) {
        const std::uint32_t actor_ptr = hooks_.read_ram_u32((scene_ptr - 0x80000000u) + 0xA0u);
        if (is_ps1_ptr(actor_ptr)) {
            const std::uint32_t cid = hooks_.read_ram_u32((actor_ptr - 0x80000000u) + 0x4BCu) & 0xFFu;
            diag_cid = cid;
            if (cid < 3u) {
                active_char = static_cast<std::uint8_t>(cid);
            }
        }
    }

    // Lightweight change-only diagnostic line for F10 HUD (zero synchronous disk I/O per transition)
    {
        const std::uint64_t sig = (static_cast<std::uint64_t>(authority_owner_) << 48) |
                                  (static_cast<std::uint64_t>(phase) << 40) |
                                  (static_cast<std::uint64_t>(battle_flag & 0xFFu) << 32) |
                                  (static_cast<std::uint64_t>(ovl_id & 0xFFu) << 24) |
                                  (static_cast<std::uint64_t>(sub_ovl & 0xFFu) << 16) |
                                  (static_cast<std::uint64_t>(active_char) << 8) |
                                  static_cast<std::uint64_t>(diag_cid & 0xFFu);
        if (sig != kdl_last_diag_sig_) {
            kdl_last_diag_sig_ = sig;
            bool any_direct = false;
            const auto &tps = transport_.peers();
            for (int pi = 0; pi < kMaxPlayers; ++pi) {
                if (pi != transport_.local_slot() && tps[pi].connected && tps[pi].direct_ok) {
                    any_direct = true;
                    break;
                }
            }
            char hud_buf[192];
            std::snprintf(hud_buf, sizeof(hud_buf),
                          "CO-OP P%u (%ums %s) | ph=%d bf=%u sm=%u ov=%u/%u b4=%u act=%u lm=%u rf=%u jb=%zu sl=%u,%u,%u",
                          unsigned(authority_owner_) + 1u,
                          static_cast<unsigned>(max_peer_rtt_ms()),
                          any_direct ? "DIR" : (transport_.using_relay() ? "REL" : "LAN"),
                          static_cast<int>(phase), battle_flag, scene_mode, ovl_id, sub_ovl,
                          active_char_u32, unsigned(active_char),
                          unsigned(kdl_leveled_mask_), kdl_return_host_on_field_ ? 1u : 0u,
                          jitter_.buffered_count(),
                          unsigned(settings_.slot_owner[0]) + 1u, unsigned(settings_.slot_owner[1]) + 1u, unsigned(settings_.slot_owner[2]) + 1u);
            kdl_diag_line_ = hud_buf;
        }
    }

    // 3-frame debounce to ignore transient mid-overlay-load states
    if (phase != kdl_pending_phase_ || active_char != kdl_pending_char_) {
        kdl_pending_phase_ = phase;
        kdl_pending_char_ = active_char;
        kdl_pending_frames_ = 1;
        return;
    }
    if (kdl_pending_frames_ < 3) {
        ++kdl_pending_frames_;
        if (kdl_pending_frames_ < 3) return;
    }

    if (!kdl_observer_primed_) {
        kdl_observer_primed_ = true;
        kdl_phase_ = phase;
        kdl_char_ = active_char;
        kdl_return_host_on_field_ = (phase == KdlPhase::Battle || phase == KdlPhase::LevelUp ||
                                     active_char == 1u || active_char == 2u);
        std::fprintf(stderr, "[coop][kdl] primed phase=%d char=%u ovl=%u sub=%u bflag=%u lvlup=0x%08X slots=%u,%u,%u\n",
                     static_cast<int>(phase), unsigned(active_char), ovl_id, sub_ovl, battle_flag, lvlup_ptr,
                     unsigned(settings_.slot_owner[0]), unsigned(settings_.slot_owner[1]), unsigned(settings_.slot_owner[2]));
        // If we primed directly onto Edward (1) or James (2) (e.g. via F8 Load State mid-battle),
        // hand control immediately to their assigned player instead of waiting for the next turn.
        if (active_char == 1u || active_char == 2u) {
            std::uint8_t target_owner = settings_.slot_owner[active_char];
            if (target_owner >= kMaxPlayers || !transport_.peers()[target_owner].connected) {
                target_owner = 0;
            }
            if (target_owner != authority_owner_ && transport_.peers()[target_owner].connected) {
                const AuthorityReason reason = (phase == KdlPhase::LevelUp)
                                                   ? AuthorityReason::LevelUp
                                                   : AuthorityReason::BattleTurn;
                grant_authority_to(target_owner, active_char, reason);
            }
        }
        return;
    }

    // Verified on live Koudelka (SLUS_010.51..54): during real battles, ovl=5/sub=10 and gm+0x36C
    // can both stay 0/10 while 0x800B4D5C actively tracks the current turn character (0=Koudelka,
    // 1=Edward, 2=James). Trigger turn handoff whenever active_char changes on ovl=5, OR when
    // entering Battle/LevelUp (but NEVER when returning from LevelUp/Other -> Field).
    const bool returning_from_transition =
        (kdl_phase_ == KdlPhase::LevelUp || kdl_phase_ == KdlPhase::Other || was_post_battle_levelup) &&
        (phase == KdlPhase::Field);
    // Only trigger live actor-index turn handoffs on ovl=5 (Battle/Field) — NEVER on ovl=4
    // (overworld Pause/Equip/Status Menu where highlighting Edward sets 0x800B4D5C = 1!).
    const bool char_changed_in_play = (!returning_from_transition && active_char < 3u && active_char != kdl_char_ &&
                                       ovl_id == 5u && !kdl_post_battle_levelup_);
    const bool battle_owner_mismatch = (!returning_from_transition && kdl_synced_this_battle_ && ovl_id == 5u &&
                                        active_char < 3u && !kdl_post_battle_levelup_ &&
                                        settings_.slot_owner[active_char] < kMaxPlayers &&
                                        transport_.peers()[settings_.slot_owner[active_char]].connected &&
                                        settings_.slot_owner[active_char] != authority_owner_);
    if (((phase == KdlPhase::Battle || phase == KdlPhase::LevelUp) && active_char < 3u) ||
        char_changed_in_play || battle_owner_mismatch) {
        if (phase == KdlPhase::Battle || phase == KdlPhase::LevelUp || char_changed_in_play || battle_owner_mismatch) {
            kdl_return_host_on_field_ = true;
            if (char_changed_in_play) kdl_synced_this_battle_ = true;
        }
        if (phase != kdl_phase_ || active_char != kdl_char_ || battle_owner_mismatch) {
            const bool first_battle_frame = (phase == KdlPhase::Battle && !kdl_synced_this_battle_);
            if (phase == KdlPhase::Battle) {
                kdl_synced_this_battle_ = true;
                if (first_battle_frame) kdl_leveled_mask_ = 0u;
            }
            kdl_phase_ = phase;
            kdl_char_ = active_char;

            std::uint8_t target_owner = settings_.slot_owner[active_char];
            if (target_owner >= kMaxPlayers || !transport_.peers()[target_owner].connected) {
                target_owner = 0; // Fallback to Host (P1) if assigned slot isn't connected
            }
            std::fprintf(stderr, "[coop][kdl] transition phase=%d char=%u (%s) bflag=%u owner=P%u->P%u\n",
                         static_cast<int>(phase), unsigned(active_char), koudelka_char_name(active_char),
                         battle_flag, unsigned(authority_owner_) + 1u, unsigned(target_owner) + 1u);
            const AuthorityReason reason = (phase == KdlPhase::LevelUp)
                                               ? AuthorityReason::LevelUp
                                               : AuthorityReason::BattleTurn;
            if (target_owner != authority_owner_ && transport_.peers()[target_owner].connected) {
                grant_authority_to(target_owner, active_char, reason);
            } else {
                active_party_slot_ = active_char;
                if (first_battle_frame) maybe_auto_checkpoint();
                const std::string cname = koudelka_char_name(active_char);
                if (phase == KdlPhase::LevelUp) {
                    push_banner(tr_fmt("coop.banner.level_up", "LEVEL UP: {0}!", {cname}), tr("coop.banner.bonus", "Hand out the Bonus Points"), 0xFFE060FFu, 3000);
                } else {
                    push_banner(tr_fmt("coop.banner.your_turn_name", "YOUR TURN: {0}", {cname}), tr("coop.reason.battle", "BATTLE TURN"), 0xF0C850FFu, 2200);
                }
            }
        }
        return;
    }

    if (phase == KdlPhase::Field) {
        const bool was_lvlup_or_transition = (kdl_phase_ == KdlPhase::LevelUp || kdl_phase_ == KdlPhase::Other || was_post_battle_levelup);
        const bool was_explicit_battle_or_lvlup = (kdl_phase_ == KdlPhase::Battle || kdl_phase_ == KdlPhase::LevelUp || was_post_battle_levelup);
        kdl_post_battle_levelup_ = false;
        kdl_phase_ = phase;
        kdl_char_ = active_char;
        // During live Koudelka battles, ov=5/9 (bf=1) -> ov=5/10 (bf=0) happens mid-battle while
        // Edward (1) or James (2) is still taking their turn. Never falsely fire FieldReturn on a
        // direct Battle->Field flip while a non-Koudelka actor is still active; a real battle exit
        // always passes through Level-Up (ph=3), an overlay/fade transition (ph=4), or active_char==0.
        if (kdl_return_host_on_field_ && (was_lvlup_or_transition || active_char == 0u)) {
            kdl_return_host_on_field_ = false;
            kdl_synced_this_battle_ = false;
            kdl_leveled_mask_ = 0u;
            std::uint8_t field_owner = settings_.slot_owner[0];
            if (field_owner >= kMaxPlayers || !transport_.peers()[field_owner].connected) {
                field_owner = 0;
            }
            if (authority_owner_ != field_owner && transport_.peers()[field_owner].connected) {
                grant_authority_to(field_owner, 0, AuthorityReason::FieldReturn);
            } else if (was_lvlup_or_transition || was_explicit_battle_or_lvlup) {
                maybe_auto_checkpoint();
            }
        } else if (!kdl_return_host_on_field_) {
            kdl_synced_this_battle_ = false;
            kdl_leveled_mask_ = 0u;
        }
        return;
    }

    // Other (loading / menus / FMV / post-battle Got Items screen): keep kdl_return_host_on_field_
    // intact across overlay loads, and push a fast delta checkpoint when exiting Battle into
    // post-battle aftermath (ov=4) so spectators immediately see the victory / Got Items screen.
    if (kdl_phase_ == KdlPhase::Battle && phase == KdlPhase::Other) {
        maybe_auto_checkpoint();
    }
    // If the LAST post-battle LevelUpBonusScreen just closed (lvlup_ptr==0, kdl_leveled_mask_==0,
    // battle_flag==0), all bonus points have been allocated and the battle is 100% over — return
    // control to Koudelka's owner (P1) right away even if the game stays on ov=4 (post-boss
    // cutscene or ov=4 field room) instead of waiting for ov=5.
    if (was_post_battle_levelup && kdl_return_host_on_field_ && battle_flag == 0u &&
        !is_ps1_ptr(lvlup_ptr) && kdl_leveled_mask_ == 0u) {
        kdl_return_host_on_field_ = false;
        kdl_synced_this_battle_ = false;
        kdl_post_battle_levelup_ = false;
        kdl_phase_ = phase;
        kdl_char_ = active_char;
        std::uint8_t field_owner = settings_.slot_owner[0];
        if (field_owner >= kMaxPlayers || !transport_.peers()[field_owner].connected) {
            field_owner = 0;
        }
        if (authority_owner_ != field_owner && transport_.peers()[field_owner].connected) {
            grant_authority_to(field_owner, 0, AuthorityReason::FieldReturn);
        }
        return;
    }
    kdl_phase_ = phase;
    kdl_char_ = active_char;
}

void CoopSession::set_local_mod_manifest(std::uint64_t gameplay_hash, const std::string &summary) {
    local_mod_hash_ = gameplay_hash;
    local_mod_summary_ = summary.empty() ? std::string("none") : summary;
    if (active_) {
        transport_.send_mod_manifest(local_mod_hash_, local_mod_summary_);
    }
}

void CoopSession::set_debug_telemetry(bool enabled) {
    debug_telemetry_ = enabled;
    if (!enabled) {
        std::error_code ec;
        std::filesystem::remove(std::filesystem::temp_directory_path(ec) / "nocturne_coop_live.txt", ec);
    } else {
        log_debug_event("DEBUG_TELEMETRY ON");
        write_live_telemetry_if_due(/*force=*/true);
    }
}

void CoopSession::log_debug_event(const std::string &ev) {
    debug_events_.push_back("f=" + std::to_string(last_frame_) + " " + ev);
    while (debug_events_.size() > 40) debug_events_.pop_front();
}

std::string CoopSession::format_peer_telemetry_snapshot(double tx_kbs, double rx_kbs, double retx_pct, int direct_cnt) const {
    const auto &ns = transport_.net_stats();
    std::string out;
    out.reserve(768);
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "[COOP] role=%s slot=P%u owner=P%u epoch=%u frame=%u rtt_ms=%u path=%s\n",
                  is_host() ? "host" : "guest",
                  unsigned(local_slot()) + 1u, unsigned(authority_owner_) + 1u,
                  unsigned(authority_epoch_), last_frame_, max_peer_rtt_ms(),
                  (direct_cnt > 0 ? "DIRECT" : (transport_.using_relay() ? "RELAY" : "LAN")));
    out += buf;
    std::snprintf(buf, sizeof(buf),
                  "[NET] tx=%.1fKB/s rx=%.1fKB/s retx=%llu(%.1f%%) dir_fb=%llu jb=%zu stalls=%u catchups=%u\n",
                  tx_kbs, rx_kbs,
                  static_cast<unsigned long long>(ns.chunks_retransmitted), retx_pct,
                  static_cast<unsigned long long>(ns.direct_fallbacks),
                  jitter_.unplayed_after(last_frame_), jitter_.stall_count(), jitter_.catchup_count());
    out += buf;
    std::snprintf(buf, sizeof(buf),
                  "[SYNC] ckpt_rx=%u desyncs=%u xfer=%d%% last_load=%ums hitches=%u max_ms=%u\n",
                  checkpoints_recv_, hash_desync_count_,
                  transport_.state_transfer_active() ? transport_.state_transfer_percent() : 0,
                  last_ckpt_load_ms_, hitch_count_, max_frame_ms_);
    out += buf;
    if (!engine_diag_line_.empty()) {
        out += "[ENGINE] " + engine_diag_line_ + "\n";
    }
    if (!kdl_diag_line_.empty()) {
        out += "[KDL] " + kdl_diag_line_ + "\n";
    }
    if (!debug_events_.empty()) {
        const std::size_t start = (debug_events_.size() > 8u) ? (debug_events_.size() - 8u) : 0u;
        out += "--- events ---\n";
        for (std::size_t i = start; i < debug_events_.size(); ++i) {
            if (out.size() + debug_events_[i].size() + 2u > 1140u) break;
            out += debug_events_[i] + "\n";
        }
    }
    return out;
}

void CoopSession::write_live_telemetry_if_due(bool force) {
    const std::uint64_t now = steady_now_ms();
    const std::uint64_t dt_ms = (last_telemetry_ms_ != 0 && now > last_telemetry_ms_) ? (now - last_telemetry_ms_) : 1000u;
    if (!force && last_telemetry_ms_ != 0 && dt_ms < 1000) return;
    last_telemetry_ms_ = now;
    const auto &ps = transport_.peers();
    const auto &ns = transport_.net_stats();
    const double sec = std::max(0.1, static_cast<double>(dt_ms) / 1000.0);
    const double tx_kbs = (ns.bytes_tx >= prev_bytes_tx_) ? (static_cast<double>(ns.bytes_tx - prev_bytes_tx_) / 1024.0 / sec) : 0.0;
    const double rx_kbs = (ns.bytes_rx >= prev_bytes_rx_) ? (static_cast<double>(ns.bytes_rx - prev_bytes_rx_) / 1024.0 / sec) : 0.0;
    prev_bytes_tx_ = ns.bytes_tx;
    prev_bytes_rx_ = ns.bytes_rx;
    const double retx_pct = (ns.chunks_sent > 0) ? (100.0 * static_cast<double>(ns.chunks_retransmitted) / static_cast<double>(ns.chunks_sent)) : 0.0;
    int direct_cnt = 0;
    for (int i = 0; i < kMaxPlayers; ++i) {
        if (i != transport_.local_slot() && ps[i].connected && ps[i].direct_ok) ++direct_cnt;
    }
    if (!is_host() && connected_peers() > 1) {
        transport_.send_peer_telemetry(format_peer_telemetry_snapshot(tx_kbs, rx_kbs, retx_pct, direct_cnt));
    }
    if (!debug_telemetry_) return;
    std::error_code ec;
    const auto path = std::filesystem::temp_directory_path(ec) / "nocturne_coop_live.txt";
    if (ec) return;
    std::ofstream ofs(path, std::ios::trunc);
    if (!ofs.is_open()) return;
    ofs << "[COOP] role=" << (is_host() ? "host" : "guest")
        << " slot=P" << (unsigned(local_slot()) + 1u)
        << " owner=P" << (unsigned(authority_owner_) + 1u)
        << " epoch=" << authority_epoch_
        << " frame=" << last_frame_
        << " peers=" << connected_peers()
        << " rtt_ms=" << max_peer_rtt_ms()
        << " path=" << (direct_cnt > 0 ? "DIRECT" : (transport_.using_relay() ? "RELAY" : "LAN"))
        << " pending_grant=" << (pending_grant_active_ ? 1 : 0) << "\n";
    char net_buf[256];
    std::snprintf(net_buf, sizeof(net_buf),
                  "[NET] tx=%.1fKB/s rx=%.1fKB/s pkts=%llu/%llu chunks=%llu acked=%llu retx=%llu (%.1f%%) dir_fb=%llu jb=%zu stalls=%u\n",
                  tx_kbs, rx_kbs,
                  static_cast<unsigned long long>(ns.pkts_tx), static_cast<unsigned long long>(ns.pkts_rx),
                  static_cast<unsigned long long>(ns.chunks_sent), static_cast<unsigned long long>(ns.chunks_acked),
                  static_cast<unsigned long long>(ns.chunks_retransmitted), retx_pct,
                  static_cast<unsigned long long>(ns.direct_fallbacks),
                  jitter_.buffered_count(), jitter_.stall_count());
    ofs << net_buf;
    std::uint32_t ckpt_raw_kb = 0, ckpt_comp_kb = 0, ckpt_ms = 0;
    {
        std::lock_guard<std::mutex> lk(compress_mtx_);
        ckpt_raw_kb = last_ckpt_raw_kb_;
        ckpt_comp_kb = last_ckpt_comp_kb_;
        ckpt_ms = last_ckpt_compress_ms_;
    }
    ofs << "[SYNC] ckpt_tx=" << checkpoints_sent_
        << " ckpt_rx=" << checkpoints_recv_
        << " desyncs=" << hash_desync_count_
        << " xfer=" << (transport_.state_transfer_active() ? transport_.state_transfer_percent() : 0) << "%"
        << " last_tx=" << ckpt_raw_kb << "KB->" << ckpt_comp_kb << "KB (" << ckpt_ms << "ms)"
        << " last_load=" << last_ckpt_load_ms_ << "ms"
        << " hitches=" << hitch_count_
        << " max_ms=" << max_frame_ms_ << "\n";
    for (int i = 0; i < kMaxPlayers; ++i) {
        if (!ps[i].connected) continue;
        ofs << "[PEER] P" << (i + 1) << " name=" << ps[i].name
            << " direct=" << (ps[i].direct_ok ? 1 : 0)
            << " rtt=" << ps[i].rtt_ms << "ms\n";
    }
    if (!engine_diag_line_.empty()) {
        ofs << "[ENGINE] " << engine_diag_line_ << "\n";
    }
    if (!kdl_diag_line_.empty()) {
        ofs << "[KDL] " << kdl_diag_line_ << "\n";
    }
    if (!debug_events_.empty()) {
        ofs << "--- recent events (" << debug_events_.size() << ") ---\n";
        for (const auto &e : debug_events_) ofs << e << "\n";
    }
    if (is_host()) {
        for (int i = 0; i < kMaxPlayers; ++i) {
            if (i == local_slot() || remote_telemetry_[i].empty()) continue;
            const std::uint64_t age_ms = (now >= remote_telemetry_ms_[i]) ? (now - remote_telemetry_ms_[i]) : 0u;
            const std::string &pname = !ps[i].name.empty() ? ps[i].name : ("P" + std::to_string(i + 1));
            ofs << "\n=== REMOTE P" << (i + 1) << " (" << pname << ", age=" << age_ms << "ms) ===\n"
                << remote_telemetry_[i];
        }
    }
}

void CoopSession::maybe_auto_checkpoint() {
    if (!active_ || !has_authority() || !hooks_.save_state_mem) return;
    if (connected_peers() <= 1 || transport_.state_transfer_active()) return;
    const std::uint64_t now = steady_now_ms();
    if (last_auto_checkpoint_ms_ != 0 && now - last_auto_checkpoint_ms_ < 3000) return;
    last_auto_checkpoint_ms_ = now;
    broadcast_checkpoint(false, 0xFF, false, true);
}

void CoopSession::pass_authority_next(AuthorityReason reason) {
    if (!active_) return;
    const auto &peers = transport_.peers();
    if (!has_authority()) {
        // Emergency reclaim on Host:
        //  - If active peer has been silent >=1.5s (split-brain), reclaim immediately on first F6.
        //  - If Host double-taps F6 within 3s (even while peer is streaming neutral frames), force-reclaim immediately.
        const std::uint64_t now = steady_now_ms();
        const bool peer_silent = (last_remote_input_ms_ == 0 || now - last_remote_input_ms_ >= 1500);
        const bool double_tap = (last_f6_request_ms_ != 0 && now - last_f6_request_ms_ <= 3000);
        if (is_host() && (peer_silent || double_tap)) {
            last_f6_request_ms_ = 0;
            commit_authority_grant(0, active_party_slot_, reason);
            push_banner(tr("coop.banner.took_control", "YOU HAVE CONTROL (F6)"),
                        peer_silent ? tr("coop.banner.took_silent", "Your partner did not answer") : tr("coop.banner.took_f6", "Taken back by the host (F6 twice)"),
                        0xF0C850FFu, 2200);
            return;
        }
        last_f6_request_ms_ = now;
        // Ask current authority to pass to us
        transport_.send_authority_request(transport_.local_slot(), reason);
        push_banner(tr("coop.banner.asked", "ASKED FOR CONTROL"),
                    is_host() ? tr("coop.banner.asked_host", "Press F6 again to take control right away")
                              : tr_fmt("coop.banner.asked_sub", "Waiting for {0}", {authority_owner_name()}),
                    0x98C8FFFFu, 2200);
        return;
    }
    for (int step = 1; step < kMaxPlayers; ++step) {
        const std::uint8_t cand = static_cast<std::uint8_t>((authority_owner_ + step) % kMaxPlayers);
        if (peers[cand].connected) {
            const std::uint8_t next_party = static_cast<std::uint8_t>((active_party_slot_ + 1u) %
                                                                       (settings_.game == GameKind::Koudelka ? 3u : 4u));
            grant_authority_to(cand, next_party, reason);
            return;
        }
    }
}

void CoopSession::grant_authority_to(std::uint8_t target_player, std::uint8_t party_slot, AuthorityReason reason) {
    if (!active_ || target_player >= kMaxPlayers) return;
    if (!transport_.peers()[target_player].connected) return;
    if (pending_grant_active_) return;

    // Ordered Handoff: send a silent Delta-LZ0 checkpoint BEFORE transferring authority,
    // and defer AuthorityGrant until peers ACK the checkpoint so the new controller owner
    // NEVER receives a late checkpoint rollback that snaps back or doubles actions.
    if (has_authority() && target_player != transport_.local_slot() && hooks_.save_state_mem) {
        broadcast_checkpoint(false, 0xFF, false, true);
        if (compress_busy_.load(std::memory_order_acquire) || transport_.state_transfer_active()) {
            pending_grant_active_ = true;
            pending_grant_target_ = target_player;
            pending_grant_party_ = party_slot;
            pending_grant_reason_ = reason;
            pending_grant_started_ms_ = steady_now_ms();
            return;
        }
    }
    commit_authority_grant(target_player, party_slot, reason);
}

void CoopSession::commit_authority_grant(std::uint8_t target_player, std::uint8_t party_slot, AuthorityReason reason) {
    if (!active_ || target_player >= kMaxPlayers) return;
    if (!transport_.peers()[target_player].connected) return;

    ++authority_epoch_;
    authority_owner_ = target_player;
    active_party_slot_ = party_slot;
    last_remote_input_ms_ = steady_now_ms();
    log_debug_event("HANDOFF -> P" + std::to_string(unsigned(target_player) + 1u) +
                    " slot=" + std::to_string(unsigned(party_slot)) +
                    " reason=" + reason_label(reason));
    jitter_.reset(0);
    auto_switch_cooldown_ = 30;
    kdl_pending_frames_ = 0;
    transport_.send_authority_grant(target_player, party_slot, reason, authority_epoch_);

    const bool is_local = (target_player == transport_.local_slot());
    if (settings_.game == GameKind::Koudelka) {
        const std::string cname = koudelka_char_name(party_slot);
        if (reason == AuthorityReason::LevelUp) {
            if (is_local) {
                push_banner(tr_fmt("coop.banner.level_up", "LEVEL UP: {0}!", {cname}), tr("coop.banner.bonus", "Hand out the Bonus Points"), 0xFFE060FFu, 3200);
            } else {
                push_banner(tr_fmt("coop.banner.level_up", "LEVEL UP: {0}!", {cname}), tr_fmt("coop.banner.passed", "PASSED TO {0}", {authority_owner_name()}), 0x8AA8E0FFu, 2400);
            }
        } else if (reason == AuthorityReason::FieldReturn) {
            push_banner(tr("coop.banner.field", "FIELD EXPLORATION"), tr_fmt("coop.banner.passed", "PASSED TO {0}", {authority_owner_name()}), 0x8AA8E0FFu, 2000);
        } else if (reason == AuthorityReason::BattleTurn) {
            if (is_local) {
                push_banner(tr_fmt("coop.banner.your_turn_name", "YOUR TURN: {0}", {cname}), tr("coop.reason.battle", "BATTLE TURN"), 0xF0C850FFu, 2600);
            } else {
                push_banner(tr_fmt("coop.banner.passed", "PASSED TO {0}", {authority_owner_name()}) + " (" + cname + ")", tr("coop.reason.battle", "BATTLE TURN"), 0x8AA8E0FFu, 2000);
            }
        } else if (is_local) {
            push_banner(tr("coop.banner.your_turn", "YOUR TURN!"), reason_text(reason), 0xF0C850FFu, 2600);
        } else {
            push_banner(tr_fmt("coop.banner.passed", "PASSED TO {0}", {authority_owner_name()}), reason_text(reason), 0x8AA8E0FFu, 2000);
        }
    } else if (is_local) {
        push_banner(tr("coop.banner.ring_ready", "YOUR TURN: RING READY!"), reason_text(reason), 0xF0C850FFu, 2600);
    } else {
        push_banner(tr_fmt("coop.banner.passed", "PASSED TO {0}", {authority_owner_name()}), reason_text(reason), 0x8AA8E0FFu, 2000);
    }
}

void CoopSession::reset_sync_hashes() {
    for (auto &e : local_hashes_) e = FrameHashEntry{};
    for (auto &e : remote_hashes_) e = FrameHashEntry{};
    last_sent_hash_frame_ = 0xFFFFFFFFu;
}

void CoopSession::record_local_sync_hash(std::uint32_t frame, std::uint64_t hash) {
    const std::size_t idx = (frame / kSyncHashInterval) % kSyncHashRingSize;
    local_hashes_[idx] = FrameHashEntry{frame, hash, false};
    const auto &rem = remote_hashes_[idx];
    if (rem.frame == frame && !rem.compared) {
        local_hashes_[idx].compared = true;
        remote_hashes_[idx].compared = true;
        check_sync_hash_match(frame, hash, rem.hash);
    }
}

void CoopSession::record_remote_sync_hash(std::uint32_t frame, std::uint64_t hash) {
    const std::size_t idx = (frame / kSyncHashInterval) % kSyncHashRingSize;
    remote_hashes_[idx] = FrameHashEntry{frame, hash, false};
    const auto &loc = local_hashes_[idx];
    if (loc.frame == frame && !loc.compared) {
        local_hashes_[idx].compared = true;
        remote_hashes_[idx].compared = true;
        check_sync_hash_match(frame, loc.hash, hash);
    }
}

void CoopSession::check_sync_hash_match(std::uint32_t frame, std::uint64_t local_h, std::uint64_t remote_h) {
    if (local_h == remote_h) {
        sync_mismatch_streak_ = 0;
        return;
    }
    // Grace window right after loading a checkpoint (45 frames = 0.75s) so transient
    // post-handoff overlay/menu edge frames don't trigger unnecessary resync checkpoints.
    if (last_ckpt_rx_frame_ != 0u && frame >= last_ckpt_rx_frame_ && (frame - last_ckpt_rx_frame_) < 45u) {
        return;
    }
    ++sync_mismatch_streak_;
    ++hash_desync_count_;
    const std::uint64_t now = steady_now_ms();
    char hex_buf[160];
    if (settings_.game == GameKind::Koudelka && hooks_.read_ram_u32) {
        const std::uint32_t ovl = hooks_.read_ram_u32(0x0B6DF0u);
        const std::uint32_t sub = (ovl == 5u) ? hooks_.read_ram_u32(0x0D5DACu) : 0u;
        const std::uint32_t b4 = hooks_.read_ram_u32(0x0B4D5Cu);
        const std::uint32_t gm = hooks_.read_ram_u32(0x0AF470u);
        const std::uint32_t gm_off = (gm >= 0x80010000u && gm < 0x801FF000u) ? (gm - 0x80000000u) : 0u;
        const std::uint32_t bf = gm_off ? hooks_.read_ram_u32(gm_off + 0x36Cu) : 0u;
        const std::uint32_t sm = gm_off ? hooks_.read_ram_u32(gm_off + 0x378u) : 0u;
        const std::uint32_t lu = (gm_off && hooks_.read_ram_u32(gm_off + 0x358u) >= 0x80000000u) ? 1u : 0u;
        std::snprintf(hex_buf, sizeof(hex_buf), "HASH_DESYNC f=%u loc=%016llX rem=%016llX [%u/%u b4=%u bf=%u sm=%u lu=%u]",
                      frame, static_cast<unsigned long long>(local_h), static_cast<unsigned long long>(remote_h),
                      ovl, sub, b4, bf, sm, lu);
    } else {
        std::snprintf(hex_buf, sizeof(hex_buf), "HASH_DESYNC f=%u loc=%016llX rem=%016llX",
                      frame,
                      static_cast<unsigned long long>(local_h),
                      static_cast<unsigned long long>(remote_h));
    }
    if (now - last_hash_resync_ms_ >= 8000u && sync_mismatch_streak_ >= 2 && !transport_.state_transfer_active()) {
        last_hash_resync_ms_ = now;
        sync_mismatch_streak_ = 0;
        log_debug_event(std::string(hex_buf) + " -> auto_resync");
        request_resync(false);
    } else {
        log_debug_event(hex_buf);
    }
}

void CoopSession::request_resync(bool force_full) {
    if (!active_) return;
    transport_.send_resync_request(force_full);
    if (force_full) {
        push_banner(tr("coop.banner.resync", "RESYNCING..."), tr("coop.banner.resync_sub", "Asking for the current game state"), 0x80C8F0FFu, 1800);
    }
}

void CoopSession::broadcast_checkpoint(bool is_quickload, std::uint8_t target_slot, bool force_full, bool silent) {
    if (!active_ || !hooks_.save_state_mem) return;
    if (is_quickload && settings_.game == GameKind::Koudelka) {
        // Re-prime the Koudelka RAM observer after loading a save state so mid-battle saves
        // immediately hand authority to whoever owns the active turn character (e.g. Edward -> P2).
        kdl_observer_primed_ = false;
        kdl_levels_primed_ = false;
        kdl_char_level_ = {0u, 0u, 0u};
        kdl_char_stat_sum_ = {0u, 0u, 0u};
        kdl_leveled_mask_ = 0u;
        kdl_active_lvlup_char_ = 0xFFu;
        kdl_lvlup_screen_open_ = false;
        kdl_pending_frames_ = 0;
        auto_switch_cooldown_ = 0;
    }
    wait_compress_idle();
    std::vector<std::uint8_t> snap;
    if (!hooks_.save_state_mem(snap) || snap.empty()) return;

    const bool is_broadcast = (target_slot == 0xFF);
    // Never diff against an un-ACKed in-flight transfer (would clobber the peer's baseline and force a full resync).
    const bool prev_in_flight = transport_.state_transfer_active();
    const bool use_delta = (is_broadcast && !force_full && !prev_in_flight &&
                            !state_baseline_.empty() && state_baseline_.size() == snap.size());
    const std::uint8_t flags = static_cast<std::uint8_t>(
        (use_delta ? 0x01u : 0x00u) | (is_quickload ? 0x02u : 0x00u) | (silent ? 0x04u : 0x00u) | (!is_broadcast ? 0x08u : 0x00u));

    std::vector<std::uint8_t> prev_base;
    if (is_broadcast) {
        if (use_delta) prev_base = std::move(state_baseline_);
        state_baseline_ = snap;
    }

    // Offload Delta-LZ0 compression to a background thread so 40 MiB PS2 states never hitch the window thread.
    ++checkpoints_sent_;
    compress_busy_.store(true, std::memory_order_release);
    compress_ready_.store(false, std::memory_order_release);
    compress_thread_ = std::thread([this, cur = std::move(snap), base = std::move(prev_base), flags, target_slot]() mutable {
        const std::uint64_t c0 = steady_now_ms();
        const std::uint32_t raw_kb = static_cast<std::uint32_t>(cur.size() / 1024u);
        auto compressed = compress_delta(cur, base);
        const std::uint32_t comp_ms = static_cast<std::uint32_t>(steady_now_ms() - c0);
        const std::uint32_t comp_kb = static_cast<std::uint32_t>(compressed.size() / 1024u);
        {
            std::lock_guard<std::mutex> lk(compress_mtx_);
            compress_out_.payload = std::move(compressed);
            compress_out_.flags = flags;
            compress_out_.target_slot = target_slot;
            last_ckpt_raw_kb_ = raw_kb;
            last_ckpt_comp_kb_ = comp_kb;
            last_ckpt_compress_ms_ = comp_ms;
        }
        compress_ready_.store(true, std::memory_order_release);
    });
}

void CoopSession::mirror_memcard_file(const std::string &mc_path) {
    memcard_path_ = mc_path;
    if (!active_ || !has_authority() || !settings_.mirror_memcard || mc_path.empty()) return;
    std::ifstream ifs(mc_path, std::ios::binary);
    if (!ifs.is_open()) return;
    std::vector<std::uint8_t> raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (raw.empty()) return;
    auto comp = compress_delta(raw, {});
    transport_.send_memcard_mirror(comp);
}

void CoopSession::drain_memcard_mirror(std::uint32_t timeout_ms) {
    if (!active_) return;
    const std::uint64_t deadline = steady_now_ms() + timeout_ms;
    while (transport_.memcard_transfer_active() && steady_now_ms() < deadline) {
        transport_.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

void CoopSession::share_trophy_unlock(const std::string &trophy_id, const std::string &trophy_name) {
    if (!active_ || !settings_.share_trophies) return;
    transport_.send_trophy_share(trophy_id, trophy_name);
}

void CoopSession::send_emote(EmoteKind emote) {
    if (!active_ || !settings_.allow_pings) return;
    transport_.send_emote_ping(emote);
    push_banner(tr_fmt("coop.banner.sent", "SENT: {0}", {emote_label(emote)}), tr("coop.banner.sent_sub", "Your partners can see it"), 0x98C8FFFFu, 1600);
}

void CoopSession::cycle_emote_ping() {
    send_emote(static_cast<EmoteKind>(next_emote_idx_ % 4));
    next_emote_idx_ = (next_emote_idx_ + 1) % 4;
}

void CoopSession::send_chat(const std::string &text) {
    if (!active_.load(std::memory_order_acquire)) return;
    std::string clean;
    clean.reserve(std::min<std::size_t>(text.size(), 140u));
    for (unsigned char c : text) {
        if (c == '\r' || c == '\n' || c == '\t') clean.push_back(' ');
        else if (c >= 0x20u && c != 0x7Fu) clean.push_back(static_cast<char>(c));
        if (clean.size() >= 140u) break;
    }
    while (!clean.empty() && clean.front() == ' ') clean.erase(clean.begin());
    while (!clean.empty() && clean.back() == ' ') clean.pop_back();
    if (clean.empty()) return;

    const std::uint64_t now = steady_now_ms();
    if (last_chat_send_ms_ != 0 && now - last_chat_send_ms_ < 350u) return;
    last_chat_send_ms_ = now;

    transport_.send_chat_message(clean);

    ChatLine line;
    line.sender_slot = transport_.local_slot();
    line.sender_name = launch_.player_name.empty() ? tr("coop.you", "You") : launch_.player_name;
    line.text = clean;
    line.received_ms = now;
    std::lock_guard<std::mutex> lk(chat_mtx_);
    chat_log_.push_back(std::move(line));
    while (chat_log_.size() > 32u) chat_log_.pop_front();
}

void CoopSession::set_show_chat(bool v) {
    settings_.show_chat = v;
}

std::vector<ChatLine> CoopSession::recent_chat(std::size_t max_lines, std::uint64_t max_age_ms) const {
    std::vector<ChatLine> out;
    const std::uint64_t now = steady_now_ms();
    std::lock_guard<std::mutex> lk(chat_mtx_);
    for (auto it = chat_log_.rbegin(); it != chat_log_.rend() && out.size() < max_lines; ++it) {
        if (max_age_ms > 0 && now >= it->received_ms && (now - it->received_ms) > max_age_ms) {
            continue;
        }
        out.push_back(*it);
    }
    std::reverse(out.begin(), out.end());
    return out;
}

void CoopSession::set_slot_owner(int party_slot, std::uint8_t player_slot) {
    if (party_slot < 0 || party_slot >= 4) return;
    settings_.slot_owner[party_slot] = player_slot & 3u;
    if (is_host()) transport_.broadcast_lobby_config(settings_);
}

void CoopSession::set_auto_battle_turn(bool v) {
    settings_.auto_battle_turn = v;
    if (is_host()) transport_.broadcast_lobby_config(settings_);
}

void CoopSession::set_relay_combos(bool v) {
    settings_.relay_combos = v;
    if (is_host()) transport_.broadcast_lobby_config(settings_);
}

void CoopSession::set_show_hud(bool v) {
    settings_.show_hud = v;
}

void CoopSession::set_allow_pings(bool v) {
    settings_.allow_pings = v;
    if (is_host()) transport_.broadcast_lobby_config(settings_);
}

std::uint32_t CoopSession::max_peer_rtt_ms() const {
    std::uint32_t m = 0;
    for (int i = 0; i < kMaxPlayers; ++i) {
        if (i != transport_.local_slot() && transport_.peers()[i].connected) {
            m = std::max(m, transport_.peers()[i].rtt_ms);
        }
    }
    return m;
}

std::string CoopSession::authority_owner_name() const {
    if (authority_owner_ < kMaxPlayers && !transport_.peers()[authority_owner_].name.empty()) {
        return transport_.peers()[authority_owner_].name;
    }
    return "P" + std::to_string(unsigned(authority_owner_) + 1u);
}

std::string CoopSession::status_summary() const {
    if (!active_) return tr("coop.status.solo", "Solo");
    const int pct = transport_.state_transfer_percent();
    std::string out = has_authority() ? tr("coop.status.your_turn", "YOUR TURN") : tr("coop.status.watching", "WATCHING");
    out += "  |  " + authority_owner_name() + " (P" + std::to_string(unsigned(authority_owner_) + 1u) + ")  |  " +
           std::to_string(connected_peers()) + "P  |  " + std::to_string(max_peer_rtt_ms()) + " ms";
    if (pct >= 0) out += "  |  " + tr_fmt("coop.status.sync", "Sync {0}%", {std::to_string(pct)});
    return out;
}

void CoopSession::push_banner(const std::string &title, const std::string &subtitle,
                              std::uint32_t accent_rgba, std::uint64_t duration_ms) {
    banner_.title = title;
    banner_.subtitle = subtitle;
    banner_.accent_rgba = accent_rgba;
    banner_.expires_ms = steady_now_ms() + duration_ms;
}

const HudBanner *CoopSession::active_banner() const {
    if (banner_.title.empty() || steady_now_ms() > banner_.expires_ms) return nullptr;
    return &banner_;
}

// ---- CLI helpers ----

int cli_arg_arity(std::string_view flag) {
    if (flag == "--coop-host" || flag == "--coop-public") return 0;
    if (flag == "--coop-join" || flag == "--coop-code" || flag == "--coop-relay" ||
        flag == "--coop-code-file" || flag == "--coop-name" || flag == "--coop-campaign" ||
        flag == "--coop-port" || flag == "--coop-slots" || flag == "--coop-auto-turn" ||
        flag == "--coop-relay-combos" || flag == "--coop-pass-stick" || flag == "--coop-hud" ||
        flag == "--coop-pings" || flag == "--coop-chat" || flag == "--coop-trophies" ||
        flag == "--coop-mirror-mc" || flag == "--coop-note") {
        return 1;
    }
    return -1;
}

void parse_coop_cli_args(int argc, char **argv, GameKind game, LaunchConfig &out) {
    out.settings.game = game;
    out.settings.max_players = (game == GameKind::Koudelka) ? 3 : 4;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string {
            return (i + 1 < argc) ? std::string(argv[++i]) : std::string();
        };
        if (a == "--coop-host") {
            out.enabled = true;
            out.is_host = true;
        } else if (a == "--coop-join") {
            out.enabled = true;
            out.is_host = false;
            out.direct_addr = next();
        } else if (a == "--coop-code") {
            out.enabled = true;
            out.room_code = normalize_room_code(next());
        } else if (a == "--coop-relay") {
            out.relay_addr = next();
        } else if (a == "--coop-code-file") {
            out.code_out_file = next();
        } else if (a == "--coop-name") {
            out.player_name = next();
        } else if (a == "--coop-campaign") {
            out.settings.campaign_name = sanitize_campaign(next());
        } else if (a == "--coop-port") {
            const int p = std::atoi(next().c_str());
            if (p > 0 && p <= 65535) out.local_port = static_cast<std::uint16_t>(p);
        } else if (a == "--coop-slots") {
            const std::string s = next();
            for (int k = 0; k < 4 && k < static_cast<int>(s.size()); ++k) {
                if (s[k] >= '0' && s[k] <= '3') out.settings.slot_owner[k] = static_cast<std::uint8_t>(s[k] - '0');
            }
        } else if (a == "--coop-auto-turn") {
            const std::string v = next();
            out.settings.auto_battle_turn = (v != "0" && v != "false" && v != "off");
        } else if (a == "--coop-relay-combos") {
            const std::string v = next();
            out.settings.relay_combos = (v != "0" && v != "false" && v != "off");
        } else if (a == "--coop-pass-stick") {
            const std::string v = next();
            out.settings.pass_the_stick = (v != "0" && v != "false" && v != "off");
        } else if (a == "--coop-hud") {
            const std::string v = next();
            out.settings.show_hud = (v != "0" && v != "false" && v != "off");
        } else if (a == "--coop-pings") {
            const std::string v = next();
            out.settings.allow_pings = (v != "0" && v != "false" && v != "off");
        } else if (a == "--coop-chat") {
            const std::string v = next();
            out.settings.show_chat = (v != "0" && v != "false" && v != "off");
        } else if (a == "--coop-trophies") {
            const std::string v = next();
            out.settings.share_trophies = (v != "0" && v != "false" && v != "off");
        } else if (a == "--coop-mirror-mc") {
            const std::string v = next();
            out.settings.mirror_memcard = (v != "0" && v != "false" && v != "off");
        } else if (a == "--coop-public") {
            out.settings.is_public = true;
        } else if (a == "--coop-note") {
            out.settings.room_note = next();
        }
    }
}

std::string build_coop_cli_args(const LaunchConfig &cfg) {
    if (!cfg.enabled) return "";
    auto quote_arg = [](const std::string &s) -> std::string {
        std::string q = "\"";
        std::size_t backslashes = 0;
        for (char c : s) {
            if (c == '\\') {
                ++backslashes;
            } else if (c == '"') {
                q.append(backslashes * 2u + 1u, '\\');
                q.push_back('"');
                backslashes = 0;
            } else {
                if (backslashes > 0) { q.append(backslashes, '\\'); backslashes = 0; }
                q.push_back(c);
            }
        }
        if (backslashes > 0) q.append(backslashes * 2u, '\\');
        q.push_back('"');
        return q;
    };
    std::string out;
    if (cfg.is_host) {
        out += " --coop-host";
    } else if (!cfg.room_code.empty() && !cfg.relay_addr.empty()) {
        out += " --coop-code " + normalize_room_code(cfg.room_code);
    } else if (!cfg.direct_addr.empty()) {
        out += " --coop-join " + quote_arg(cfg.direct_addr);
    }
    if (!cfg.relay_addr.empty()) out += " --coop-relay " + quote_arg(cfg.relay_addr);
    if (!cfg.code_out_file.empty()) out += " --coop-code-file " + quote_arg(cfg.code_out_file);
    if (!cfg.player_name.empty()) out += " --coop-name " + quote_arg(cfg.player_name);
    if (!cfg.settings.campaign_name.empty()) out += " --coop-campaign " + quote_arg(sanitize_campaign(cfg.settings.campaign_name));
    if (cfg.local_port != 0) out += " --coop-port " + std::to_string(cfg.local_port);
    char slots[5] = {
        static_cast<char>('0' + (cfg.settings.slot_owner[0] & 3u)),
        static_cast<char>('0' + (cfg.settings.slot_owner[1] & 3u)),
        static_cast<char>('0' + (cfg.settings.slot_owner[2] & 3u)),
        static_cast<char>('0' + (cfg.settings.slot_owner[3] & 3u)),
        '\0'
    };
    out += " --coop-slots ";
    out += slots;
    if (!cfg.settings.auto_battle_turn) {
        out += " --coop-auto-turn 0";
    }
    if (!cfg.settings.relay_combos) {
        out += " --coop-relay-combos 0";
    }
    if (!cfg.settings.pass_the_stick) {
        out += " --coop-pass-stick 0";
    }
    if (!cfg.settings.show_hud) {
        out += " --coop-hud 0";
    }
    if (!cfg.settings.allow_pings) {
        out += " --coop-pings 0";
    }
    if (!cfg.settings.show_chat) {
        out += " --coop-chat 0";
    }
    if (!cfg.settings.share_trophies) {
        out += " --coop-trophies 0";
    }
    if (!cfg.settings.mirror_memcard) {
        out += " --coop-mirror-mc 0";
    }
    if (cfg.settings.is_public) {
        out += " --coop-public";
    }
    if (!cfg.settings.room_note.empty()) {
        out += " --coop-note " + quote_arg(cfg.settings.room_note);
    }
    return out;
}

} // namespace coop
