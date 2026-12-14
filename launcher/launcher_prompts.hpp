// Written by NFG.
#pragma once

// [BETA] Button Icons in the launcher. Prompt text from host/button_prompts.hpp can hold icons (one private-use character
// each, U+E100 and up). DirectWrite has no glyphs for them, so text that holds one is laid out with an inline object in
// each icon's place, and the icon itself is drawn by ui_draw (host/button_glyphs.hpp), the same picture as in the games.

#include <string>

#include <d2d1.h>
#include <dwrite.h>

namespace launcher::prompt_icons {

// True when the text holds at least one Button Icon.
bool has_icons(const std::wstring &text);

// Draws `text` like ID2D1RenderTarget::DrawText with `fmt` (its alignment, wrapping and trimming), icons included.
// Returns false when it could not (no text layout); the caller then draws the text the plain way.
bool draw(ID2D1RenderTarget *rt, IDWriteFactory *dwrite, IDWriteTextFormat *fmt, const std::wstring &text, D2D1_RECT_F rect,
          ID2D1Brush *brush);

// The icon pictures belong to a render target: drop them with it.
void release();

}  // namespace launcher::prompt_icons
