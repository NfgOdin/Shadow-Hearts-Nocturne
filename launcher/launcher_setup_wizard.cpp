// Written by NFG.
#include "launcher_internal.hpp"
#include "launcher_setup_scan.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#ifdef _WIN32
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>

namespace launcher {

std::filesystem::path browse_for_folder_win32(HWND owner, const std::wstring &title) {
    // Prefer modern Windows 10/11 Explorer folder picker (IFileOpenDialog + FOS_PICKFOLDERS)
    IFileOpenDialog *pfd = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd))) && pfd) {
        DWORD opts = 0;
        if (SUCCEEDED(pfd->GetOptions(&opts))) {
            pfd->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        }
        pfd->SetTitle(title.c_str());
        std::filesystem::path res;
        if (SUCCEEDED(pfd->Show(owner))) {
            IShellItem *psi = nullptr;
            if (SUCCEEDED(pfd->GetResult(&psi)) && psi) {
                PWSTR path_str = nullptr;
                if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &path_str)) && path_str) {
                    res = std::filesystem::path(path_str);
                    CoTaskMemFree(path_str);
                }
                psi->Release();
            }
        }
        pfd->Release();
        return res;
    }

    // Legacy fallback
    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = title.c_str();
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return {};
    wchar_t buf[MAX_PATH * 4] = {};
    const BOOL ok = SHGetPathFromIDListW(pidl, buf);
    CoTaskMemFree(pidl);
    return ok ? std::filesystem::path(buf) : std::filesystem::path{};
}

namespace {

// UTF-8 text of a path. path::string() uses the ANSI code page: it gives bytes the builder's UTF-8 decode
// cannot read for a folder like "Jeux vidéo", and throws for a name the code page cannot hold (Japanese on a
// Western Windows). Disc paths are kept in UTF-8 and turned back into paths with path_from_utf8.
std::string path_utf8(const std::filesystem::path &p) {
    const std::wstring w = p.wstring();
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::filesystem::path path_from_utf8(const std::string &s) {
    return std::filesystem::path(utf8_to_wide(s));
}

static std::string to_lower_ascii(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static bool is_jp_dc_serial(const std::string &ser) {
    return ser == "SLPS_732.14" || ser == "SLPS_732.15" ||
           ser == "SLPM_732.14" || ser == "SLPM_732.15" || ser == "SLPM_658.88";
}

static bool is_disc2_filename_lower(const std::string &path_or_name) {
    std::string base = path_or_name;
    const std::size_t slash = base.find_last_of("\\/");
    if (slash != std::string::npos) base = base.substr(slash + 1);
    std::string low = to_lower_ascii(std::move(base));
    std::string stem = low;
    const std::size_t dot = low.rfind('.');
    if (dot != std::string::npos) {
        const std::string ext = low.substr(dot);
        if (ext == ".iso" || ext == ".chd" || ext == ".cso" || ext == ".bin" || ext == ".cue") {
            stem = low.substr(0, dot);
        }
    }
    std::vector<std::string> tokens;
    std::string cur;
    for (char ch : stem) {
        if (std::isalnum(static_cast<unsigned char>(ch))) {
            cur.push_back(ch);
        } else if (!cur.empty()) {
            tokens.push_back(std::move(cur));
            cur.clear();
        }
    }
    if (!cur.empty()) tokens.push_back(std::move(cur));

    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const std::string &tok = tokens[i];
        if (tok == "disc2" || tok == "disk2" || tok == "cd2" ||
            tok == "discb" || tok == "diskb" || tok == "cdb" || tok == "d2") {
            return true;
        }
        if (tok == "disc1" || tok == "disk1" || tok == "cd1" ||
            tok == "disca" || tok == "diska" || tok == "cda" || tok == "d1") {
            return false;
        }
        if ((tok == "disc" || tok == "disk" || tok == "cd") && i + 1 < tokens.size()) {
            const std::string &nxt = tokens[i + 1];
            if (nxt == "2" || nxt == "b") return true;
            if (nxt == "1" || nxt == "a") return false;
        }
    }
    if (low.find("(2)") != std::string::npos || low.find("(b)") != std::string::npos ||
        low.find("[2]") != std::string::npos || low.find("[b]") != std::string::npos) {
        return true;
    }
    if (low.find("(1)") != std::string::npos || low.find("(a)") != std::string::npos ||
        low.find("[1]") != std::string::npos || low.find("[a]") != std::string::npos) {
        return false;
    }
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i] == "b") {
            if (i == 0) return true;
            const std::string &prev = tokens[i - 1];
            if (prev != "rev" && prev != "ver" && prev != "r" && prev != "v") return true;
        }
    }
    if (tokens.size() >= 2 && tokens.back() == "2") {
        const std::string &prev = tokens[tokens.size() - 2];
        if (prev != "hearts" && prev != "sh" && prev != "ver" && prev != "rev" && prev != "v") {
            if (stem.size() >= 2 && (stem[stem.size() - 2] == '_' || stem[stem.size() - 2] == '-')) {
                return true;
            }
        }
    }
    return false;
}

static bool contains_any(const std::string &haystack, std::initializer_list<const char *> needles) {
    for (const char *n : needles) {
        if (haystack.find(n) != std::string::npos) return true;
    }
    return false;
}

static std::string read_pvd_disc_marker_native(const std::filesystem::path &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    char pvd[2048];
    const std::pair<std::uint64_t, std::uint64_t> layouts[] = {{2048, 0}, {2352, 24}, {2352, 16}};
    for (const auto &[ss, uo] : layouts) {
        f.clear();
        f.seekg(static_cast<std::streamoff>(16ull * ss + uo), std::ios::beg);
        if (!f) continue;
        f.read(pvd, 2048);
        if (f.gcount() != 2048) continue;
        if (std::memcmp(pvd, "\x01" "CD001", 6) != 0) continue;
        std::string raw(pvd + 190, 16);
        const std::size_t nul = raw.find('\0');
        if (nul != std::string::npos) raw.resize(nul);
        while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\r' || raw.back() == '\n')) raw.pop_back();
        while (!raw.empty() && raw.front() == ' ') raw.erase(raw.begin());
        return raw;
    }
    return {};
}

