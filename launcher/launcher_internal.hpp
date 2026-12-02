#pragma once

#include "launcher_app.hpp"
#include "../host/i18n.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#ifdef _WIN32
#include <shellapi.h>
#include <shobjidl.h>
#ifdef DrawText
#undef DrawText
#endif
#endif

namespace launcher {

inline constexpr float kWinW = 1220.0f;
inline constexpr float kWinH = 740.0f;
inline constexpr float kTitlebarH = 44.0f;
inline constexpr float kSidebarW = 156.0f;
inline constexpr float kPi = 3.14159265358979323846f;

#ifdef _WIN32
inline std::wstring utf8_to_wide(const std::string &s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

inline D2D1_COLOR_F col_rgba(int r, int g, int b, float a = 1.0f) {
    return D2D1::ColorF(static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f,
                        static_cast<float>(b) / 255.0f, std::clamp(a, 0.0f, 1.0f));
}

inline D2D1_COLOR_F from_u32(std::uint32_t c, float alpha_mul = 1.0f) {
    return D2D1::ColorF(static_cast<float>(c & 255u) / 255.0f,
                        static_cast<float>((c >> 8) & 255u) / 255.0f,
                        static_cast<float>((c >> 16) & 255u) / 255.0f,
                        std::clamp((static_cast<float>((c >> 24) & 255u) / 255.0f) * alpha_mul, 0.0f, 1.0f));
}

inline D2D1_COLOR_F with_a(D2D1_COLOR_F c, float a) {
    c.a = std::clamp(a, 0.0f, 1.0f);
    return c;
}

inline D2D1_COLOR_F lerp_col(D2D1_COLOR_F a, D2D1_COLOR_F b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return D2D1::ColorF(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
                        a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
}

inline bool pt_in(D2D1_RECT_F r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

inline void fill_hgrad_rounded(ID2D1RenderTarget *rt, D2D1_ROUNDED_RECT rr, D2D1_COLOR_F c0, D2D1_COLOR_F c1) {
    D2D1_GRADIENT_STOP stops[2] = {{0.0f, c0}, {1.0f, c1}};
    ID2D1GradientStopCollection *gsc = nullptr;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &gsc)) && gsc) {
        ID2D1LinearGradientBrush *br = nullptr;
        const auto props = D2D1::LinearGradientBrushProperties(
            D2D1::Point2F(rr.rect.left, rr.rect.top), D2D1::Point2F(rr.rect.right, rr.rect.bottom));
        if (SUCCEEDED(rt->CreateLinearGradientBrush(props, gsc, &br)) && br) {
            rt->FillRoundedRectangle(rr, br);
            br->Release();
        }
        gsc->Release();
    }
}

inline void fill_radial_glow(ID2D1RenderTarget *rt, float cx, float cy, float rx, float ry, D2D1_COLOR_F center, D2D1_COLOR_F edge) {
    D2D1_GRADIENT_STOP stops[2] = {{0.0f, center}, {1.0f, edge}};
    ID2D1GradientStopCollection *gsc = nullptr;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &gsc)) && gsc) {
        ID2D1RadialGradientBrush *br = nullptr;
        const auto props = D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), rx, ry);
        if (SUCCEEDED(rt->CreateRadialGradientBrush(props, gsc, &br)) && br) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), br);
            br->Release();
        }
        gsc->Release();
    }
}

