#include "retroachievements.hpp"

#ifdef NOCTURNE_WITH_RCHEEVOS
extern "C" {
#include "rc_client.h"
#include "rc_consoles.h"
#include "rc_error.h"
#include "md5.h"
}
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>
#include <unordered_set>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincrypt.h>
#include <winhttp.h>
#endif

namespace ra {
namespace {

std::string trim_copy(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

std::string base64_encode(const std::uint8_t *data, std::size_t len) {
    static constexpr char kTab[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2u) / 3u) * 4u);
    std::size_t i = 0;
    while (i + 3u <= len) {
        const std::uint32_t v = (static_cast<std::uint32_t>(data[i]) << 16) |
                                (static_cast<std::uint32_t>(data[i + 1]) << 8) |
                                static_cast<std::uint32_t>(data[i + 2]);
        out.push_back(kTab[(v >> 18) & 63u]);
        out.push_back(kTab[(v >> 12) & 63u]);
        out.push_back(kTab[(v >> 6) & 63u]);
        out.push_back(kTab[v & 63u]);
        i += 3u;
    }
    if (i < len) {
        std::uint32_t v = static_cast<std::uint32_t>(data[i]) << 16;
        if (i + 1u < len) v |= static_cast<std::uint32_t>(data[i + 1]) << 8;
        out.push_back(kTab[(v >> 18) & 63u]);
        out.push_back(kTab[(v >> 12) & 63u]);
        out.push_back(i + 1u < len ? kTab[(v >> 6) & 63u] : '=');
        out.push_back('=');
    }
    return out;
}

bool base64_decode(std::string_view in, std::vector<std::uint8_t> &out) {
    out.clear();
    if (in.empty() || (in.size() % 4u) != 0u) return false;
    auto dec = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    out.reserve((in.size() / 4u) * 3u);
    for (std::size_t i = 0; i < in.size(); i += 4u) {
        const int a = dec(in[i]);
        const int b = dec(in[i + 1]);
        const int c = (in[i + 2] == '=') ? -2 : dec(in[i + 2]);
        const int d = (in[i + 3] == '=') ? -2 : dec(in[i + 3]);
        if (a < 0 || b < 0 || c == -1 || d == -1) return false;
        const std::uint32_t v = (static_cast<std::uint32_t>(a) << 18) |
                                (static_cast<std::uint32_t>(b) << 12) |
                                (static_cast<std::uint32_t>(c >= 0 ? c : 0) << 6) |
                                static_cast<std::uint32_t>(d >= 0 ? d : 0);
        out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
        if (c >= 0) out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
        if (d >= 0) out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    }
    return true;
}

// Case-insensitive file lookup inside a virtual disc folder (supports subdirectories like "DIR/FILE.EXE").
bool find_disc_file_ci(const std::filesystem::path &root, std::string_view rel_path,
                       std::filesystem::path &out_path) {
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) return false;

    std::vector<std::string> parts;
    std::string cur;
    for (char c : rel_path) {
        if (c == '/' || c == '\\') {
            if (!cur.empty()) {
                parts.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) parts.push_back(cur);
    if (parts.empty()) return false;

    std::filesystem::path p = root;
    for (const std::string &part : parts) {
        const std::string want = to_lower_ascii(part);
        bool found = false;
        std::filesystem::path direct = p / part;
        if (std::filesystem::exists(direct, ec)) {
            p = direct;
            found = true;
        } else {
            for (const auto &entry : std::filesystem::directory_iterator(p, ec)) {
                if (to_lower_ascii(entry.path().filename().string()) == want) {
                    p = entry.path();
                    found = true;
                    break;
                }
            }
        }
        if (!found) return false;
    }
    if (!std::filesystem::is_regular_file(p, ec)) return false;
    out_path = p;
    return true;
}

// Matches rc_hash_find_playstation_executable in third_party/rcheevos/src/hash/rc_hash_disc.c.
bool parse_system_cnf_boot(const std::filesystem::path &disc_dir,
                           const char *boot_key, const char *cdrom_prefix,
                           std::string &out_exe_name) {
    std::filesystem::path cnf_path;
    if (!find_disc_file_ci(disc_dir, "SYSTEM.CNF", cnf_path)) return false;
    std::ifstream f(cnf_path, std::ios::binary);
    if (!f) return false;
    std::string buf(2048, '\0');
    f.read(buf.data(), static_cast<std::streamsize>(buf.size() - 1));
    const std::size_t n = static_cast<std::size_t>(f.gcount());
    buf.resize(n);

    const std::size_t key_len = std::strlen(boot_key);
    const std::size_t prefix_len = std::strlen(cdrom_prefix);
    const char *ptr = buf.c_str();
    while (*ptr) {
        if (std::strncmp(ptr, boot_key, key_len) == 0) {
            ptr += key_len;
            while (*ptr && std::isspace(static_cast<unsigned char>(*ptr))) ++ptr;
            if (*ptr == '=') {
                ++ptr;
                while (*ptr && std::isspace(static_cast<unsigned char>(*ptr))) ++ptr;
                if (std::strncmp(ptr, cdrom_prefix, prefix_len) == 0) ptr += prefix_len;
                while (*ptr == '\\') ++ptr;
                const char *start = ptr;
                while (*ptr && !std::isspace(static_cast<unsigned char>(*ptr)) && *ptr != ';') ++ptr;
                if (ptr > start) {
                    out_exe_name.assign(start, static_cast<std::size_t>(ptr - start));
                    return true;
                }
                return false;
            }
        }
        while (*ptr && *ptr != '\n') ++ptr;
        if (*ptr == '\n') ++ptr;
    }
    return false;
}

#ifdef _WIN32
std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

struct HttpResult {
    int status_code = 0; // 0 = transport error
    std::string body;
};

HttpResult winhttp_request(const std::string &url, const std::string &post_data,
                           const std::string &content_type, const std::string &user_agent) {
    HttpResult res;
    const std::wstring wurl = utf8_to_wide(url);
    if (wurl.empty()) return res;

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[256]{};
    wchar_t path_buf[2048]{};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host_buf));
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path_buf));
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        return res;
    }

    const std::wstring wua = utf8_to_wide(user_agent);
    HINTERNET hSession = WinHttpOpen(wua.empty() ? L"ShadowHeartsNocturne/1.0" : wua.c_str(),
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return res;
    WinHttpSetTimeouts(hSession, 8000, 8000, 10000, 15000);

    HINTERNET hConnect = WinHttpConnect(hSession, host_buf, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return res;
    }

    const bool is_https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    const wchar_t *verb = post_data.empty() ? L"GET" : L"POST";
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, verb, path_buf[0] ? path_buf : L"/",
                                            nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            is_https ? WINHTTP_FLAG_SECURE : 0);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return res;
    }

    std::wstring extra_headers;
    if (!post_data.empty()) {
        std::string ct = content_type.empty() ? "application/x-www-form-urlencoded" : content_type;
        extra_headers = L"Content-Type: " + utf8_to_wide(ct) + L"\r\n";
    }

    BOOL ok = WinHttpSendRequest(
        hRequest,
        extra_headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : extra_headers.c_str(),
        extra_headers.empty() ? 0u : static_cast<DWORD>(extra_headers.size()),
        post_data.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char *>(post_data.data()),
        static_cast<DWORD>(post_data.size()),
        static_cast<DWORD>(post_data.size()),
        0);

    if (ok && WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD status = 0;
        DWORD status_sz = sizeof(status);
        if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz, WINHTTP_NO_HEADER_INDEX)) {
            res.status_code = static_cast<int>(status);
        }

        std::array<char, 8192> chunk{};
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0) break;
            DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(chunk.size()));
            DWORD got = 0;
            if (!WinHttpReadData(hRequest, chunk.data(), to_read, &got) || got == 0) break;
            res.body.append(chunk.data(), got);
            if (res.body.size() > (16u << 20)) break; // 16 MB safety cap
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return res;
}
#endif

} // namespace