static std::string probe_disc_serial_native(const std::filesystem::path &p) {
    // 1. Parse ISO9660 PVD (sector 16) -> Root Directory -> SYSTEM.CNF -> BOOT2 serial
    //    (handles rebuilt/patched PS2 ISOs where SYSTEM.CNF lives past 512 KiB).
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};

    auto read_sector = [&](std::uint64_t lba, std::uint64_t ss, std::uint64_t uo, char *out2048) -> bool {
        f.clear();
        f.seekg(static_cast<std::streamoff>(lba * ss + uo), std::ios::beg);
        if (!f) return false;
        f.read(out2048, 2048);
        return f.gcount() == 2048;
    };
    auto read_u32_le = [](const char *b) -> std::uint32_t {
        return static_cast<std::uint32_t>(static_cast<unsigned char>(b[0])) |
               (static_cast<std::uint32_t>(static_cast<unsigned char>(b[1])) << 8) |
               (static_cast<std::uint32_t>(static_cast<unsigned char>(b[2])) << 16) |
               (static_cast<std::uint32_t>(static_cast<unsigned char>(b[3])) << 24);
    };

    char pvd[2048];
    const std::pair<std::uint64_t, std::uint64_t> layouts[] = {{2048, 0}, {2352, 24}, {2352, 16}};
    for (const auto &[ss, uo] : layouts) {
        if (!read_sector(16, ss, uo, pvd)) continue;
        if (std::memcmp(pvd, "\x01" "CD001", 6) != 0) continue;
        const std::uint32_t root_lba = read_u32_le(pvd + 158);
        const std::uint32_t root_sz  = read_u32_le(pvd + 166);
        if (root_sz == 0 || root_sz > 1024u * 1024u) break;
        const std::uint32_t secs = std::min<std::uint32_t>((root_sz + 2047u) / 2048u, 32u);
        std::vector<char> rbuf(secs * 2048u, 0);
        for (std::uint32_t s = 0; s < secs; ++s) {
            if (!read_sector(root_lba + s, ss, uo, rbuf.data() + s * 2048u)) break;
        }
        std::size_t pos = 0;
        while (pos + 34 <= rbuf.size() && pos < root_sz) {
            const unsigned char rlen = static_cast<unsigned char>(rbuf[pos]);
            if (rlen == 0) { pos = ((pos / 2048u) + 1u) * 2048u; continue; }
            const std::uint32_t elba  = read_u32_le(rbuf.data() + pos + 2);
            const std::uint32_t esize = read_u32_le(rbuf.data() + pos + 10);
            const unsigned char nlen  = static_cast<unsigned char>(rbuf[pos + 32]);
            std::string name;
            if (pos + 33u + nlen <= rbuf.size()) {
                name.assign(rbuf.data() + pos + 33u, nlen);
                const std::size_t semi = name.find(';');
                if (semi != std::string::npos) name.resize(semi);
                for (char &c : name) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
            pos += rlen;
            if (name == "SYSTEM.CNF" && esize > 0 && esize <= 65536u) {
                char cnf_sec[2048];
                if (read_sector(elba, ss, uo, cnf_sec)) {
                    std::string cnf(cnf_sec, std::min<std::size_t>(esize, 2048u));
                    std::string up = cnf;
                    for (char &c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                    const std::size_t cd_pos = up.find("CDROM");
                    if (cd_pos != std::string::npos) {
                        std::size_t b = up.find_first_of("\\/:", cd_pos + 5);
                        if (b != std::string::npos) {
                            while (b < up.size() && (up[b] == '\\' || up[b] == '/' || up[b] == ':' || up[b] == ' ')) ++b;
                            std::size_t e = b;
                            while (e < up.size() && (std::isalnum(static_cast<unsigned char>(up[e])) || up[e] == '_' || up[e] == '.' || up[e] == '-')) ++e;
                            if (e > b) return up.substr(b, e - b);
                        }
                    }
                }
                break;
            }
        }
        break;
    }

    // 2. Fallback: scan first 512 KiB of .iso/.bin for known PS1/PS2 serial strings
    f.clear();
    f.seekg(0, std::ios::beg);
    std::string buf(512 * 1024, '\0');
    f.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    const std::streamsize got = f.gcount();
    if (got <= 0) return {};
    buf.resize(static_cast<std::size_t>(got));

    static constexpr const char *kKnownSerials[] = {
        "SLUS_010.51", "SLUS_011.00", "SLUS_011.01", "SLUS_011.02",
        "SLES_028.97", "SLES_128.97", "SLES_228.97", "SLES_328.97",
        "SLES_028.98", "SLES_128.98", "SLES_228.98", "SLES_328.98",
        "SLES_028.99", "SLES_128.99", "SLES_228.99", "SLES_328.99",
        "SLES_029.00", "SLES_129.00", "SLES_229.00", "SLES_329.00",
        "SLES_029.01", "SLES_129.01", "SLES_229.01", "SLES_329.01",
        "SLPS_024.60", "SLPS_024.61", "SLPS_024.62", "SLPS_024.63",
        "SLUS_203.47", "SLES_506.77", "SLES_508.22", "SLPS_250.41", "SLPS_734.18",
        "SLUS_210.41", "SLUS_210.44", "SLES_820.30", "SLES_820.31", "SLPS_253.34", "SLPS_253.35",
        "SLPS_732.14", "SLPS_732.15", "SLPM_732.14", "SLPM_732.15", "SLPM_658.88",
        "SLUS_213.26", "SLES_547.11", "SLPM_660.70", "SLPM_660.71",
    };
    for (const char *ser : kKnownSerials) {
        if (buf.find(ser) != std::string::npos) return ser;
    }
    return {};
}

NativeScanResult scan_folder_for_discs_impl(const std::filesystem::path &root) {
    NativeScanResult out;
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) return out;

    auto walk_dir = [&](auto &self, const std::filesystem::path &dir, int depth) -> void {
        if (depth > 4) return;
        std::error_code iec;
        // Step with increment(ec): the range-for form throws if a folder fails partway through the listing.
        std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, iec);
        for (; !iec && it != std::filesystem::directory_iterator(); it.increment(iec)) {
            const auto &ent = *it;
            const auto &p = ent.path();
            if (ent.is_directory(iec)) {
                const std::string dn = to_lower_ascii(path_utf8(p.filename()));
                if (!dn.empty() && dn[0] != '.' && dn != "$recycle.bin" && dn != "system volume information") {
                    self(self, p, depth + 1);
                }
                continue;
            }
            if (!ent.is_regular_file(iec)) continue;
            const std::string ext = to_lower_ascii(path_utf8(p.extension()));
            if (ext != ".iso" && ext != ".bin" && ext != ".cue" && ext != ".chd" && ext != ".cso") continue;

            const std::string full = path_utf8(p);
            const std::string low_name = to_lower_ascii(path_utf8(p.filename()));
            const std::string low_parent = to_lower_ascii(path_utf8(p.parent_path().filename()));

            // 1. Binary serial probe on uncompressed .iso / .bin
            if (ext == ".iso" || ext == ".bin") {
                const std::string ser = probe_disc_serial_native(p);
                if (!ser.empty()) {
                    if (ser.rfind("SLUS_010", 0) == 0 || ser.rfind("SLUS_011", 0) == 0 ||
                        ser.rfind("SLES_028", 0) == 0 || ser.rfind("SLES_128", 0) == 0 ||
                        ser.rfind("SLES_228", 0) == 0 || ser.rfind("SLES_328", 0) == 0 ||
                        ser.rfind("SLES_029", 0) == 0 || ser.rfind("SLES_129", 0) == 0 ||
                        ser.rfind("SLES_229", 0) == 0 || ser.rfind("SLES_329", 0) == 0 ||
                        ser.rfind("SLPS_024.6", 0) == 0) {
                        if (out.koudelka_dir.empty()) out.koudelka_dir = path_utf8(p.parent_path());
                        continue;
                    }
                    if (ser == "SLUS_203.47" || ser == "SLES_506.77" || ser == "SLES_508.22" ||
                        ser == "SLPS_250.41" || ser == "SLPS_734.18") { if (out.sh1.empty()) out.sh1 = full; continue; }
                    if (ser == "SLUS_210.41" || ser == "SLES_820.30" || ser == "SLPS_253.34") {
                        if (out.sh2_d1.empty()) { out.sh2_d1 = full; out.sh2_base_serial = ser; }
                        continue;
                    }
                    if (ser == "SLUS_210.44" || ser == "SLES_820.31" || ser == "SLPS_253.35") { if (out.sh2_d2.empty()) out.sh2_d2 = full; continue; }
                    if (ser == "SLUS_213.26" || ser == "SLES_547.11" ||
                        ser == "SLPM_660.70" || ser == "SLPM_660.71") { if (out.sh3.empty()) out.sh3 = full; continue; }
                    if (is_jp_dc_serial(ser)) {
                        const std::string mk = read_pvd_disc_marker_native(p);
                        const bool is_d2 = (ser == "SLPS_732.15" || ser == "SLPM_732.15") || (mk == "1") ||
                            is_disc2_filename_lower(low_name);
                        const bool is_standalone_hack =
                            (low_name.find("covenant") != std::string::npos || low_name.find("undub") != std::string::npos ||
                             low_name.find("english") != std::string::npos || low_name.find("chinese") != std::string::npos ||
                             low_name.find("chs") != std::string::npos || low_name.find("cht") != std::string::npos ||
                             low_name.find("hack") != std::string::npos);
                        if (is_standalone_hack) {
                            if (is_d2) { if (out.sh2_d2.empty()) out.sh2_d2 = full; }
                            else { if (out.sh2_d1.empty()) { out.sh2_d1 = full; out.sh2_base_serial = ser; } }
                        } else if (is_d2) {
                            if (out.sh2_dc_d2.empty()) out.sh2_dc_d2 = full;
                        } else {
                            if (out.sh2_dc_d1.empty()) out.sh2_dc_d1 = full;
                        }
                        continue;
                    }
                }
            }

            // 2. Smart filename fallback (for .chd / .cso or patched discs)
            if (low_name.find("koudelka") != std::string::npos || low_parent.find("koudelka") != std::string::npos) {
                if (out.koudelka_dir.empty()) out.koudelka_dir = path_utf8(p.parent_path());
            } else if (contains_any(low_name, {"20347", "203.47", "50677", "506.77", "50822", "508.22", "25041", "250.41", "73418", "734.18"})) {
                if (out.sh1.empty()) out.sh1 = full;
            } else if (contains_any(low_name, {"21041", "210.41", "82030", "820.30", "25334", "253.34"})) {
                if (out.sh2_d1.empty()) out.sh2_d1 = full;
            } else if (contains_any(low_name, {"21044", "210.44", "82031", "820.31", "25335", "253.35", "73215", "732.15"})) {
                if (out.sh2_d2.empty()) out.sh2_d2 = full;
            } else if (contains_any(low_name, {"73214", "732.14", "65888", "658.88"})) {
                if (is_disc2_filename_lower(low_name)) {
                    if (out.sh2_dc_d2.empty()) out.sh2_dc_d2 = full;
                } else {
                    if (out.sh2_dc_d1.empty()) out.sh2_dc_d1 = full;
                }
            } else if (contains_any(low_name, {"21326", "213.26", "54711", "547.11", "66070", "660.70", "66071", "660.71"}) ||
                       low_name.find("new world") != std::string::npos || low_name.find("ftnw") != std::string::npos ||
                       low_name.find("shadow hearts 3") != std::string::npos || low_name.find("shadow_hearts_3") != std::string::npos ||
                       low_name.find("shadow hearts iii") != std::string::npos || low_name.find("sh3") != std::string::npos) {
                if (out.sh3.empty()) out.sh3 = full;
            } else if (low_name.find("covenant") != std::string::npos || low_name.find("director") != std::string::npos ||
                       low_name.find("shadow hearts 2") != std::string::npos || low_name.find("shadow_hearts_2") != std::string::npos ||
                       low_name.find("shadow hearts ii") != std::string::npos || low_name.find("shadow_hearts_ii") != std::string::npos ||
                       low_name.find("sh2") != std::string::npos) {
                const bool is_d2 = is_disc2_filename_lower(low_name);
                const bool is_jp_dc = (low_name.find("director") != std::string::npos && (low_name.find("japan") != std::string::npos || low_name.find("(jp)") != std::string::npos));
                if (is_jp_dc) {
                    if (is_d2) { if (out.sh2_dc_d2.empty()) out.sh2_dc_d2 = full; }
                    else { if (out.sh2_dc_d1.empty()) out.sh2_dc_d1 = full; }
                } else {
                    if (is_d2) { if (out.sh2_d2.empty()) out.sh2_d2 = full; }
                    else { if (out.sh2_d1.empty()) out.sh2_d1 = full; }
                }
            } else if (low_name.find("shadow hearts") != std::string::npos || low_name.find("shadow_hearts") != std::string::npos ||
                       low_name.find("sh1") != std::string::npos) {
                if (out.sh1.empty()) out.sh1 = full;
            }
        }
    };
    walk_dir(walk_dir, root, 0);
    // Promote JP Shadow Hearts II Director's Cut into main SH2 slots when no US/PAL base disc is present
    // (including when JP Original SLPS_253.34 is also in the folder).
    if (!out.sh2_dc_d1.empty() && (out.sh2_d1.empty() || out.sh2_base_serial == "SLPS_253.34")) {
        out.sh2_d1 = std::move(out.sh2_dc_d1);
        out.sh2_dc_d1.clear();
        const std::string promoted_ser = probe_disc_serial_native(std::filesystem::path(utf8_to_wide(out.sh2_d1)));
        out.sh2_base_serial = !promoted_ser.empty() ? promoted_ser : "SLPS_732.14";
        if (!out.sh2_dc_d2.empty()) {
            out.sh2_d2 = std::move(out.sh2_dc_d2);
            out.sh2_dc_d2.clear();
        }
    }
    return out;
}

static std::filesystem::path browse_for_disc_win32(HWND owner, const std::wstring &title) {
    wchar_t file_buf[MAX_PATH * 4] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"Disc Images (*.iso;*.chd;*.cso;*.bin;*.cue)\0*.iso;*.chd;*.cso;*.bin;*.cue\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(file_buf));
    ofn.lpstrTitle = title.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return std::filesystem::path(file_buf);
    }
    return {};
}