// Crisp Direct2D vector country flag icons for all supported languages (zero external image assets)
inline void draw_flag_icon(ID2D1RenderTarget *rt, D2D1_RECT_F r, const std::string &code) {
    const float w = r.right - r.left;
    const float h = r.bottom - r.top;
    auto fill_r = [&](D2D1_RECT_F rr, D2D1_COLOR_F c) {
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(c, &b)) && b) {
            rt->FillRectangle(rr, b);
            b->Release();
        }
    };
    rt->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (code == "es") {
        fill_r(D2D1::RectF(r.left, r.top, r.right, r.top + h * 0.25f), col_rgba(198, 28, 36));
        fill_r(D2D1::RectF(r.left, r.top + h * 0.25f, r.right, r.top + h * 0.75f), col_rgba(244, 196, 36));
        fill_r(D2D1::RectF(r.left, r.top + h * 0.75f, r.right, r.bottom), col_rgba(198, 28, 36));
    } else if (code == "it") {
        fill_r(D2D1::RectF(r.left, r.top, r.left + w / 3.0f, r.bottom), col_rgba(0, 146, 70));
        fill_r(D2D1::RectF(r.left + w / 3.0f, r.top, r.left + w * 2.0f / 3.0f, r.bottom), col_rgba(248, 248, 248));
        fill_r(D2D1::RectF(r.left + w * 2.0f / 3.0f, r.top, r.right, r.bottom), col_rgba(206, 43, 55));
    } else if (code == "fr") {
        fill_r(D2D1::RectF(r.left, r.top, r.left + w / 3.0f, r.bottom), col_rgba(0, 85, 164));
        fill_r(D2D1::RectF(r.left + w / 3.0f, r.top, r.left + w * 2.0f / 3.0f, r.bottom), col_rgba(248, 248, 248));
        fill_r(D2D1::RectF(r.left + w * 2.0f / 3.0f, r.top, r.right, r.bottom), col_rgba(239, 65, 53));
    } else if (code == "de") {
        fill_r(D2D1::RectF(r.left, r.top, r.right, r.top + h / 3.0f), col_rgba(18, 18, 22));
        fill_r(D2D1::RectF(r.left, r.top + h / 3.0f, r.right, r.top + h * 2.0f / 3.0f), col_rgba(221, 0, 0));
        fill_r(D2D1::RectF(r.left, r.top + h * 2.0f / 3.0f, r.right, r.bottom), col_rgba(255, 206, 0));
    } else if (code == "pt-BR" || code == "pt-br") {
        fill_r(r, col_rgba(0, 155, 58));
        fill_r(D2D1::RectF(r.left + w * 0.22f, r.top + h * 0.22f, r.right - w * 0.22f, r.bottom - h * 0.22f), col_rgba(254, 223, 0));
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(0, 39, 118), &b)) && b) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.left + w * 0.5f, r.top + h * 0.5f), h * 0.22f, h * 0.22f), b);
            b->Release();
        }
    } else if (code == "ja") {
        fill_r(r, col_rgba(248, 248, 248));
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(188, 0, 45), &b)) && b) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.left + w * 0.5f, r.top + h * 0.5f), h * 0.28f, h * 0.28f), b);
            b->Release();
        }
    } else if (code == "ru") {
        // Russian Federation: white / blue / red horizontal tricolor
        fill_r(D2D1::RectF(r.left, r.top, r.right, r.top + h / 3.0f), col_rgba(248, 248, 248));
        fill_r(D2D1::RectF(r.left, r.top + h / 3.0f, r.right, r.top + h * 2.0f / 3.0f), col_rgba(0, 57, 166));
        fill_r(D2D1::RectF(r.left, r.top + h * 2.0f / 3.0f, r.right, r.bottom), col_rgba(213, 43, 30));
    } else if (code == "ko") {
        // South Korea: white field, red/blue Taegeuk center + 4 dark corner trigram bars
        fill_r(r, col_rgba(248, 248, 248));
        const float cx = r.left + w * 0.5f, cy = r.top + h * 0.5f, rad = h * 0.26f;
        ID2D1SolidColorBrush *br_r = nullptr, *br_b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(205, 46, 58), &br_r)) && br_r) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), br_r);
            br_r->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(0, 71, 160), &br_b)) && br_b) {
            rt->PushAxisAlignedClip(D2D1::RectF(r.left, cy, r.right, r.bottom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), br_b);
            rt->PopAxisAlignedClip();
            br_b->Release();
        }
        const D2D1_COLOR_F ink = col_rgba(24, 24, 28);
        fill_r(D2D1::RectF(r.left + w * 0.12f, r.top + h * 0.16f, r.left + w * 0.26f, r.top + h * 0.28f), ink);
        fill_r(D2D1::RectF(r.right - w * 0.26f, r.top + h * 0.16f, r.right - w * 0.12f, r.top + h * 0.28f), ink);
        fill_r(D2D1::RectF(r.left + w * 0.12f, r.bottom - h * 0.28f, r.left + w * 0.26f, r.bottom - h * 0.16f), ink);
        fill_r(D2D1::RectF(r.right - w * 0.26f, r.bottom - h * 0.28f, r.right - w * 0.12f, r.bottom - h * 0.16f), ink);
    } else if (code == "zh-CN" || code == "zh-cn" || code == "zh") {
        // Simplified Chinese: crimson field + gold canton star accent
        fill_r(r, col_rgba(222, 41, 16));
        const D2D1_COLOR_F gold = col_rgba(255, 222, 0);
        ID2D1SolidColorBrush *bg = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(gold, &bg)) && bg) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.left + w * 0.24f, r.top + h * 0.34f), h * 0.16f, h * 0.16f), bg);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.left + w * 0.42f, r.top + h * 0.20f), h * 0.055f, h * 0.055f), bg);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.left + w * 0.48f, r.top + h * 0.32f), h * 0.055f, h * 0.055f), bg);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.left + w * 0.46f, r.top + h * 0.46f), h * 0.055f, h * 0.055f), bg);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.left + w * 0.38f, r.top + h * 0.56f), h * 0.055f, h * 0.055f), bg);
            bg->Release();
        }
    } else {
        // Default: US/English stripes + blue canton
        fill_r(r, col_rgba(245, 245, 248));
        for (int s = 0; s < 7; s += 2) {
            fill_r(D2D1::RectF(r.left, r.top + h * static_cast<float>(s) / 7.0f,
                               r.right, r.top + h * static_cast<float>(s + 1) / 7.0f), col_rgba(186, 30, 46));
        }
        fill_r(D2D1::RectF(r.left, r.top, r.left + w * 0.44f, r.top + h * 0.54f), col_rgba(24, 52, 118));
    }
    rt->PopAxisAlignedClip();
    ID2D1SolidColorBrush *bdr = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(230, 215, 180, 0.72f), &bdr)) && bdr) {
        rt->DrawRectangle(r, bdr, 1.0f);
        bdr->Release();
    }
}