std::string protect_token(const std::string &plain_token) {
    if (plain_token.empty()) return {};
#ifdef _WIN32
    DATA_BLOB in_blob{};
    in_blob.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(plain_token.data()));
    in_blob.cbData = static_cast<DWORD>(plain_token.size());
    DATA_BLOB out_blob{};
    if (!CryptProtectData(&in_blob, L"NocturneRA", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &out_blob)) {
        return {};
    }
    std::string encoded = "dpapi:" + base64_encode(out_blob.pbData, out_blob.cbData);
    LocalFree(out_blob.pbData);
    return encoded;
#else
    return "plain:" + base64_encode(reinterpret_cast<const std::uint8_t *>(plain_token.data()), plain_token.size());
#endif
}

std::string unprotect_token(const std::string &protected_token) {
    if (protected_token.empty()) return {};
#ifdef _WIN32
    constexpr std::string_view kPrefix = "dpapi:";
    if (protected_token.rfind(kPrefix, 0) != 0) return {};
    std::vector<std::uint8_t> raw;
    if (!base64_decode(std::string_view(protected_token).substr(kPrefix.size()), raw) || raw.empty()) {
        return {};
    }
    DATA_BLOB in_blob{};
    in_blob.pbData = raw.data();
    in_blob.cbData = static_cast<DWORD>(raw.size());
    DATA_BLOB out_blob{};
    if (!CryptUnprotectData(&in_blob, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &out_blob)) {
        return {};
    }
    std::string plain(reinterpret_cast<const char *>(out_blob.pbData), out_blob.cbData);
    LocalFree(out_blob.pbData);
    return plain;
#else
    constexpr std::string_view kPrefix = "plain:";
    if (protected_token.rfind(kPrefix, 0) != 0) return {};
    std::vector<std::uint8_t> raw;
    if (!base64_decode(std::string_view(protected_token).substr(kPrefix.size()), raw)) return {};
    return std::string(reinterpret_cast<const char *>(raw.data()), raw.size());
#endif
}

std::filesystem::path find_launcher_root(const std::filesystem::path &hint_dir) {
    std::error_code ec;
    std::filesystem::path cur = hint_dir;
    if (cur.empty()) cur = std::filesystem::current_path(ec);
    if (std::filesystem::is_regular_file(cur, ec)) cur = cur.parent_path();
    for (int depth = 0; depth < 6 && !cur.empty(); ++depth) {
        if (std::filesystem::is_regular_file(cur / "launcher.ini", ec) ||
            std::filesystem::is_regular_file(cur / "Shadow Hearts Nocturne.exe", ec) ||
            std::filesystem::is_directory(cur / "games", ec)) {
            return cur;
        }
        auto parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }
    return hint_dir.empty() ? std::filesystem::current_path(ec) : hint_dir;
}

