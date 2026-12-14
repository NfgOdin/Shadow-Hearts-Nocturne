// Written by NFG.
// The launcher's RetroAchievements page: sign in once (the token is kept, never the password), then show the
// player's RA list for this game as the engine last saw it (<root>/user/ra/<game>.json), with RA's badges.
//
// RetroAchievements' terms bind this page (.agents/rules/retroachievements-compliance.md): casual only, RA's sets
// shown as they are, titles and descriptions only (never trigger logic), badges cached on this PC for the player's
// own use, and port problems go to our GitHub, not to RA.
#include "launcher_internal.hpp"

#include "../host/build_stamp.hpp"
#include "../host/ra_credentials.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>

#ifdef _WIN32
#include <shellapi.h>

namespace launcher {
namespace {

namespace ra = nocturne::ra;

// Repaints the launcher when an answer arrives, so the page updates without the animation timer running.
class RepaintingTransport final : public ra::Transport {
public:
    RepaintingTransport(std::unique_ptr<ra::Transport> inner, HWND hwnd) : inner_(std::move(inner)), hwnd_(hwnd) {}
    void send(const ra::HttpRequest &request, std::function<void(ra::HttpResponse)> done) override {
        HWND hwnd = hwnd_;
        inner_->send(request, [hwnd, done = std::move(done)](ra::HttpResponse r) {
            done(std::move(r));
            if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
        });
    }
    void stop() override { inner_->stop(); }

private:
    std::unique_ptr<ra::Transport> inner_;
    HWND hwnd_;
};

std::string ra_agent() { return ra::user_agent(nocturne_build_version, nocturne_build_commit); }

// RA badge names are numbers; anything else in the cached list is ignored rather than used in a path or URL.
bool badge_name_ok(const std::string &b) {
    if (b.empty() || b.size() > 16) return false;
    return std::all_of(b.begin(), b.end(), [](unsigned char c) { return std::isalnum(c) != 0; });
}

}  // namespace

std::filesystem::path LauncherApp::ra_badge_file(const std::string &badge, bool locked) {
    if (!badge_name_ok(badge)) return {};
    const std::filesystem::path dir = state_.paths.root_dir / "user" / "ra" / "badges";
    const std::string name = badge + (locked ? "_lock.png" : ".png");
    const std::filesystem::path file = dir / name;
    std::error_code ec;
    if (std::filesystem::is_regular_file(file, ec)) return file;
    if (!ra_badge_requested_.insert(name).second) return {};
    if (!ra_badge_net_) ra_badge_net_ = std::make_unique<RepaintingTransport>(ra::make_winhttp_transport(ra_agent()), hwnd_);
    ra::HttpRequest req;
    req.url = "https://media.retroachievements.org/Badge/" + name;
    ra_badge_net_->send(req, [dir, file](ra::HttpResponse r) {
        // A PNG or nothing: never keep an error page under a badge's name.
        if (r.status != 200 || r.body.size() < 8 || r.body.compare(0, 4, "\x89PNG") != 0) return;
        std::error_code ec2;
        std::filesystem::create_directories(dir, ec2);
        std::filesystem::path tmp = file;
        tmp += ".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return;
            out.write(r.body.data(), static_cast<std::streamsize>(r.body.size()));
            if (!out) return;
        }
        std::filesystem::rename(tmp, file, ec2);
        if (ec2) std::filesystem::remove(tmp, ec2);
    });
    return {};
}

void LauncherApp::ra_refresh_account() {
    ra_account_checked_ = true;
    ra_account_.clear();
    if (auto c = ra::load_credentials(ra::credentials_path(state_.paths.root_dir))) ra_account_ = c->user;
}

void LauncherApp::ra_begin_login() {
    if (ra_login_ || ra_user_input_.empty() || ra_pass_input_.empty()) return;
    ra_edit_field_ = 0;
    auto net = std::make_unique<RepaintingTransport>(ra::make_winhttp_transport(ra_agent()), hwnd_);
    ra_login_ = std::make_unique<ra::Session>(ra::Console::Ps2, std::move(net),
                                              [](std::uint32_t, std::uint8_t *, std::uint32_t) -> std::uint32_t { return 0; });
    ra_login_->login_with_password(ra_user_input_, ra_pass_input_);
    // The password is sent once and not kept anywhere.
    std::fill(ra_pass_input_.begin(), ra_pass_input_.end(), '\0');
    ra_pass_input_.clear();
    ra_status_ = nocturne::i18n::tr("launcher.ra.signing_in", "Logging in...");
    ra_status_bad_ = false;
}