// Vector Bell icon; when muted (!enabled), draws a circle + diagonal slash cancel sign over it
inline void draw_bell_icon(ID2D1RenderTarget *rt, D2D1_RECT_F r, bool enabled, D2D1_COLOR_F bell_col, D2D1_COLOR_F cancel_col) {
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float sz = std::min(r.right - r.left, r.bottom - r.top) * 0.42f;
    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(bell_col, &b)) && b) {
        // Bell dome + body + flared rim + clapper
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - sz * 0.22f), sz * 0.56f, sz * 0.56f), b);
        rt->FillRectangle(D2D1::RectF(cx - sz * 0.56f, cy - sz * 0.22f, cx + sz * 0.56f, cy + sz * 0.36f), b);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - sz * 0.78f, cy + sz * 0.26f, cx + sz * 0.78f, cy + sz * 0.48f), 2.5f, 2.5f), b);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + sz * 0.64f), sz * 0.20f, sz * 0.20f), b);
        b->Release();
    }
    if (!enabled) {
        if (SUCCEEDED(rt->CreateSolidColorBrush(cancel_col, &b)) && b) {
            const float cr = sz * 0.96f;
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), cr, cr), b, 2.1f);
            const float d = cr * 0.68f;
            rt->DrawLine(D2D1::Point2F(cx - d, cy - d), D2D1::Point2F(cx + d, cy + d), b, 2.2f);
            b->Release();
        }
    }
}