StoredConfig load_stored_config(const std::filesystem::path &root_dir) {
    StoredConfig cfg;
    const std::filesystem::path ini_path = root_dir / "launcher.ini";
    std::ifstream f(ini_path, std::ios::binary);
    if (!f) return cfg;

    std::string line;
    std::string raw_token;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string t = trim_copy(line);
        if (t.empty() || t[0] == '#' || t[0] == ';' || t[0] == '[') continue;
        const std::size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = to_lower_ascii(trim_copy(std::string_view(t).substr(0, eq)));
        const std::string val = trim_copy(std::string_view(t).substr(eq + 1));
        if (key == "ra_username") cfg.username = val;
        else if (key == "ra_token") raw_token = val;
        else if (key == "achievement_mode") cfg.mode = parse_mode(val);
    }
    if (!raw_token.empty()) {
        cfg.token = unprotect_token(raw_token);
    }
    return cfg;
}

bool compute_ps1_disc_hash(const std::filesystem::path &disc_dir, std::string &out_hash, std::string *out_exe_name) {
    out_hash.clear();
#ifndef NOCTURNE_WITH_RCHEEVOS
    (void)disc_dir;
    (void)out_exe_name;
    return false;
#else
    std::string exe_name;
    std::filesystem::path exe_path;
    if (parse_system_cnf_boot(disc_dir, "BOOT", "cdrom:", exe_name)) {
        if (!find_disc_file_ci(disc_dir, exe_name, exe_path)) exe_path.clear();
    }
    if (exe_path.empty()) {
        if (find_disc_file_ci(disc_dir, "PSX.EXE", exe_path)) {
            exe_name = "PSX.EXE";
        } else if (find_disc_file_ci(disc_dir / "exe", "SLUS_010.51", exe_path)) {
            exe_name = "SLUS_010.51";
        } else if (find_disc_file_ci(disc_dir, "SLUS_010.51", exe_path)) {
            exe_name = "SLUS_010.51";
        } else {
            return false;
        }
    }

    std::ifstream f(exe_path, std::ios::binary);
    if (!f) return false;
    std::array<std::uint8_t, 32> hdr{};
    f.read(reinterpret_cast<char *>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
    if (f.gcount() < static_cast<std::streamsize>(hdr.size())) return false;

    std::error_code ec;
    const std::uint64_t file_size = std::filesystem::file_size(exe_path, ec);
    if (ec || file_size < 32u) return false;

    std::uint64_t hash_size = file_size;
    if (std::memcmp(hdr.data(), "PS-X EXE", 7) == 0) {
        const std::uint32_t body_len =
            (static_cast<std::uint32_t>(hdr[31]) << 24) |
            (static_cast<std::uint32_t>(hdr[30]) << 16) |
            (static_cast<std::uint32_t>(hdr[29]) << 8) |
            static_cast<std::uint32_t>(hdr[28]);
        hash_size = static_cast<std::uint64_t>(body_len) + 2048u;
        if (hash_size > file_size) hash_size = file_size;
    }

    f.seekg(0, std::ios::beg);
    md5_state_t md5{};
    md5_init(&md5);
    md5_append(&md5, reinterpret_cast<const md5_byte_t *>(exe_name.data()), static_cast<int>(exe_name.size()));

    std::array<char, 65536> buf{};
    std::uint64_t remaining = hash_size;
    while (remaining > 0) {
        const std::size_t chunk = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, buf.size()));
        f.read(buf.data(), static_cast<std::streamsize>(chunk));
        const std::size_t got = static_cast<std::size_t>(f.gcount());
        if (got == 0) break;
        md5_append(&md5, reinterpret_cast<const md5_byte_t *>(buf.data()), static_cast<int>(got));
        remaining -= got;
    }

    md5_byte_t digest[16]{};
    md5_finish(&md5, digest);
    char hex[33]{};
    for (int i = 0; i < 16; ++i) std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    out_hash.assign(hex, 32);
    if (out_exe_name) *out_exe_name = exe_name;
    return true;
#endif
}

bool compute_ps2_disc_hash(const std::filesystem::path &disc_dir, std::string &out_hash, std::string *out_exe_name) {
    out_hash.clear();
#ifndef NOCTURNE_WITH_RCHEEVOS
    (void)disc_dir;
    (void)out_exe_name;
    return false;
#else
    std::string exe_name;
    if (!parse_system_cnf_boot(disc_dir, "BOOT2", "cdrom0:", exe_name)) return false;

    std::filesystem::path exe_path;
    if (!find_disc_file_ci(disc_dir, exe_name, exe_path)) return false;

    std::ifstream f(exe_path, std::ios::binary);
    if (!f) return false;

    std::error_code ec;
    const std::uint64_t file_size = std::filesystem::file_size(exe_path, ec);
    if (ec || file_size < 4u) return false;

    md5_state_t md5{};
    md5_init(&md5);
    md5_append(&md5, reinterpret_cast<const md5_byte_t *>(exe_name.data()), static_cast<int>(exe_name.size()));

    std::array<char, 65536> buf{};
    std::uint64_t remaining = file_size;
    while (remaining > 0) {
        const std::size_t chunk = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, buf.size()));
        f.read(buf.data(), static_cast<std::streamsize>(chunk));
        const std::size_t got = static_cast<std::size_t>(f.gcount());
        if (got == 0) break;
        md5_append(&md5, reinterpret_cast<const md5_byte_t *>(buf.data()), static_cast<int>(got));
        remaining -= got;
    }

    md5_byte_t digest[16]{};
    md5_finish(&md5, digest);
    char hex[33]{};
    for (int i = 0; i < 16; ++i) std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    out_hash.assign(hex, 32);
    if (out_exe_name) *out_exe_name = exe_name;
    return true;