static std::string json_extract_str_field(const std::string &json, const char *key) {
    const std::string needle = std::string("\"") + key + "\":";
    std::size_t pos = json.find(needle);
    if (pos == std::string::npos) return {};
    pos += needle.size();
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    if (pos >= json.size() || json[pos] != '"') return {};
    ++pos;
    std::string out;
    while (pos < json.size() && json[pos] != '"') {
        if (json[pos] == '\\' && pos + 1 < json.size()) {
            const char nx = json[++pos];
            if (nx == 'n') out.push_back('\n');
            else if (nx == 'r') out.push_back('\r');
            else if (nx == 't') out.push_back('\t');
            else out.push_back(nx);
        } else {
            out.push_back(json[pos]);
        }
        ++pos;
    }
    return out;
}

static int run_process_streaming(const std::filesystem::path &cwd,
                                 const std::wstring &cmd,
                                 const std::function<void(const std::string &)> &on_line) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE h_read = nullptr, h_write = nullptr;
    if (!CreatePipe(&h_read, &h_write, &sa, 0)) return -1;
    SetHandleInformation(h_read, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = h_write;
    si.hStdError = h_write;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');

    DWORD exit_code = 1;
    if (CreateProcessW(nullptr, cmd_buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                       nullptr, cwd.empty() ? nullptr : cwd.wstring().c_str(), &si, &pi)) {
        CloseHandle(h_write);
        h_write = nullptr;
        char buf[1024];
        DWORD got = 0;
        std::string pending;
        while (ReadFile(h_read, buf, sizeof(buf), &got, nullptr) && got > 0) {
            pending.append(buf, got);
            std::size_t nl = 0;
            while ((nl = pending.find_first_of("\r\n")) != std::string::npos) {
                std::string line = pending.substr(0, nl);
                std::size_t skip = nl + 1;
                while (skip < pending.size() && (pending[skip] == '\r' || pending[skip] == '\n')) ++skip;
                pending.erase(0, skip);
                if (!line.empty()) on_line(line);
            }
        }
        if (!pending.empty()) on_line(pending);
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &exit_code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    } else {
        on_line("[ERROR] Failed to start helper process.");
    }
    if (h_write) CloseHandle(h_write);
    CloseHandle(h_read);
    return static_cast<int>(exit_code);
}

static bool portable_toolchain_ready(const std::filesystem::path &root_dir) {
    std::error_code ec;
    return std::filesystem::is_regular_file(root_dir / "tools" / "portable" / "llvm-mingw" / "bin" / "clang++.exe", ec) &&
           std::filesystem::is_regular_file(root_dir / "tools" / "portable" / "cmake" / "bin" / "cmake.exe", ec) &&
           std::filesystem::is_regular_file(root_dir / "tools" / "portable" / "ninja" / "ninja.exe", ec) &&
           std::filesystem::is_regular_file(root_dir / "tools" / "portable" / "python" / "python.exe", ec) &&
           std::filesystem::is_regular_file(root_dir / "tools" / "portable" / "mingit" / "usr" / "bin" / "sh.exe", ec);
}

static std::wstring safe_win_arg_path(const std::filesystem::path &p) {
    std::wstring s = p.wstring();
    while (s.size() > 1 && (s.back() == L'\\' || s.back() == L'/')) {
        if (s.size() == 3 && s[1] == L':') {
            s += L'.';
            break;
        }
        s.pop_back();
    }
    return s;
}

static std::wstring escape_ps_single_quoted(const std::wstring &s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c == L'\'') out += L"''";
        else out.push_back(c);
    }
    return out;
}

}  // namespace

NativeScanResult native_scan_folder_for_discs(const std::filesystem::path &root) {
    return scan_folder_for_discs_impl(root);
}

void LauncherApp::open_setup_wizard(int focus_game_idx) {
    launcher_settings_open_ = false;
    lang_popup_open_ = false;
    updates_page_active_ = false;
    if (!setup_building_) {
        setup_step_ = 0;
        setup_build_done_ = false;
        setup_build_ok_ = false;
        if (focus_game_idx >= 0 && focus_game_idx < 4) {
            for (int i = 0; i < 4; ++i) setup_selected_[i] = (i == focus_game_idx);
        }
    }
    page_ = Page::SetupWizard;
}

void LauncherApp::start_setup_rom_scan(const std::filesystem::path &folder) {
    if (folder.empty()) return;
    {
        std::lock_guard<std::mutex> lk(setup_mu_);
        if (setup_scanning_ || setup_building_) return;
        setup_scanning_ = true;
        setup_scan_summary_ = nocturne::i18n::tr("launcher.setup.scanning", "Scanning folder for Koudelka & Shadow Hearts discs...");
    }
    if (setup_thread_.joinable()) setup_thread_.join();

    const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
    const std::filesystem::path setup_py = sr / "scripts" / "nocturne_setup.py";
    HWND target_hwnd = hwnd_;

    setup_thread_ = std::thread([this, sr, setup_py, folder, target_hwnd]() {
        std::error_code ec;
        std::string scan_json;
        // Strip trailing backslash on drive roots (e.g. "D:\" -> "D:.") so Windows CommandLineToArgvW
        // doesn't treat \" as an escaped literal quote.
        std::wstring clean_folder = folder.wstring();
        while (clean_folder.size() > 1 && (clean_folder.back() == L'\\' || clean_folder.back() == L'/')) {
            if (clean_folder.size() == 3 && clean_folder[1] == L':') {
                clean_folder += L'.';
                break;
            }
            clean_folder.pop_back();
        }
        const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
        if (std::filesystem::is_regular_file(portable_py, ec) && std::filesystem::is_regular_file(setup_py, ec)) {
            const std::wstring cmd = L"\"" + portable_py.wstring() + L"\" -X utf8 \"" + setup_py.wstring() +
                                     L"\" --scan-json \"" + clean_folder + L"\"";
            run_process_streaming(sr, cmd, [&](const std::string &line) {
                const std::string prefix = "NOCTURNE_SCAN_JSON:";
                if (line.rfind(prefix, 0) == 0) {
                    scan_json = line.substr(prefix.size());
                }
            });
        }

        // Always fall back to our zero-dependency native C++ disc scanner if Python isn't installed yet
        // (fresh portable release unzip) or returned nothing.
        NativeScanResult native_res;
        if (scan_json.empty()) {
            native_res = native_scan_folder_for_discs(folder);
        }

        int found_games = 0;
        {
            std::lock_guard<std::mutex> lk(setup_mu_);
            const std::string kdir   = !scan_json.empty() ? json_extract_str_field(scan_json, "koudelka_dir") : native_res.koudelka_dir;
            const std::string sh1    = !scan_json.empty() ? json_extract_str_field(scan_json, "sh1")          : native_res.sh1;
            const std::string sh2_d1 = !scan_json.empty() ? json_extract_str_field(scan_json, "sh2_d1")       : native_res.sh2_d1;
            const std::string sh2_d2 = !scan_json.empty() ? json_extract_str_field(scan_json, "sh2_d2")       : native_res.sh2_d2;
            const std::string sh2_dc1= !scan_json.empty() ? json_extract_str_field(scan_json, "sh2_dc_d1")    : native_res.sh2_dc_d1;
            const std::string sh2_dc2= !scan_json.empty() ? json_extract_str_field(scan_json, "sh2_dc_d2")    : native_res.sh2_dc_d2;
            const std::string sh2_ser= !scan_json.empty() ? json_extract_str_field(scan_json, "sh2_base_serial") : native_res.sh2_base_serial;
            const std::string sh3    = !scan_json.empty() ? json_extract_str_field(scan_json, "sh3")          : native_res.sh3;

            if (!kdir.empty()) { setup_disc1_[0] = kdir; setup_selected_[0] = true; ++found_games; }
            if (!sh1.empty())  { setup_disc1_[1] = sh1;  setup_selected_[1] = true; ++found_games; }
            if (!sh2_d1.empty()) {
                setup_disc1_[2] = sh2_d1;
                if (!sh2_d2.empty()) setup_disc2_[2] = sh2_d2;
                setup_sh2_base_serial_ = sh2_ser;
                setup_selected_[2] = true;
                ++found_games;
            }
            if (!sh2_dc1.empty()) setup_dc_d1_ = sh2_dc1;
            if (!sh2_dc2.empty()) setup_dc_d2_ = sh2_dc2;
            const bool is_non_us_sh2 = !setup_sh2_base_serial_.empty() &&
                                       (setup_sh2_base_serial_.rfind("SLES_", 0) == 0 ||
                                        setup_sh2_base_serial_.rfind("SLPS_", 0) == 0 ||
                                        setup_sh2_base_serial_.rfind("SLPM_", 0) == 0);
            if (!sh2_dc1.empty() && !is_non_us_sh2) {
                setup_dc_mode_ = 1;
                setup_apply_dc_ = true;
            } else if (is_non_us_sh2) {
                setup_dc_mode_ = 0;
                setup_apply_dc_ = false;
            }
            if (!sh3.empty())  { setup_disc1_[3] = sh3;  setup_selected_[3] = true; ++found_games; }
            if (found_games > 0) {
                setup_scan_summary_ = nocturne::i18n::tr_fmt("launcher.setup.scan_found",
                    "Auto-detected {0} game(s) in selected folder! Review below and click Continue.",
                    {std::to_string(found_games)});
            } else {
                setup_scan_summary_ = nocturne::i18n::tr("launcher.setup.scan_none",
                    "No matching discs auto-detected in that folder — you can pick each disc manually below.");
            }
            setup_scanning_ = false;
        }
        if (target_hwnd && IsWindow(target_hwnd)) {
            InvalidateRect(target_hwnd, nullptr, FALSE);
        }
    });
}