void LauncherApp::ra_poll_login() {
    if (!ra_login_) return;
    for (const auto &e : ra_login_->take_events()) {
        if (e.kind == ra::Event::Kind::LoggedIn) {
            const ra::Credentials c{ra_login_->account_name(), ra_login_->token()};
            if (!c.user.empty() && !c.token.empty() &&
                ra::save_credentials(ra::credentials_path(state_.paths.root_dir), c)) {
                ra_status_ = nocturne::i18n::tr_fmt("launcher.ra.signed_in",
                                                    "Logged in as {0}. Start the game to load its achievements.", {e.text});
                ra_status_bad_ = false;
                audio_.play(SoundCue::Click);
            } else {
                ra_status_ = nocturne::i18n::tr("launcher.ra.save_failed", "Logged in, but the login could not be saved on this PC.");
                ra_status_bad_ = true;
            }
            ra_login_.reset();
            ra_refresh_account();
            return;
        }
        if (e.kind == ra::Event::Kind::LoginFailed) {
            ra_status_ = nocturne::i18n::tr_fmt("launcher.ra.sign_in_failed", "Login failed: {0}", {e.text});
            ra_status_bad_ = true;
            ra_login_.reset();
            return;
        }
    }
}

void LauncherApp::ra_logout() {
    ra::forget_credentials(ra::credentials_path(state_.paths.root_dir));
    ra_refresh_account();
    ra_status_ = nocturne::i18n::tr("launcher.ra.signed_out", "Logged out. The game stops using RetroAchievements next time it starts.");
    ra_status_bad_ = false;
}

bool LauncherApp::ra_handle_char(wchar_t ch) {
    if (page_ != Page::Trophies || ra_edit_field_ == 0) return false;
    std::string &target = (ra_edit_field_ == 1) ? ra_user_input_ : ra_pass_input_;
    const std::size_t max_len = (ra_edit_field_ == 1) ? 32 : 128;
    if (ch == L'\b') {
        if (!target.empty()) target.pop_back();
    } else if (ch == L'\t') {
        ra_edit_field_ = (ra_edit_field_ == 1) ? 2 : 1;
    } else if (ch == L'\r') {
        if (ra_edit_field_ == 1) ra_edit_field_ = 2;
        else ra_begin_login();
    } else if (ch == 27) {
        ra_edit_field_ = 0;
    } else if (ch >= 32 && ch < 127 && target.size() < max_len) {
        target.push_back(static_cast<char>(ch));
    }
    return true;
}

