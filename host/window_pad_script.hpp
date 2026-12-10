// Written by NFG.
#pragma once

// Virtual SDL controller script playback for automated PS2 input replay (extracted from host/window.cpp).

#include <string>

namespace ps2_pad_script {

void load(const std::string &path);
bool active() noexcept;
void tick(bool menu_open);

}  // namespace ps2_pad_script