#endif
}

bool compute_ps2_hash_from_elf(std::string_view boot_program, const std::uint8_t *elf_data,
                               std::size_t elf_size, std::string &out_hash) {
    out_hash.clear();
#ifndef NOCTURNE_WITH_RCHEEVOS
    (void)boot_program;
    (void)elf_data;
    (void)elf_size;
    return false;
#else
    if (!elf_data || elf_size < 4u) return false;
    std::string_view name = boot_program;
    if (name.rfind("cdrom0:", 0) == 0) name.remove_prefix(7);
    while (!name.empty() && (name.front() == '\\' || name.front() == '/')) name.remove_prefix(1);
    const std::size_t semi = name.find(';');
    if (semi != std::string_view::npos) name = name.substr(0, semi);
    const std::string exe_name = trim_copy(name);
    if (exe_name.empty()) return false;

    md5_state_t md5{};
    md5_init(&md5);
    md5_append(&md5, reinterpret_cast<const md5_byte_t *>(exe_name.data()), static_cast<int>(exe_name.size()));
    std::size_t off = 0;
    while (off < elf_size) {
        const std::size_t chunk = std::min<std::size_t>(elf_size - off, 65536u);
        md5_append(&md5, reinterpret_cast<const md5_byte_t *>(elf_data + off), static_cast<int>(chunk));
        off += chunk;
    }
    md5_byte_t digest[16]{};
    md5_finish(&md5, digest);
    char hex[33]{};
    for (int i = 0; i < 16; ++i) std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    out_hash.assign(hex, 32);
    return true;
#endif
}

bool compute_game_disc_hash(const std::filesystem::path &disc_dir, bool is_ps1,
                            std::string &out_hash, std::string *out_exe_name) {
    return is_ps1 ? compute_ps1_disc_hash(disc_dir, out_hash, out_exe_name)
                  : compute_ps2_disc_hash(disc_dir, out_hash, out_exe_name);
}

bool download_badge_sync(const std::string &url, const std::filesystem::path &dest_path) {
    if (url.empty() || dest_path.empty()) return false;
    std::error_code ec;
    if (std::filesystem::is_regular_file(dest_path, ec) && std::filesystem::file_size(dest_path, ec) > 64u) {
        return true;
    }
#ifdef _WIN32
    HttpResult r = winhttp_request(url, {}, {}, "ShadowHeartsNocturne/1.0 (Windows)");
    if (r.status_code != 200 || r.body.size() < 64u) return false;
    std::filesystem::create_directories(dest_path.parent_path(), ec);
    const std::filesystem::path tmp = dest_path.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(r.body.data(), static_cast<std::streamsize>(r.body.size()));
        if (!out.good()) return false;
    }
    std::filesystem::rename(tmp, dest_path, ec);
    if (ec) {
        std::filesystem::remove(dest_path, ec);
        std::filesystem::rename(tmp, dest_path, ec);
    }
    return !ec;
#else
    (void)url;
    (void)dest_path;
    return false;
#endif
}

// ============================================================================
// ra::Client::Impl
// ============================================================================

struct Client::Impl {
#ifdef NOCTURNE_WITH_RCHEEVOS
    struct HttpJob {
        std::string url;
        std::string post_data;
        std::string content_type;
        rc_client_server_callback_t callback = nullptr;
        void *callback_data = nullptr;
    };

    struct BadgeJob {
        std::string url;
        std::filesystem::path dest;
    };

    mutable std::mutex client_mu;
    rc_client_t *client = nullptr;
    MemoryReadFn read_fn;
    std::filesystem::path badge_cache_dir;
    std::string user_agent;

    Snapshot snap;
    OverlayState overlay;
    std::deque<ToastEvent> toast_queue;
    std::uint32_t rp_frame_counter = 0;

    // Async HTTP worker for rc_client API calls
    std::mutex http_mu;
    std::condition_variable http_cv;
    std::deque<HttpJob> http_queue;
    bool http_stop = false;
    std::thread http_thread;

    // Separate low-priority badge image download worker
    std::mutex badge_mu;
    std::condition_variable badge_cv;
    std::deque<BadgeJob> badge_queue;
    std::unordered_set<std::string> badge_queued_keys;
    bool badge_stop = false;
    std::thread badge_thread;

    static std::uint32_t RC_CCONV read_memory_cb(std::uint32_t address, std::uint8_t *buffer,
                                                 std::uint32_t num_bytes, rc_client_t *c) {
        auto *self = static_cast<Impl *>(rc_client_get_userdata(c));
        if (!self || !self->read_fn) {
            std::memset(buffer, 0, num_bytes);
            return num_bytes;
        }
        return self->read_fn(address, buffer, num_bytes);
    }

    static void RC_CCONV server_call_cb(const rc_api_request_t *request,
                                        rc_client_server_callback_t callback,
                                        void *callback_data, rc_client_t *c) {
        auto *self = static_cast<Impl *>(rc_client_get_userdata(c));
        if (!self || !request || !request->url) {
            rc_api_server_response_t resp{};
            resp.http_status_code = RC_API_SERVER_RESPONSE_CLIENT_ERROR;
            if (callback) callback(&resp, callback_data);
            return;
        }
        HttpJob job;
        job.url = request->url;
        if (request->post_data) job.post_data = request->post_data;
        if (request->content_type) job.content_type = request->content_type;
        job.callback = callback;
        job.callback_data = callback_data;
        {
            std::lock_guard<std::mutex> lk(self->http_mu);
            if (!self->http_stop) self->http_queue.push_back(std::move(job));
        }
        self->http_cv.notify_one();
    }

