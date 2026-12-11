#include "ra_credentials.hpp"

#include <cstring>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#endif

namespace nocturne::ra {
namespace {

constexpr char kMagic[] = "NFGRA1";        // file header, then the DPAPI blob
constexpr char kPlainTag[] = "nfg-ra-login-v1";  // first line inside the blob
constexpr char kEntropy[] = "Shadow Hearts Nocturne RetroAchievements login";

#ifdef _WIN32
bool protect(const std::string &plain, std::vector<std::uint8_t> &out) {
    DATA_BLOB in{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE *>(const_cast<char *>(plain.data()))};
    DATA_BLOB ent{static_cast<DWORD>(sizeof kEntropy - 1), reinterpret_cast<BYTE *>(const_cast<char *>(kEntropy))};
    DATA_BLOB blob{};
    if (!CryptProtectData(&in, L"Nocturne RA login", &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &blob)) return false;
    out.assign(blob.pbData, blob.pbData + blob.cbData);
    LocalFree(blob.pbData);
    return true;
}

bool unprotect(const std::vector<std::uint8_t> &data, std::string &plain) {
    DATA_BLOB in{static_cast<DWORD>(data.size()), const_cast<BYTE *>(data.data())};
    DATA_BLOB ent{static_cast<DWORD>(sizeof kEntropy - 1), reinterpret_cast<BYTE *>(const_cast<char *>(kEntropy))};
    DATA_BLOB blob{};
    if (!CryptUnprotectData(&in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &blob)) return false;
    plain.assign(reinterpret_cast<char *>(blob.pbData), blob.cbData);
    SecureZeroMemory(blob.pbData, blob.cbData);
    LocalFree(blob.pbData);
    return true;
}
#else
bool protect(const std::string &, std::vector<std::uint8_t> &) { return false; }
bool unprotect(const std::vector<std::uint8_t> &, std::string &) { return false; }
#endif

bool clean_field(const std::string &s) {
    if (s.empty() || s.size() > 256) return false;
    for (char c : s) {
        if (c == '\n' || c == '\r' || c == '\0') return false;
    }
    return true;
}

}  // namespace

std::filesystem::path credentials_path(const std::filesystem::path &nocturne_root) {
    return nocturne_root / "user" / "retroachievements.dat";
}

bool save_credentials(const std::filesystem::path &file, const Credentials &c) {
    if (!clean_field(c.user) || !clean_field(c.token)) return false;
    std::string plain = std::string(kPlainTag) + "\n" + c.user + "\n" + c.token + "\n";
    std::vector<std::uint8_t> blob;
    const bool ok = protect(plain, blob);
    std::fill(plain.begin(), plain.end(), '\0');
    if (!ok) return false;
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::filesystem::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(kMagic, sizeof kMagic - 1);
        out.write(reinterpret_cast<const char *>(blob.data()), static_cast<std::streamsize>(blob.size()));
        if (!out) return false;
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

std::optional<Credentials> load_credentials(const std::filesystem::path &file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::size_t m = sizeof kMagic - 1;
    if (data.size() <= m || std::memcmp(data.data(), kMagic, m) != 0 || data.size() > (64u << 10)) return std::nullopt;
    std::string plain;
    if (!unprotect(std::vector<std::uint8_t>(data.begin() + static_cast<std::ptrdiff_t>(m), data.end()), plain)) {
        return std::nullopt;
    }
    Credentials c;
    std::size_t a = plain.find('\n');
    std::size_t b = (a == std::string::npos) ? a : plain.find('\n', a + 1);
    std::size_t e = (b == std::string::npos) ? b : plain.find('\n', b + 1);
    const bool ok = e != std::string::npos && plain.compare(0, a, kPlainTag) == 0;
    if (ok) {
        c.user = plain.substr(a + 1, b - a - 1);
        c.token = plain.substr(b + 1, e - b - 1);
    }
    std::fill(plain.begin(), plain.end(), '\0');
    if (!ok || !clean_field(c.user) || !clean_field(c.token)) return std::nullopt;
    return c;
}

bool forget_credentials(const std::filesystem::path &file) {
    std::error_code ec;
    std::filesystem::remove(file, ec);
    return !std::filesystem::exists(file, ec);
}

}  // namespace nocturne::ra
