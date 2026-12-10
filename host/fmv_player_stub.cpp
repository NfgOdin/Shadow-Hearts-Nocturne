// Written by NFG.
#include "fmv_player.hpp"

#ifndef _WIN32

namespace fmvplayer {

void configure(const std::filesystem::path &, bool, bool) {}
void set_extra_dirs(const std::vector<std::filesystem::path> &) {}
void set_enabled(bool) {}
bool is_enabled() { return false; }
void reload() {}
void shutdown() {}
std::shared_ptr<const VideoFrame> poll_frame(const ps2::FmvStreamInfo &) { return nullptr; }
std::filesystem::path resolve_video_by_name(const std::string &, int) { return {}; }
std::shared_ptr<const VideoFrame> poll_frame_by_name(bool, const std::string &, int, double, bool *matched_out) {
    if (matched_out) *matched_out = false;
    return nullptr;
}
bool self_test_backend() { return true; }
Stats stats() { return Stats{}; }

}  // namespace fmvplayer

#endif