    static void RC_CCONV event_handler_cb(const rc_client_event_t *event, rc_client_t *c) {
        auto *self = static_cast<Impl *>(rc_client_get_userdata(c));
        if (!self || !event) return;
        // Caller already holds self->client_mu.
        switch (event->type) {
        case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
            if (event->achievement) {
                ToastEvent t;
                t.header = "RETROACHIEVEMENTS UNLOCKED";
                t.title = event->achievement->title ? event->achievement->title : "";
                t.description = event->achievement->description ? event->achievement->description : "";
                t.points = event->achievement->points;
                t.badge_name = event->achievement->badge_name;
                self->toast_queue.push_back(std::move(t));
                if (event->achievement->badge_url && event->achievement->badge_url[0]) {
                    self->enqueue_badge_download(event->achievement->badge_url,
                                                 event->achievement->badge_name, false);
                }
                self->refresh_snapshot_locked();
            }
            break;
        case RC_CLIENT_EVENT_GAME_COMPLETED: {
            ToastEvent t;
            t.header = "RETROACHIEVEMENTS COMPLETED";
            t.title = self->snap.game_title.empty() ? "Game Completed!" : self->snap.game_title;
            t.description = "All RetroAchievements unlocked (Softcore)";
            t.is_completion = true;
            self->toast_queue.push_back(std::move(t));
            self->refresh_snapshot_locked();
            break;
        }
        case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_SHOW:
        case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_UPDATE:
            if (event->achievement) {
                self->overlay.has_progress = true;
                self->overlay.progress_title = event->achievement->title ? event->achievement->title : "";
                self->overlay.progress_text = event->achievement->measured_progress;
                self->overlay.progress_percent = event->achievement->measured_percent;
            }
            break;
        case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_HIDE:
            self->overlay.has_progress = false;
            self->overlay.progress_title.clear();
            self->overlay.progress_text.clear();
            self->overlay.progress_percent = 0.0f;
            break;
        case RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_SHOW:
            ++self->overlay.active_challenges;
            if (event->achievement && event->achievement->title) {
                self->overlay.challenge_title = event->achievement->title;
            }
            break;
        case RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_HIDE:
            if (self->overlay.active_challenges > 0) --self->overlay.active_challenges;
            if (self->overlay.active_challenges == 0) self->overlay.challenge_title.clear();
            break;
        case RC_CLIENT_EVENT_DISCONNECTED:
            self->snap.disconnected = true;
            self->snap.status_message = "RA Disconnected — pending unlocks will retry";
            break;
        case RC_CLIENT_EVENT_RECONNECTED:
            self->snap.disconnected = false;
            self->snap.status_message = "RA Reconnected";
            break;
        case RC_CLIENT_EVENT_SERVER_ERROR:
            if (event->server_error && event->server_error->error_message) {
                self->snap.status_message = event->server_error->error_message;
            }
            break;
        default:
            break;
        }
    }

    static void RC_CCONV login_cb(int result, const char *error_message, rc_client_t *c, void *userdata) {
        auto *self = static_cast<Impl *>(userdata);
        if (!self) return;
        // Caller (http_worker_loop) already holds client_mu.
        self->snap.logging_in = false;
        if (result == RC_OK) {
            const rc_client_user_t *user = rc_client_get_user_info(c);
            self->snap.logged_in = (user != nullptr);
            self->snap.login_error.clear();
            if (user) {
                self->snap.username = user->username ? user->username : "";
                self->snap.display_name = user->display_name ? user->display_name : self->snap.username;
                self->snap.token = user->token ? user->token : "";
                self->snap.score_hardcore = user->score;
                self->snap.score_softcore = user->score_casual;
                self->snap.status_message = "Signed in as " + self->snap.display_name + " (Softcore)";
            }
        } else {
            self->snap.logged_in = false;
            self->snap.token.clear();
            self->snap.login_error = error_message ? error_message : "RetroAchievements login failed";
            self->snap.status_message = self->snap.login_error;
        }
    }

    static void RC_CCONV load_game_cb(int result, const char *error_message, rc_client_t *c, void *userdata) {
        auto *self = static_cast<Impl *>(userdata);
        if (!self) return;
        // Caller already holds client_mu.
        self->snap.game_loading = false;
        if (result == RC_OK) {
            const rc_client_game_t *g = rc_client_get_game_info(c);
            if (g && g->id != 0) {
                self->snap.game_loaded = true;
                self->snap.game_unrecognized = false;
                self->snap.disconnected = false;
                self->refresh_snapshot_locked();
                self->snap.status_message = "RA Active (Softcore): " + self->snap.game_title;

                ToastEvent banner;
                banner.header = "RETROACHIEVEMENTS (SOFTCORE)";
                banner.title = self->snap.game_title;
                banner.description = std::to_string(self->snap.num_unlocked) + " / " +
                                     std::to_string(self->snap.num_total) + " achievements unlocked";
                banner.is_info = true;
                self->toast_queue.push_back(std::move(banner));
            } else {
                self->snap.game_loaded = false;
                self->snap.game_unrecognized = true;
                self->snap.achievements.clear();
                self->snap.status_message = "Unrecognized disc hash — RA inactive (Nocturne Trophies active)";
            }
        } else {
            self->snap.game_loaded = false;
            self->snap.game_unrecognized = (result == RC_NO_GAME_LOADED);
            self->snap.status_message = error_message ? error_message : "Could not load RA game data";
        }
    }

