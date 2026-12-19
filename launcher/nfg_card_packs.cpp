// Written by NFG.
#include "nfg_card_packs.hpp"
#include "../host/i18n.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <system_error>
#include <unordered_set>

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wsign-compare"
#endif
#define STB_IMAGE_STATIC
#define STBI_SUPPORT_ZLIB
#define STBI_ONLY_ZLIB
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb/stb_image.h"
#ifdef __clang__
#pragma clang diagnostic pop
#endif

namespace nfg::card_packs {
namespace {

constexpr std::uint64_t kMaxArchiveEntryBytes = 32ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxCentralDirBytes = 16ull * 1024ull * 1024ull;

std::string to_lower_ascii(std::string s) {
    for (char &c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string trim_ascii(const std::string &s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string normalize_slash(std::string s) {
    for (char &c : s) {
        if (c == '\\') c = '/';
    }
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    return s;
}

bool is_safe_archive_relpath(const std::string &entry) {
    if (entry.empty()) return false;
    if (entry.find(':') != std::string::npos) return false;
    if (entry.front() == '/' || entry.front() == '\\') return false;
    std::string norm = normalize_slash(entry);
    if (norm.empty()) return false;
    std::size_t i = 0;
    while (i < norm.size()) {
        std::size_t j = norm.find('/', i);
        if (j == std::string::npos) j = norm.size();
        const std::string seg = norm.substr(i, j - i);
        if (seg == ".." || seg == ".") return false;
        if (!seg.empty() && seg.front() == '.') return false;
        if (to_lower_ascii(seg) == "__macosx") return false;
        i = j + 1;
    }
    return true;
}

bool is_card_image_ext(const std::string &path_or_ext) {
    std::string ext = to_lower_ascii(std::filesystem::path(path_or_ext).extension().string());
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp";
}

std::uint16_t rd_le16(const std::uint8_t *p) {
    return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8);
}

std::uint32_t rd_le32(const std::uint8_t *p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint16_t rd_be16(const std::uint8_t *p) {
    return (static_cast<std::uint16_t>(p[0]) << 8) | static_cast<std::uint16_t>(p[1]);
}

std::uint32_t rd_be32(const std::uint8_t *p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
           static_cast<std::uint32_t>(p[3]);
}

void wr_le16(std::vector<std::uint8_t> &buf, std::uint16_t v) {
    buf.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
}

void wr_le32(std::vector<std::uint8_t> &buf, std::uint32_t v) {
    buf.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
}

std::uint32_t crc32_ieee(const std::uint8_t *data, std::size_t size) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

std::string json_escape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '\"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c >= 0x20) out.push_back(static_cast<char>(c));
            break;
        }
    }
    return out;
}

std::string read_json_string_token(const std::string &json, std::size_t q1, std::size_t &out_after) {
    std::string val;
    std::size_t i = q1 + 1;
    while (i < json.size()) {
        const char ch = json[i++];
        if (ch == '\\' && i < json.size()) {
            const char esc = json[i++];
            if (esc == 'n') val.push_back('\n');
            else if (esc == 'r') val.push_back('\r');
            else if (esc == 't') val.push_back('\t');
            else val.push_back(esc);
        } else if (ch == '\"') {
            out_after = i;
            return val;
        } else {
            val.push_back(ch);
        }
    }
    out_after = json.size();
    return val;
}

std::string json_extract_string(const std::string &json, const std::string &key, const std::string &fallback = {}) {
    // Search top-level-friendly keys by scanning JSON string tokens before colons.
    std::size_t i = 0;
    int depth = 0;
    while (i < json.size()) {
        const char c = json[i];
        if (c == '{' || c == '[') {
            ++depth;
            ++i;
        } else if (c == '}' || c == ']') {
            --depth;
            ++i;
        } else if (c == '\"') {
            std::size_t after = i + 1;
            const std::string tok = read_json_string_token(json, i, after);
            i = after;
            std::size_t j = i;
            while (j < json.size() && std::isspace(static_cast<unsigned char>(json[j]))) ++j;
            if (j < json.size() && json[j] == ':' && depth == 1 && tok == key) {
                ++j;
                while (j < json.size() && std::isspace(static_cast<unsigned char>(json[j]))) ++j;
                if (j < json.size() && json[j] == '\"') {
                    std::size_t dummy = 0;
                    return read_json_string_token(json, j, dummy);
                }
            }
        } else {
            ++i;
        }
    }
    return fallback;
}

std::unordered_map<std::string, std::string> json_extract_string_map(const std::string &json, const std::string &key) {
    std::unordered_map<std::string, std::string> out;
    std::size_t i = 0;
    int depth = 0;
    while (i < json.size()) {
        const char c = json[i];
        if (c == '{' || c == '[') {
            ++depth;
            ++i;
        } else if (c == '}' || c == ']') {
            --depth;
            ++i;
        } else if (c == '\"') {
            std::size_t after = i + 1;
            const std::string tok = read_json_string_token(json, i, after);
            i = after;
            std::size_t j = i;
            while (j < json.size() && std::isspace(static_cast<unsigned char>(json[j]))) ++j;
            if (j < json.size() && json[j] == ':' && depth == 1 && tok == key) {
                ++j;
                while (j < json.size() && std::isspace(static_cast<unsigned char>(json[j]))) ++j;
                if (j < json.size() && json[j] == '{') {
                    ++j;
                    int inner_depth = 1;
                    while (j < json.size() && inner_depth > 0) {
                        const char ic = json[j];
                        if (ic == '{') { ++inner_depth; ++j; }
                        else if (ic == '}') { --inner_depth; ++j; }
                        else if (ic == '\"' && inner_depth == 1) {
                            std::size_t k_after = j + 1;
                            const std::string mk = read_json_string_token(json, j, k_after);
                            j = k_after;
                            while (j < json.size() && std::isspace(static_cast<unsigned char>(json[j]))) ++j;
                            if (j < json.size() && json[j] == ':') {
                                ++j;
                                while (j < json.size() && std::isspace(static_cast<unsigned char>(json[j]))) ++j;
                                if (j < json.size() && json[j] == '\"') {
                                    std::size_t v_after = j + 1;
                                    const std::string mv = read_json_string_token(json, j, v_after);
                                    j = v_after;
                                    if (!mk.empty() && !mv.empty()) {
                                        out[to_lower_ascii(mk)] = mv;
                                    }
                                }
                            }
                        } else {
                            ++j;
                        }
                    }
                    return out;
                }
            }
        } else {
            ++i;
        }
    }
    return out;
}

bool read_file_bytes(const std::filesystem::path &path, std::vector<std::uint8_t> &out) {
    out.clear();
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz <= 0 || static_cast<std::uint64_t>(sz) > kMaxArchiveEntryBytes) return false;
    out.resize(static_cast<std::size_t>(sz));
    in.seekg(0, std::ios::beg);
    return static_cast<bool>(in.read(reinterpret_cast<char *>(out.data()), sz));
}

bool write_file_atomic(const std::filesystem::path &path, const void *data, std::size_t size) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(static_cast<const char *>(data), static_cast<std::streamsize>(size));
        out.flush();
        if (!out.good()) {
            out.close();
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        ec.clear();
        std::filesystem::rename(tmp, path, ec);
        if (ec) {
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    return true;
}

struct ZipEntryMeta {
    std::string name;
    std::uint16_t method = 0;
    std::uint32_t crc = 0;
    std::uint32_t comp_size = 0;
    std::uint32_t uncomp_size = 0;
    std::uint32_t local_offset = 0;
};

bool list_zip_entries(const std::filesystem::path &zip_path, std::vector<ZipEntryMeta> &out_entries) {
    out_entries.clear();
    std::ifstream in(zip_path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const std::uint64_t file_size = static_cast<std::uint64_t>(in.tellg());
    if (file_size < 22u) return false;

    const std::size_t tail_len = static_cast<std::size_t>(std::min<std::uint64_t>(file_size, 65536u + 22u));
    std::vector<std::uint8_t> tail(tail_len);
    in.seekg(static_cast<std::streamoff>(file_size - tail_len), std::ios::beg);
    if (!in.read(reinterpret_cast<char *>(tail.data()), static_cast<std::streamsize>(tail_len))) return false;

    std::size_t eocd_pos = static_cast<std::size_t>(-1);
    for (std::size_t i = tail_len - 22u;; --i) {
        if (rd_le32(tail.data() + i) == 0x06054b50u) {
            const std::uint16_t cmt_len = rd_le16(tail.data() + i + 20u);
            if (i + 22u + cmt_len == tail_len) {
                eocd_pos = i;
                break;
            }
        }
        if (i == 0) break;
    }
    if (eocd_pos == static_cast<std::size_t>(-1)) return false;

    const std::uint16_t disk_no = rd_le16(tail.data() + eocd_pos + 4u);
    const std::uint16_t cd_disk = rd_le16(tail.data() + eocd_pos + 6u);
    const std::uint16_t cd_count = rd_le16(tail.data() + eocd_pos + 10u);
    const std::uint32_t cd_size = rd_le32(tail.data() + eocd_pos + 12u);
    const std::uint32_t cd_offset = rd_le32(tail.data() + eocd_pos + 16u);
    if (disk_no != 0 || cd_disk != 0) return false;
    if (cd_size > kMaxCentralDirBytes) return false;
    if (static_cast<std::uint64_t>(cd_offset) + cd_size > file_size) return false;

    std::vector<std::uint8_t> cd(cd_size);
    in.seekg(static_cast<std::streamoff>(cd_offset), std::ios::beg);
    if (cd_size > 0 && !in.read(reinterpret_cast<char *>(cd.data()), static_cast<std::streamsize>(cd_size))) return false;

    std::size_t off = 0;
    for (std::uint16_t idx = 0; idx < cd_count && off + 46u <= cd.size(); ++idx) {
        if (rd_le32(cd.data() + off) != 0x02014b50u) return false;
        const std::uint16_t method = rd_le16(cd.data() + off + 10u);
        const std::uint32_t crc = rd_le32(cd.data() + off + 16u);
        const std::uint32_t csz = rd_le32(cd.data() + off + 20u);
        const std::uint32_t usz = rd_le32(cd.data() + off + 24u);
        const std::uint16_t nlen = rd_le16(cd.data() + off + 28u);
        const std::uint16_t xlen = rd_le16(cd.data() + off + 30u);
        const std::uint16_t clen = rd_le16(cd.data() + off + 32u);
        const std::uint32_t lfh_off = rd_le32(cd.data() + off + 42u);
        if (off + 46u + nlen + xlen + clen > cd.size()) return false;
        std::string name(reinterpret_cast<const char *>(cd.data() + off + 46u), nlen);
        off += 46u + nlen + xlen + clen;

        if (!name.empty() && name.back() == '/') continue;
        name = normalize_slash(std::move(name));
        if (!is_safe_archive_relpath(name)) continue;

        ZipEntryMeta meta;
        meta.name = std::move(name);
        meta.method = method;
        meta.crc = crc;
        meta.comp_size = csz;
        meta.uncomp_size = usz;
        meta.local_offset = lfh_off;
        out_entries.push_back(std::move(meta));
    }
    return true;
}

bool read_zip_entry(const std::filesystem::path &zip_path, const ZipEntryMeta &meta, std::vector<std::uint8_t> &out) {
    out.clear();
    if (meta.uncomp_size > kMaxArchiveEntryBytes || meta.comp_size > kMaxArchiveEntryBytes) return false;
    std::ifstream in(zip_path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const std::uint64_t file_size = static_cast<std::uint64_t>(in.tellg());
    if (static_cast<std::uint64_t>(meta.local_offset) + 30u > file_size) return false;

    std::uint8_t lfh[30]{};
    in.seekg(static_cast<std::streamoff>(meta.local_offset), std::ios::beg);
    if (!in.read(reinterpret_cast<char *>(lfh), 30)) return false;
    if (rd_le32(lfh) != 0x04034b50u) return false;
    const std::uint16_t lf_nlen = rd_le16(lfh + 26);
    const std::uint16_t lf_xlen = rd_le16(lfh + 28);
    const std::uint64_t data_off = static_cast<std::uint64_t>(meta.local_offset) + 30u + lf_nlen + lf_xlen;
    if (data_off + meta.comp_size > file_size) return false;

    if (meta.method == 0u) {
        if (meta.comp_size != meta.uncomp_size) return false;
        out.resize(meta.uncomp_size);
        if (meta.uncomp_size > 0) {
            in.seekg(static_cast<std::streamoff>(data_off), std::ios::beg);
            if (!in.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(meta.uncomp_size))) {
                out.clear();
                return false;
            }
        }
        return true;
    }

    if (meta.method == 8u) {
        std::vector<char> comp(meta.comp_size);
        if (meta.comp_size > 0) {
            in.seekg(static_cast<std::streamoff>(data_off), std::ios::beg);
            if (!in.read(comp.data(), static_cast<std::streamsize>(meta.comp_size))) return false;
        }
        // Inflate into a buffer of exactly the declared size (already capped above). The growing decoder this
        // replaces had no limit, so an entry declaring a few bytes could inflate to gigabytes.
        out.assign(static_cast<std::size_t>(meta.uncomp_size) + 1u, 0u);
        const int got = stbi_zlib_decode_noheader_buffer(reinterpret_cast<char *>(out.data()), static_cast<int>(out.size()),
                                                         comp.data(), static_cast<int>(comp.size()));
        if (got < 0 || static_cast<std::uint32_t>(got) != meta.uncomp_size ||
            crc32_ieee(out.data(), meta.uncomp_size) != meta.crc) {
            out.clear();
            return false;
        }
        out.resize(meta.uncomp_size);
        return true;
    }
    return false;
}

bool read_zip_entry_by_name(const std::filesystem::path &zip_path, const std::string &entry_name,
                            std::vector<std::uint8_t> &out) {
    std::vector<ZipEntryMeta> entries;
    if (!list_zip_entries(zip_path, entries)) return false;
    const std::string want = normalize_slash(entry_name);
    for (const auto &e : entries) {
        if (e.name == want) return read_zip_entry(zip_path, e, out);
    }
    return false;
}

struct ZipWriteEntry {
    std::string name;
    std::vector<std::uint8_t> data;
};

bool write_zip_archive(const std::filesystem::path &out_path, const std::vector<ZipWriteEntry> &entries) {
    std::vector<std::uint8_t> archive;
    std::vector<std::uint8_t> cd;

    for (const auto &e : entries) {
        const std::string norm = normalize_slash(e.name);
        if (norm.size() > 65535u || e.data.size() > 0xFFFFFFFFu) return false;
        const std::uint32_t offset = static_cast<std::uint32_t>(archive.size());
        const std::uint32_t crc = crc32_ieee(e.data.data(), e.data.size());
        const std::uint32_t sz = static_cast<std::uint32_t>(e.data.size());
        const std::uint16_t nlen = static_cast<std::uint16_t>(norm.size());

        // Local File Header
        wr_le32(archive, 0x04034b50u);
        wr_le16(archive, 20);
        wr_le16(archive, 0x0800u);  // UTF-8 filename flag
        wr_le16(archive, 0);        // method 0: STORE
        wr_le16(archive, 0);
        wr_le16(archive, 0);
        wr_le32(archive, crc);
        wr_le32(archive, sz);
        wr_le32(archive, sz);
        wr_le16(archive, nlen);
        wr_le16(archive, 0);
        archive.insert(archive.end(), norm.begin(), norm.end());
        archive.insert(archive.end(), e.data.begin(), e.data.end());

        // Central Directory Header
        wr_le32(cd, 0x02014b50u);
        wr_le16(cd, 20);
        wr_le16(cd, 20);
        wr_le16(cd, 0x0800u);
        wr_le16(cd, 0);
        wr_le16(cd, 0);
        wr_le16(cd, 0);
        wr_le32(cd, crc);
        wr_le32(cd, sz);
        wr_le32(cd, sz);
        wr_le16(cd, nlen);
        wr_le16(cd, 0);
        wr_le16(cd, 0);
        wr_le16(cd, 0);
        wr_le16(cd, 0);
        wr_le32(cd, 0);
        wr_le32(cd, offset);
        cd.insert(cd.end(), norm.begin(), norm.end());
    }

    const std::uint32_t cd_offset = static_cast<std::uint32_t>(archive.size());
    const std::uint32_t cd_size = static_cast<std::uint32_t>(cd.size());
    const std::uint16_t count = static_cast<std::uint16_t>(std::min<std::size_t>(entries.size(), 65535u));
    archive.insert(archive.end(), cd.begin(), cd.end());

    // End of Central Directory Record
    wr_le32(archive, 0x06054b50u);
    wr_le16(archive, 0);
    wr_le16(archive, 0);
    wr_le16(archive, count);
    wr_le16(archive, count);
    wr_le32(archive, cd_size);
    wr_le32(archive, cd_offset);
    wr_le16(archive, 0);

    return write_file_atomic(out_path, archive.data(), archive.size());
}

struct CatalogLookup {
    std::unordered_map<std::string, std::string> by_id;
    std::unordered_map<std::string, std::string> by_rel_suffix;
    std::unordered_map<std::string, std::string> by_stem;
    std::unordered_set<std::string> ambiguous_stems;
};

const CatalogLookup &catalog_lookup() {
    static const CatalogLookup lut = []() {
        CatalogLookup out;
        for (const auto &def : cards::catalog()) {
            const std::string low_id = to_lower_ascii(def.id);
            out.by_id[low_id] = def.id;

            const std::filesystem::path art_p(def.art_rel_path);
            const std::string stem = to_lower_ascii(art_p.stem().string());
            const std::string parent = to_lower_ascii(art_p.parent_path().filename().string());
            if (!parent.empty() && !stem.empty()) {
                out.by_rel_suffix[parent + "/" + stem] = def.id;
            }
            if (!stem.empty()) {
                if (out.by_stem.find(stem) != out.by_stem.end()) {
                    out.ambiguous_stems.insert(stem);
                } else {
                    out.by_stem[stem] = def.id;
                }
            }
        }
        return out;
    }();
    return lut;
}

std::string match_entry_to_card_or_back(const std::string &rel_path_or_name, bool &out_is_back) {
    out_is_back = false;
    const std::string norm = normalize_slash(rel_path_or_name);
    const std::filesystem::path p(norm);
    const std::string stem = to_lower_ascii(p.stem().string());
    if (stem.empty()) return {};
    if (stem == "card_back" || stem == "cardback") {
        out_is_back = true;
        return "card_back";
    }
    const CatalogLookup &lut = catalog_lookup();
    if (auto it = lut.by_id.find(stem); it != lut.by_id.end()) {
        return it->second;
    }
    const std::string parent = to_lower_ascii(p.parent_path().filename().string());
    if (!parent.empty()) {
        if (auto it = lut.by_rel_suffix.find(parent + "/" + stem); it != lut.by_rel_suffix.end()) {
            return it->second;
        }
    }
    if (lut.ambiguous_stems.find(stem) == lut.ambiguous_stems.end()) {
        if (auto it = lut.by_stem.find(stem); it != lut.by_stem.end()) {
            return it->second;
        }
    }
    return {};
}

struct OrderEntry {
    std::string id;
    bool enabled = true;
};

std::vector<OrderEntry> load_order_file(const std::filesystem::path &path) {
    std::vector<OrderEntry> out;
    std::vector<std::uint8_t> raw;
    if (!read_file_bytes(path, raw)) return out;
    const std::string txt(raw.begin(), raw.end());
    const std::size_t arr = txt.find('[');
    if (arr == std::string::npos) return out;
    const std::size_t arr_end = txt.rfind(']');
    const std::size_t limit = (arr_end != std::string::npos && arr_end > arr) ? arr_end : txt.size();
    std::size_t i = arr + 1;
    while (i < limit) {
        const std::size_t ob = txt.find('{', i);
        if (ob == std::string::npos || ob >= limit) break;
        const std::size_t cb = txt.find('}', ob);
        if (cb == std::string::npos || cb >= limit) break;
        const std::string obj = txt.substr(ob, cb - ob + 1);
        const std::string id = json_extract_string(obj, "id");
        bool en = true;
        const std::size_t en_pos = obj.find("\"enabled\"");
        if (en_pos != std::string::npos) {
            const std::size_t f_pos = obj.find("false", en_pos);
            if (f_pos != std::string::npos && f_pos < obj.size()) en = false;
        }
        if (!id.empty()) out.push_back({id, en});
        i = cb + 1;
    }
    return out;
}

}  // namespace

bool probe_image_dimensions(const std::uint8_t *data, std::size_t size, int &out_w, int &out_h) {
    out_w = 0;
    out_h = 0;
    if (!data || size < 16) return false;

    // 1. PNG (8-byte signature + IHDR chunk)
    static constexpr std::uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (size >= 24 && std::memcmp(data, kPngSig, 8) == 0 &&
        std::memcmp(data + 12, "IHDR", 4) == 0) {
        const std::uint32_t w = rd_be32(data + 16);
        const std::uint32_t h = rd_be32(data + 20);
        if (w > 0 && h > 0 && w <= 32768u && h <= 32768u) {
            out_w = static_cast<int>(w);
            out_h = static_cast<int>(h);
            return true;
        }
        return false;
    }

    // 2. JPEG (SOI FF D8 -> walk markers to SOF0..SOF3, SOF5..SOF7, SOF9..SOF11, SOF13..SOF15)
    if (data[0] == 0xFF && data[1] == 0xD8) {
        std::size_t pos = 2;
        while (pos + 4 <= size) {
            while (pos < size && data[pos] != 0xFF) ++pos;
            while (pos < size && data[pos] == 0xFF) ++pos;
            if (pos >= size) break;
            const std::uint8_t marker = data[pos++];
            if (marker == 0x00 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) continue;
            if (marker == 0xD9 || marker == 0xDA) break;
            if (pos + 2 > size) break;
            const std::uint16_t seg_len = rd_be16(data + pos);
            if (seg_len < 2 || pos + seg_len > size) break;
            const bool is_sof = (marker >= 0xC0 && marker <= 0xCF) &&
                                marker != 0xC4 && marker != 0xC8 && marker != 0xCC;
            if (is_sof && seg_len >= 7 && pos + 7 <= size) {
                const int h = static_cast<int>(rd_be16(data + pos + 3));
                const int w = static_cast<int>(rd_be16(data + pos + 5));
                if (w > 0 && h > 0) {
                    out_w = w;
                    out_h = h;
                    return true;
                }
                return false;
            }
            pos += seg_len;
        }
        return false;
    }

    // 3. WebP (RIFF....WEBP + VP8 / VP8L / VP8X)
    if (size >= 30 && std::memcmp(data, "RIFF", 4) == 0 && std::memcmp(data + 8, "WEBP", 4) == 0) {
        if (std::memcmp(data + 12, "VP8 ", 4) == 0 &&
            data[23] == 0x9Du && data[24] == 0x01u && data[25] == 0x2Au) {
            const int w = static_cast<int>(rd_le16(data + 26) & 0x3FFFu);
            const int h = static_cast<int>(rd_le16(data + 28) & 0x3FFFu);
            if (w > 0 && h > 0) { out_w = w; out_h = h; return true; }
        } else if (std::memcmp(data + 12, "VP8L", 4) == 0 && data[20] == 0x2Fu) {
            const std::uint32_t bits = rd_le32(data + 21);
            const int w = static_cast<int>((bits & 0x3FFFu) + 1u);
            const int h = static_cast<int>(((bits >> 14) & 0x3FFFu) + 1u);
            if (w > 0 && h > 0) { out_w = w; out_h = h; return true; }
        } else if (std::memcmp(data + 12, "VP8X", 4) == 0) {
            const int w = 1 + (static_cast<int>(data[24]) | (static_cast<int>(data[25]) << 8) | (static_cast<int>(data[26]) << 16));
            const int h = 1 + (static_cast<int>(data[27]) | (static_cast<int>(data[28]) << 8) | (static_cast<int>(data[29]) << 16));
            if (w > 0 && h > 0) { out_w = w; out_h = h; return true; }
        }
    }
    return false;
}

bool probe_image_dimensions_file(const std::filesystem::path &path, int &out_w, int &out_h) {
    out_w = 0;
    out_h = 0;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::vector<std::uint8_t> head(65536);
    in.read(reinterpret_cast<char *>(head.data()), static_cast<std::streamsize>(head.size()));
    const std::streamsize got = in.gcount();
    if (got <= 0) return false;
    return probe_image_dimensions(head.data(), static_cast<std::size_t>(got), out_w, out_h);
}

ImageValidation validate_card_dimensions(int w, int h) {
    ImageValidation r;
    r.width = w;
    r.height = h;
    if (w <= 0 || h <= 0) {
        r.status = DimStatus::Invalid;
        r.ok = false;
        r.message = "Unreadable or invalid image dimensions.";
        return r;
    }
    const double ratio = static_cast<double>(w) / static_cast<double>(h);
    constexpr double kTargetRatio = static_cast<double>(kBaseW) / static_cast<double>(kBaseH);  // 0.625 (5:8)
    if (std::fabs(ratio - kTargetRatio) > 0.03) {
        r.status = DimStatus::AspectMismatch;
        r.ok = false;
        r.message = "Aspect ratio mismatch (" + std::to_string(w) + "x" + std::to_string(h) +
                    ", expected 5:8 Tarot ratio like 320x512, 640x1024, or 1280x2048).";
        return r;
    }
    if (w > kMaxW || h > kMaxH) {
        r.status = DimStatus::ExceedsCap;
        r.ok = false;
        r.message = "Exceeds 4x max cap (" + std::to_string(w) + "x" + std::to_string(h) +
                    " > 1280x2048). Downscale on load applies if loaded directly.";
        return r;
    }
    r.ok = true;
    if (w == kBaseW && h == kBaseH) {
        r.status = DimStatus::Exact1x;
        r.message = "1x Standard (320x512)";
    } else if (w == kRecW && h == kRecH) {
        r.status = DimStatus::Exact2x;
        r.message = "2x Recommended (640x1024)";
    } else if (w == kMaxW && h == kMaxH) {
        r.status = DimStatus::Exact4x;
        r.message = "4x Ultra (1280x2048)";
    } else {
        r.status = DimStatus::ValidRatio;
        r.message = "Valid 5:8 ratio (" + std::to_string(w) + "x" + std::to_string(h) + ")";
    }
    return r;
}

std::string sanitize_pack_filename(const std::string &name) {
    std::string out;
    out.reserve(name.size());
    for (unsigned char c : name) {
        if (std::isalnum(c)) out.push_back(static_cast<char>(c));
        else if (c == '_' || c == '-' || c == ' ') {
            if (out.empty() || out.back() != '_') out.push_back('_');
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.empty()) out = "Nocturne_Card_Pack";
    return out;
}

void PackManager::clear() {
    packs_.clear();
    indexed_.clear();
}

void PackManager::scan(const std::filesystem::path &root_dir) {
    root_dir_ = root_dir;
    clear();
    const std::filesystem::path pdir = packs_dir();
    std::error_code ec;
    if (!std::filesystem::is_directory(pdir, ec)) return;

    std::vector<PackIndex> found;
    for (const auto &ent : std::filesystem::directory_iterator(pdir, ec)) {
        const std::string fname = ent.path().filename().string();
        if (fname.empty() || fname.front() == '.') continue;
        const std::string low_ext = to_lower_ascii(ent.path().extension().string());

        PackIndex pi;
        if (ent.is_regular_file(ec) && (low_ext == ".nctp" || low_ext == ".zip")) {
            std::vector<ZipEntryMeta> entries;
            if (!list_zip_entries(ent.path(), entries)) continue;

            pi.info.id = ent.path().filename().string();
            pi.info.name = ent.path().stem().string();
            pi.info.source_path = ent.path();
            pi.info.is_archive = true;

            // Optional pack.json manifest (prefer shortest path like "pack.json" or "<Folder>/pack.json")
            std::string manifest_entry;
            for (const auto &e : entries) {
                if (to_lower_ascii(std::filesystem::path(e.name).filename().string()) == "pack.json") {
                    if (manifest_entry.empty() || e.name.size() < manifest_entry.size()) {
                        manifest_entry = e.name;
                    }
                }
            }
            if (!manifest_entry.empty()) {
                std::vector<std::uint8_t> mbytes;
                for (const auto &e : entries) {
                    if (e.name == manifest_entry && read_zip_entry(ent.path(), e, mbytes)) {
                        const std::string mtxt(mbytes.begin(), mbytes.end());
                        pi.info.name = json_extract_string(mtxt, "name", pi.info.name);
                        pi.info.artist = json_extract_string(mtxt, "artist", "");
                        pi.info.version = json_extract_string(mtxt, "version", "1.0");
                        pi.info.description = json_extract_string(mtxt, "description", "");
                        pi.info.card_artists = json_extract_string_map(mtxt, "artists");
                        break;
                    }
                }
            }

            for (const auto &e : entries) {
                if (!is_card_image_ext(e.name)) continue;
                bool is_back = false;
                const std::string cid = match_entry_to_card_or_back(e.name, is_back);
                if (is_back) {
                    pi.info.has_card_back = true;
                    pi.card_back_entry.archive_entry = e.name;
                } else if (!cid.empty()) {
                    if (pi.card_entries.find(cid) == pi.card_entries.end()) {
                        IndexedEntry ie;
                        ie.archive_entry = e.name;
                        pi.card_entries.emplace(cid, std::move(ie));
                    }
                }
            }
            pi.info.card_count = static_cast<int>(pi.card_entries.size());
            if (pi.info.card_count > 0 || pi.info.has_card_back || !manifest_entry.empty()) {
                found.push_back(std::move(pi));
            }
        } else if (ent.is_directory(ec)) {
            pi.info.id = ent.path().filename().string();
            pi.info.name = ent.path().filename().string();
            pi.info.source_path = ent.path();
            pi.info.is_archive = false;

            const std::filesystem::path mpath = ent.path() / "pack.json";
            std::vector<std::uint8_t> mbytes;
            if (std::filesystem::is_regular_file(mpath, ec) && read_file_bytes(mpath, mbytes)) {
                const std::string mtxt(mbytes.begin(), mbytes.end());
                pi.info.name = json_extract_string(mtxt, "name", pi.info.name);
                pi.info.artist = json_extract_string(mtxt, "artist", "");
                pi.info.version = json_extract_string(mtxt, "version", "1.0");
                pi.info.description = json_extract_string(mtxt, "description", "");
                pi.info.card_artists = json_extract_string_map(mtxt, "artists");
            }

            for (const auto &fit : std::filesystem::recursive_directory_iterator(
                     ent.path(), std::filesystem::directory_options::skip_permission_denied, ec)) {
                if (!fit.is_regular_file(ec)) continue;
                const std::filesystem::path rel = std::filesystem::relative(fit.path(), ent.path(), ec);
                const std::string rel_s = ec ? fit.path().filename().generic_string() : rel.generic_string();
                if (!is_safe_archive_relpath(rel_s) || !is_card_image_ext(rel_s)) continue;
                bool is_back = false;
                const std::string cid = match_entry_to_card_or_back(rel_s, is_back);
                if (is_back) {
                    pi.info.has_card_back = true;
                    pi.card_back_entry.disk_path = fit.path();
                } else if (!cid.empty()) {
                    if (pi.card_entries.find(cid) == pi.card_entries.end()) {
                        IndexedEntry ie;
                        ie.disk_path = fit.path();
                        pi.card_entries.emplace(cid, std::move(ie));
                    }
                }
            }
            pi.info.card_count = static_cast<int>(pi.card_entries.size());
            if (pi.info.card_count > 0 || pi.info.has_card_back || std::filesystem::is_regular_file(mpath, ec)) {
                found.push_back(std::move(pi));
            }
        }
    }

    // Apply persisted order & enable flags from packs_order.json
    const std::vector<OrderEntry> order = load_order_file(pdir / "packs_order.json");
    std::unordered_map<std::string, std::size_t> found_idx;
    for (std::size_t i = 0; i < found.size(); ++i) {
        found_idx[to_lower_ascii(found[i].info.id)] = i;
    }
    std::vector<bool> placed(found.size(), false);
    for (const auto &oe : order) {
        auto it = found_idx.find(to_lower_ascii(oe.id));
        if (it == found_idx.end() || placed[it->second]) continue;
        placed[it->second] = true;
        found[it->second].info.enabled = oe.enabled;
        indexed_.push_back(std::move(found[it->second]));
    }
    std::vector<PackIndex> remaining;
    for (std::size_t i = 0; i < found.size(); ++i) {
        if (!placed[i]) remaining.push_back(std::move(found[i]));
    }
    std::sort(remaining.begin(), remaining.end(), [](const PackIndex &a, const PackIndex &b) {
        return to_lower_ascii(a.info.name) < to_lower_ascii(b.info.name);
    });
    for (auto &pi : remaining) {
        indexed_.push_back(std::move(pi));
    }

    packs_.reserve(indexed_.size());
    for (const auto &pi : indexed_) {
        packs_.push_back(pi.info);
    }
}

bool PackManager::set_enabled(std::size_t index, bool enabled) {
    if (index >= indexed_.size()) return false;
    indexed_[index].info.enabled = enabled;
    packs_[index].enabled = enabled;
    return true;
}

bool PackManager::move_pack(std::size_t index, int delta) {
    if (indexed_.size() < 2 || index >= indexed_.size() || delta == 0) return false;
    const std::size_t target = (delta < 0)
        ? (index > 0 ? index - 1 : 0)
        : std::min(indexed_.size() - 1, index + 1);
    if (target == index) return false;
    std::swap(indexed_[index], indexed_[target]);
    std::swap(packs_[index], packs_[target]);
    return true;
}

bool PackManager::save_order(const std::filesystem::path &root_dir) const {
    const std::filesystem::path p = (root_dir.empty() ? root_dir_ : root_dir) / "assets" / "cards" / "packs" / "packs_order.json";
    std::string json = "{\n  \"packs\": [\n";
    for (std::size_t i = 0; i < packs_.size(); ++i) {
        json += "    {\"id\": \"" + json_escape(packs_[i].id) + "\", \"enabled\": " +
                (packs_[i].enabled ? "true" : "false") + "}";
        if (i + 1 < packs_.size()) json += ",";
        json += "\n";
    }
    json += "  ]\n}\n";
    return write_file_atomic(p, json.data(), json.size());
}

ResolvedCardArt PackManager::resolve_card(const cards::CardDef &def, bool load_bytes) const {
    ResolvedCardArt res;
    for (const auto &pi : indexed_) {
        if (!pi.info.enabled) continue;
        auto it = pi.card_entries.find(def.id);
        if (it == pi.card_entries.end()) continue;

        res.pack_id = pi.info.id;
        const std::string low_id = to_lower_ascii(def.id);
        if (auto ait = pi.info.card_artists.find(low_id); ait != pi.info.card_artists.end() && !ait->second.empty()) {
            res.artist = ait->second;
        } else {
            res.artist = pi.info.artist;
        }

        if (pi.info.is_archive) {
            res.from_archive = true;
            res.archive_path = pi.info.source_path;
            res.archive_entry = it->second.archive_entry;
            if (load_bytes) {
                if (!read_zip_entry_by_name(pi.info.source_path, it->second.archive_entry, res.bytes)) {
                    continue;
                }
            }
            res.found = true;
            return res;
        } else {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(it->second.disk_path, ec)) continue;
            res.from_archive = false;
            res.disk_path = it->second.disk_path;
            if (load_bytes) {
                read_file_bytes(it->second.disk_path, res.bytes);
            }
            res.found = true;
            return res;
        }
    }
    return res;
}

ResolvedCardArt PackManager::resolve_card_back(bool load_bytes) const {
    ResolvedCardArt res;
    for (const auto &pi : indexed_) {
        if (!pi.info.enabled || !pi.info.has_card_back) continue;
        res.pack_id = pi.info.id;
        res.artist = pi.info.artist;
        if (pi.info.is_archive) {
            res.from_archive = true;
            res.archive_path = pi.info.source_path;
            res.archive_entry = pi.card_back_entry.archive_entry;
            if (load_bytes) {
                if (!read_zip_entry_by_name(pi.info.source_path, pi.card_back_entry.archive_entry, res.bytes)) {
                    continue;
                }
            }
            res.found = true;
            return res;
        } else {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(pi.card_back_entry.disk_path, ec)) continue;
            res.from_archive = false;
            res.disk_path = pi.card_back_entry.disk_path;
            if (load_bytes) {
                read_file_bytes(pi.card_back_entry.disk_path, res.bytes);
            }
            res.found = true;
            return res;
        }
    }
    return res;
}

BuildScanSummary PackManager::scan_source_folder(const std::filesystem::path &src_dir) {
    BuildScanSummary sum;
    std::error_code ec;
    if (src_dir.empty() || !std::filesystem::is_directory(src_dir, ec)) return sum;

    int cnt_1x = 0, cnt_2x = 0, cnt_4x = 0, cnt_other = 0;
    std::unordered_set<std::string> seen_targets;

    std::vector<std::filesystem::path> files;
    for (const auto &ent : std::filesystem::recursive_directory_iterator(
             src_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (!ent.is_regular_file(ec)) continue;
        const std::filesystem::path rel = std::filesystem::relative(ent.path(), src_dir, ec);
        const std::string rel_s = ec ? ent.path().filename().generic_string() : rel.generic_string();
        if (!is_safe_archive_relpath(rel_s) || !is_card_image_ext(rel_s)) continue;
        files.push_back(ent.path());
    }
    std::sort(files.begin(), files.end());

    for (const auto &fp : files) {
        ++sum.total_images;
        const std::filesystem::path rel = std::filesystem::relative(fp, src_dir, ec);
        const std::string rel_s = ec ? fp.filename().generic_string() : rel.generic_string();
        bool is_back = false;
        const std::string cid = match_entry_to_card_or_back(rel_s, is_back);
        if (cid.empty()) {
            ++sum.skipped_count;
            if (sum.warnings.size() < 24) {
                sum.warnings.push_back(nocturne::i18n::tr_fmt("launcher.cards.warn_skip", "Skipped, no card has this name: {0}", {rel_s}));
            }
            continue;
        }
        if (seen_targets.find(cid) != seen_targets.end()) {
            ++sum.skipped_count;
            continue;
        }
        seen_targets.insert(cid);

        int w = 0, h = 0;
        probe_image_dimensions_file(fp, w, h);
        const ImageValidation dim = validate_card_dimensions(w, h);
        if (!dim.ok) {
            ++sum.warning_count;
            if (sum.warnings.size() < 24) {
                sum.warnings.push_back(fp.filename().string() + ": " + dim.message);
            }
        }
        if (dim.status == DimStatus::Exact1x) ++cnt_1x;
        else if (dim.status == DimStatus::Exact2x) ++cnt_2x;
        else if (dim.status == DimStatus::Exact4x) ++cnt_4x;
        else ++cnt_other;

        BuildScanEntry entry;
        entry.src_path = fp;
        entry.card_id = cid;
        entry.target_entry = cid + to_lower_ascii(fp.extension().string());
        entry.dim = dim;
        sum.matched.push_back(std::move(entry));
        if (is_back) sum.has_card_back = true;
        else ++sum.matched_count;
    }

    std::vector<std::string> parts;
    if (cnt_4x > 0) parts.push_back(std::to_string(cnt_4x) + "x 4K (1280x2048)");
    if (cnt_2x > 0) parts.push_back(std::to_string(cnt_2x) + "x 2x (640x1024)");
    if (cnt_1x > 0) parts.push_back(std::to_string(cnt_1x) + "x 1x (320x512)");
    if (cnt_other > 0) parts.push_back(std::to_string(cnt_other) + "x custom/warn");
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) sum.tier_summary += " | ";
        sum.tier_summary += parts[i];
    }
    return sum;
}