void LauncherApp::start_setup_build() {
    std::vector<int> queue;
    for (int i = 0; i < 4; ++i) {
        if (setup_selected_[i] && !setup_disc1_[i].empty()) queue.push_back(i);
    }
    if (queue.empty()) {
        show_toast(nocturne::i18n::tr("launcher.setup.none_selected", "Select at least one game and its disc image first."));
        return;
    }

    {
        std::lock_guard<std::mutex> lk(setup_mu_);
        if (setup_building_) return;
        setup_building_ = true;
        setup_build_done_ = false;
        setup_build_ok_ = false;
        setup_progress_ = 0.03f;
        setup_build_start_ms_ = GetTickCount64();
        setup_log_lines_.clear();
        setup_status_line_ = nocturne::i18n::tr("launcher.setup.preparing", "Preparing portable build environment...");
        setup_active_detail_ = setup_status_line_;
        setup_step_ = 2;
    }
    if (setup_thread_.joinable()) setup_thread_.join();

    const std::filesystem::path install_dir = state_.paths.root_dir;
    const std::filesystem::path sr = state_.paths.scripts_root.empty() ? install_dir : state_.paths.scripts_root;
    const bool keep_sources = setup_keep_sources_;
    const int dc_mode = setup_dc_mode_;
    const bool apply_dc = setup_apply_dc_ || (dc_mode == 1) || (dc_mode == 2);
    const std::string disc1_copy[4] = {setup_disc1_[0], setup_disc1_[1], setup_disc1_[2], setup_disc1_[3]};
    const std::string disc2_copy[4] = {setup_disc2_[0], setup_disc2_[1], setup_disc2_[2], setup_disc2_[3]};
    const std::string dc1_copy = setup_dc_d1_;
    const std::string dc2_copy = setup_dc_d2_;
    HWND target_hwnd = hwnd_;

    setup_thread_ = std::thread([this, queue, install_dir, sr, keep_sources, dc_mode, apply_dc,
                                 disc1_copy, disc2_copy, dc1_copy, dc2_copy, target_hwnd]() {
        std::error_code log_ec;
        const std::filesystem::path setup_log_dir = install_dir / "logs";
        std::filesystem::create_directories(setup_log_dir, log_ec);
        std::ofstream setup_log_file(setup_log_dir / "last_setup.log", std::ios::binary | std::ios::trunc);
        auto push_log = [&](const std::string &line) {
            if (setup_log_file.is_open()) {
                setup_log_file << line << "\n";
                setup_log_file.flush();
            }
            std::lock_guard<std::mutex> lk(setup_mu_);
            setup_log_lines_.push_back(line);
            if (setup_log_lines_.size() > 240) {
                setup_log_lines_.erase(setup_log_lines_.begin(), setup_log_lines_.begin() + 40);
            }
            if (!line.empty()) setup_active_detail_ = line;
            if (target_hwnd && IsWindow(target_hwnd)) InvalidateRect(target_hwnd, nullptr, FALSE);
        };
        auto set_status = [&](const std::string &st, float prog) {
            std::lock_guard<std::mutex> lk(setup_mu_);
            setup_status_line_ = st;
            setup_active_detail_ = st;
            setup_progress_ = std::max(setup_progress_, prog);
            if (target_hwnd && IsWindow(target_hwnd)) InvalidateRect(target_hwnd, nullptr, FALSE);
        };
        auto set_live_progress = [&](float prog, const std::string &detail) {
            std::lock_guard<std::mutex> lk(setup_mu_);
            if (prog > setup_progress_) setup_progress_ = std::clamp(prog, 0.0f, 0.99f);
            if (!detail.empty()) setup_active_detail_ = detail;
            if (target_hwnd && IsWindow(target_hwnd)) InvalidateRect(target_hwnd, nullptr, FALSE);
        };

        std::error_code ec;
        bool all_ok = true;

        // Phase 0: Self-heal missing open-source build kit (scripts/portable.ps1, CMakeLists.txt, cmake/, third_party/, builders)
        // so even a bare portable zip or standalone Shadow Hearts Nocturne.exe can build ISOs automatically.
        const bool need_build_kit =
            !std::filesystem::is_regular_file(sr / "scripts" / "portable.ps1", ec) ||
            !std::filesystem::is_regular_file(sr / "scripts" / "fetch_lib.sh", ec) ||
            !std::filesystem::is_regular_file(sr / "CMakeLists.txt", ec) ||
            !std::filesystem::is_regular_file(sr / "scripts" / "sh2_build.py", ec) ||
            !std::filesystem::is_regular_file(sr / "cmake" / "lowopt.cmake", ec) ||
            !std::filesystem::is_directory(sr / "third_party" / "cgltf", ec) ||
            !std::filesystem::is_directory(sr / "nfg_psxruntime", ec) ||
            !std::filesystem::is_directory(sr / "recomp" / "nfg_psxrecomp", ec) ||
            !std::filesystem::is_directory(sr / "tools" / "nfg_disc_toolkit", ec);
        if (need_build_kit) {
            const std::string branch_utf8 = (global_cfg_.update_channel == "nightly") ? "nightly" : "main";
            const std::wstring branch = (global_cfg_.update_channel == "nightly") ? L"nightly" : L"main";
            set_status(nocturne::i18n::tr("launcher.setup.fetching_kit",
                "Downloading Nocturne open-source build kit from GitHub (first-time only)..."), 0.04f);
            push_log("=== Downloading open-source build kit (" + branch_utf8 + ") ===");
            const std::wstring sr_escaped = escape_ps_single_quoted(safe_win_arg_path(sr));
            std::wstring ps_cmd =
                L"powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command \""
                L"$ErrorActionPreference='Stop'; [Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12; "
                L"Add-Type -AssemblyName System.IO.Compression.FileSystem; "
                L"$dst='" + sr_escaped + L"'; "
                L"$tmp=Join-Path $env:TEMP ('nocturne_kit_' + [guid]::NewGuid().ToString('N')); "
                L"$zip=$tmp + '.zip'; "
                L"$url='https://github.com/NfgOdin/Shadow-Hearts-Nocturne/archive/refs/heads/" + branch + L".zip'; "
                L"Write-Output ('Fetching ' + $url); "
                L"$req=[Net.HttpWebRequest]::Create($url); $req.UserAgent='NocturneLauncher/1.0'; $req.AllowAutoRedirect=$true; "
                L"$resp=$req.GetResponse(); $total=$resp.ContentLength; $in=$resp.GetResponseStream(); "
                L"$out=[IO.File]::Create($zip); $buf=New-Object byte[] 65536; $got=[int64]0; $sw=[Diagnostics.Stopwatch]::StartNew(); $lastMs=-500; "
                L"try { while (($n=$in.Read($buf,0,$buf.Length)) -gt 0) { "
                L"  $out.Write($buf,0,$n); $got+=$n; "
                L"  if (($sw.ElapsedMilliseconds - $lastMs) -ge 350) { "
                L"    $lastMs=$sw.ElapsedMilliseconds; $mb=[math]::Round($got/1048576.0, 1); "
                L"    if ($total -gt 0) { $pct=[int][math]::Min(100, ($got*100/$total)); $tmb=[math]::Round($total/1048576.0, 1); Write-Output ('@@PROG:DL:' + $pct + '|Downloading build kit: ' + $mb + ' / ' + $tmb + ' MB (' + $pct + '%)'); } "
                L"    else { $est=[int][math]::Min(95, ($mb / 35.0) * 95); Write-Output ('@@PROG:DL:' + $est + '|Downloading build kit: ' + $mb + ' MB received...'); } "
                L"  } "
                L"} } finally { $out.Close(); $in.Close(); $resp.Close(); } "
                L"$finalMb=[math]::Round($got/1048576.0, 1); Write-Output ('[OK] Downloaded build kit (' + $finalMb + ' MB).'); "
                L"Write-Output 'Extracting build kit...'; "
                L"[IO.Directory]::CreateDirectory($tmp) | Out-Null; "
                L"$za=[IO.Compression.ZipFile]::OpenRead($zip); $cnt=$za.Entries.Count; $idx=0; $lastMs=-500; "
                L"try { foreach ($e in $za.Entries) { "
                L"  $idx++; $ep=Join-Path $tmp ($e.FullName -replace '/','\\'); "
                L"  if ($e.FullName.EndsWith('/')) { [IO.Directory]::CreateDirectory($ep) | Out-Null } "
                L"  else { [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($ep)) | Out-Null; [IO.Compression.ZipFileExtensions]::ExtractToFile($e, $ep, $true) } "
                L"  if (($sw.ElapsedMilliseconds - $lastMs) -ge 250) { $lastMs=$sw.ElapsedMilliseconds; $pct=[int]($idx*100/[math]::Max(1,$cnt)); Write-Output ('@@PROG:EX:' + $pct + '|Extracting build kit: ' + $pct + '% (' + $idx + '/' + $cnt + ' files)'); } "
                L"} } finally { $za.Dispose(); } "
                L"$inner=(Get-ChildItem -Directory $tmp | Select-Object -First 1).FullName; "
                L"$items=@('CMakeLists.txt','LICENSE','cmake','scripts','runtime','nfg_psxruntime','recomp','host','launcher','assets','docs','tools','third_party','tests'); "
                L"$ci=0; foreach ($item in $items) { "
                L"  $ci++; $s=Join-Path $inner $item; "
                L"  Write-Output ('@@PROG:CP:' + [int]($ci*100/$items.Count) + '|Staging build kit: ' + $item + '...'); "
                L"  if (Test-Path $s) { Copy-Item -Path $s -Destination $dst -Recurse -Force } "
                L"} "
                L"Remove-Item $zip -Force -ErrorAction SilentlyContinue; "
                L"Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue; "
                L"Write-Output '[OK] Build kit staged.'\"";
            const int krc = run_process_streaming(sr, ps_cmd, [&](const std::string &line) {
                if (line.rfind("@@PROG:", 0) == 0) {
                    const std::size_t bar = line.find('|');
                    const std::string detail = (bar != std::string::npos) ? line.substr(bar + 1) : std::string{};
                    const std::string tag = line.substr(7, bar != std::string::npos ? bar - 7 : std::string::npos);
                    const std::size_t col = tag.find(':');
                    const std::string kind = (col != std::string::npos) ? tag.substr(0, col) : std::string{};
                    int pct = 0;
                    if (col != std::string::npos) {
                        try { pct = std::clamp(std::stoi(tag.substr(col + 1)), 0, 100); } catch (...) {}
                    }
                    float mapped = 0.04f;
                    if (kind == "DL") mapped = 0.04f + 0.06f * (static_cast<float>(pct) / 100.0f);
                    else if (kind == "EX") mapped = 0.10f + 0.03f * (static_cast<float>(pct) / 100.0f);
                    else if (kind == "CP") mapped = 0.13f + 0.02f * (static_cast<float>(pct) / 100.0f);
                    set_live_progress(mapped, detail);
                    return;
                }
                push_log(line);
            });
            if (krc != 0 || !std::filesystem::is_regular_file(sr / "scripts" / "portable.ps1", ec)) {
                push_log("[ERROR] Failed to download build kit from GitHub (exit code " + std::to_string(krc) + "). Check internet connection.");
                all_ok = false;
            }
        }

        // Phase 1: Auto-bootstrap portable toolchain if not present yet
        if (all_ok && !portable_toolchain_ready(sr)) {
            set_status(nocturne::i18n::tr("launcher.setup.bootstrapping",
                "Downloading portable toolchain (Clang, Ninja, Python) into tools/portable/ (first-time only)..."), 0.15f);
            const std::filesystem::path ps1 = sr / "scripts" / "portable.ps1";
            if (!std::filesystem::is_regular_file(ps1, ec)) {
                push_log("[ERROR] scripts/portable.ps1 not found — cannot bootstrap portable toolchain.");
                all_ok = false;
            } else {
                const std::wstring cmd = L"powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File \"" +
                                         ps1.wstring() + L"\" -SkipBusyBox";
                float tc_prog = 0.15f;
                const int rc = run_process_streaming(sr, cmd, [&](const std::string &line) {
                    push_log(line);
                    const std::string low = to_lower_ascii(line);
                    if (low.find("download") != std::string::npos || low.find("extract") != std::string::npos ||
                        low.find("ready") != std::string::npos || low.find("installed") != std::string::npos ||
                        low.find("llvm") != std::string::npos || low.find("cmake") != std::string::npos ||
                        low.find("ninja") != std::string::npos || low.find("python") != std::string::npos) {
                        tc_prog = std::min(0.28f, tc_prog + 0.012f);
                        set_live_progress(tc_prog, line);
                    }
                });
                if (rc != 0) {
                    push_log("[ERROR] Portable toolchain bootstrap failed with exit code " + std::to_string(rc));
                    all_ok = false;
                }
            }
        }

        // Phase 2: Build each selected game using its official builder script
        const std::filesystem::path py_exe_path = sr / "tools" / "portable" / "python" / "python.exe";
        const std::wstring py_exe = std::filesystem::is_regular_file(py_exe_path, ec) ? py_exe_path.wstring() : L"python.exe";

        static constexpr const char *kBuildScripts[4] = {
            "koudelka_build.py", "sh1_build.py", "sh2_build.py", "sh3_build.py"
        };
        static constexpr const char *kGameNames[4] = {
            "Koudelka (1898)", "Shadow Hearts (1913)", "Shadow Hearts: Covenant (1915)", "Shadow Hearts: From the New World (1929)"
        };

        if (all_ok) {
            const float step_span = 0.70f / static_cast<float>(std::max<std::size_t>(1, queue.size()));
            for (std::size_t qi = 0; qi < queue.size(); ++qi) {
                const int gidx = queue[qi];
                const float base_p = 0.28f + static_cast<float>(qi) * step_span;
                set_status(nocturne::i18n::tr_fmt("launcher.setup.building_game",
                    "Building {0} ({1}/{2})...",
                    {kGameNames[gidx], std::to_string(qi + 1), std::to_string(queue.size())}), base_p);

                const std::filesystem::path script = sr / "scripts" / kBuildScripts[gidx];
                if (!std::filesystem::is_regular_file(script, ec)) {
                    push_log(std::string("[ERROR] Builder script missing: ") + path_utf8(script));
                    all_ok = false;
                    break;
                }

                std::wstring cmd = L"\"" + py_exe + L"\" -X utf8 \"" + script.wstring() + L"\"";
                if (gidx == 0) {
                    const std::filesystem::path kpath(utf8_to_wide(disc1_copy[0]));
                    cmd += L" --source \"" + safe_win_arg_path(kpath) + L"\"";
                    // If the user/scanner pointed at a single-disc subfolder (e.g. ".../Koudelka (USA) (Disc 1)"),
                    // also pass its parent folder so koudelka_build.py discovers Discs 1-4 automatically.
                    const std::string klow = to_lower_ascii(path_utf8(kpath.filename()));
                    if ((klow.find("disc 1") != std::string::npos || klow.find("disc1") != std::string::npos) &&
                        kpath.has_parent_path()) {
                        cmd += L" --source \"" + safe_win_arg_path(kpath.parent_path()) + L"\"";
                    }
                } else if (gidx == 2) {
                    const bool direct_jp_dc = (dc_mode == 3 && !dc1_copy.empty());
                    const std::string &use_d1 = direct_jp_dc ? dc1_copy : disc1_copy[2];
                    const std::string &use_d2 = direct_jp_dc ? dc2_copy : disc2_copy[2];
                    cmd += L" --disc1 \"" + safe_win_arg_path(std::filesystem::path(utf8_to_wide(use_d1))) + L"\"";
                    if (!use_d2.empty()) cmd += L" --disc2 \"" + safe_win_arg_path(std::filesystem::path(utf8_to_wide(use_d2))) + L"\"";
                } else {
                    cmd += L" --disc \"" + safe_win_arg_path(std::filesystem::path(utf8_to_wide(disc1_copy[gidx]))) + L"\"";
                }
                cmd += L" --install-dir \"" + safe_win_arg_path(install_dir) + L"\" --non-interactive --skip-app-check --jobs 2";
                // Skip rebuilding the shared engine when prebuilt engine EXEs are already staged
                const std::filesystem::path need_eng = install_dir / "engine" / (gidx == 0 ? "nfg_psx.exe" : "nfg_ps2.exe");
                if (std::filesystem::is_regular_file(need_eng, ec)) {
                    cmd += L" --game-dll-only";
                }
                cmd += keep_sources ? L" --keep-sources" : L" --delete-sources";

                push_log(std::string("=== Building ") + kGameNames[gidx] + " ===");
                float game_sub = 0.02f;
                const int rc = run_process_streaming(sr, cmd, [&](const std::string &line) {
                    push_log(line);
                    // Parse Ninja "[cur/tot]" progress lines for smooth real-time progress bar movement
                    if (line.size() > 4 && line[0] == '[') {
                        const std::size_t sl = line.find('/');
                        const std::size_t rb = line.find(']');
                        if (sl != std::string::npos && rb != std::string::npos && sl < rb) {
                            try {
                                const int cur = std::stoi(line.substr(1, sl - 1));
                                const int tot = std::stoi(line.substr(sl + 1, rb - sl - 1));
                                if (tot > 0 && cur >= 0 && cur <= tot) {
                                    const float frac = static_cast<float>(cur) / static_cast<float>(tot);
                                    game_sub = std::max(game_sub, 0.25f + 0.70f * frac);
                                    set_live_progress(base_p + step_span * game_sub, line);
                                    return;
                                }
                            } catch (...) {}
                        }
                    }
                    const std::string low = to_lower_ascii(line);
                    if (low.find("extract") != std::string::npos || low.find("unpack") != std::string::npos) {
                        game_sub = std::max(game_sub, std::min(0.18f, game_sub + 0.02f));
                        set_live_progress(base_p + step_span * game_sub, line);
                    } else if (low.find("recompil") != std::string::npos || low.find("nfg_psxrecomp") != std::string::npos || low.find("psxrecomp") != std::string::npos ||
                               low.find("eerecomp") != std::string::npos) {
                        game_sub = std::max(game_sub, std::min(0.24f, game_sub + 0.02f));
                        set_live_progress(base_p + step_span * game_sub, line);
                    } else if (low.find("staging") != std::string::npos || low.find("ready to play") != std::string::npos) {
                        game_sub = std::max(game_sub, 0.96f);
                        set_live_progress(base_p + step_span * game_sub, line);
                    }
                });
                if (rc != 0) {
                    push_log(std::string("[ERROR] ") + kGameNames[gidx] + " build failed (exit code " + std::to_string(rc) + ").");
                    all_ok = false;
                    break;
                }

                // Optional Covenant Director's Cut upgrade if requested & JP DC discs present (not used for direct JP DC mode 3)
                if (gidx == 2 && dc_mode != 3 && apply_dc && !dc1_copy.empty()) {
                    const std::filesystem::path dc_script = sr / "scripts" / "sh2_dc_upgrade.py";
                    if (std::filesystem::is_regular_file(dc_script, ec)) {
                        set_status(nocturne::i18n::tr("launcher.setup.upgrading_dc",
                            "Applying Shadow Hearts: Covenant Director's Cut upgrade..."), base_p + step_span * 0.7f);
                        const std::wstring active_ed = (dc_mode == 2) ? L"undub" : L"regular";
                        std::wstring dcmd = L"\"" + py_exe + L"\" -X utf8 \"" + dc_script.wstring() +
                                            L"\" --dc1 \"" + safe_win_arg_path(std::filesystem::path(utf8_to_wide(dc1_copy))) + L"\"";
                        if (!dc2_copy.empty()) dcmd += L" --dc2 \"" + safe_win_arg_path(std::filesystem::path(utf8_to_wide(dc2_copy))) + L"\"";
                        dcmd += L" --install-dir \"" + safe_win_arg_path(install_dir) +
                                L"\" --edition both --active-edition " + active_ed + L" --non-interactive --skip-app-check --jobs 2";
                        push_log("=== Applying Covenant Director's Cut Upgrade ===");
                        const int drc = run_process_streaming(sr, dcmd, push_log);
                        if (drc != 0) {
                            push_log("[WARN] Director's Cut upgrade exited with code " + std::to_string(drc) + " (base game is still playable).");
                        }
                    }
                }
            }
        }

        {
            std::lock_guard<std::mutex> lk(setup_mu_);
            setup_building_ = false;
            setup_build_done_ = true;
            setup_build_ok_ = all_ok;
            setup_progress_ = all_ok ? 1.0f : setup_progress_;
            setup_status_line_ = all_ok
                ? nocturne::i18n::tr("launcher.setup.done_ok", "All selected games built & ready to play!")
                : nocturne::i18n::tr("launcher.setup.done_fail", "Build encountered an error — review the log below.");
        }
        if (target_hwnd && IsWindow(target_hwnd)) {
            InvalidateRect(target_hwnd, nullptr, FALSE);
        }
    });
}