    void refresh_snapshot_locked() {
        if (!client) return;
        const rc_client_user_t *user = rc_client_get_user_info(client);
        snap.logged_in = (user != nullptr);
        if (user) {
            snap.username = user->username ? user->username : "";
            snap.display_name = user->display_name ? user->display_name : snap.username;
            if (user->token && user->token[0]) snap.token = user->token;
            snap.score_hardcore = user->score;
            snap.score_softcore = user->score_casual;
        }

        const rc_client_game_t *g = rc_client_get_game_info(client);
        if (!g || g->id == 0) {
            snap.game_loaded = false;
            snap.game_id = 0;
            snap.game_title.clear();
            snap.rich_presence.clear();
            snap.num_unlocked = 0;
            snap.num_total = 0;
            snap.points_unlocked = 0;
            snap.points_total = 0;
            snap.achievements.clear();
            return;
        }

        snap.game_loaded = true;
        snap.game_unrecognized = false;
        snap.game_id = g->id;
        snap.game_title = g->title ? g->title : "";
        if (g->hash && g->hash[0]) snap.game_hash = g->hash;
        snap.game_badge_url = g->badge_url ? g->badge_url : "";

        rc_client_user_game_summary_t sum{};
        rc_client_get_user_game_summary(client, &sum);
        snap.num_unlocked = sum.num_unlocked_achievements;
        snap.num_total = sum.num_promoted_achievements;
        snap.points_unlocked = sum.points_unlocked;
        snap.points_total = sum.points_available;

        char rp_buf[256]{};
        if (rc_client_has_rich_presence(client)) {
            rc_client_get_rich_presence_message(client, rp_buf, sizeof(rp_buf));
        }
        snap.rich_presence = rp_buf;

        snap.achievements.clear();
        rc_client_achievement_list_t *list = rc_client_create_achievement_list(
            client, RC_CLIENT_ACHIEVEMENT_CATEGORY_PROMOTED, RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
        if (list) {
            for (std::uint32_t b = 0; b < list->num_buckets; ++b) {
                const auto &bucket = list->buckets[b];
                for (std::uint32_t i = 0; i < bucket.num_achievements; ++i) {
                    const rc_client_achievement_t *a = bucket.achievements[i];
                    if (!a) continue;
                    AchievementItem item;
                    item.id = a->id;
                    item.title = a->title ? a->title : "";
                    item.description = a->description ? a->description : "";
                    item.points = a->points;
                    item.unlocked = (a->unlocked != RC_CLIENT_ACHIEVEMENT_UNLOCKED_NONE) ||
                                    (a->state == RC_CLIENT_ACHIEVEMENT_STATE_UNLOCKED);
                    item.unlocked_hardcore = (a->unlocked & RC_CLIENT_ACHIEVEMENT_UNLOCKED_HARDCORE) != 0;
                    item.unlock_time = static_cast<std::int64_t>(a->unlock_time);
                    item.type = static_cast<int>(a->type);
                    item.rarity = a->rarity;
                    item.badge_name = a->badge_name;
                    item.badge_url = a->badge_url ? a->badge_url : "";
                    item.badge_locked_url = a->badge_locked_url ? a->badge_locked_url : "";
                    item.measured_progress = a->measured_progress;
                    item.measured_percent = a->measured_percent;
                    snap.achievements.push_back(std::move(item));
                }
            }
            rc_client_destroy_achievement_list(list);
        }
    }

    std::filesystem::path badge_path_for(const std::string &badge_name, bool locked) const {
        if (badge_cache_dir.empty() || badge_name.empty()) return {};
        return badge_cache_dir / (badge_name + (locked ? "_lock.png" : ".png"));
    }

    void enqueue_badge_download(const std::string &url, const std::string &badge_name, bool locked) {
        if (url.empty() || badge_name.empty() || badge_cache_dir.empty()) return;
        const std::filesystem::path dest = badge_path_for(badge_name, locked);
        std::error_code ec;
        if (std::filesystem::is_regular_file(dest, ec) && std::filesystem::file_size(dest, ec) > 64u) {
            return;
        }
        const std::string key = badge_name + (locked ? "_L" : "_U");
        {
            std::lock_guard<std::mutex> lk(badge_mu);
            if (badge_stop || !badge_queued_keys.insert(key).second) return;
            badge_queue.push_back(BadgeJob{url, dest});
        }
        badge_cv.notify_one();
    }

    void http_worker_loop() {
        for (;;) {
            HttpJob job;
            {
                std::unique_lock<std::mutex> lk(http_mu);
                http_cv.wait(lk, [&]() { return http_stop || !http_queue.empty(); });
                if (http_stop && http_queue.empty()) break;
                job = std::move(http_queue.front());
                http_queue.pop_front();
            }

            rc_api_server_response_t resp{};
            std::string body_storage;
#ifdef _WIN32
            HttpResult hr = winhttp_request(job.url, job.post_data, job.content_type, user_agent);
            if (hr.status_code > 0) {
                body_storage = std::move(hr.body);
                resp.body = body_storage.data();
                resp.body_length = body_storage.size();
                resp.http_status_code = hr.status_code;
            } else {
                resp.http_status_code = RC_API_SERVER_RESPONSE_CLIENT_ERROR;
            }
#else
            resp.http_status_code = RC_API_SERVER_RESPONSE_CLIENT_ERROR;
#endif

            std::lock_guard<std::mutex> lk(client_mu);
            if (client && job.callback) {
                job.callback(&resp, job.callback_data);
            }
        }
    }

    void badge_worker_loop() {
        for (;;) {
            BadgeJob job;
            {
                std::unique_lock<std::mutex> lk(badge_mu);
                badge_cv.wait(lk, [&]() { return badge_stop || !badge_queue.empty(); });
                if (badge_stop) break;
                job = std::move(badge_queue.front());
                badge_queue.pop_front();
            }
            download_badge_sync(job.url, job.dest);
        }
    }
#endif
};

Client::Client() : impl_(std::make_unique<Impl>()) {}
Client::~Client() { shutdown(); }

bool Client::init(MemoryReadFn read_fn, const std::filesystem::path &badge_cache_dir) {
#ifndef NOCTURNE_WITH_RCHEEVOS
    (void)read_fn;
    (void)badge_cache_dir;
    return false;
#else
    shutdown();
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    impl_->read_fn = std::move(read_fn);
    impl_->badge_cache_dir = badge_cache_dir;
    impl_->client = rc_client_create(&Impl::read_memory_cb, &Impl::server_call_cb);
    if (!impl_->client) return false;

    rc_client_set_userdata(impl_->client, impl_.get());
    rc_client_set_event_handler(impl_->client, &Impl::event_handler_cb);
    rc_client_set_hardcore_enabled(impl_->client, 0); // Softcore only in v1
    rc_client_set_allow_background_memory_reads(impl_->client, 0);

    char clause[64]{};
    rc_client_get_user_agent_clause(impl_->client, clause, sizeof(clause));
    impl_->user_agent = std::string("ShadowHeartsNocturne/1.0 (Windows) ") + clause;

    impl_->snap = Snapshot{};
    impl_->snap.initialized = true;
    impl_->overlay = OverlayState{};
    impl_->toast_queue.clear();

    {
        std::lock_guard<std::mutex> hlk(impl_->http_mu);
        impl_->http_stop = false;
        impl_->http_queue.clear();
    }
    impl_->http_thread = std::thread([this]() { impl_->http_worker_loop(); });

    {
        std::lock_guard<std::mutex> blk(impl_->badge_mu);
        impl_->badge_stop = false;
        impl_->badge_queue.clear();
        impl_->badge_queued_keys.clear();
    }
    impl_->badge_thread = std::thread([this]() { impl_->badge_worker_loop(); });
    return true;
#endif
}

void Client::shutdown() {
#ifdef NOCTURNE_WITH_RCHEEVOS
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> blk(impl_->badge_mu);
        impl_->badge_stop = true;
        impl_->badge_queue.clear();
    }
    impl_->badge_cv.notify_all();
    if (impl_->badge_thread.joinable()) impl_->badge_thread.join();

