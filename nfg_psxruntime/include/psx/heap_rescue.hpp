// Written by NFG.
#pragma once

#include <cstdint>

namespace psx {

class System;

namespace heap_rescue {

// Koudelka keeps an uploaded texture's buffer until a delayed task frees it. Those tasks only run from the main loop.
// Some room loads on disc 4 ask for more memory while four of them (128 KB) are still waiting. The game then calls
// _exit and asks again forever: black screen, music still playing.
//
// Call this from _exit, A(3Ah). When it is that case, it runs the game's own cleanup on the waiting buffers, so the
// next try finds room. It does nothing for any other caller or any other build of the game.
// Returns how many buffers were freed.
int on_exit_call(System &sys);

}  // namespace heap_rescue
}  // namespace psx
