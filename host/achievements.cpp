// Written by NFG.
// RetroAchievements list and unlock popups for both engines. See achievements.hpp for what this does and does not hold.
#include "achievements.hpp"
#include "i18n.hpp"
#include "ui_draw.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace achievements {

bool write_file_atomic(const std::filesystem::path &path, const std::string &data, std::string *why);  // achievements_cache.cpp

namespace {

constexpr std::uint32_t rgba_u32(int r, int g, int b, int a = 255) {
    return ui_draw::rgba(r, g, b, a);
}

std::string now_timestamp() {
    const std::time_t t = std::time(nullptr);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d:%02d",
                  tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday, tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);
    return buf;
}

}  // namespace

const char *tier_name(Tier t) { return catalog_tier_name(t); }
const char *tier_short(Tier t) { return catalog_tier_short(t); }
const char *toast_theme_name(int theme) { return catalog_toast_theme_name(theme); }
const char *toast_theme_word(int theme) { return catalog_toast_theme_word(theme); }
int parse_toast_theme(const std::string &word) { return catalog_parse_toast_theme(word); }

void Manager::theme_colors(Tier t, int theme_index, std::uint32_t &grad_left, std::uint32_t &grad_right, std::uint32_t &border, std::uint32_t &accent) {
    catalog_theme_colors(t, theme_index, grad_left, grad_right, border, accent);
}

Manager::Manager(CatalogGame game) : game_(game) {}

Manager::~Manager() {
    {
        std::lock_guard<std::mutex> lk(save_mutex_);
        save_stop_ = true;
    }
    save_cv_.notify_all();
    if (save_thread_.joinable()) save_thread_.join();
}

void Manager::writer_loop() {
    for (;;) {
        std::filesystem::path path;
        std::string payload;
        {
            std::unique_lock<std::mutex> lk(save_mutex_);
            save_cv_.wait(lk, [this] { return save_pending_ || save_stop_; });
            if (!save_pending_) {
                if (save_stop_) return;
                continue;
            }
            path = pending_path_;
            payload = std::move(pending_json_);
            save_pending_ = false;
            save_writing_ = true;
        }
        std::string why;
        if (!write_file_atomic(path, payload, &why))
            std::fprintf(stderr, "[achievements] list cache not written: %s\n", why.c_str());
        {
            std::lock_guard<std::mutex> lk(save_mutex_);
            save_writing_ = false;
        }
        save_cv_.notify_all();
    }
}

void Manager::flush() {
    std::unique_lock<std::mutex> lk(save_mutex_);
    save_cv_.wait(lk, [this] { return !save_pending_ && !save_writing_; });
}

void Manager::save() const {
    if (path_.empty() || entries_.empty()) return;
    std::string out = build_cached_list(game_title_, user_, entries_);
    {
        std::lock_guard<std::mutex> lk(save_mutex_);
        if (!save_thread_.joinable() && !save_stop_)
            save_thread_ = std::thread([this] { const_cast<Manager *>(this)->writer_loop(); });
        pending_path_ = path_;
        pending_json_ = std::move(out);
        save_pending_ = true;
    }
    save_cv_.notify_one();
}

void Manager::set_list(std::string game_title, std::string user, std::vector<Entry> entries) {
    game_title_ = std::move(game_title);
    user_ = std::move(user);
    entries_ = std::move(entries);
    for (Entry &e : entries_) {
        e.missable = (e.tier == Tier::Missable);
        if (e.unlocked) e.progress_ratio = 1.0;
    }
    // Popups for the old list point at entries that are gone; notes (game loaded and so on) stay.
    toast_queue_.erase(std::remove_if(toast_queue_.begin(), toast_queue_.end(), [](const ToastItem &t) { return !t.is_note; }),
                       toast_queue_.end());
    if (toast_active_ && !active_toast_.is_note) toast_active_ = false;
    save();
}

void Manager::clear_list() {
    game_title_.clear();
    entries_.clear();
    toast_queue_.erase(std::remove_if(toast_queue_.begin(), toast_queue_.end(), [](const ToastItem &t) { return !t.is_note; }),
                       toast_queue_.end());
    if (toast_active_ && !active_toast_.is_note) toast_active_ = false;
}

bool Manager::unlock_by_id(const std::string &id) {
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        Entry &e = entries_[i];
        if (e.id != id) continue;
        if (e.unlocked) return false;
        e.unlocked = true;
        e.progress_ratio = 1.0;
        e.progress_text.clear();
        e.unlocked_at = now_timestamp();
        ToastItem item;
        item.entry_idx = i;
        item.tint = e.tier;
        item.serial = next_toast_serial_++;
        toast_queue_.push_back(std::move(item));
        save();
        return true;
    }
    return false;
}

void Manager::set_progress(const std::string &id, std::string text, double ratio) {
    for (Entry &e : entries_) {
        if (e.id != id || e.unlocked) continue;
        e.progress_text = std::move(text);
        e.progress_ratio = std::clamp(ratio, 0.0, 1.0);
        return;
    }
}