    {
        std::lock_guard<std::mutex> hlk(impl_->http_mu);
        impl_->http_stop = true;
        impl_->http_queue.clear();
    }
    impl_->http_cv.notify_all();
    if (impl_->http_thread.joinable()) impl_->http_thread.join();

    std::lock_guard<std::mutex> lk(impl_->client_mu);
    if (impl_->client) {
        rc_client_destroy(impl_->client);
        impl_->client = nullptr;
    }
    impl_->snap = Snapshot{};
    impl_->overlay = OverlayState{};
    impl_->toast_queue.clear();
#endif
}

void Client::set_memory_reader(MemoryReadFn read_fn) {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    impl_->read_fn = std::move(read_fn);
#else
    (void)read_fn;
#endif
}

void Client::set_badge_cache_dir(const std::filesystem::path &badge_cache_dir) {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    impl_->badge_cache_dir = badge_cache_dir;
#else
    (void)badge_cache_dir;
#endif
}

void Client::login_with_password(const std::string &username, const std::string &password) {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    if (!impl_->client || username.empty() || password.empty()) return;
    impl_->snap.logging_in = true;
    impl_->snap.login_error.clear();
    impl_->snap.status_message = "Signing in to RetroAchievements...";
    rc_client_begin_login_with_password(impl_->client, username.c_str(), password.c_str(),
                                        &Impl::login_cb, impl_.get());
#else
    (void)username;
    (void)password;
#endif
}

void Client::login_with_token(const std::string &username, const std::string &token) {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    if (!impl_->client || username.empty() || token.empty()) return;
    impl_->snap.logging_in = true;
    impl_->snap.login_error.clear();
    impl_->snap.status_message = "Connecting to RetroAchievements...";
    rc_client_begin_login_with_token(impl_->client, username.c_str(), token.c_str(),
                                     &Impl::login_cb, impl_.get());
#else
    (void)username;
    (void)token;
#endif
}

void Client::logout() {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    if (!impl_->client) return;
    rc_client_unload_game(impl_->client);
    rc_client_logout(impl_->client);
    impl_->snap.logged_in = false;
    impl_->snap.logging_in = false;
    impl_->snap.username.clear();
    impl_->snap.display_name.clear();
    impl_->snap.token.clear();
    impl_->snap.score_softcore = 0;
    impl_->snap.score_hardcore = 0;
    impl_->snap.game_loaded = false;
    impl_->snap.game_loading = false;
    impl_->snap.game_id = 0;
    impl_->snap.game_title.clear();
    impl_->snap.rich_presence.clear();
    impl_->snap.achievements.clear();
    impl_->snap.status_message = "Signed out of RetroAchievements";
    impl_->overlay = OverlayState{};
#endif
}

