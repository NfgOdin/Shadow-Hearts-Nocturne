#pragma once

// The RetroAchievements login kept on this PC: the user name and the token RA hands out at login. Never the password
// (RA: "Never store the user's password"). The file is encrypted with Windows DPAPI for the current Windows user, so a
// copied folder on another PC or account cannot read it and simply asks for a new login.
//
// It lives at <Nocturne root>/user/retroachievements.dat, outside games/, so bug reports (which copy keys.ini and other
// per-game files) never pick it up.

#include <filesystem>
#include <optional>
#include <string>

namespace nocturne::ra {

struct Credentials {
    std::string user;
    std::string token;
};

std::filesystem::path credentials_path(const std::filesystem::path &nocturne_root);

// Writes atomically (temporary file, then rename). False when encryption or writing fails.
bool save_credentials(const std::filesystem::path &file, const Credentials &c);
// Nothing when the file is missing, damaged, or was written by another Windows user or PC.
std::optional<Credentials> load_credentials(const std::filesystem::path &file);
// Log out: removes the file. True when it is gone afterwards.
bool forget_credentials(const std::filesystem::path &file);

}  // namespace nocturne::ra