void Manager::notify(Tier tint, std::string header, std::string title, std::string sub) {
    if (toast_queue_.size() >= 16) return;
    ToastItem item;
    item.is_note = true;
    item.tint = tint;
    item.header = std::move(header);
    item.title = std::move(title);
    item.sub = std::move(sub);
    item.serial = next_toast_serial_++;
    toast_queue_.push_back(std::move(item));
}

int Manager::unlocked_count() const {
    int n = 0;
    for (const Entry &e : entries_) if (e.unlocked) ++n;
    return n;
}

unsigned Manager::points_unlocked() const {
    unsigned n = 0;
    for (const Entry &e : entries_) if (e.unlocked) n += e.points;
    return n;
}

unsigned Manager::points_total() const {
    unsigned n = 0;
    for (const Entry &e : entries_) n += e.points;
    return n;
}

int Manager::tier_unlocked(Tier t) const {
    int n = 0;
    for (const Entry &e : entries_) if (e.tier == t && e.unlocked) ++n;
    return n;
}

int Manager::tier_total(Tier t) const {
    int n = 0;
    for (const Entry &e : entries_) if (e.tier == t) ++n;
    return n;
}

void Manager::render_toast_pixels(const ToastRenderSpec &spec, ToastPicture &out) {
    const Tier tier = spec.tier;
    const int window_w = spec.window_w, window_h = spec.window_h, theme_index = spec.theme_index;

    const float scale = std::clamp(static_cast<float>(std::min(window_w, window_h)) / 900.0f, 0.72f, 1.55f);
    const int hdr_px = std::max(11, static_cast<int>(13.0f * scale + 0.5f));
    const int ttl_px = std::max(14, static_cast<int>(19.0f * scale + 0.5f));
    const int sub_px = std::max(10, static_cast<int>(12.0f * scale + 0.5f));
    const int pad_x = std::max(12, static_cast<int>(16.0f * scale + 0.5f));
    const int pad_y = std::max(10, static_cast<int>(13.0f * scale + 0.5f));
    const int med_r = std::max(18, static_cast<int>(26.0f * scale + 0.5f));
    const int gap = std::max(12, static_cast<int>(15.0f * scale + 0.5f));

    const int max_toast_w = std::max(260, window_w * 42 / 100);
    const int text_area_max = std::max(140, max_toast_w - (pad_x * 2 + med_r * 2 + gap));

    const std::string fit_hdr = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, hdr_px, true, spec.header, text_area_max);
    const std::string fit_ttl = ui_draw::fit_text_px(ui_draw::FontStyle::Serif, ttl_px, true, spec.title, text_area_max);
    const std::string fit_sub = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, sub_px, false, spec.sub, text_area_max);

    const auto m_hdr = ui_draw::measure_text(ui_draw::FontStyle::Sans, hdr_px, true, fit_hdr);
    const auto m_ttl = ui_draw::measure_text(ui_draw::FontStyle::Serif, ttl_px, true, fit_ttl);
    const auto m_sub = ui_draw::measure_text(ui_draw::FontStyle::Sans, sub_px, false, fit_sub);
    const int text_w = std::max({m_hdr.width, m_ttl.width, m_sub.width, static_cast<int>(200.0f * scale)});

    const int w = std::min(max_toast_w, pad_x * 2 + med_r * 2 + gap + text_w + 6);
    const int text_block_h = m_hdr.height + 3 + m_ttl.height + 3 + m_sub.height;
    const int h = std::max(med_r * 2 + pad_y * 2, text_block_h + pad_y * 2);

    const int margin_y = std::max(14, window_h / 34);
    out.width = static_cast<std::uint32_t>(w);
    out.height = static_cast<std::uint32_t>(h);
    out.y = static_cast<std::uint32_t>(margin_y);
    out.active = true;
    out.rgba.assign(static_cast<std::size_t>(w) * h, 0u);

    std::uint32_t gl, gr, border, accent;
    theme_colors(tier, theme_index, gl, gr, border, accent);

    ui_draw::Surface surf(out.rgba.data(), w, h);
    const float rad = std::max(8.0f, 11.0f * scale);

    // Subtle soft drop shadow + beveled tier-tinted gradient card
    surf.fill_rounded_rect(2, 3, w - 2, h - 3, rad, rgba_u32(0, 0, 0, 110));
    surf.fill_gradient_rounded_rect(0, 0, w - 2, h - 3, rad, gl, gr, 0.25f, true);
    surf.stroke_rounded_rect(0, 0, w - 2, h - 3, rad, std::max(1.5f, 1.8f * scale), border);
    surf.stroke_rounded_rect(2, 2, w - 6, h - 7, std::max(4.0f, rad - 2.0f), 1.0f, ui_draw::with_alpha(accent, 90));

    // Left Ornate Tier Medallion
    const float cx = static_cast<float>(pad_x + med_r);
    const float cy = static_cast<float>(h - 3) * 0.5f;
    ui_draw::draw_tier_medallion(surf, cx, cy, static_cast<float>(med_r), static_cast<int>(tier), gl, gr, border, accent, true, false);

    // Text stack on right
    const int tx = pad_x + med_r * 2 + gap;
    int ty = (h - 3 - text_block_h) / 2;
    ui_draw::draw_text(surf, tx, ty, ui_draw::FontStyle::Sans, hdr_px, true, fit_hdr, accent, true);
    ty += m_hdr.height + 3;
    ui_draw::draw_text(surf, tx, ty, ui_draw::FontStyle::Serif, ttl_px, true, fit_ttl, rgba_u32(252, 249, 242, 255), true);
    ty += m_ttl.height + 3;
    ui_draw::draw_text(surf, tx, ty, ui_draw::FontStyle::Sans, sub_px, false, fit_sub, ui_draw::lerp_color(accent, rgba_u32(210, 214, 224, 230), 0.55f), true);
}