void Client::load_game_by_hash(const std::string &hash) {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    if (!impl_->client || hash.empty()) return;
    impl_->snap.game_hash = hash;
    impl_->snap.game_loading = true;
    impl_->snap.game_unrecognized = false;
    impl_->snap.status_message = "Identifying disc hash on RetroAchievements...";
    rc_client_begin_load_game(impl_->client, hash.c_str(), &Impl::load_game_cb, impl_.get());
#else
    (void)hash;
#endif
}

void Client::change_disc_by_hash(const std::string &hash) {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    if (!impl_->client || hash.empty()) return;
    if (!rc_client_is_game_loaded(impl_->client)) {
        impl_->snap.game_hash = hash;
        impl_->snap.game_loading = true;
        rc_client_begin_load_game(impl_->client, hash.c_str(), &Impl::load_game_cb, impl_.get());
        return;
    }
    impl_->snap.game_hash = hash;
    rc_client_begin_change_media(impl_->client, hash.c_str(), &Impl::load_game_cb, impl_.get());
#else
    (void)hash;
#endif
}

void Client::unload_game() {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    if (!impl_->client) return;
    rc_client_unload_game(impl_->client);
    impl_->snap.game_loaded = false;
    impl_->snap.game_loading = false;
    impl_->snap.game_id = 0;
    impl_->snap.game_title.clear();
    impl_->snap.rich_presence.clear();
    impl_->snap.achievements.clear();
    impl_->overlay = OverlayState{};
#endif
}

void Client::do_frame() {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    if (!impl_->client || !rc_client_is_game_loaded(impl_->client)) return;
    rc_client_do_frame(impl_->client);
    if (++impl_->rp_frame_counter >= 60u) {
        impl_->rp_frame_counter = 0;
        if (rc_client_has_rich_presence(impl_->client)) {
            char rp_buf[256]{};
            rc_client_get_rich_presence_message(impl_->client, rp_buf, sizeof(rp_buf));
            impl_->snap.rich_presence = rp_buf;
        }
    }
#endif
}

void Client::idle() {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    if (!impl_->client) return;
    rc_client_idle(impl_->client);
#endif
}

void Client::reset() {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    if (!impl_->client) return;
    rc_client_reset(impl_->client);
    impl_->overlay = OverlayState{};
#endif
}

bool Client::save_state_sidecar(const std::filesystem::path &state_path) {
#ifndef NOCTURNE_WITH_RCHEEVOS
    (void)state_path;
    return false;
#else
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    if (!impl_->client || !rc_client_is_game_loaded(impl_->client)) return false;
    const std::size_t sz = rc_client_progress_size(impl_->client);
    if (sz == 0) return false;
    std::vector<std::uint8_t> buf(sz);
    if (rc_client_serialize_progress_sized(impl_->client, buf.data(), buf.size()) != RC_OK) {
        return false;
    }
    const std::filesystem::path sidecar = state_path.string() + ".ra";
    std::ofstream out(sidecar, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char *>(buf.data()), static_cast<std::streamsize>(buf.size()));
    return out.good();
#endif
}

void Client::load_state_sidecar(const std::filesystem::path &state_path) {
#ifndef NOCTURNE_WITH_RCHEEVOS
    (void)state_path;
#else
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    if (!impl_->client || !rc_client_is_game_loaded(impl_->client)) return;
    const std::filesystem::path sidecar = state_path.string() + ".ra";
    std::ifstream in(sidecar, std::ios::binary);
    if (in) {
        in.seekg(0, std::ios::end);
        const std::streamoff sz = in.tellg();
        if (sz > 0 && sz < (4 << 20)) {
            in.seekg(0, std::ios::beg);
            std::vector<std::uint8_t> buf(static_cast<std::size_t>(sz));
            in.read(reinterpret_cast<char *>(buf.data()), sz);
            if (in.gcount() == sz &&
                rc_client_deserialize_progress_sized(impl_->client, buf.data(), buf.size()) == RC_OK) {
                return;
            }
        }
    }
    // Missing, older, or mismatched sidecar -> safely reset multi-frame RA triggers.
    rc_client_reset(impl_->client);
    impl_->overlay = OverlayState{};
#endif
}

void Client::prefetch_badges(int max_count) {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    int queued = 0;
    for (const auto &a : impl_->snap.achievements) {
        if (queued >= max_count) break;
        const std::string &url = a.unlocked ? a.badge_url : (a.badge_locked_url.empty() ? a.badge_url : a.badge_locked_url);
        if (!url.empty() && !a.badge_name.empty()) {
            impl_->enqueue_badge_download(url, a.badge_name, !a.unlocked);
            ++queued;
        }
    }
#else
    (void)max_count;
#endif
}

std::filesystem::path Client::badge_cache_path(const std::string &badge_name, bool locked) const {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    return impl_->badge_path_for(badge_name, locked);
#else
    (void)badge_name;
    (void)locked;
    return {};
#endif
}

Snapshot Client::snapshot() const {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    return impl_->snap;
#else
    return {};
#endif
}

std::vector<ToastEvent> Client::drain_toasts() {
    std::vector<ToastEvent> out;
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    while (!impl_->toast_queue.empty()) {
        out.push_back(std::move(impl_->toast_queue.front()));
        impl_->toast_queue.pop_front();
    }
#endif
    return out;
}

OverlayState Client::overlay_state() const {
#ifdef NOCTURNE_WITH_RCHEEVOS
    std::lock_guard<std::mutex> lk(impl_->client_mu);
    return impl_->overlay;
#else
    return {};
#endif
}

} // namespace ra