// Vector Library / Grimoire Bookshelf icon (3 books leaning on shelf)
inline void draw_library_icon(ID2D1RenderTarget *rt, D2D1_RECT_F r, D2D1_COLOR_F col, D2D1_COLOR_F accent) {
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float s = std::min(r.right - r.left, r.bottom - r.top) * 0.42f;
    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col, &b)) && b) {
        // Shelf base
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - s * 1.05f, cy + s * 0.68f, cx + s * 1.05f, cy + s * 0.92f), 1.5f, 1.5f), b);
        // Three vertical tomes
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - s * 0.92f, cy - s * 0.78f, cx - s * 0.36f, cy + s * 0.64f), 1.5f, 1.5f), b, 1.6f);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - s * 0.24f, cy - s * 0.92f, cx + s * 0.32f, cy + s * 0.64f), 1.5f, 1.5f), b, 1.6f);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + s * 0.44f, cy - s * 0.62f, cx + s * 0.96f, cy + s * 0.64f), 1.5f, 1.5f), b, 1.6f);
        b->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(accent, &b)) && b) {
        // Spine bands
        rt->DrawLine(D2D1::Point2F(cx - s * 0.84f, cy - s * 0.44f), D2D1::Point2F(cx - s * 0.44f, cy - s * 0.44f), b, 1.3f);
        rt->DrawLine(D2D1::Point2F(cx - s * 0.16f, cy - s * 0.56f), D2D1::Point2F(cx + s * 0.24f, cy - s * 0.56f), b, 1.3f);
        rt->DrawLine(D2D1::Point2F(cx + s * 0.52f, cy - s * 0.30f), D2D1::Point2F(cx + s * 0.88f, cy - s * 0.30f), b, 1.3f);
        b->Release();
    }
}

// Vector 3-Ring Collectible Card Binder icon (open binder cover + 3 rings + 2x2 card sleeves)
inline void draw_card_binder_icon(ID2D1RenderTarget *rt, D2D1_RECT_F r, D2D1_COLOR_F col, D2D1_COLOR_F accent) {
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float s = std::min(r.right - r.left, r.bottom - r.top) * 0.44f;
    const D2D1_RECT_F cover{cx - s * 0.86f, cy - s * 0.92f, cx + s * 0.94f, cy + s * 0.92f};
    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col, &b)) && b) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(cover, 2.5f, 2.5f), b, 1.7f);
        // Spine divider
        const float spx = cx - s * 0.48f;
        rt->DrawLine(D2D1::Point2F(spx, cover.top + 1.5f), D2D1::Point2F(spx, cover.bottom - 1.5f), b, 1.3f);
        // 3 binder rings along spine
        for (int k = -1; k <= 1; ++k) {
            const float ry = cy + static_cast<float>(k) * s * 0.52f;
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(spx, ry), s * 0.14f, s * 0.11f), b, 1.3f);
        }
        b->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(accent, &b)) && b) {
        // 2x2 collectible card sleeves inside the binder page
        const float px0 = cx - s * 0.28f;
        const float py0 = cy - s * 0.68f;
        const float cw = s * 0.46f;
        const float ch = s * 0.58f;
        const float gx = s * 0.14f;
        const float gy = s * 0.18f;
        for (int row = 0; row < 2; ++row) {
            for (int col_i = 0; col_i < 2; ++col_i) {
                const float x0 = px0 + static_cast<float>(col_i) * (cw + gx);
                const float y0 = py0 + static_cast<float>(row) * (ch + gy);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x0, y0, x0 + cw, y0 + ch), 1.5f, 1.5f), b);
            }
        }
        b->Release();
    }
}

