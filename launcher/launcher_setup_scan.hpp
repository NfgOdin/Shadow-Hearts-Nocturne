#pragma once

#include <filesystem>
#include <string>

namespace launcher {

// Disc paths the Setup Wizard's built-in scanner found in a folder. Every path is UTF-8, the form the builder
// command line decodes, so folders named in any language survive the trip.
struct NativeScanResult {
    std::string koudelka_dir;
    std::string sh1;
    std::string sh2_d1;
    std::string sh2_d2;
    std::string sh2_dc_d1;
    std::string sh2_dc_d2;
    std::string sh2_base_serial;
    std::string sh3;
};

// Zero-dependency scan used when Python is not installed yet. A folder that cannot be listed is skipped.
NativeScanResult native_scan_folder_for_discs(const std::filesystem::path &root);

}  // namespace launcher
