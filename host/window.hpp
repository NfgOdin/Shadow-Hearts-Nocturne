#pragma once

#include <functional>
#include <string>

namespace coop { struct LaunchConfig; }

bool open_window(bool fullscreen);
int run_window(const std::function<int()> &emulate);
// The file the host's log copy goes to (main.cpp), named in the box a window run shows when the game stops on its own.
void set_run_log_path(const std::string &path);
void configure_coop(const coop::LaunchConfig &cfg, const std::string &game_root_dir);
// reads SDL's events, the keyboard and the game controllers into the console's two controller ports (once a frame in a window
// run); host/pad_test.cpp calls it without a window
void poll_input();
// PS2_SCALE_SWITCH test hook (window.cpp); the headless drawing loop calls it too.
void scale_switch_test_tick();