void LauncherApp::render_setup_wizard(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 28.0f;
    const float max_w = std::min(1020.0f, (area.right - area.left) - pad * 2.0f);
    const float x0 = area.left + ((area.right - area.left) - max_w) * 0.5f;
    const float x1 = x0 + max_w;
    float y = area.top + 18.0f;

    // Header row: Title + Skip / Back to Hub
    draw_text(rt, nocturne::i18n::tr("launcher.setup.title", "Setup Walkthrough — Add Your Retail Discs"),
              fmt_h1_, D2D1::RectF(x0, y, x1 - 160.0f, y + 34.0f), col_rgba(255, 250, 236));
    if (!setup_building_) {
        const D2D1_RECT_F r_skip{x1 - 148.0f, y, x1, y + 34.0f};
        draw_button(rt, "setup_skip_hub", r_skip,
                    nocturne::i18n::tr("launcher.setup.skip_hub", "Skip to Hub"),
                    pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        trilogy_summaries_ = load_trilogy_summaries(state_.paths.root_dir);
                        page_ = Page::Trilogy;
                    });
        register_tooltip(r_skip, nocturne::i18n::tr("launcher.tooltip.setup_skip",
            "Close the Setup Walkthrough and return to the Soul Chronicle Hub."));
    }
    y += 42.0f;

    // 3-step indicator pills
    const std::string step_labels[3] = {
        nocturne::i18n::tr("launcher.setup.step1", "1. Pick Your Discs"),
        nocturne::i18n::tr("launcher.setup.step2", "2. Safe Defaults & Confirm"),
        nocturne::i18n::tr("launcher.setup.step3", "3. Build & Play"),
    };
    const float sw = (max_w - 20.0f) / 3.0f;
    for (int s = 0; s < 3; ++s) {
        const D2D1_RECT_F sr{x0 + static_cast<float>(s) * (sw + 10.0f), y,
                             x0 + static_cast<float>(s) * (sw + 10.0f) + sw, y + 30.0f};
        const bool active = (setup_step_ == s);
        const bool done = (setup_step_ > s);
        if (ID2D1SolidColorBrush *bg = solid_brush(rt, active ? with_a(pal.accent_crimson, 0.72f)
                                                              : (done ? with_a(pal.good, 0.22f) : pal.card_bg))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sr, 7.0f, 7.0f), bg);
        }
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, active ? pal.border_hi : (done ? pal.good : with_a(pal.border, 0.55f)))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(sr, 7.0f, 7.0f), bd, active ? 1.4f : 1.0f);
        }
        draw_text(rt, step_labels[s], fmt_small_, sr,
                  active ? col_rgba(255, 250, 236) : (done ? pal.good : pal.text_dim),
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    y += 44.0f;

    static constexpr GameId kOrder[4] = {
        GameId::Koudelka, GameId::ShadowHearts1, GameId::Covenant, GameId::FromTheNewWorld
    };
    static constexpr const char *kYears[4] = {"1898", "1913", "1915", "1929"};

    // =========================================================================
    // STEP 0: PICK YOUR DISCS (1-Click Folder Scan + Per-Game Manual Pickers)
    // =========================================================================
    if (setup_step_ == 0) {
        bool scanning = false;
        std::string scan_msg;
        {
            std::lock_guard<std::mutex> lk(setup_mu_);
            scanning = setup_scanning_;
            scan_msg = setup_scan_summary_;
        }

        // Top 1-Click ROM Folder Auto-Scan Banner
        const D2D1_RECT_F scan_card{x0, y, x1, y + 74.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(scan_card, 10.0f, 10.0f),
                           with_a(pal.accent_crimson, 0.26f), pal.card_bg);
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(pal.accent, 0.62f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(scan_card, 10.0f, 10.0f), bd, 1.2f);
        }
        draw_text(rt, nocturne::i18n::tr("launcher.setup.byod_hdr", "Bring Your Own Discs (BYOD) — 100% Local & Portable"),
                  fmt_card_title_, D2D1::RectF(scan_card.left + 16, scan_card.top + 10, scan_card.right - 260, scan_card.top + 32),
                  col_rgba(255, 250, 236));
        float scan_sub_x = scan_card.left + 16.0f;
        if (scanning) {
            draw_spinner(rt, scan_card.left + 23.0f, scan_card.top + 47.0f, 6.5f, pal, 1.8f);
            scan_sub_x = scan_card.left + 36.0f;
        }
        draw_text(rt, scan_msg.empty()
                      ? nocturne::i18n::tr("launcher.setup.byod_sub", "Point to your ROM folder to auto-detect all 4 games (.iso, .chd, .cso, .bin/.cue), or pick individual discs below.")
                      : scan_msg,
                  fmt_small_, D2D1::RectF(scan_sub_x, scan_card.top + 36, scan_card.right - 260, scan_card.bottom - 10),
                  scan_msg.empty() ? pal.text_dim : pal.accent);
        if (scanning) {
            draw_activity_bar(rt, D2D1::RectF(scan_card.left + 14.0f, scan_card.bottom - 8.0f, scan_card.right - 14.0f, scan_card.bottom - 3.0f),
                              -1.0f, true, false, pal);
        }

        const D2D1_RECT_F r_scan{scan_card.right - 242.0f, scan_card.top + 16.0f, scan_card.right - 16.0f, scan_card.bottom - 16.0f};
        draw_button(rt, "setup_scan_folder", r_scan,
                    scanning ? nocturne::i18n::tr("launcher.setup.scanning_short", "Scanning...")
                             : nocturne::i18n::tr("launcher.setup.scan_btn", "Scan ROM Folder..."),
                    pal.accent_crimson, pal.border_hi, col_rgba(255, 250, 236), true, [this]() {
                        const auto dir = browse_for_folder_win32(hwnd_, utf8_to_wide(nocturne::i18n::tr("launcher.dlg.roms", "Select your PS1 / PS2 ROMs folder to auto-detect Koudelka & Shadow Hearts discs")).c_str());
                        if (!dir.empty()) start_setup_rom_scan(dir);
                    });
        register_tooltip(r_scan, nocturne::i18n::tr("launcher.tooltip.setup_scan",
            "Auto-scan a folder (and subfolders) for Koudelka (4 discs), Shadow Hearts, Covenant (2 discs), and From the New World."));
        y += 88.0f;

        // 4 Per-Game Disc Picker Cards
        const float row_h = 84.0f;
        const float row_gap = 10.0f;
        int ready_to_build = 0;

        for (int i = 0; i < 4; ++i) {
            const GameId gid = kOrder[i];
            const GameProfile &gp = game_profile(gid);
            const TrilogyCardSummary &gs = trilogy_summaries_[static_cast<std::size_t>(gid)];
            const bool sel = setup_selected_[i];
            const bool has_d1 = !setup_disc1_[i].empty();
            if (sel && has_d1) ++ready_to_build;

            const D2D1_RECT_F cr{x0, y, x1, y + row_h};
            const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 9.0f, 9.0f);
            if (ID2D1SolidColorBrush *bg = solid_brush(rt, sel ? with_a(pal.accent_crimson, 0.22f) : pal.card_bg)) {
                rt->FillRoundedRectangle(crr, bg);
            }
            if (ID2D1SolidColorBrush *bd = solid_brush(rt, sel ? pal.border_hi : with_a(pal.border, 0.55f))) {
                rt->DrawRoundedRectangle(crr, bd, sel ? 1.4f : 1.0f);
            }

            // Checkbox
            const D2D1_RECT_F chk{cr.left + 14.0f, cr.top + 28.0f, cr.left + 40.0f, cr.top + 54.0f};
            draw_button(rt, "setup_chk_" + std::to_string(i), chk, sel ? "✓" : "",
                        sel ? pal.accent_crimson : col_rgba(20, 18, 32),
                        sel ? pal.border_hi : pal.border, col_rgba(255, 250, 236), false, [this, i]() {
                            audio_.play(SoundCue::Click);
                            setup_selected_[i] = !setup_selected_[i];
                        });
            register_tooltip(chk, nocturne::i18n::tr("launcher.tooltip.setup_chk",
                "Include or exclude this game from the installation queue."));

            // Title + Status + Path
            const float tx0 = chk.right + 14.0f;
            const float right_btns_w = (i == 2) ? 276.0f : 156.0f;
            const float tx1 = cr.right - right_btns_w - 16.0f;
            draw_text(rt, std::string(kYears[i]) + "  •  " + gp.full_title, fmt_card_title_,
                      D2D1::RectF(tx0, cr.top + 10.0f, tx1, cr.top + 32.0f), col_rgba(255, 250, 236));

            std::string sub;
            D2D1_COLOR_F sub_col = pal.text_dim;
            if (has_d1) {
                sub = path_utf8(path_from_utf8(setup_disc1_[i]).filename());
                if (i == 2 && !setup_disc2_[2].empty()) {
                    sub += "  +  " + path_utf8(path_from_utf8(setup_disc2_[2]).filename());
                }
                sub_col = pal.good;
            } else if (gs.ready_to_play) {
                sub = nocturne::i18n::tr("launcher.setup.already_installed", "Already installed & ready (pick a disc only if you want to rebuild)");
                sub_col = pal.accent;
            } else {
                sub = (i == 0)
                    ? nocturne::i18n::tr("launcher.setup.koudelka_hint", "Select the folder containing Koudelka Discs 1-4 (.chd or .bin/.cue)")
                    : nocturne::i18n::tr("launcher.setup.disc_hint", "No disc selected yet — click Browse Disc... or use Scan ROM Folder above");
            }
            draw_text(rt, sub, fmt_small_, D2D1::RectF(tx0, cr.top + 38.0f, tx1, cr.bottom - 10.0f), sub_col);

            // Browse button(s)
            if (i == 2) {
                const D2D1_RECT_F b1{cr.right - 270.0f, cr.top + 22.0f, cr.right - 144.0f, cr.bottom - 22.0f};
                const D2D1_RECT_F b2{cr.right - 134.0f, cr.top + 22.0f, cr.right - 14.0f, cr.bottom - 22.0f};
                draw_button(rt, "setup_browse_d1_2", b1,
                            nocturne::i18n::tr("launcher.setup.disc1_btn", "Disc 1..."),
                            pal.card_hover, pal.border, pal.text, false, [this]() {
                                const auto p = browse_for_disc_win32(hwnd_, utf8_to_wide(nocturne::i18n::tr("launcher.dlg.sh2_d1", "Select Shadow Hearts: Covenant Disc 1 (.iso / .chd / .cso)")).c_str());
                                if (!p.empty()) {
                                    setup_disc1_[2] = path_utf8(p);
                                    setup_selected_[2] = true;
                                    const std::string ext = to_lower_ascii(path_utf8(p.extension()));
                                    setup_sh2_base_serial_ = (ext == ".iso" || ext == ".bin") ? probe_disc_serial_native(p) : std::string{};
                                    if (!setup_sh2_base_serial_.empty() &&
                                        (setup_sh2_base_serial_.rfind("SLES_", 0) == 0 ||
                                         setup_sh2_base_serial_.rfind("SLPS_", 0) == 0 ||
                                         setup_sh2_base_serial_.rfind("SLPM_", 0) == 0)) {
                                        setup_dc_mode_ = 0;
                                        setup_apply_dc_ = false;
                                    }
                                }
                            });
                register_tooltip(b1, nocturne::i18n::tr("launcher.tooltip.setup_browse", "Browse for a retail disc image (.iso, .chd, .cso, .bin/.cue)."));
                draw_button(rt, "setup_browse_d2_2", b2,
                            nocturne::i18n::tr("launcher.setup.disc2_btn", "Disc 2..."),
                            pal.card_hover, pal.border, pal.text, false, [this]() {
                                const auto p = browse_for_disc_win32(hwnd_, utf8_to_wide(nocturne::i18n::tr("launcher.dlg.sh2_d2", "Select Shadow Hearts: Covenant Disc 2 (.iso / .chd / .cso)")).c_str());
                                if (!p.empty()) { setup_disc2_[2] = path_utf8(p); setup_selected_[2] = true; }
                            });
                register_tooltip(b2, nocturne::i18n::tr("launcher.tooltip.setup_browse_d2", "Browse for Shadow Hearts: Covenant Disc 2 (optional, recommended)."));
            } else {
                const D2D1_RECT_F b1{cr.right - 150.0f, cr.top + 22.0f, cr.right - 14.0f, cr.bottom - 22.0f};
                draw_button(rt, "setup_browse_" + std::to_string(i), b1,
                            (i == 0) ? nocturne::i18n::tr("launcher.setup.folder_btn", "Pick Folder...")
                                     : nocturne::i18n::tr("launcher.setup.browse_btn", "Browse Disc..."),
                            pal.card_hover, pal.border, pal.text, false, [this, i]() {
                                const auto p = (i == 0)
                                    ? browse_for_folder_win32(hwnd_, utf8_to_wide(nocturne::i18n::tr("launcher.dlg.kdl", "Select folder containing Koudelka Discs 1-4 (.chd or .bin/.cue)")).c_str())
                                    : browse_for_disc_win32(hwnd_, utf8_to_wide(nocturne::i18n::tr("launcher.dlg.ps2_disc", "Select retail PS2 disc image (.iso / .chd / .cso)")).c_str());
                                if (!p.empty()) { setup_disc1_[i] = path_utf8(p); setup_selected_[i] = true; }
                            });
                register_tooltip(b1, nocturne::i18n::tr("launcher.tooltip.setup_browse", "Browse for a retail disc image (.iso, .chd, .cso, .bin/.cue)."));
            }
            y += row_h + row_gap;
        }

        // Bottom Continue button
        const float by = area.bottom - 64.0f;
        const D2D1_RECT_F r_next{x1 - 210.0f, by, x1, by + 44.0f};
        draw_button(rt, "setup_next_step", r_next,
                    nocturne::i18n::tr("launcher.setup.continue_btn", "Continue →"),
                    ready_to_build > 0 ? pal.accent_crimson : col_rgba(40, 38, 52),
                    ready_to_build > 0 ? pal.border_hi : pal.border,
                    ready_to_build > 0 ? col_rgba(255, 250, 236) : pal.text_dim,
                    ready_to_build > 0, [this, ready_to_build]() {
                        if (ready_to_build <= 0) {
                            show_toast(nocturne::i18n::tr("launcher.setup.none_selected", "Select at least one game and its disc image first."));
                            return;
                        }
                        audio_.play(SoundCue::TabSwitch);
                        setup_step_ = 1;
                    });
        register_tooltip(r_next, nocturne::i18n::tr("launcher.tooltip.setup_continue",
            "Proceed to review safe defaults and start building your selected game(s)."));
        return;
    }

    // =========================================================================
    // STEP 1: SAFE DEFAULTS & CONFIRM
    // =========================================================================
    if (setup_step_ == 1) {
        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
        const bool tc_ready = portable_toolchain_ready(sr);

        // Summary Card
        const D2D1_RECT_F sum_r{x0, y, x1, y + 130.0f};
        if (ID2D1SolidColorBrush *bg = solid_brush(rt, pal.card_bg)) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sum_r, 10.0f, 10.0f), bg);
        }
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(pal.border, 0.60f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(sum_r, 10.0f, 10.0f), bd, 1.0f);
        }
        draw_text(rt, nocturne::i18n::tr("launcher.setup.ready_queue", "GAMES QUEUED TO INSTALL"), fmt_pill_,
                  D2D1::RectF(sum_r.left + 16, sum_r.top + 12, sum_r.right - 16, sum_r.top + 28), pal.accent);

        float qy = sum_r.top + 34.0f;
        for (int i = 0; i < 4; ++i) {
            if (!setup_selected_[i] || setup_disc1_[i].empty()) continue;
            const GameProfile &gp = game_profile(kOrder[i]);
            const std::string line = std::string("•  ") + gp.full_title + "  —  " + path_utf8(path_from_utf8(setup_disc1_[i]).filename());
            draw_text(rt, line, fmt_small_, D2D1::RectF(sum_r.left + 20, qy, sum_r.right - 16, qy + 20), pal.text);
            qy += 22.0f;
        }
        y += 144.0f;

        // Safe Defaults Toggle Card
        const D2D1_RECT_F opt_r{x0, y, x1, y + 150.0f};
        if (ID2D1SolidColorBrush *bg = solid_brush(rt, pal.card_bg)) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(opt_r, 10.0f, 10.0f), bg);
        }
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(pal.border, 0.60f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(opt_r, 10.0f, 10.0f), bd, 1.0f);
        }
        draw_text(rt, nocturne::i18n::tr("launcher.setup.options_hdr", "SAFE DEFAULTS & OPTIONAL EXTRAS"), fmt_pill_,
                  D2D1::RectF(opt_r.left + 16, opt_r.top + 12, opt_r.right - 16, opt_r.top + 28), pal.accent);

        // Toggle 1: Keep original ISO/CHD files untouched
        const D2D1_RECT_F r_keep{opt_r.left + 16, opt_r.top + 38, opt_r.right - 16, opt_r.top + 76};
        draw_button(rt, "setup_keep_iso", r_keep,
                    (setup_keep_sources_ ? "[✓]  " : "[ ]  ") +
                    nocturne::i18n::tr("launcher.setup.keep_sources", "Keep my original ISO / CHD files untouched (Recommended)"),
                    setup_keep_sources_ ? with_a(pal.good, 0.18f) : col_rgba(22, 20, 34),
                    setup_keep_sources_ ? pal.good : pal.border, pal.text, false, [this]() {
                        audio_.play(SoundCue::Click);
                        setup_keep_sources_ = !setup_keep_sources_;
                    });
        register_tooltip(r_keep, nocturne::i18n::tr("launcher.tooltip.setup_keep",
            "When checked, your original disc images are never deleted after building."));

        // Toggle 2: Optional Covenant Director's Cut (only if Covenant is queued)
        if (setup_selected_[2] && !setup_disc1_[2].empty()) {
            const D2D1_RECT_F r_dc{opt_r.left + 16, opt_r.top + 88, opt_r.right - 16, opt_r.top + 126};
            const bool base_is_jp_dc = is_jp_dc_serial(setup_sh2_base_serial_);
            const bool base_is_pal_or_jp_orig = !setup_sh2_base_serial_.empty() &&
                (setup_sh2_base_serial_.rfind("SLES_", 0) == 0 ||
                 setup_sh2_base_serial_ == "SLPS_253.34" || setup_sh2_base_serial_ == "SLPS_253.35");
            if (base_is_jp_dc) {
                if (ID2D1SolidColorBrush *bg = solid_brush(rt, with_a(pal.good, 0.14f))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(r_dc, 7.0f, 7.0f), bg);
                }
                if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(pal.good, 0.55f))) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(r_dc, 7.0f, 7.0f), bd, 1.0f);
                }
                draw_text(rt, nocturne::i18n::tr("launcher.setup.jp_dc_native",
                              "✓ Native Japanese Director's Cut detected — installs directly with all DC content."),
                          fmt_small_, D2D1::RectF(r_dc.left + 12, r_dc.top, r_dc.right - 12, r_dc.bottom),
                          pal.good, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                register_tooltip(r_dc, nocturne::i18n::tr("launcher.tooltip.setup_jp_dc_native",
                    "This disc is already the complete Japanese Director's Cut; no cross-region upgrade patch is needed."));
            } else if (!base_is_pal_or_jp_orig) {
                std::string dc_lbl;
                if (setup_dc_mode_ == 1) {
                    dc_lbl = nocturne::i18n::tr("launcher.setup.dc_mode_reg",
                        "Covenant Edition: Director's Cut (English Dub + DC Content)");
                } else if (setup_dc_mode_ == 2) {
                    dc_lbl = nocturne::i18n::tr("launcher.setup.dc_mode_undub",
                        "Covenant Edition: Director's Cut (UnDub: JP Voices + EN Text)");
                } else if (setup_dc_mode_ == 3) {
                    dc_lbl = nocturne::i18n::tr("launcher.setup.dc_mode_jp",
                        "Covenant Edition: Native Japanese Director's Cut (Full JP)");
                } else {
                    dc_lbl = nocturne::i18n::tr("launcher.setup.dc_mode_off",
                        "Covenant Edition: Original US Release (No Director's Cut)");
                }
                const bool active_dc = (setup_dc_mode_ != 0);
                draw_button(rt, "setup_dc_toggle", r_dc,
                            (active_dc ? "[✓]  " : "[ ]  ") + dc_lbl,
                            active_dc ? with_a(pal.accent_crimson, 0.28f) : col_rgba(22, 20, 34),
                            active_dc ? pal.border_hi : pal.border, pal.text, false, [this]() {
                                audio_.play(SoundCue::Click);
                                const int max_mode = setup_dc_d1_.empty() ? 2 : 3;
                                int next = (setup_dc_mode_ + 1) % (max_mode + 1);
                                if ((next == 1 || next == 2) && setup_dc_d1_.empty()) {
                                    const auto p = browse_for_disc_win32(hwnd_, utf8_to_wide(nocturne::i18n::tr("launcher.dlg.dc_d1", "Select JP Shadow Hearts II: Director's Cut Disc 1")).c_str());
                                    if (!p.empty()) {
                                        setup_dc_d1_ = path_utf8(p);
                                    } else {
                                        next = 0;
                                    }
                                }
                                setup_dc_mode_ = next;
                                setup_apply_dc_ = (next == 1 || next == 2);
                            });
                register_tooltip(r_dc, nocturne::i18n::tr("launcher.tooltip.setup_dc_mode",
                    "Click to cycle Covenant edition: Original US, Director's Cut (English Dub), Director's Cut (UnDub), or Native JP DC."));
            }
        }
        y += 164.0f;

        // Portable Toolchain status banner
        const D2D1_RECT_F tc_r{x0, y, x1, y + 54.0f};
        if (ID2D1SolidColorBrush *bg = solid_brush(rt, tc_ready ? with_a(pal.good, 0.14f) : with_a(pal.accent, 0.14f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(tc_r, 8.0f, 8.0f), bg);
        }
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, tc_ready ? with_a(pal.good, 0.55f) : with_a(pal.accent, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(tc_r, 8.0f, 8.0f), bd, 1.0f);
        }
        draw_text(rt, tc_ready
                      ? nocturne::i18n::tr("launcher.setup.tc_ready", "✓ Portable Build Toolchain is ready — no extra downloads required.")
                      : nocturne::i18n::tr("launcher.setup.tc_auto", "First-time setup: Portable Clang/Ninja/Python (~400 MB) will auto-download into tools/portable/ — 100% self-contained."),
                  fmt_small_, D2D1::RectF(tc_r.left + 16, tc_r.top + 8, tc_r.right - 16, tc_r.bottom - 8),
                  tc_ready ? pal.good : pal.accent, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Bottom Back + Build buttons
        const float by = area.bottom - 64.0f;
        const D2D1_RECT_F r_back{x0, by, x0 + 150.0f, by + 44.0f};
        draw_button(rt, "setup_back_step", r_back,
                    nocturne::i18n::tr("launcher.setup.back_btn", "← Back"),
                    pal.card_bg, pal.border, pal.text, false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        setup_step_ = 0;
                    });
        register_tooltip(r_back, nocturne::i18n::tr("launcher.tooltip.setup_back", "Return to disc selection."));

        const D2D1_RECT_F r_go{x1 - 260.0f, by, x1, by + 44.0f};
        draw_button(rt, "setup_start_build", r_go,
                    nocturne::i18n::tr("launcher.setup.build_btn", "Install & Build Games"),
                    pal.accent_crimson, pal.border_hi, col_rgba(255, 250, 236), true, [this]() {
                        audio_.play(SoundCue::Click);
                        start_setup_build();
                    });
        register_tooltip(r_go, nocturne::i18n::tr("launcher.tooltip.setup_build",
            "Recompile your selected retail disc(s) locally into games/<slug>/game.dll and create mods folders."));
        return;
    }

    // =========================================================================
    // STEP 2: LIVE BUILD PROGRESS & LOG
    // =========================================================================
    std::string st_line;
    std::string active_detail;
    float prog = 0.0f;
    bool building = false;
    bool done = false;
    bool ok = false;
    std::uint64_t start_ms = 0;
    std::vector<std::string> log_copy;
    {
        std::lock_guard<std::mutex> lk(setup_mu_);
        st_line = setup_status_line_;
        active_detail = setup_active_detail_;
        prog = setup_progress_;
        building = setup_building_;
        done = setup_build_done_;
        ok = setup_build_ok_;
        start_ms = setup_build_start_ms_;
        log_copy = setup_log_lines_;
    }

    // Status row: rotating gothic ring spinner (while working) + headline + live % & elapsed timer
    float st_x0 = x0;
    if (building) {
        draw_spinner(rt, x0 + 11.0f, y + 13.0f, 9.5f, pal, 2.3f);
        st_x0 = x0 + 28.0f;
    }
    const int pct_int = std::clamp(static_cast<int>(std::round(prog * 100.0f)), 0, 100);
    std::string right_meta = std::to_string(pct_int) + "%";
    if (start_ms > 0) {
        const std::uint64_t now_ms = GetTickCount64();
        const std::uint64_t elapsed_s = (now_ms >= start_ms) ? ((now_ms - start_ms) / 1000ULL) : 0ULL;
        char tbuf[32];
        std::snprintf(tbuf, sizeof(tbuf), "  •  %02llu:%02llu",
                      static_cast<unsigned long long>(elapsed_s / 60ULL),
                      static_cast<unsigned long long>(elapsed_s % 60ULL));
        right_meta += tbuf;
    }
    draw_text(rt, st_line, fmt_card_title_, D2D1::RectF(st_x0, y, x1 - 150.0f, y + 28.0f),
              done ? (ok ? pal.good : pal.warn) : col_rgba(255, 250, 236));
    draw_text(rt, right_meta, fmt_small_, D2D1::RectF(x1 - 146.0f, y + 2.0f, x1, y + 26.0f),
              done ? (ok ? pal.good : pal.warn) : pal.accent,
              DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    y += 34.0f;

    // Animated Progress Bar (with live sweeping shimmer & track pulse while working)
    const D2D1_RECT_F pbar{x0, y, x1, y + 14.0f};
    draw_activity_bar(rt, pbar, prog, building, done && ok, pal);
    y += 28.0f;

    // Live Output Log Box
    const float by = area.bottom - 64.0f;
    const D2D1_RECT_F log_r{x0, y, x1, by - 16.0f};
    if (ID2D1SolidColorBrush *lbg = solid_brush(rt, col_rgba(12, 11, 20, 0.94f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(log_r, 9.0f, 9.0f), lbg);
    }
    if (ID2D1SolidColorBrush *lbd = solid_brush(rt, with_a(pal.border, 0.55f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(log_r, 9.0f, 9.0f), lbd, 1.0f);
    }
    const float footer_h = building ? 30.0f : 0.0f;
    const float line_h = 18.0f;
    const int max_lines = std::max(1, static_cast<int>((log_r.bottom - log_r.top - 20.0f - footer_h) / line_h));
    const int start_idx = std::max(0, static_cast<int>(log_copy.size()) - max_lines);
    float ly = log_r.top + 10.0f;
    for (int i = start_idx; i < static_cast<int>(log_copy.size()); ++i) {
        const std::string &ln = log_copy[static_cast<std::size_t>(i)];
        D2D1_COLOR_F col = pal.text_dim;
        if (ln.find("[ERROR]") != std::string::npos) col = pal.warn;
        else if (ln.find("===") != std::string::npos || ln.find("[OK]") != std::string::npos) col = pal.accent;
        draw_text(rt, ln, fmt_small_, D2D1::RectF(log_r.left + 12.0f, ly, log_r.right - 12.0f, ly + line_h), col);
        ly += line_h;
    }

    // Live animated activity footer inside the log box while working (never a static black screen)
    if (building) {
        const D2D1_RECT_F foot_r{log_r.left + 1.0f, log_r.bottom - footer_h, log_r.right - 1.0f, log_r.bottom - 1.0f};
        if (ID2D1SolidColorBrush *fbg = solid_brush(rt, col_rgba(22, 18, 34, 0.96f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(foot_r, 8.0f, 8.0f), fbg);
        }
        if (ID2D1SolidColorBrush *sep = solid_brush(rt, with_a(pal.accent, 0.28f))) {
            rt->DrawLine(D2D1::Point2F(foot_r.left + 10.0f, foot_r.top),
                         D2D1::Point2F(foot_r.right - 10.0f, foot_r.top), sep, 1.0f);
        }
        draw_spinner(rt, foot_r.left + 20.0f, (foot_r.top + foot_r.bottom) * 0.5f, 6.5f, pal, 1.8f);
        const int dot_phase = static_cast<int>(std::fmod(time_sec_ * 2.5f, 4.0f));
        const char *dots = (dot_phase == 0) ? "" : (dot_phase == 1) ? "." : (dot_phase == 2) ? ".." : "...";
        const std::string live_msg = (active_detail.empty() ? st_line : active_detail) + " " + dots;
        const float pulse = 0.72f + 0.28f * std::sin(time_sec_ * 3.8f);
        draw_text(rt, live_msg, fmt_small_,
                  D2D1::RectF(foot_r.left + 34.0f, foot_r.top + 4.0f, foot_r.right - 12.0f, foot_r.bottom - 4.0f),
                  with_a(pal.accent, pulse), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    if (done) {
        const D2D1_RECT_F r_done{x1 - 240.0f, by, x1, by + 44.0f};
        draw_button(rt, "setup_finish_play", r_done,
                    ok ? nocturne::i18n::tr("launcher.setup.play_now_btn", "Enter Soul Chronicle →")
                       : nocturne::i18n::tr("launcher.setup.try_again_btn", "← Back to Discs"),
                    ok ? pal.accent_crimson : pal.card_hover, pal.border_hi, col_rgba(255, 250, 236), ok, [this, ok]() {
                        audio_.play(SoundCue::TabSwitch);
                        trilogy_summaries_ = load_trilogy_summaries(state_.paths.root_dir);
                        if (ok) {
                            page_ = Page::Trilogy;
                        } else {
                            setup_step_ = 0;
                        }
                    });
        register_tooltip(r_done, ok
            ? nocturne::i18n::tr("launcher.tooltip.setup_finish", "Return to the Soul Chronicle Hub and launch your newly built game!")
            : nocturne::i18n::tr("launcher.tooltip.setup_retry", "Return to disc selection to adjust paths and retry."));
    }
}

}  // namespace launcher

#endif