ToastTickResult Manager::tick_toast_step(double now_seconds, int window_w, int window_h, int theme_index, ToastRenderSpec &spec_out) {
    ToastTickResult res;
    spec_out = ToastRenderSpec{};
    constexpr double kSlideIn = 0.35;
    constexpr double kHold = 4.30;
    constexpr double kSlideOut = 0.35;
    constexpr double kTotal = kSlideIn + kHold + kSlideOut;
    constexpr double kShotAt = 0.60;

    if (!toast_active_) {
        if (toast_queue_.empty()) return res;
        active_toast_ = std::move(toast_queue_.front());
        toast_queue_.erase(toast_queue_.begin());
        if (!active_toast_.is_note && active_toast_.entry_idx >= entries_.size()) return res;
        toast_active_ = true;
        toast_start_ = now_seconds;
        toast_shot_taken_ = false;
        res.chime = !active_toast_.is_note;
    }

    const double elapsed = now_seconds - toast_start_;
    if (elapsed >= kTotal) {
        toast_active_ = false;
        res.changed = true;
        return res;
    }

    float slide_t = 1.0f;
    if (elapsed < kSlideIn) {
        const float u = static_cast<float>(elapsed / kSlideIn);
        slide_t = 1.0f - (1.0f - u) * (1.0f - u) * (1.0f - u);  // cubic ease-out
    } else if (elapsed > kSlideIn + kHold) {
        const float u = static_cast<float>((elapsed - (kSlideIn + kHold)) / kSlideOut);
        slide_t = 1.0f - u * u;
    }

    spec_out.active = true;
    spec_out.tier = active_toast_.tint;
    if (active_toast_.is_note) {
        spec_out.header = active_toast_.header;
        spec_out.title = active_toast_.title;
        spec_out.sub = active_toast_.sub;
    } else {
        const Entry &e = entries_[active_toast_.entry_idx];
        if (!toast_shot_taken_ && elapsed >= kShotAt) {
            toast_shot_taken_ = true;
            res.take_screenshot = true;
            res.screenshot_title = e.title;
        }
        spec_out.header = nocturne::i18n::tr_fmt("qm.toast.ra_unlocked", "ACHIEVEMENT UNLOCKED  \u2022  {0} POINTS",
                                                 {std::to_string(e.points)});
        spec_out.title = e.title;  // RA's own text, never translated or changed
        spec_out.sub = e.description;
    }
    spec_out.window_w = window_w;
    spec_out.window_h = window_h;
    spec_out.theme_index = theme_index;
    spec_out.slide_t = slide_t;
    spec_out.serial = active_toast_.serial;
    return res;
}

bool Manager::apply_toast_render(const ToastRenderSpec &spec, ToastPicture &out,
                                 std::uint64_t &cache_serial, int &cache_theme, int &cache_w, int &cache_h, int &last_x) {
    if (!spec.active) {
        const bool was_active = out.active;
        out.active = false;
        out.rgba.clear();
        last_x = -99999;
        return was_active;
    }
    const bool pixels_dirty = (cache_serial != spec.serial || cache_theme != spec.theme_index ||
                               cache_w != spec.window_w || cache_h != spec.window_h || out.rgba.empty());
    if (pixels_dirty) {
        render_toast_pixels(spec, out);
        cache_serial = spec.serial;
        cache_theme = spec.theme_index;
        cache_w = spec.window_w;
        cache_h = spec.window_h;
    }

    const int margin_x = std::max(14, spec.window_w / 48);
    const int target_x = std::max(0, spec.window_w - static_cast<int>(out.width) - margin_x);
    const int offscreen_x = spec.window_w + 4;
    const int cur_x = std::max(0, static_cast<int>(offscreen_x + (target_x - offscreen_x) * spec.slide_t + 0.5f));

    if (pixels_dirty || cur_x != last_x || !out.active) {
        out.x = static_cast<std::uint32_t>(cur_x);
        out.active = true;
        last_x = cur_x;
        return true;
    }
    return false;
}

ToastTickResult Manager::tick_toast(double now_seconds, int window_w, int window_h, int theme_index, ToastPicture &out) {
    ToastRenderSpec spec;
    ToastTickResult res = tick_toast_step(now_seconds, window_w, window_h, theme_index, spec);
    if (apply_toast_render(spec, out, cached_toast_serial_, cached_toast_theme_, cached_win_w_, cached_win_h_, last_toast_x_))
        res.changed = true;
    return res;
}

}  // namespace achievements
