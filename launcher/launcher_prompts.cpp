// Written by NFG.
#include "launcher_prompts.hpp"

#include "../host/button_glyphs.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <tuple>
#include <vector>

namespace launcher::prompt_icons {
namespace {

namespace glyph = ui_draw::glyph;

bool decode(wchar_t c, glyph::Family &f, glyph::Button &b) {
    const auto cp = static_cast<std::uint32_t>(c);
    if (cp < glyph::kFirst || cp >= glyph::kEnd) return false;
    const std::uint32_t n = cp - glyph::kFirst;
    if (n % glyph::kPerFamily >= static_cast<std::uint32_t>(glyph::Button::Count)) return false;
    f = static_cast<glyph::Family>(n / glyph::kPerFamily);
    b = static_cast<glyph::Button>(n % glyph::kPerFamily);
    return true;
}

// One icon picture at one pixel size, premultiplied for Direct2D.
struct Picture {
    ID2D1Bitmap *bitmap = nullptr;
    int width = 0, height = 0;  // pixels
};

ID2D1RenderTarget *g_owner = nullptr;  // the target the pictures were made on
std::map<std::tuple<int, int, int>, Picture> g_pictures;

Picture picture(ID2D1RenderTarget *rt, glyph::Family f, glyph::Button b, int px, float dpi) {
    if (rt != g_owner) {
        release();
        g_owner = rt;
    }
    const auto key = std::make_tuple(static_cast<int>(f), static_cast<int>(b), px);
    if (auto it = g_pictures.find(key); it != g_pictures.end()) return it->second;

    Picture pic;
    pic.width = std::max(1, glyph::advance(f, b, px));
    pic.height = std::max(1, glyph::icon_h(px));
    std::vector<std::uint32_t> rgba(static_cast<std::size_t>(pic.width) * static_cast<std::size_t>(pic.height), 0u);
    ui_draw::Surface surf(rgba.data(), pic.width, pic.height);
    glyph::draw(surf, 0, pic.height / 2, px, f, b, 255);
    // ui_draw: straight alpha, red in the low byte. Direct2D: premultiplied BGRA.
    for (std::uint32_t &p : rgba) {
        const std::uint32_t a = p >> 24, r = p & 255u, g = (p >> 8) & 255u, bl = (p >> 16) & 255u;
        p = (a << 24) | (((r * a + 127u) / 255u) << 16) | (((g * a + 127u) / 255u) << 8) | ((bl * a + 127u) / 255u);
    }
    const D2D1_BITMAP_PROPERTIES props =
        D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
    if (FAILED(rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(pic.width), static_cast<UINT32>(pic.height)), rgba.data(),
                                static_cast<UINT32>(pic.width) * 4u, props, &pic.bitmap))) {
        pic.bitmap = nullptr;
    }
    g_pictures.emplace(key, pic);
    return pic;
}

struct Placed {
    float x, y, w, h;
    glyph::Family f;
    glyph::Button b;
};

// Keeps the icon's room in the line. Draw only notes where the icon landed; the picture is drawn after the text, so
// nothing draws on the render target from inside DrawTextLayout.
class IconSpace final : public IDWriteInlineObject {
public:
    IconSpace(float w, float h, float baseline, glyph::Family f, glyph::Button b, std::vector<Placed> *out)
        : w_(w), h_(h), baseline_(baseline), f_(f), b_(b), out_(out) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **obj) override {
        if (!obj) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteInlineObject)) {
            *obj = static_cast<IDWriteInlineObject *>(this);
            AddRef();
            return S_OK;
        }
        *obj = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = InterlockedDecrement(&refs_);
        if (n == 0) delete this;
        return static_cast<ULONG>(n);
    }

    HRESULT STDMETHODCALLTYPE Draw(void *, IDWriteTextRenderer *, FLOAT x, FLOAT y, BOOL, BOOL, IUnknown *) override {
        if (out_) out_->push_back({x, y, w_, h_, f_, b_});
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS *m) override {
        if (!m) return E_POINTER;
        m->width = w_;
        m->height = h_;
        m->baseline = baseline_;
        m->supportsSideways = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS *o) override {
        if (!o) return E_POINTER;
        *o = DWRITE_OVERHANG_METRICS{0, 0, 0, 0};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION *before, DWRITE_BREAK_CONDITION *after) override {
        if (before) *before = DWRITE_BREAK_CONDITION_NEUTRAL;
        if (after) *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }

private:
    LONG refs_ = 1;
    float w_, h_, baseline_;
    glyph::Family f_;
    glyph::Button b_;
    std::vector<Placed> *out_;
};

}  // namespace

bool has_icons(const std::wstring &text) {
    glyph::Family f;
    glyph::Button b;
    for (wchar_t c : text)
        if (decode(c, f, b)) return true;
    return false;
}

bool draw(ID2D1RenderTarget *rt, IDWriteFactory *dwrite, IDWriteTextFormat *fmt, const std::wstring &text, D2D1_RECT_F rect,
          ID2D1Brush *brush) {
    if (!rt || !dwrite || !fmt || !brush) return false;
    const float box_w = std::max(1.0f, rect.right - rect.left), box_h = std::max(1.0f, rect.bottom - rect.top);
    IDWriteTextLayout *layout = nullptr;
    if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt, box_w, box_h, &layout)) || !layout) {
        return false;
    }
    float dpi_x = 96.0f, dpi_y = 96.0f;
    rt->GetDpi(&dpi_x, &dpi_y);
    const float scale = std::max(0.5f, dpi_x / 96.0f);
    const float font = fmt->GetFontSize();  // DIPs
    const int px = std::clamp(static_cast<int>(std::lround(font * scale)), 8, 96);

    std::vector<Placed> placed;
    for (std::size_t i = 0; i < text.size(); ++i) {
        glyph::Family f;
        glyph::Button b;
        if (!decode(text[i], f, b)) continue;
        const float w = static_cast<float>(glyph::advance(f, b, px)) / scale;
        const float h = static_cast<float>(glyph::icon_h(px)) / scale;
        // Centred on the middle of the capital letters around it.
        auto *space = new IconSpace(w, h, h * 0.5f + font * 0.36f, f, b, &placed);
        layout->SetInlineObject(space, DWRITE_TEXT_RANGE{static_cast<UINT32>(i), 1u});
        space->Release();
    }
    rt->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    layout->Release();

    if (!placed.empty()) {
        rt->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        for (const Placed &p : placed) {
            const Picture pic = picture(rt, p.f, p.b, px, dpi_x);
            if (!pic.bitmap) continue;
            rt->DrawBitmap(pic.bitmap, D2D1::RectF(p.x, p.y, p.x + p.w, p.y + p.h), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        rt->PopAxisAlignedClip();
    }
    return true;
}

void release() {
    for (auto &kv : g_pictures)
        if (kv.second.bitmap) kv.second.bitmap->Release();
    g_pictures.clear();
    g_owner = nullptr;
}

}  // namespace launcher::prompt_icons
