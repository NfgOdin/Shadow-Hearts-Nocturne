// Written by NFG.
#include "launcher_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>

#ifdef _WIN32
#include <commdlg.h>
#include <mmsystem.h>

namespace launcher {

void LauncherApp::bind_coop_transport_callbacks() {
    coop_callbacks_bound_ = true;
    coop::TransportCallbacks cb;
    cb.on_room_created = [this](const std::string &code, std::uint32_t) {
        show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_ready", "Co-op room ready. Code: {0}", {coop::format_room_code_pretty(code)}));
    };
    cb.on_joined_room = [this](std::uint8_t slot, std::uint32_t) {
        coop_in_lobby_ = true;
        coop_hosting_ = false;
        coop_lobby_chat_.clear();
        show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_joined", "Joined the co-op lobby as Player {0}", {std::to_string(unsigned(slot) + 1u)}));
    };
    cb.on_error = [this](const std::string &why) {
        show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_error", "Co-op: {0}", {why}));
    };
    cb.on_kicked = [this](const std::string &) {  // the host sends its reason in English
        coop_net_.close();
        coop_in_lobby_ = false;
        coop_hosting_ = false;
        coop_ready_ = false;
        coop_lobby_chat_.clear();
        coop_chat_input_.clear();
        if (coop_edit_field_ == 6) coop_edit_field_ = 0;
        show_toast(nocturne::i18n::tr("coop.err.kicked", "You were removed from this room"));
    };
    cb.on_peer_joined = [this](std::uint8_t slot, const coop::PeerInfo &p) {
        audio_.play(SoundCue::TabSwitch);
        show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_peer_joined", "{0} joined as Player {1}", {p.name, std::to_string(unsigned(slot) + 1u)}));
    };
    cb.on_peer_left = [this](std::uint8_t slot) {
        if (!coop_hosting_ && slot == 0) {
            coop_net_.close();
            coop_in_lobby_ = false;
            coop_hosting_ = false;
            coop_ready_ = false;
            coop_lobby_chat_.clear();
            coop_chat_input_.clear();
            if (coop_edit_field_ == 6) coop_edit_field_ = 0;
            show_toast(nocturne::i18n::tr("launcher.toast.coop_host_closed", "The host closed the co-op lobby"));
        } else if (slot > 0) {
            show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_peer_left", "Player {0} left the co-op lobby", {std::to_string(unsigned(slot) + 1u)}));
        }
    };
    cb.on_lobby_config = [this](const coop::LobbySettings &cfg) {
        const bool keep_pub = coop_settings_.is_public;
        const std::string keep_note = coop_settings_.room_note;
        coop_settings_ = cfg;
        coop_settings_.is_public = keep_pub;
        coop_settings_.room_note = keep_note;
    };
    cb.on_launch_together = [this](const coop::LobbySettings &cfg, std::uint16_t game_port,
                                   bool use_relay, const std::string &game_room_code) {
        if (game_running_) return;
        const GameId target_gid = (cfg.game == coop::GameKind::Koudelka) ? GameId::Koudelka
                                : (cfg.game == coop::GameKind::SH1) ? GameId::ShadowHearts1
                                : (cfg.game == coop::GameKind::SH3) ? GameId::FromTheNewWorld
                                : GameId::Covenant;
        if (active_game_ != target_gid || state_.game_id != target_gid) {
            select_game(target_gid, false);
        }
        coop::LaunchConfig lc;
        lc.enabled = true;
        lc.is_host = false;
        lc.player_name = global_cfg_.coop_player_name;
        if (use_relay && !game_room_code.empty() && !global_cfg_.coop_relay_url.empty()) {
            lc.relay_addr = global_cfg_.coop_relay_url;
            lc.room_code = game_room_code;
        } else {
            lc.relay_addr.clear();
            lc.room_code.clear();
            lc.direct_addr = coop_net_.peers()[0].direct_ep.valid()
                                 ? (coop::Endpoint{coop_net_.peers()[0].direct_ep.ipv4, game_port}.to_string())
                                 : coop_join_input_;
        }
        lc.settings = cfg;
        coop_net_.close();
        coop_in_lobby_ = false;
        coop_lobby_chat_.clear();
        launch_game_with_args(-1, coop::build_coop_cli_args(lc), true);
    };
    cb.on_chat_message = [this](std::uint8_t sender, const std::string &sname, const std::string &text) {
        if (text.empty()) return;
        coop::ChatLine ln;
        ln.sender_slot = sender;
        ln.sender_name = sname.empty() ? ("P" + std::to_string(unsigned(sender) + 1u)) : sname;
        ln.text = text;
        ln.received_ms = coop::steady_now_ms();
        coop_lobby_chat_.push_back(std::move(ln));
        if (coop_lobby_chat_.size() > 32u) {
            coop_lobby_chat_.erase(coop_lobby_chat_.begin(),
                                   coop_lobby_chat_.begin() + static_cast<std::ptrdiff_t>(coop_lobby_chat_.size() - 32u));
        }
    };
    cb.on_public_rooms_listed = [this](const std::vector<coop::PublicRoomInfo> &rooms) {
        coop_public_rooms_ = rooms;
    };
    cb.on_lan_room_found = [this](const coop::LanRoomInfo &info) {
        for (auto &r : coop_lan_rooms_) {
            if (r.endpoint == info.endpoint) { r = info; return; }
        }
        if (coop_lan_rooms_.size() < 6) coop_lan_rooms_.push_back(info);
    };
    coop_net_.set_callbacks(std::move(cb));
}

void LauncherApp::send_coop_lobby_chat() {
    if (!coop_in_lobby_ || coop_chat_input_.empty()) return;
    std::string msg = coop_chat_input_;
    while (!msg.empty() && msg.front() == ' ') msg.erase(msg.begin());
    while (!msg.empty() && msg.back() == ' ') msg.pop_back();
    coop_chat_input_.clear();
    if (msg.empty()) return;
    coop_net_.send_chat_message(msg);
    coop::ChatLine ln;
    ln.sender_slot = coop_net_.local_slot();
    ln.sender_name = global_cfg_.coop_player_name.empty() ? nocturne::i18n::tr("coop.you", "You") : global_cfg_.coop_player_name;
    ln.text = msg;
    ln.received_ms = coop::steady_now_ms();
    coop_lobby_chat_.push_back(std::move(ln));
    if (coop_lobby_chat_.size() > 32u) {
        coop_lobby_chat_.erase(coop_lobby_chat_.begin(),
                               coop_lobby_chat_.begin() + static_cast<std::ptrdiff_t>(coop_lobby_chat_.size() - 32u));
    }
}

void LauncherApp::poll_coop_lobby() {
    const std::uint64_t now = coop::steady_now_ms();
    if (page_ == Page::Coop && !coop_in_lobby_ && !global_cfg_.coop_relay_url.empty()) {
        if (!coop_callbacks_bound_) bind_coop_transport_callbacks();
        if (coop_last_public_poll_ms_ == 0 || now - coop_last_public_poll_ms_ >= 5000u) {
            coop_last_public_poll_ms_ = now;
            coop_net_.request_public_rooms(global_cfg_.coop_relay_url, coop_public_filter_);
        }
    }
    if (!coop_net_.is_open()) return;
    coop_net_.poll();

    // Relay handoff: wait for host's newly launched game process to register its live Relay room code,
    // then send LaunchTogether carrying that exact code to all guests before closing the lobby socket.
    if (coop_pending_relay_launch_) {
        if (coop_pending_live_code_.empty()) {
            std::ifstream ifs(coop_pending_code_file_, std::ios::binary);
            if (ifs.is_open()) {
                std::string raw;
                std::getline(ifs, raw);
                ifs.close();
                const std::string code = coop::normalize_room_code(raw);
                if (code.size() == 6) {
                    std::error_code ec;
                    std::filesystem::remove(coop_pending_code_file_, ec);
                    coop_pending_live_code_ = code;
                    coop_net_.send_launch_together(coop_settings_, coop_pending_game_port_, true, code);
                    coop_pending_resend_ms_ = now + 150;
                    coop_pending_close_ms_ = now + 900;
                    show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_synced", "Co-op synced. Your partners are joining room {0}", {coop::format_room_code_pretty(code)}));
                }
            }
            if (coop_pending_live_code_.empty() && !game_running_ && now - coop_pending_launch_start_ms_ > 400) {
                std::error_code ec;
                std::filesystem::remove(coop_pending_code_file_, ec);
                coop_pending_relay_launch_ = false;
                show_toast(nocturne::i18n::tr("launcher.toast.coop_exited", "The game closed before the room was synced. The lobby stays open."));
            } else if (coop_pending_live_code_.empty() && now - coop_pending_launch_start_ms_ > 20000) {
                std::error_code ec;
                std::filesystem::remove(coop_pending_code_file_, ec);
                coop_pending_relay_launch_ = false;
                show_toast(nocturne::i18n::tr("launcher.toast.coop_timeout", "The room sync took too long. The lobby stays open."));
            }
        } else {
            if (coop_pending_resend_ms_ != 0 && now >= coop_pending_resend_ms_) {
                coop_net_.send_launch_together(coop_settings_, coop_pending_game_port_, true, coop_pending_live_code_);
                coop_pending_resend_ms_ = (now + 150 < coop_pending_close_ms_) ? (now + 150) : 0;
            }
            // Close early once all guests have already left the lobby to launch their game, or after 900ms
            if ((coop_pending_close_ms_ != 0 && now >= coop_pending_close_ms_) ||
                coop_net_.connected_peer_count() <= 1) {
                coop_net_.close();
                coop_in_lobby_ = false;
                coop_hosting_ = false;
                coop_pending_relay_launch_ = false;
                coop_pending_live_code_.clear();
                coop_pending_close_ms_ = 0;
            }
        }
    }

    // Prune stale LAN beacons (> 8s old)
    coop_lan_rooms_.erase(
        std::remove_if(coop_lan_rooms_.begin(), coop_lan_rooms_.end(),
                       [now](const coop::LanRoomInfo &r) { return now - r.last_seen_ms > 8000; }),
        coop_lan_rooms_.end());
}

void LauncherApp::render_coop_lobby(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 26.0f;
    const float x0 = area.left + pad;
    const float x1 = area.right - pad;
    const float w = x1 - x0;
    const GameProfile &prof = game_profile(active_game_);
    const int max_p = (active_game_ == GameId::Koudelka) ? 3 : 4;
    coop_settings_.max_players = static_cast<std::uint8_t>(max_p);
    coop_settings_.campaign_name = global_cfg_.coop_campaign.empty() ? "nocturne_coop" : global_cfg_.coop_campaign;
    coop_settings_.game = (active_game_ == GameId::Koudelka) ? coop::GameKind::Koudelka
                        : (active_game_ == GameId::ShadowHearts1) ? coop::GameKind::SH1
                        : (active_game_ == GameId::FromTheNewWorld) ? coop::GameKind::SH3
                        : coop::GameKind::SH2;

    // Ensure callbacks are bound
    auto bind_coop_callbacks = [&]() { bind_coop_transport_callbacks(); };
    if (!coop_callbacks_bound_) bind_coop_transport_callbacks();

    auto draw_coop_card = [&](D2D1_RECT_F r) {
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 10.0f, 10.0f);
        if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.card_bg)) {
            rt->FillRoundedRectangle(rr, br);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, pal.border)) {
            rt->DrawRoundedRectangle(rr, br, 1.1f);
        }
    };
    auto coop_btn = [&](const std::string &id, const std::string &label, D2D1_RECT_F rect,
                        bool primary, std::function<void()> on_click) {
        draw_button(rt, id, rect, label,
                    primary ? with_a(pal.accent_crimson, 0.72f) : pal.card_bg,
                    primary ? pal.border_hi : pal.border,
                    primary ? pal.accent : pal.text, primary, std::move(on_click));
    };

    float y = area.top + 18.0f;
    draw_text(rt, nocturne::i18n::tr("launcher.coop.title", "NFG TURNSYNC CO-OP LOBBY [BETA]"),
              fmt_h1_, D2D1::RectF(x0, y, x1, y + 32.0f), pal.accent);
    y += 32.0f;
    const std::string coop_sub = (active_game_ == GameId::Koudelka)
        ? nocturne::i18n::tr_fmt("launcher.coop.subtitle_kdl", "{0}  •  Up to {1} Players  •  [BETA] Played live with 2, not yet with 3  •  Separate Co-op Saves", {std::string(prof.full_title), std::to_string(max_p)})
        : (nocturne::i18n::tr_fmt("launcher.coop.subtitle",
               "{0}  •  Up to {1} Players  •  0 ms Local Judgment Ring  •  Isolated Auto-Mirrored Co-op Saves",
               {std::string(prof.full_title), std::to_string(max_p)}) +
           "  •  " + nocturne::i18n::tr("launcher.coop.ps2_unverified", "[BETA - PS2 Unverified]"));
    draw_text(rt, coop_sub, fmt_small_, D2D1::RectF(x0, y, x1, y + 20.0f), pal.text_dim);
    y += 28.0f;

    const float col_gap = 18.0f;
    const float left_w = (w - col_gap) * 0.50f;
    const float rx0 = x0 + left_w + col_gap;
    const float right_w = x1 - rx0;
    const float panel_h = std::max(180.0f, area.bottom - y - 18.0f);
    const bool coop_compact = (panel_h < 500.0f);

    // --- LEFT COLUMN: Connection, Room Code, Public Visibility & Profile ---
    const float conn_h = std::min(292.0f, std::max(186.0f, panel_h * 0.56f));
    const D2D1_RECT_F conn_card{x0, y, x0 + left_w, y + conn_h};
    draw_coop_card(conn_card);
    const D2D1_RECT_F cclip{conn_card.left + 4.0f, conn_card.top + 4.0f, conn_card.right - 4.0f, conn_card.bottom - 4.0f};
    rt->PushAxisAlignedClip(cclip, D2D1_ANTIALIAS_MODE_ALIASED);
    has_clip_rect_ = true;
    active_clip_rect_ = cclip;
    float ly = conn_card.top + (coop_compact ? 8.0f : 12.0f);
    draw_text(rt, coop_in_lobby_
                      ? (coop_hosting_ ? nocturne::i18n::tr("launcher.coop.hosting_hdr", "HOSTING CO-OP ROOM")
                                       : nocturne::i18n::tr("launcher.coop.connected_hdr", "CONNECTED TO CO-OP ROOM"))
                      : nocturne::i18n::tr("launcher.coop.host_or_join", "HOST OR JOIN SESSION"),
              fmt_card_title_, D2D1::RectF(x0 + 16, ly, conn_card.right - 16, ly + 22), pal.accent);
    ly += coop_compact ? 21.0f : 26.0f;

    const float field_h = (conn_h < 250.0f) ? 20.0f : 24.0f;
    const float field_step = (conn_h < 250.0f) ? 23.0f : 29.0f;
    auto draw_field = [&](const std::string &id, const std::string &lbl, const std::string &val, int field_idx, float fy) {
        const bool editing = (coop_edit_field_ == field_idx);
        draw_text(rt, lbl, fmt_small_, D2D1::RectF(x0 + 16, fy, x0 + 132, fy + field_h), pal.text_dim);
        const D2D1_RECT_F box{x0 + 134, fy, conn_card.right - 16, fy + field_h};
        if (ID2D1SolidColorBrush *br = solid_brush(rt, editing ? col_rgba(32, 24, 48, 0.96f) : col_rgba(14, 13, 24, 0.88f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(box, 5, 5), br);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, editing ? pal.accent : pal.border)) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 5, 5), br, editing ? 1.5f : 1.0f);
        }
        std::string disp = val.empty()
            ? (field_idx == 3 ? nocturne::i18n::tr("launcher.coop.ph_relay", "(Optional: host:47191 for Room Codes)")
               : (field_idx == 5 ? nocturne::i18n::tr("launcher.coop.ph_note", "(Optional 40-char note)")
                                 : nocturne::i18n::tr("launcher.coop.ph_type", "(click to type)")))
            : val;
        if (editing) disp += "|";
        draw_text(rt, disp, fmt_small_, D2D1::RectF(box.left + 8, box.top + 2, box.right - 8, box.bottom - 2),
                  val.empty() && !editing ? pal.text_dim : pal.text,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        hits_.push_back({id, box, [this, field_idx]() {
            coop_edit_field_ = (coop_edit_field_ == field_idx) ? 0 : field_idx;
            if (coop_edit_field_ == 0) persist_global_config();
        }, nullptr, false});
        const char *ftip = (field_idx == 2) ? "Click to edit your display name shown to Co-op partners."
                         : (field_idx == 4) ? "Save folder name for isolated Co-op memory cards and states."
                         : (field_idx == 3) ? "Optional UDP relay address (host:47191) for 6-char room codes."
                         : (field_idx == 5) ? "Optional public room browser note (up to 40 characters)."
                                            : "Enter a 6-character Room Code or direct host IP:Port.";
        register_tooltip(box, nocturne::i18n::tr("launcher.tooltip." + id, ftip));
    };

    draw_field("coop_f_name", nocturne::i18n::tr("launcher.coop.f_name", "Player Name"), global_cfg_.coop_player_name, 2, ly); ly += field_step;
    draw_field("coop_f_camp", nocturne::i18n::tr("launcher.coop.f_camp", "Campaign Save"), global_cfg_.coop_campaign, 4, ly); ly += field_step;
    draw_field("coop_f_relay", nocturne::i18n::tr("launcher.coop.f_relay", "Relay Server"), global_cfg_.coop_relay_url, 3, ly); ly += field_step;
    draw_field("coop_f_join", nocturne::i18n::tr("launcher.coop.f_join", "Code or IP:Port"), coop_join_input_, 1, ly); ly += field_step;
    draw_field("coop_f_note", nocturne::i18n::tr("launcher.coop.f_note", "Public Note"), coop_room_note_, 5, ly); ly += field_step + 2.0f;

    // Public Room toggle (Default Private; auto-unlists on Launch Together)
    {
        draw_text(rt, nocturne::i18n::tr("launcher.coop.list_public", "List in Public Browser (waiting lobby only)"), fmt_small_,
                  D2D1::RectF(x0 + 16, ly + 2, conn_card.right - 108, ly + field_h), pal.text_dim);
        coop_btn("coop_tog_public",
                 coop_settings_.is_public ? nocturne::i18n::tr("launcher.coop.public", "PUBLIC")
                                          : nocturne::i18n::tr("launcher.coop.private", "PRIVATE"),
                 D2D1::RectF(conn_card.right - 100, ly, conn_card.right - 16, ly + field_h),
                 coop_settings_.is_public,
                 [this]() {
                     coop_settings_.is_public = !coop_settings_.is_public;
                     coop_settings_.room_note = coop_room_note_;
                     if (coop_in_lobby_ && coop_hosting_) {
                         coop_net_.set_room_public(coop_settings_.is_public, coop_room_note_);
                         show_toast(coop_settings_.is_public ? nocturne::i18n::tr("launcher.toast.coop_public", "The room is listed in the public browser") : nocturne::i18n::tr("launcher.toast.coop_private", "The room is private (code only)"));
                     }
                 });
        ly += field_h + 4.0f;
    }

    const float conn_btn_y = std::min(ly, conn_card.bottom - 38.0f);
    const float conn_btn_h = std::min(34.0f, conn_card.bottom - conn_btn_y - 6.0f);
    const float btn_w = (left_w - 44.0f) * 0.5f;
    if (!coop_in_lobby_) {
        coop_btn("coop_host_btn", nocturne::i18n::tr("launcher.coop.host_btn", "Host Co-op Room"),
                 D2D1::RectF(x0 + 16, conn_btn_y, x0 + 16 + btn_w, conn_btn_y + conn_btn_h), true,
                 [this, bind_coop_callbacks]() {
                     persist_global_config();
                     bind_coop_callbacks();
                     coop_settings_.room_note = coop_room_note_;
                     coop_lobby_chat_.clear();
                     if (coop_net_.host_room(global_cfg_.coop_player_name, coop_settings_, global_cfg_.coop_relay_url)) {
                         coop_in_lobby_ = true;
                         coop_hosting_ = true;
                         coop_ready_ = true;
                         show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_hosting", "Hosting co-op room {0}", {coop::format_room_code_pretty(coop_net_.room_code())}));
                     } else {
                         show_toast(nocturne::i18n::tr("launcher.toast.coop_port", "Could not open the co-op network port (UDP)"));
                     }
                 });
        coop_btn("coop_join_btn", nocturne::i18n::tr("launcher.coop.join_btn", "Join Room / IP"),
                 D2D1::RectF(x0 + 28 + btn_w, conn_btn_y, conn_card.right - 16, conn_btn_y + conn_btn_h), false,
                 [this, bind_coop_callbacks]() {
                     persist_global_config();
                     bind_coop_callbacks();
                     coop_lobby_chat_.clear();
                     const std::string norm = coop::normalize_room_code(coop_join_input_);
                     const bool looks_code = (norm.size() == 6 && coop_join_input_.find('.') == std::string::npos &&
                                              coop_join_input_.find(':') == std::string::npos);
                     if (looks_code && !global_cfg_.coop_relay_url.empty()) {
                         coop_net_.join_by_code(global_cfg_.coop_player_name, norm, global_cfg_.coop_relay_url);
                         show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_joining", "Joining room {0}...", {coop::format_room_code_pretty(norm)}));
                     } else {
                         coop_net_.join_direct(global_cfg_.coop_player_name, coop_join_input_);
                         show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_connecting", "Connecting to {0}...", {coop_join_input_}));
                     }
                 });
    } else {
        const std::string code_lbl = nocturne::i18n::tr_fmt("launcher.coop.code_port", "Code: {0}  (Port {1})", {coop::format_room_code_pretty(coop_net_.room_code()), std::to_string(coop_net_.local_port())});
        coop_btn("coop_copy_code", code_lbl, D2D1::RectF(x0 + 16, conn_btn_y, x0 + 16 + btn_w, conn_btn_y + conn_btn_h), false,
                 [this]() {
                     const std::string code = coop_net_.room_code();
                     if (code.empty()) {
                         show_toast(nocturne::i18n::tr("launcher.toast.coop_lan_code", "This LAN room uses your local IP and has no room code"));
                         return;
                     }
                     const std::string txt = coop::format_room_code_pretty(code);
                     if (OpenClipboard(hwnd_)) {
                         EmptyClipboard();
                         HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, txt.size() + 1);
                         if (hg) {
                             std::memcpy(GlobalLock(hg), txt.c_str(), txt.size() + 1);
                             GlobalUnlock(hg);
                             SetClipboardData(CF_TEXT, hg);
                         }
                         CloseClipboard();
                     }
                     show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_copied", "Room code copied: {0}", {txt}));
                 });
        coop_btn("coop_leave_btn", nocturne::i18n::tr("launcher.coop.leave_btn", "Leave Room"),
                 D2D1::RectF(x0 + 28 + btn_w, conn_btn_y, conn_card.right - 16, conn_btn_y + conn_btn_h), false,
                 [this]() {
                     coop_net_.close();
                     coop_in_lobby_ = false;
                     coop_hosting_ = false;
                     coop_ready_ = false;
                     coop_lobby_chat_.clear();
                     coop_chat_input_.clear();
                     if (coop_edit_field_ == 6) coop_edit_field_ = 0;
                     coop_last_public_poll_ms_ = 0;
                     show_toast(nocturne::i18n::tr("launcher.toast.coop_left", "You left the co-op lobby"));
                 });
    }

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();

    // --- LEFT BOTTOM: Public Room Browser + LAN Discovery (when browsing) OR Lobby Chat (when in room) ---
    const D2D1_RECT_F lan_card{x0, conn_card.bottom + 12.0f, x0 + left_w, area.bottom - 18.0f};
    draw_coop_card(lan_card);
    const D2D1_RECT_F lclip{lan_card.left + 4.0f, lan_card.top + 4.0f, lan_card.right - 4.0f, lan_card.bottom - 4.0f};
    rt->PushAxisAlignedClip(lclip, D2D1_ANTIALIAS_MODE_ALIASED);
    has_clip_rect_ = true;
    active_clip_rect_ = lclip;
    float dly = lan_card.top + 12.0f;

    if (coop_in_lobby_) {
        draw_text(rt, nocturne::i18n::tr("launcher.coop.chat_hdr", "ROOM CHAT  (Type below or press F8 in-game)"),
                  fmt_card_title_, D2D1::RectF(x0 + 16, dly, lan_card.right - 16, dly + 22), pal.accent);
        dly += 26.0f;

        const float input_y = lan_card.bottom - 38.0f;
        const float log_bottom = input_y - 8.0f;
        const float line_h = 20.0f;
        const int max_vis = std::max(1, static_cast<int>((log_bottom - dly) / line_h));
        if (coop_lobby_chat_.empty()) {
            draw_text(rt, nocturne::i18n::tr("launcher.coop.chat_empty", "No messages yet. Coordinate party slots, disc/save, or ready-up here!"),
                      fmt_small_, D2D1::RectF(x0 + 16, dly, lan_card.right - 16, dly + 36), pal.text_dim);
        } else {
            const std::size_t start_i = (coop_lobby_chat_.size() > static_cast<std::size_t>(max_vis))
                                            ? (coop_lobby_chat_.size() - static_cast<std::size_t>(max_vis))
                                            : 0u;
            for (std::size_t i = start_i; i < coop_lobby_chat_.size() && dly + line_h <= log_bottom + 2.0f; ++i) {
                const auto &ln = coop_lobby_chat_[i];
                const std::string txt = ln.sender_name + ": " + ln.text;
                draw_text(rt, txt, fmt_small_, D2D1::RectF(x0 + 16, dly, lan_card.right - 16, dly + line_h),
                          ln.sender_slot == coop_net_.local_slot() ? pal.accent : pal.text);
                dly += line_h;
            }
        }

        // Chat input box + Send button
        const bool chat_ed = (coop_edit_field_ == 6);
        const D2D1_RECT_F cbox{x0 + 16, input_y, lan_card.right - 88, input_y + 26};
        if (ID2D1SolidColorBrush *br = solid_brush(rt, chat_ed ? col_rgba(32, 24, 48, 0.96f) : col_rgba(14, 13, 24, 0.88f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(cbox, 5, 5), br);
        }
        if (ID2D1SolidColorBrush *br = solid_brush(rt, chat_ed ? pal.accent : pal.border)) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(cbox, 5, 5), br, chat_ed ? 1.5f : 1.0f);
        }
        std::string cdisp = coop_chat_input_.empty() && !chat_ed
            ? nocturne::i18n::tr("launcher.coop.chat_ph", "Click to type message...")
            : (coop_chat_input_ + (chat_ed ? "|" : ""));
        draw_text(rt, cdisp, fmt_small_, D2D1::RectF(cbox.left + 8, cbox.top + 4, cbox.right - 8, cbox.bottom - 2),
                  coop_chat_input_.empty() && !chat_ed ? pal.text_dim : pal.text);
        hits_.push_back({"coop_f_chat", cbox, [this]() {
            coop_edit_field_ = (coop_edit_field_ == 6) ? 0 : 6;
        }, nullptr, false});
        coop_btn("coop_chat_send", nocturne::i18n::tr("launcher.coop.send_btn", "Send"),
                 D2D1::RectF(lan_card.right - 80, input_y, lan_card.right - 16, input_y + 26), true,
                 [this]() { send_coop_lobby_chat(); });
    } else {
        draw_text(rt, nocturne::i18n::tr_fmt("launcher.coop.rooms_hdr", "PUBLIC ROOMS ({0})  &  LAN ({1})",
                      {std::to_string(coop_public_rooms_.size()), std::to_string(coop_lan_rooms_.size())}),
                  fmt_card_title_, D2D1::RectF(x0 + 16, dly, lan_card.right - 122, dly + 22), pal.accent);
        coop_btn("coop_pub_refresh", nocturne::i18n::tr("launcher.tools.refresh", "Refresh"),
                 D2D1::RectF(lan_card.right - 116, dly - 2, lan_card.right - 16, dly + 22), false,
                 [this]() {
                     if (global_cfg_.coop_relay_url.empty()) {
                         show_toast(nocturne::i18n::tr("launcher.toast.coop_need_relay", "Enter a relay server address above to see public rooms"));
                         return;
                     }
                     coop_last_public_poll_ms_ = coop::steady_now_ms();
                     coop_net_.request_public_rooms(global_cfg_.coop_relay_url, coop_public_filter_);
                     show_toast(nocturne::i18n::tr("launcher.toast.coop_refreshing", "Refreshing public rooms..."));
                 });
        dly += 26.0f;

        // Game filter pills: All / KDL / SH1 / SH2 / SH3
        struct FilterPill { std::uint8_t val; const char *lbl; };
        static constexpr FilterPill kFilters[5] = {
            {0xFFu, "All"}, {0u, "KDL"}, {1u, "SH1"}, {2u, "SH2"}, {3u, "SH3"}
        };
        float fx = x0 + 16.0f;
        const float fw = (left_w - 32.0f - 4.0f * 6.0f) / 5.0f;
        for (int fi = 0; fi < 5; ++fi) {
            const bool active = (coop_public_filter_ == kFilters[fi].val);
            coop_btn("coop_flt_" + std::to_string(fi), fi == 0 ? nocturne::i18n::tr("launcher.coop.filter_all", "All") : std::string(kFilters[fi].lbl),
                     D2D1::RectF(fx, dly, fx + fw, dly + 22.0f), active,
                     [this, fv = kFilters[fi].val]() {
                         coop_public_filter_ = fv;
                         coop_last_public_poll_ms_ = coop::steady_now_ms();
                         if (!global_cfg_.coop_relay_url.empty()) {
                             coop_net_.request_public_rooms(global_cfg_.coop_relay_url, coop_public_filter_);
                         }
                     });
            fx += fw + 6.0f;
        }
        dly += 28.0f;

        auto game_short = [](coop::GameKind gk) -> const char * {
            switch (gk) {
            case coop::GameKind::Koudelka: return "KDL";
            case coop::GameKind::SH1: return "SH1";
            case coop::GameKind::SH3: return "SH3";
            default: return "SH2";
            }
        };
        auto to_game_id = [](coop::GameKind gk) -> GameId {
            switch (gk) {
            case coop::GameKind::Koudelka: return GameId::Koudelka;
            case coop::GameKind::SH1: return GameId::ShadowHearts1;
            case coop::GameKind::SH3: return GameId::FromTheNewWorld;
            default: return GameId::Covenant;
            }
        };

        if (coop_public_rooms_.empty() && coop_lan_rooms_.empty()) {
            draw_text(rt, nocturne::i18n::tr("launcher.coop.rooms_empty", "No open rooms right now.\nSet your room to Public and host it so others can find you."),
                      fmt_small_, D2D1::RectF(x0 + 16, dly, lan_card.right - 16, dly + 52), pal.text_dim);
        } else {
            for (std::size_t i = 0; i < coop_public_rooms_.size() && dly + 32.0f < lan_card.bottom - 8.0f; ++i) {
                const auto &rm = coop_public_rooms_[i];
                std::string lbl = std::string("[") + game_short(rm.game) + "] " + rm.host_name +
                                  " (" + std::to_string(rm.player_count) + "/" + std::to_string(rm.max_players) + ")";
                if (!rm.note.empty()) lbl += " — " + rm.note;
                coop_btn("coop_pub_" + std::to_string(i), lbl,
                         D2D1::RectF(x0 + 16, dly, lan_card.right - 16, dly + 28.0f), false,
                         [this, rm, to_game_id, bind_coop_callbacks]() {
                             const GameId gid = to_game_id(rm.game);
                             const LauncherPaths tp = resolve_paths(state_.paths.root_dir, gid);
                             if (!std::filesystem::exists(tp.game_dll) && !std::filesystem::exists(tp.game_exe)) {
                                 show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_need_game", "Install {0} first to join this room", {game_profile(gid).full_title}));
                                 return;
                             }
                             if (active_game_ != gid || state_.game_id != gid) {
                                 select_game(gid, false);
                             }
                             coop_join_input_ = rm.room_code;
                             coop_lobby_chat_.clear();
                             bind_coop_callbacks();
                             coop_net_.join_by_code(global_cfg_.coop_player_name, rm.room_code, global_cfg_.coop_relay_url);
                             show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_join_public", "Joining {0}'s room ({1})...", {rm.host_name, coop::format_room_code_pretty(rm.room_code)}));
                         });
                dly += 33.0f;
            }
            for (std::size_t i = 0; i < coop_lan_rooms_.size() && dly + 32.0f < lan_card.bottom - 8.0f; ++i) {
                const auto &rm = coop_lan_rooms_[i];
                const std::string lbl = std::string("[LAN] ") + rm.host_name + "  •  " + rm.campaign_name + " (" +
                                        std::to_string(rm.player_count) + "/" + std::to_string(rm.max_players) + ")";
                coop_btn("coop_lan_" + std::to_string(i), lbl,
                         D2D1::RectF(x0 + 16, dly, lan_card.right - 16, dly + 28.0f), false,
                         [this, rm, bind_coop_callbacks]() {
                             coop_join_input_ = rm.endpoint.to_string();
                             coop_lobby_chat_.clear();
                             bind_coop_callbacks();
                             coop_net_.join_direct(global_cfg_.coop_player_name, coop_join_input_);
                             show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_join_lan", "Joining {0} on the local network...", {rm.host_name}));
                         });
                dly += 33.0f;
            }
        }
    }

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();

    // --- RIGHT COLUMN: Party Roster, Slot Split, Rules & Launch Together ---
    const D2D1_RECT_F right_card{rx0, y, rx0 + right_w, area.bottom - 18.0f};
    draw_coop_card(right_card);
    const D2D1_RECT_F launch_r{rx0 + 16, right_card.bottom - 52.0f, right_card.right - 16, right_card.bottom - 14.0f};
    const D2D1_RECT_F rclip{right_card.left + 4.0f, right_card.top + 4.0f, right_card.right - 4.0f, launch_r.top - 6.0f};
    rt->PushAxisAlignedClip(rclip, D2D1_ANTIALIAS_MODE_ALIASED);
    has_clip_rect_ = true;
    active_clip_rect_ = rclip;
    float ry = right_card.top + (coop_compact ? 10.0f : 14.0f);
    draw_text(rt, nocturne::i18n::tr("launcher.coop.roster_hdr", "PARTY ROSTER & TURN-AUTHORITY SPLIT"),
              fmt_card_title_, D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 22), pal.accent);
    ry += coop_compact ? 22.0f : 28.0f;

    const float peer_h = coop_compact ? 26.0f : 32.0f;
    const float peer_step = coop_compact ? 30.0f : 38.0f;
    const auto &peers = coop_net_.peers();
    for (int i = 0; i < max_p; ++i) {
        const bool conn = coop_in_lobby_ ? peers[i].connected : (i == 0);
        const std::string pname = conn ? (coop_in_lobby_ ? peers[i].name : global_cfg_.coop_player_name)
                                       : nocturne::i18n::tr("launcher.coop.open_slot", "Open Slot");
        const std::string meta = conn
            ? ((i == 0 ? nocturne::i18n::tr("launcher.coop.role_host", "HOST")
                       : (peers[i].ready ? nocturne::i18n::tr("launcher.coop.role_ready", "READY")
                                         : nocturne::i18n::tr("launcher.coop.role_waiting", "WAITING"))) +
               (peers[i].rtt_ms > 0 ? ("  •  " + std::to_string(peers[i].rtt_ms) + " ms") : std::string()))
            : nocturne::i18n::tr("launcher.coop.waiting_partner", "Waiting for partner...");
        const D2D1_RECT_F pr{rx0 + 16, ry, right_card.right - 16, ry + peer_h};
        if (ID2D1SolidColorBrush *br = solid_brush(rt, conn ? col_rgba(26, 22, 42, 0.90f) : col_rgba(14, 13, 22, 0.55f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(pr, 6, 6), br);
        }
        const bool show_kick = (coop_in_lobby_ && coop_hosting_ && i >= 1 && conn);
        const float meta_right = show_kick ? (pr.right - 68.0f) : (pr.right - 10.0f);
        draw_text(rt, "P" + std::to_string(i + 1) + "  " + pname, fmt_body_,
                  D2D1::RectF(pr.left + 10, pr.top + 3, meta_right - 130, pr.bottom - 3), conn ? pal.text : pal.text_dim);
        draw_text(rt, meta, fmt_small_,
                  D2D1::RectF(meta_right - 130, pr.top + 5, meta_right, pr.bottom - 3), conn ? pal.accent : pal.text_dim);
        if (show_kick) {
            coop_btn("coop_kick_" + std::to_string(i), nocturne::i18n::tr("launcher.coop.kick_btn", "Kick"),
                     D2D1::RectF(pr.right - 60, pr.top + 3, pr.right - 6, pr.bottom - 3), false,
                     [this, i, pname]() {
                         coop_net_.kick_peer(static_cast<std::uint8_t>(i));
                         show_toast(nocturne::i18n::tr_fmt("launcher.toast.coop_kick_done", "Kicked {0} from this room", {pname}));
                     });
        }
        ry += peer_step;
    }

    ry += coop_compact ? 3.0f : 6.0f;
    draw_text(rt, nocturne::i18n::tr("launcher.coop.slot_hdr", "BATTLE PARTY SLOT OWNERSHIP (CLICK TO ASSIGN)"), fmt_small_,
              D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 18), pal.text_dim);
    ry += coop_compact ? 19.0f : 22.0f;
    const float sw = (right_w - 32.0f - (max_p - 1) * 8.0f) / static_cast<float>(max_p);
    static constexpr const char *kKoudelkaSlots[3] = {"Koudelka", "Edward", "James"};
    for (int s = 0; s < max_p; ++s) {
        const float sx = rx0 + 16.0f + s * (sw + 8.0f);
        const std::string slot_name = (coop_settings_.game == coop::GameKind::Koudelka && s < 3)
                                          ? std::string(kKoudelkaSlots[s])
                                          : (nocturne::i18n::tr("launcher.saves.slot", "Slot") + " " + std::to_string(s + 1));
        const std::string slbl = slot_name + ": P" + std::to_string((coop_settings_.slot_owner[s] % max_p) + 1);
        coop_btn("coop_slot_" + std::to_string(s), slbl, D2D1::RectF(sx, ry, sx + sw, ry + (coop_compact ? 25.0f : 30.0f)), false,
                 [this, s, max_p]() {
                     coop_settings_.slot_owner[s] = static_cast<std::uint8_t>((coop_settings_.slot_owner[s] + 1) % max_p);
                     if (coop_in_lobby_ && coop_hosting_) coop_net_.broadcast_lobby_config(coop_settings_);
                 });
    }
    ry += coop_compact ? 31.0f : 40.0f;

    // Signature Co-op feature toggles
    const float tog_step = coop_compact ? 26.0f : 32.0f;
    const float tog_h = coop_compact ? 22.0f : 26.0f;
    auto draw_coop_toggle = [&](const std::string &id, const std::string &lbl, bool &flag) {
        const D2D1_RECT_F tr{rx0 + 16, ry, right_card.right - 16, ry + tog_h};
        draw_text(rt, lbl, fmt_small_, D2D1::RectF(tr.left, tr.top + 2, tr.right - 70, tr.bottom), pal.text);
        coop_btn(id, flag ? nocturne::i18n::tr("qm.common.on", "ON") : nocturne::i18n::tr("qm.common.off", "OFF"),
                 D2D1::RectF(tr.right - 64, tr.top, tr.right, tr.bottom), flag,
                 [this, &flag]() {
                     flag = !flag;
                     if (coop_in_lobby_ && coop_hosting_) coop_net_.broadcast_lobby_config(coop_settings_);
                 });
        ry += tog_step;
    };
    draw_coop_toggle("coop_tog_auto", nocturne::i18n::tr("launcher.coop.tog_auto", "Auto Battle-Turn Authority"), coop_settings_.auto_battle_turn);
    if (active_game_ != GameId::Koudelka) {
        draw_coop_toggle("coop_tog_relay", nocturne::i18n::tr("launcher.coop.tog_relay", "Relay Combos (Mid-Combo Ring Baton Pass)"), coop_settings_.relay_combos);
    }
    draw_coop_toggle("coop_tog_hud", nocturne::i18n::tr("launcher.coop.tog_hud", "Turn Spotlight HUD & Partner Callouts"), coop_settings_.show_hud);
    draw_coop_toggle("coop_tog_mc", nocturne::i18n::tr("launcher.coop.tog_mc", "Auto-Mirror Isolated Co-op Memory Card"), coop_settings_.mirror_memcard);

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();

    // Bottom primary action: Launch Together (Host) or Toggle Ready (Guest)
    if (!coop_in_lobby_ || coop_hosting_) {
        coop_btn("coop_launch_btn",
                 coop_in_lobby_ ? nocturne::i18n::tr("launcher.coop.launch_together", "LAUNCH CO-OP TOGETHER")
                                : nocturne::i18n::tr("launcher.coop.start_hosted", "START HOSTED CO-OP SESSION"),
                 launch_r, true,
                 [this]() {
                     if (game_running_ || coop_pending_relay_launch_) return;
                     persist_global_config();
                     const bool in_hosted_lobby = (coop_in_lobby_ && coop_hosting_);
                     const bool relay_mode = in_hosted_lobby ? coop_net_.using_relay()
                                                             : !global_cfg_.coop_relay_url.empty();
                     // During Relay handoff the Launcher keeps its lobby socket open while waiting for the
                     // game process to register a fresh Relay room code. Use a distinct UDP port so Windows
                     // never routes the RelayRoomCreated reply back to the Launcher socket instead of the game.
                     const std::uint16_t game_port = (in_hosted_lobby && relay_mode && coop_net_.local_port() == coop::kDefaultGamePort)
                                                         ? static_cast<std::uint16_t>(coop::kDefaultGamePort + 1u)
                                                         : coop::kDefaultGamePort;
                     coop::LaunchConfig lc;
                     lc.enabled = true;
                     lc.is_host = true;
                     lc.player_name = global_cfg_.coop_player_name;
                     lc.relay_addr = relay_mode ? global_cfg_.coop_relay_url : std::string();
                     lc.local_port = game_port;
                     lc.settings = coop_settings_;

                     if (in_hosted_lobby && relay_mode) {
                         const std::filesystem::path code_path = state_.paths.root_dir / "coop_launch_code.tmp";
                         std::error_code ec;
                         std::filesystem::remove(code_path, ec);
                         lc.code_out_file = code_path.string();
                         coop_pending_relay_launch_ = true;
                         coop_pending_code_file_ = lc.code_out_file;
                         coop_pending_game_port_ = game_port;
                         coop_pending_launch_start_ms_ = coop::steady_now_ms();
                         coop_pending_live_code_.clear();
                         coop_pending_resend_ms_ = 0;
                         coop_pending_close_ms_ = 0;
                         show_toast(nocturne::i18n::tr("launcher.toast.coop_launching", "Starting co-op and sending the room code to your partners..."));
                         launch_game_with_args(-1, coop::build_coop_cli_args(lc), true);
                     } else {
                         if (in_hosted_lobby) {
                             for (int burst = 0; burst < 3; ++burst) {
                                 coop_net_.send_launch_together(coop_settings_, game_port, false, "");
                                 if (burst < 2) {
                                     Sleep(80);
                                     coop_net_.poll();
                                 }
                             }
                             Sleep(120);
                         }
                         coop_net_.close();
                         coop_in_lobby_ = false;
                         coop_hosting_ = false;
                         launch_game_with_args(-1, coop::build_coop_cli_args(lc), true);
                     }
                 });
    } else {
        coop_btn("coop_ready_btn", coop_ready_ ? nocturne::i18n::tr("launcher.coop.ready_wait", "READY! (Waiting for Host)") : nocturne::i18n::tr("launcher.coop.ready_up", "CLICK TO READY UP"),
                 launch_r, coop_ready_,
                 [this]() {
                     coop_ready_ = !coop_ready_;
                     coop_net_.set_ready(coop_ready_);
                 });
    }
}


}  // namespace launcher

#endif