void LauncherApp::render_trophies(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    if (!ra_account_checked_) ra_refresh_account();
    ra_poll_login();

    const float pad = 22.0f;
    const float x = area.left + pad;
    const float w = area.right - area.left - pad * 2.0f;
    float y = area.top + 14.0f;
    const int tot = static_cast<int>(state_.trophies.size());

    // 1. Title line: RetroAchievements, the game, progress and points.
    draw_text(rt, "RetroAchievements", fmt_h1_, D2D1::RectF(x, y, x + 260, y + 30), pal.accent);
    {
        std::string sub = state_.ra_game_title.empty() ? std::string(game_profile(active_game_).full_title) : state_.ra_game_title;
        if (tot > 0) {
            const int pct = state_.trophies_unlocked * 100 / tot;
            sub += "  •  " + nocturne::i18n::tr_fmt("launcher.ra.progress", "{0} / {1} unlocked ({2}%)  •  {3} / {4} points",
                                                     {std::to_string(state_.trophies_unlocked), std::to_string(tot), std::to_string(pct),
                                                      std::to_string(state_.ra_points_unlocked), std::to_string(state_.ra_points_total)});
        }
        draw_text(rt, sub, fmt_body_, D2D1::RectF(x + 264, y + 6, x + w, y + 28), pal.text_dim);
    }
    y += 40.0f;

    // 2. Account bar: the login form, or who is logged in with a Log out button.
    {
        const D2D1_RECT_F bar{x, y, x + w, y + 44.0f};
        if (ID2D1SolidColorBrush *b = solid_brush(rt, pal.card_bg)) rt->FillRoundedRectangle(D2D1::RoundedRect(bar, 9, 9), b);
        if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border, 0.6f))) rt->DrawRoundedRectangle(D2D1::RoundedRect(bar, 9, 9), b, 1.0f);
        const float by = bar.top + 9.0f, bh = 26.0f;
        float bx = bar.left + 12.0f;
        if (!ra_account_.empty()) {
            draw_text(rt, nocturne::i18n::tr_fmt("launcher.ra.logged_in_as", "Logged in as {0}  •  Casual", {ra_account_}),
                      fmt_body_, D2D1::RectF(bx, by, bar.right - 140.0f, by + bh), pal.good,
                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            draw_button(rt, "ra_logout", D2D1::RectF(bar.right - 124.0f, by, bar.right - 12.0f, by + bh),
                        nocturne::i18n::tr("launcher.ra.log_out", "Log out"), pal.card_hover, pal.border, pal.text, false,
                        [this]() { ra_logout(); });
        } else {
            auto field = [&](const std::string &id, int idx, const std::string &label, const std::string &shown, float fw) {
                draw_text(rt, label, fmt_small_, D2D1::RectF(bx, by, bx + 86.0f, by + bh), pal.text_dim,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                bx += 88.0f;
                const bool editing = (ra_edit_field_ == idx);
                const D2D1_RECT_F box{bx, by, bx + fw, by + bh};
                if (ID2D1SolidColorBrush *b = solid_brush(rt, editing ? col_rgba(32, 24, 48, 0.96f) : col_rgba(14, 13, 24, 0.88f))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(box, 5, 5), b);
                }
                if (ID2D1SolidColorBrush *b = solid_brush(rt, editing ? pal.accent : pal.border)) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 5, 5), b, editing ? 1.5f : 1.0f);
                }
                draw_text(rt, shown + (editing ? "|" : ""), fmt_small_, D2D1::RectF(box.left + 8, box.top, box.right - 8, box.bottom),
                          pal.text, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                hits_.push_back({id, box, [this, idx]() { ra_edit_field_ = (ra_edit_field_ == idx) ? 0 : idx; }, nullptr, false});
                bx += fw + 14.0f;
            };
            const float fw = std::clamp((w - 520.0f) * 0.5f, 120.0f, 220.0f);
            field("ra_user", 1, nocturne::i18n::tr("launcher.ra.user_name", "User name"), ra_user_input_, fw);
            field("ra_pass", 2, nocturne::i18n::tr("launcher.ra.password", "Password"), std::string(ra_pass_input_.size(), '*'), fw);
            const bool busy = static_cast<bool>(ra_login_);
            draw_button(rt, "ra_login", D2D1::RectF(bx, by, bx + 100.0f, by + bh),
                        busy ? nocturne::i18n::tr("launcher.ra.wait", "Wait...") : nocturne::i18n::tr("launcher.ra.log_in", "Log in"),
                        with_a(pal.accent_crimson, 0.55f), pal.border_hi, col_rgba(255, 248, 230), true, [this]() { ra_begin_login(); });
            bx += 112.0f;
            if (bx + 150.0f <= bar.right) {
                draw_button(rt, "ra_signup", D2D1::RectF(bar.right - 150.0f, by, bar.right - 12.0f, by + bh),
                            nocturne::i18n::tr("launcher.ra.make_account", "Make an account"), pal.card_hover, pal.border, pal.text, false,
                            [this]() { ShellExecuteW(hwnd_, L"open", L"https://retroachievements.org/", nullptr, nullptr, SW_SHOWNORMAL); });
            }
        }
        y = bar.bottom + 6.0f;
        const std::string note = !ra_status_.empty()
            ? ra_status_
            : nocturne::i18n::tr("launcher.ra.about",
                                 "Casual mode only. Needs Experimental / Beta Features on, and is off in co-op. "
                                 "Your password is sent to RetroAchievements once and never saved.");
        draw_text(rt, note, fmt_small_, D2D1::RectF(x + 4, y, x + w, y + 18), ra_status_bad_ ? pal.warn : pal.text_dim);
        y += 26.0f;
    }

    // 3. Nothing to show yet.
    if (tot == 0) {
        const float card_w = std::min(680.0f, w);
        const float card_h = 180.0f;
        const float cx0 = x + (w - card_w) * 0.5f;
        const D2D1_RECT_F cr{cx0, y + 10.0f, cx0 + card_w, y + 10.0f + card_h};
        const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 14.0f, 14.0f);
        fill_hgrad_rounded(rt, crr, pal.card_bg, lerp_col(pal.card_bg, pal.bg_bot, 0.45f));
        if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border_hi, 0.72f))) rt->DrawRoundedRectangle(crr, b, 1.4f);
        const std::string head = ra_account_.empty()
            ? nocturne::i18n::tr("launcher.ra.empty_login_head", "Log in to use RetroAchievements")
            : nocturne::i18n::tr("launcher.ra.empty_play_head", "Play once to load the list");
        const std::string body = ra_account_.empty()
            ? nocturne::i18n::tr("launcher.ra.empty_login_body",
                                 "Log in above with your RetroAchievements account. The game then loads this disc's "
                                 "achievement set from RetroAchievements and unlocks show up here.")
            : nocturne::i18n::tr("launcher.ra.empty_play_body",
                                 "Start the game with Experimental / Beta Features on. If RetroAchievements has a set for "
                                 "your disc, it shows up here afterwards. Some games and disc versions have no set yet.");
        draw_text(rt, head, fmt_h2_, D2D1::RectF(cr.left + 24, cr.top + 24, cr.right - 24, cr.top + 54), pal.text,
                  DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, body, fmt_body_, D2D1::RectF(cr.left + 36, cr.top + 64, cr.right - 36, cr.bottom - 16), pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
        return;
    }

    // 4. Status pills and type tabs.
    {
        const std::string st_lbl[3] = {nocturne::i18n::tr("launcher.trophies.filter_all", "All"),
                                       nocturne::i18n::tr("launcher.trophies.filter_unlocked", "Unlocked"),
                                       nocturne::i18n::tr("launcher.trophies.filter_locked", "Locked")};
        float rx = x + w;
        for (int st = 2; st >= 0; --st) {
            const float pw = st == 0 ? 52.0f : 82.0f;
            rx -= pw;
            const std::string id = "tr_st_" + std::to_string(st);
            const D2D1_RECT_F r{rx, y, rx + pw, y + 26.0f};
            const bool active = trophy_status_ == st;
            if (ID2D1SolidColorBrush *b = solid_brush(rt, active ? with_a(pal.accent, 0.35f) : (hovered_id_ == id ? pal.card_hover : pal.card_bg))) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(r, 13, 13), b);
            }
            if (ID2D1SolidColorBrush *b = solid_brush(rt, active ? pal.accent : pal.border)) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(r, 13, 13), b, active ? 1.4f : 1.0f);
            }
            draw_text(rt, st_lbl[st], fmt_small_, r, active ? col_rgba(255, 252, 244) : pal.text_dim,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            hits_.push_back({id, r, [this, st]() {
                trophy_status_ = st;
                trophy_selected_ = 0;
                trophy_scroll_ = 0;
            }, nullptr, false});
            rx -= 8.0f;
        }
        constexpr int kTabs = static_cast<int>(achievements::kGalleryTierTabs.size());
        const float tgap = 6.0f;
        const float tw = std::max(60.0f, (rx - x - tgap * static_cast<float>(kTabs)) / static_cast<float>(kTabs));
        for (int t = 0; t < kTabs; ++t) {
            const auto &spec = achievements::kGalleryTierTabs[static_cast<std::size_t>(t)];
            const float tx = x + static_cast<float>(t) * (tw + tgap);
            const D2D1_RECT_F tr{tx, y - 3.0f, tx + tw, y + 29.0f};
            const bool active = (trophy_tier_ == spec.tier_filter);
            const std::string tid = "tr_tier_" + std::to_string(t);
            std::uint32_t gl_u, gr_u, bdr_u, acc_u;
            if (spec.tier_filter < 0) {
                gl_u = achievements::catalog_rgba(56, 40, 24);
                gr_u = achievements::catalog_rgba(136, 94, 40);
                bdr_u = achievements::catalog_rgba(244, 208, 120);
                acc_u = achievements::catalog_rgba(255, 230, 150);
            } else {
                achievements::catalog_theme_colors(static_cast<achievements::Tier>(spec.tier_filter), state_.settings.toast_theme,
                                                   gl_u, gr_u, bdr_u, acc_u);
            }
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(tr, 7, 7);
            if (active) {
                fill_hgrad_rounded(rt, rr, from_u32(gl_u), from_u32(gr_u));
            } else if (ID2D1SolidColorBrush *b = solid_brush(rt, hovered_id_ == tid ? pal.card_hover : pal.card_bg)) {
                rt->FillRoundedRectangle(rr, b);
            }
            if (ID2D1SolidColorBrush *b = solid_brush(rt, active ? from_u32(bdr_u) : with_a(pal.border, 0.5f))) {
                rt->DrawRoundedRectangle(rr, b, active ? 1.5f : 1.0f);
            }
            const int cu = spec.tier_filter < 0 ? state_.trophies_unlocked : state_.tier_unlocked[spec.tier_filter];
            const int ct = spec.tier_filter < 0 ? tot : state_.tier_total[spec.tier_filter];
            const std::string lbl = nocturne::i18n::tr("qm.ra.tab." + std::to_string(spec.tier_filter + 1), spec.label);
            draw_text(rt, lbl + " (" + std::to_string(cu) + "/" + std::to_string(ct) + ")", fmt_pill_, tr,
                      active ? col_rgba(255, 252, 242) : lerp_col(from_u32(acc_u), pal.text_dim, 0.6f),
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            const int target = spec.tier_filter;
            hits_.push_back({tid, tr, [this, target]() {
                trophy_tier_ = target;
                trophy_selected_ = 0;
                trophy_scroll_ = 0;
            }, nullptr, false});
        }
        y += 40.0f;
    }

    // 5. The list and the inspector.
    std::vector<std::size_t> filtered;
    for (std::size_t i = 0; i < state_.trophies.size(); ++i) {
        const auto &e = state_.trophies[i];
        if (trophy_tier_ >= 0 && static_cast<int>(e.tier) != trophy_tier_) continue;
        if (trophy_status_ == 1 && !e.unlocked) continue;
        if (trophy_status_ == 2 && e.unlocked) continue;
        filtered.push_back(i);
    }
    const int n = static_cast<int>(filtered.size());
    const float body_h = std::max(140.0f, area.bottom - y - 16.0f);
    const int vis = std::clamp(static_cast<int>((body_h + 8.0f) / 68.0f), 3, 8);
    trophy_selected_ = n > 0 ? std::clamp(trophy_selected_, 0, n - 1) : 0;
    trophy_scroll_ = n > vis ? std::clamp(trophy_scroll_, 0, n - vis) : 0;

    const float col_gap = 16.0f;
    const float left_w = (w - col_gap) * 0.58f;
    const float right_x = x + left_w + col_gap;
    const float right_w = w - left_w - col_gap;
    const float sb_w = 8.0f;
    const float card_w = left_w - sb_w - 8.0f;
    const float card_gap = 8.0f;
    const float card_h = (body_h - card_gap * static_cast<float>(vis - 1)) / static_cast<float>(vis);

    // The badge (locked art while locked), or the type medallion until the badge is downloaded.
    auto draw_badge = [&](const TrophyEntry &e, float cx, float cy, float r, D2D1_COLOR_F gl, D2D1_COLOR_F gr, D2D1_COLOR_F bdr,
                          D2D1_COLOR_F acc) {
        const std::filesystem::path file = ra_badge_file(e.badge_name, !e.unlocked);
        const int px = static_cast<int>(r * 2.0f + 0.5f);
        if (ID2D1Bitmap *bmp = file.empty() ? nullptr : load_bitmap_cached(rt, file, px, px)) {
            const D2D1_RECT_F br{cx - r, cy - r, cx + r, cy + r};
            rt->DrawBitmap(bmp, br, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            if (ID2D1SolidColorBrush *b = solid_brush(rt, e.unlocked ? bdr : with_a(pal.border, 0.6f))) rt->DrawRectangle(br, b, 1.2f);
        } else {
            draw_medallion_d2d(rt, cx, cy, r, static_cast<int>(e.tier), gl, gr, bdr, acc, e.unlocked, false);
        }
    };

    if (n == 0) {
        draw_text(rt, nocturne::i18n::tr("launcher.ra.empty_filter", "No achievements match this filter."), fmt_h2_,
                  D2D1::RectF(x + 16, y + 24, x + card_w, y + 60), pal.text_dim);
    } else {
        for (int r = 0; r < std::min(n, vis); ++r) {
            const int idx = trophy_scroll_ + r;
            const auto &e = state_.trophies[filtered[static_cast<std::size_t>(idx)]];
            const bool sel = (idx == trophy_selected_);
            const float cy = y + static_cast<float>(r) * (card_h + card_gap);
            const D2D1_RECT_F cr{x, cy, x + card_w, cy + card_h};
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(cr, 9, 9);
            const std::string cid = "tr_card_" + std::to_string(r);
            std::uint32_t gl_u, gr_u, bdr_u, acc_u;
            achievements::catalog_theme_colors(e.tier, state_.settings.toast_theme, gl_u, gr_u, bdr_u, acc_u);
            const D2D1_COLOR_F gl = from_u32(gl_u), gr = from_u32(gr_u), bdr = from_u32(bdr_u), acc = from_u32(acc_u);
            if (sel) {
                fill_hgrad_rounded(rt, rr, lerp_col(gl, pal.card_hover, 0.25f), lerp_col(gr, pal.card_hover, 0.25f));
            } else if (e.unlocked) {
                fill_hgrad_rounded(rt, rr, with_a(gl, 0.72f), with_a(gr, 0.58f));
            } else if (ID2D1SolidColorBrush *b = solid_brush(rt, hovered_id_ == cid ? pal.card_hover : pal.card_bg)) {
                rt->FillRoundedRectangle(rr, b);
            }
            if (ID2D1SolidColorBrush *b = solid_brush(rt, sel ? pal.border_hi : (e.unlocked ? with_a(bdr, 0.75f) : with_a(pal.border, 0.45f)))) {
                rt->DrawRoundedRectangle(rr, b, sel ? 1.8f : 1.0f);
            }
            const float mr = std::min(22.0f, card_h * 0.36f);
            draw_badge(e, cr.left + 14.0f + mr, (cr.top + cr.bottom) * 0.5f, mr, gl, gr, bdr, acc);

            const float tx = cr.left + 26.0f + mr * 2.0f;
            float right_limit = cr.right - 12.0f;
            const std::string pts = nocturne::i18n::tr_fmt("qm.ra.points", "{0} pts", {std::to_string(e.points)});
            {
                const D2D1_RECT_F pr{right_limit - 58.0f, cr.top + 8.0f, right_limit, cr.top + 26.0f};
                draw_text(rt, pts, fmt_pill_, pr, e.unlocked ? pal.good : pal.text_dim, DWRITE_TEXT_ALIGNMENT_TRAILING,
                          DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                right_limit -= 64.0f;
            }
            if (e.unlocked) {
                const std::string dt = e.unlocked_at.size() >= 10 ? e.unlocked_at.substr(0, 10) : e.unlocked_at;
                const D2D1_RECT_F dr{right_limit - 82.0f, cr.top + 8.0f, right_limit, cr.top + 26.0f};
                if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(20, 74, 56, 0.9f))) rt->FillRoundedRectangle(D2D1::RoundedRect(dr, 9, 9), b);
                draw_text(rt, dt, fmt_pill_, dr, pal.good, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                right_limit -= 88.0f;
            } else if (e.tier != achievements::Tier::Standard) {
                const std::string tl = nocturne::i18n::tr("qm.ra.tab." + std::to_string(static_cast<int>(e.tier) + 1), achievements::catalog_tier_name(e.tier));
                const D2D1_RECT_F mr_rect{right_limit - 86.0f, cr.top + 8.0f, right_limit, cr.top + 26.0f};
                if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(gl, 0.9f))) rt->FillRoundedRectangle(D2D1::RoundedRect(mr_rect, 9, 9), b);
                draw_text(rt, tl, fmt_pill_, mr_rect, acc, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                right_limit -= 92.0f;
            }
            draw_text(rt, e.title, fmt_card_title_, D2D1::RectF(tx, cr.top + 8.0f, right_limit, cr.top + 28.0f),
                      sel ? col_rgba(255, 252, 240) : (e.unlocked ? acc : pal.text));
            draw_text(rt, e.description, fmt_small_, D2D1::RectF(tx, cr.top + 30.0f, cr.right - 14.0f, cr.bottom - 8.0f),
                      sel ? col_rgba(232, 232, 242) : pal.text_dim);
            hits_.push_back({cid, cr, [this, idx]() { trophy_selected_ = idx; }, nullptr, false});
        }
    }

    const D2D1_RECT_F sb{x + card_w + 8.0f, y, x + card_w + 8.0f + sb_w, y + body_h};
    if (ID2D1SolidColorBrush *sbr = solid_brush(rt, col_rgba(22, 24, 38, 0.88f))) rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 4, 4), sbr);
    if (n > vis) {
        const float th = std::max(28.0f, body_h * static_cast<float>(vis) / static_cast<float>(n));
        const float ty = y + (body_h - th) * static_cast<float>(trophy_scroll_) / static_cast<float>(n - vis);
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 3, 3), pal.accent_crimson, pal.accent);
        hits_.push_back({"tr_scroll", D2D1::RectF(sb.left - 4, sb.top, sb.right + 4, sb.bottom), nullptr, [this, n, vis](float t) {
            trophy_scroll_ = std::clamp(static_cast<int>(t * static_cast<float>(n - vis) + 0.5f), 0, std::max(0, n - vis));
        }, true});
    }

    const D2D1_RECT_F insp{right_x, y, right_x + right_w, y + body_h};
    const D2D1_ROUNDED_RECT irr = D2D1::RoundedRect(insp, 11, 11);
    if (ID2D1SolidColorBrush *sbr = solid_brush(rt, pal.card_bg)) rt->FillRoundedRectangle(irr, sbr);
    if (ID2D1SolidColorBrush *sbr = solid_brush(rt, with_a(pal.border, 0.65f))) rt->DrawRoundedRectangle(irr, sbr, 1.2f);
    if (n == 0) return;

    const auto &e = state_.trophies[filtered[static_cast<std::size_t>(trophy_selected_)]];
    std::uint32_t gl_u, gr_u, bdr_u, acc_u;
    achievements::catalog_theme_colors(e.tier, state_.settings.toast_theme, gl_u, gr_u, bdr_u, acc_u);
    const D2D1_COLOR_F gl = from_u32(gl_u), gr = from_u32(gr_u), bdr = from_u32(bdr_u), acc = from_u32(acc_u);
    const float mcx = (insp.left + insp.right) * 0.5f;
    const float mcy = insp.top + 64.0f;
    draw_badge(e, mcx, mcy, 38.0f, gl, gr, bdr, acc);
    draw_text(rt, e.title, fmt_h2_, D2D1::RectF(insp.left + 16, mcy + 48, insp.right - 16, mcy + 76), e.unlocked ? acc : pal.text,
              DWRITE_TEXT_ALIGNMENT_CENTER);
    std::string meta = nocturne::i18n::tr_fmt("qm.ra.points", "{0} pts", {std::to_string(e.points)});
    if (e.tier != achievements::Tier::Standard) meta += "  •  " + nocturne::i18n::tr("qm.ra.tab." + std::to_string(static_cast<int>(e.tier) + 1), achievements::catalog_tier_name(e.tier));
    meta += "  •  " + (e.unlocked ? nocturne::i18n::tr_fmt("qm.ra.unlocked_on", "Unlocked on {0}", {e.unlocked_at})
                                  : nocturne::i18n::tr("qm.ra.not_unlocked", "Not unlocked yet"));
    draw_text(rt, meta, fmt_small_, D2D1::RectF(insp.left + 16, mcy + 78, insp.right - 16, mcy + 98),
              e.unlocked ? pal.good : (e.missable ? pal.warn : pal.text_dim), DWRITE_TEXT_ALIGNMENT_CENTER);
    draw_text(rt, e.description, fmt_body_, D2D1::RectF(insp.left + 20, mcy + 108, insp.right - 20, mcy + 168), pal.text,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
    draw_text(rt, nocturne::i18n::tr("qm.ra.report_here", "Not unlocking as it should? Report it on our GitHub, not to RetroAchievements."),
              fmt_small_, D2D1::RectF(insp.left + 20, mcy + 170, insp.right - 20, mcy + 206), pal.text_dim,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);

    const float bot_y = mcy + 212.0f;
    ID2D1Bitmap *shot = (e.unlocked && !e.screenshot_path.empty()) ? load_bitmap_cached(rt, e.screenshot_path, 360, 220) : nullptr;
    if (shot && insp.bottom - bot_y > 80.0f) {
        draw_text(rt, nocturne::i18n::tr("launcher.ra.captured", "CAPTURED MOMENT"), fmt_pill_,
                  D2D1::RectF(insp.left + 20, bot_y, insp.right - 20, bot_y + 18), pal.accent);
        const D2D1_RECT_F fr{insp.left + 20, bot_y + 22, insp.right - 20, insp.bottom - 18};
        rt->DrawBitmap(shot, fr, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        if (ID2D1SolidColorBrush *sbr = solid_brush(rt, bdr)) rt->DrawRectangle(fr, sbr, 1.4f);
    }
}

}  // namespace launcher

#endif