BuildReport PackManager::build_nctp_pack(const std::filesystem::path &src_dir,
                                         const std::filesystem::path &out_nctp_path,
                                         const std::string &name,
                                         const std::string &artist,
                                         const std::string &version,
                                         const std::string &description) {
    BuildReport rep;
    rep.out_path = out_nctp_path;
    std::error_code ec;
    if (src_dir.empty() || !std::filesystem::is_directory(src_dir, ec)) {
        rep.error = nocturne::i18n::tr("launcher.cards.err_folder", "Pick a folder with your card images first.");
        return rep;
    }
    const BuildScanSummary scan = scan_source_folder(src_dir);
    if (scan.matched.empty()) {
        rep.error = nocturne::i18n::tr("launcher.cards.err_none", "No matching card images found (name the files after the card, like kdl_koudelka.png or card_back.png).");
        return rep;
    }

    const std::string clean_name = trim_ascii(name).empty() ? src_dir.filename().string() : trim_ascii(name);
    const std::string clean_artist = trim_ascii(artist);
    const std::string clean_ver = trim_ascii(version).empty() ? "1.0" : trim_ascii(version);
    const std::string clean_desc = trim_ascii(description);

    std::string manifest = "{\n";
    manifest += "  \"name\": \"" + json_escape(clean_name) + "\",\n";
    manifest += "  \"artist\": \"" + json_escape(clean_artist) + "\",\n";
    manifest += "  \"version\": \"" + json_escape(clean_ver) + "\",\n";
    manifest += "  \"description\": \"" + json_escape(clean_desc) + "\"\n";
    manifest += "}\n";

    std::vector<ZipWriteEntry> zentries;
    zentries.reserve(scan.matched.size() + 1);
    {
        ZipWriteEntry ze;
        ze.name = "pack.json";
        ze.data.assign(manifest.begin(), manifest.end());
        zentries.push_back(std::move(ze));
    }
    for (const auto &m : scan.matched) {
        std::vector<std::uint8_t> bytes;
        if (!read_file_bytes(m.src_path, bytes)) continue;
        ZipWriteEntry ze;
        ze.name = m.target_entry;
        ze.data = std::move(bytes);
        zentries.push_back(std::move(ze));
    }

    if (!write_zip_archive(out_nctp_path, zentries)) {
        rep.error = nocturne::i18n::tr_fmt("launcher.mc.err_write", "Could not write {0}", {out_nctp_path.filename().string()});
        return rep;
    }

    rep.ok = true;
    rep.matched_count = scan.matched_count;
    rep.skipped_count = scan.skipped_count;
    rep.warning_count = scan.warning_count;
    rep.tier_summary = scan.tier_summary;
    rep.warnings = scan.warnings;
    return rep;
}

}  // namespace nfg::card_packs