// Vector GitHub Octocat-inspired badge icon (clean circular silhouette with ears & shoulders)
inline void draw_github_icon(ID2D1RenderTarget *rt, D2D1_RECT_F r, D2D1_COLOR_F col) {
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float rad = std::min(r.right - r.left, r.bottom - r.top) * 0.44f;
    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col, &b)) && b) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), b, 1.5f);
        // Cat head + ears + shoulders silhouette
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - rad * 0.08f), rad * 0.48f, rad * 0.40f), b);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - rad * 0.34f, cy - rad * 0.44f), rad * 0.17f, rad * 0.20f), b);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + rad * 0.34f, cy - rad * 0.44f), rad * 0.17f, rad * 0.20f), b);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - rad * 0.32f, cy + rad * 0.24f, cx + rad * 0.32f, cy + rad * 0.88f), 2.5f, 2.5f), b);
        b->Release();
    }
}

// Vector Reddit Snoo-inspired icon (circle, antenna + orb, ears & alien head)
inline void draw_reddit_icon(ID2D1RenderTarget *rt, D2D1_RECT_F r, D2D1_COLOR_F col, D2D1_COLOR_F eye_col) {
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float rad = std::min(r.right - r.left, r.bottom - r.top) * 0.44f;
    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col, &b)) && b) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), b, 1.5f);
        // Antenna + tip orb
        rt->DrawLine(D2D1::Point2F(cx, cy - rad * 0.24f), D2D1::Point2F(cx + rad * 0.18f, cy - rad * 0.66f), b, 1.3f);
        rt->DrawLine(D2D1::Point2F(cx + rad * 0.18f, cy - rad * 0.66f), D2D1::Point2F(cx + rad * 0.48f, cy - rad * 0.58f), b, 1.3f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + rad * 0.52f, cy - rad * 0.56f), rad * 0.14f, rad * 0.14f), b);
        // Ears + oval Snoo head
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - rad * 0.54f, cy + rad * 0.08f), rad * 0.15f, rad * 0.15f), b);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + rad * 0.54f, cy + rad * 0.08f), rad * 0.15f, rad * 0.15f), b);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + rad * 0.14f), rad * 0.50f, rad * 0.36f), b);
        b->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(eye_col, &b)) && b) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - rad * 0.20f, cy + rad * 0.10f), rad * 0.10f, rad * 0.10f), b);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + rad * 0.20f, cy + rad * 0.10f), rad * 0.10f, rad * 0.10f), b);
        b->Release();
    }
}

// Vector Bug / Beetle icon (head, segmented shell, antennae & 6 legs)
inline void draw_bug_icon(ID2D1RenderTarget *rt, D2D1_RECT_F r, D2D1_COLOR_F col) {
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float rad = std::min(r.right - r.left, r.bottom - r.top) * 0.44f;
    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col, &b)) && b) {
        // Head + antennae
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - rad * 0.46f), rad * 0.26f, rad * 0.22f), b);
        rt->DrawLine(D2D1::Point2F(cx - rad * 0.14f, cy - rad * 0.62f), D2D1::Point2F(cx - rad * 0.36f, cy - rad * 0.88f), b, 1.3f);
        rt->DrawLine(D2D1::Point2F(cx + rad * 0.14f, cy - rad * 0.62f), D2D1::Point2F(cx + rad * 0.36f, cy - rad * 0.88f), b, 1.3f);
        // Oval shell + center seam
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + rad * 0.14f), rad * 0.44f, rad * 0.56f), b, 1.6f);
        rt->DrawLine(D2D1::Point2F(cx, cy - rad * 0.36f), D2D1::Point2F(cx, cy + rad * 0.68f), b, 1.2f);
        // 3 pairs of legs
        for (int k = -1; k <= 1; ++k) {
            const float ly = cy + rad * (0.14f + static_cast<float>(k) * 0.32f);
            const float tip_y = ly + static_cast<float>(k) * rad * 0.12f;
            rt->DrawLine(D2D1::Point2F(cx - rad * 0.44f, ly), D2D1::Point2F(cx - rad * 0.84f, tip_y), b, 1.4f);
            rt->DrawLine(D2D1::Point2F(cx + rad * 0.44f, ly), D2D1::Point2F(cx + rad * 0.84f, tip_y), b, 1.4f);
        }
        b->Release();
    }
}
#endif

}  // namespace launcher
