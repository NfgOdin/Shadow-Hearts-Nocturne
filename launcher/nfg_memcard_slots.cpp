// Written by NFG.
#include "nfg_memcard_slots.hpp"

#include "nfg_memcard_suite.hpp"

#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <fstream>
#include <iterator>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace nfg::memcard_slots {

namespace {

namespace fs = std::filesystem;

fs::path from_utf8(const std::string &s) { return fs::path(std::u8string(s.begin(), s.end())); }

std::string to_utf8(const fs::path &p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

std::wstring folded(const fs::path &p) {
    std::error_code ec;
    fs::path abs = fs::absolute(p, ec);
    if (ec) abs = p;
    std::wstring w = abs.lexically_normal().wstring();
    for (wchar_t &ch : w) ch = static_cast<wchar_t>(std::towlower(ch));
    return w;
}

bool same_file(const fs::path &a, const fs::path &b) { return folded(a) == folded(b); }

bool is_builtin(const fs::path &game_dir, bool ps1, const fs::path &card) {
    return same_file(card, default_card(game_dir, ps1, 1)) || same_file(card, default_card(game_dir, ps1, 2));
}

bool in_cards_dir(const fs::path &game_dir, const fs::path &card) {
    return same_file(card.parent_path(), cards_dir(game_dir));
}

struct Slots {
    std::string slot1, slot2;  // relative to the game folder, UTF-8 with forward slashes; empty: the default
};

Slots read_slots(const fs::path &game_dir) {
    Slots s;
    std::ifstream in(slots_ini(game_dir), std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == "slot1") s.slot1 = value;
        else if (key == "slot2") s.slot2 = value;
    }
    return s;
}

bool write_slots(const fs::path &game_dir, const Slots &s) {
    std::error_code ec;
    fs::create_directories(game_dir, ec);
    const fs::path target = slots_ini(game_dir);
    fs::path tmp = target;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << "; The memory cards in the two slots, relative to this folder (written by the launcher's Memory Card Suite)\r\n";
        out << "slot1=" << s.slot1 << "\r\n";
        out << "slot2=" << s.slot2 << "\r\n";
        out.flush();
        if (!out) return false;
    }
    fs::rename(tmp, target, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

std::string relative_text(const fs::path &game_dir, const fs::path &card) {
    std::error_code ec;
    fs::path rel = fs::relative(card, game_dir, ec);
    if (ec || rel.empty()) rel = card;
    std::string s = to_utf8(rel);
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

fs::path resolve(const fs::path &game_dir, const std::string &text) {
    if (text.empty()) return {};
    const fs::path p = from_utf8(text);
    return p.is_absolute() ? p : game_dir / p;
}

bool reserved_device_name(const std::string &name) {
    std::string upper;
    for (char ch : name) upper.push_back(static_cast<char>(ch >= 'a' && ch <= 'z' ? ch - 32 : ch));
    const std::size_t dot = upper.find('.');
    if (dot != std::string::npos) upper.resize(dot);
    while (!upper.empty() && upper.back() == ' ') upper.pop_back();
    static const char *const kNames[] = {"CON", "PRN", "AUX", "NUL"};
    for (const char *n : kNames)
        if (upper == n) return true;
    if (upper.size() == 4 && (upper.rfind("COM", 0) == 0 || upper.rfind("LPT", 0) == 0) && upper[3] >= '1' && upper[3] <= '9') return true;
    return false;
}

Result write_new_file(const fs::path &target, const std::vector<std::uint8_t> &bytes) {
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    if (fs::exists(target, ec)) return Result::exists;
    fs::path tmp = target;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return Result::io_error;
        out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        if (!out) {
            out.close();
            fs::remove(tmp, ec);
            return Result::io_error;
        }
    }
#ifdef _WIN32
    // no MOVEFILE_REPLACE_EXISTING: a card made in the meantime is never written over
    if (!MoveFileExW(tmp.wstring().c_str(), target.wstring().c_str(), MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        fs::remove(tmp, ec);
        return code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS ? Result::exists : Result::io_error;
    }
#else
    if (fs::exists(target, ec)) {
        fs::remove(tmp, ec);
        return Result::exists;
    }
    fs::rename(tmp, target, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return Result::io_error;
    }
#endif
    return Result::ok;
}

// "<folder>/<stem>.backups", where the PS2 engine keeps copies of a card (runtime/src/iop/sio2.cpp backups_dir)
fs::path engine_backups_dir(const fs::path &card) {
    fs::path name = card.stem();
    name += ".backups";
    return card.parent_path() / name;
}

Result named_target(const fs::path &game_dir, bool ps1, const std::string &name, fs::path &target) {
    const std::string clean = clean_name(name);
    if (clean.empty()) return Result::bad_name;
    target = cards_dir(game_dir) / from_utf8(clean + card_extension(ps1));
    std::error_code ec;
    if (fs::exists(target, ec)) return Result::exists;
    return Result::ok;
}

}  // namespace

std::string card_extension(bool ps1) { return ps1 ? ".mcr" : ".ps2"; }

fs::path default_card(const fs::path &game_dir, bool ps1, int slot) {
    return game_dir / ((slot == 2 ? std::string("memcard2") : std::string("memcard")) + card_extension(ps1));
}

fs::path cards_dir(const fs::path &game_dir) { return game_dir / "cards"; }

fs::path slots_ini(const fs::path &game_dir) { return game_dir / "memcard_slots.ini"; }

std::vector<Card> list_cards(const fs::path &game_dir, bool ps1) {
    std::vector<Card> cards;
    cards.push_back({default_card(game_dir, ps1, 1), "memcard", 1});
    cards.push_back({default_card(game_dir, ps1, 2), "memcard2", 2});
    std::vector<Card> made;
    std::error_code ec;
    const std::string ext = card_extension(ps1);
    for (fs::directory_iterator it(cards_dir(game_dir), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fec;
        if (!it->is_regular_file(fec)) continue;
        const fs::path &p = it->path();
        std::string e = to_utf8(p.extension());
        for (char &ch : e) ch = static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
        if (e != ext) continue;
        // the engine's own files beside a card: memory cards made when one could not be used, after a crash, or put aside damaged
        const std::string stem = to_utf8(p.stem());
        if (stem.find(".fresh") != std::string::npos || stem.find(".crash") != std::string::npos ||
            stem.find(".damaged-") != std::string::npos)
            continue;
        made.push_back({p, stem, 0});
    }
    std::sort(made.begin(), made.end(), [](const Card &a, const Card &b) { return folded(a.file) < folded(b.file); });
    cards.insert(cards.end(), made.begin(), made.end());
    return cards;
}

fs::path slot_card(const fs::path &game_dir, bool ps1, int slot) {
    const Slots s = read_slots(game_dir);
    auto pick = [&](int which) {
        const fs::path chosen = resolve(game_dir, which == 2 ? s.slot2 : s.slot1);
        std::error_code ec;
        if (chosen.empty()) return default_card(game_dir, ps1, which);
        // Memory Card 1 and 2 may not exist until the game makes them; a card the player made must be there.
        if (is_builtin(game_dir, ps1, chosen) || fs::is_regular_file(chosen, ec)) return chosen;
        return default_card(game_dir, ps1, which);
    };
    const fs::path one = pick(1);
    if (slot != 2) return one;
    const fs::path two = pick(2);
    if (!same_file(one, two)) return two;
    // both slots name the same file: slot 2 gets whichever default card is not in slot 1
    const fs::path d2 = default_card(game_dir, ps1, 2);
    return same_file(one, d2) ? default_card(game_dir, ps1, 1) : d2;
}

Result set_slot_card(const fs::path &game_dir, bool ps1, int slot, const fs::path &card) {
    std::error_code ec;
    if (!is_builtin(game_dir, ps1, card) && !fs::is_regular_file(card, ec)) return Result::missing;
    const fs::path one = slot_card(game_dir, ps1, 1), two = slot_card(game_dir, ps1, 2);
    const fs::path mine = slot == 2 ? two : one, other = slot == 2 ? one : two;
    if (same_file(mine, card)) return Result::ok;
    // a running game holds the cards in its slots; changing them now would only take effect after it is closed, and a swap
    // would hand it a card it does not hold
    if (card_in_use(mine) || card_in_use(card)) return Result::in_use;
    Slots s;
    const fs::path new_mine = card, new_other = same_file(other, card) ? mine : other;
    s.slot1 = relative_text(game_dir, slot == 2 ? new_other : new_mine);
    s.slot2 = relative_text(game_dir, slot == 2 ? new_mine : new_other);
    return write_slots(game_dir, s) ? Result::ok : Result::io_error;
}

bool slot_has_card(const fs::path &game_dir, bool ps1, int slot) {
    std::error_code ec;
    return fs::is_regular_file(slot_card(game_dir, ps1, slot), ec);
}

Result place_card(const fs::path &game_dir, bool ps1, const fs::path &card, Placement where) {
    if (where == Placement::library) return Result::ok;
    if (where == Placement::slot1) return set_slot_card(game_dir, ps1, 1, card);
    if (where == Placement::slot2) return set_slot_card(game_dir, ps1, 2, card);
    std::error_code ec;
    if (!is_builtin(game_dir, ps1, card) && !fs::is_regular_file(card, ec)) return Result::missing;
    const fs::path one = slot_card(game_dir, ps1, 1), two = slot_card(game_dir, ps1, 2);
    if (same_file(one, card)) return Result::ok;  // already in slot 1, nothing moves
    if (same_file(two, card)) return set_slot_card(game_dir, ps1, 1, card);  // the two swap
    // both slots change, so a game holding either card (or the new one) stops it
    if (card_in_use(one) || card_in_use(two) || card_in_use(card)) return Result::in_use;
    Slots s;
    s.slot1 = relative_text(game_dir, card);
    s.slot2 = relative_text(game_dir, one);
    return write_slots(game_dir, s) ? Result::ok : Result::io_error;
}

std::string clean_name(const std::string &utf8) {
    std::string out;
    std::size_t chars = 0;
    for (std::size_t i = 0; i < utf8.size() && chars < 40;) {
        const unsigned char c = static_cast<unsigned char>(utf8[i]);
        std::size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
        if (len == 0 || i + len > utf8.size()) {  // not UTF-8: dropped
            ++i;
            continue;
        }
        bool keep = true;
        if (len == 1) keep = c >= 32 && c != 127 && std::string("<>:\"/\\|?*").find(static_cast<char>(c)) == std::string::npos;
        if (keep) {
            out.append(utf8, i, len);
            ++chars;
        }
        i += len;
    }
    // Windows drops trailing dots and spaces from file names; leading ones would only confuse
    auto trim = [](char ch) { return ch == ' ' || ch == '.'; };
    while (!out.empty() && trim(out.back())) out.pop_back();
    std::size_t start = 0;
    while (start < out.size() && trim(out[start])) ++start;
    out.erase(0, start);
    if (out.empty() || reserved_device_name(out)) return {};
    return out;
}

bool card_in_use(const fs::path &card) {
#ifdef _WIN32
    fs::path lock = card;
    lock += ".lock";
    const HANDLE h = CreateFileW(lock.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(h);
    return false;
#else
    (void)card;
    return false;
#endif
}

Result create_card(const fs::path &game_dir, bool ps1, const std::string &name, fs::path *out) {
    fs::path target;
    if (const Result r = named_target(game_dir, ps1, name, target); r != Result::ok) return r;
    std::vector<std::uint8_t> blank;
    if (ps1) nfg::memcard::format_ps1_card(blank);
    else nfg::memcard::format_ps2_card(blank);
    const Result r = write_new_file(target, blank);
    if (r == Result::ok && out) *out = target;
    return r;
}

Result duplicate_card(const fs::path &game_dir, bool ps1, const fs::path &src, const std::string &name, fs::path *out) {
    std::error_code ec;
    std::vector<std::uint8_t> bytes;
    if (fs::is_regular_file(src, ec)) {
        std::ifstream in(src, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (!in.good() && !in.eof()) return Result::io_error;
    } else if (is_builtin(game_dir, ps1, src)) {
        // the game has not made this card yet: the copy is a blank card
        if (ps1) nfg::memcard::format_ps1_card(bytes);
        else nfg::memcard::format_ps2_card(bytes);
    } else {
        return Result::missing;
    }
    fs::path target;
    if (const Result r = named_target(game_dir, ps1, name, target); r != Result::ok) return r;
    const Result r = write_new_file(target, bytes);
    if (r == Result::ok && out) *out = target;
    return r;
}

Result rename_card(const fs::path &game_dir, bool ps1, const fs::path &card, const std::string &name, fs::path *out) {
    if (is_builtin(game_dir, ps1, card) || !in_cards_dir(game_dir, card)) return Result::builtin;
    std::error_code ec;
    if (!fs::is_regular_file(card, ec)) return Result::missing;
    if (card_in_use(card)) return Result::in_use;
    fs::path target;
    const Result named = named_target(game_dir, ps1, name, target);
    // a new name that only changes upper and lower case is the same file to Windows, so it is not "taken"
    if (named == Result::exists && !same_file(target, card)) return named;
    if (named == Result::bad_name || named == Result::io_error) return named;
    const fs::path one = slot_card(game_dir, ps1, 1), two = slot_card(game_dir, ps1, 2);
    fs::rename(card, target, ec);
    if (ec) return Result::io_error;
    const fs::path old_backups = engine_backups_dir(card), new_backups = engine_backups_dir(target);
    if (fs::is_directory(old_backups, ec) && !fs::exists(new_backups, ec)) fs::rename(old_backups, new_backups, ec);
    if (same_file(one, card) || same_file(two, card)) {
        Slots s;
        s.slot1 = relative_text(game_dir, same_file(one, card) ? target : one);
        s.slot2 = relative_text(game_dir, same_file(two, card) ? target : two);
        if (!write_slots(game_dir, s)) return Result::io_error;
    }
    if (out) *out = target;
    return Result::ok;
}

Result delete_card(const fs::path &game_dir, bool ps1, const fs::path &card) {
    if (is_builtin(game_dir, ps1, card) || !in_cards_dir(game_dir, card)) return Result::builtin;
    std::error_code ec;
    if (!fs::is_regular_file(card, ec)) return Result::missing;
    if (card_in_use(card)) return Result::in_use;
    const fs::path one = slot_card(game_dir, ps1, 1), two = slot_card(game_dir, ps1, 2);
#ifdef _WIN32
    std::wstring from = fs::absolute(card, ec).wstring();
    from.push_back(L'\0');  // the list ends with two zeros
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    if (SHFileOperationW(&op) != 0 || op.fAnyOperationsAborted) return Result::io_error;
#else
    if (!fs::remove(card, ec)) return Result::io_error;
#endif
    if (same_file(one, card) || same_file(two, card)) {
        Slots s;
        s.slot1 = same_file(one, card) ? std::string() : relative_text(game_dir, one);
        s.slot2 = same_file(two, card) ? std::string() : relative_text(game_dir, two);
        if (!write_slots(game_dir, s)) return Result::io_error;
    }
    return Result::ok;
}

std::string next_free_name(const fs::path &game_dir, bool ps1, const std::string &base) {
    for (int n = 3; n < 1000; ++n) {
        const std::string name = base + " " + std::to_string(n);
        std::error_code ec;
        if (!fs::exists(cards_dir(game_dir) / from_utf8(clean_name(name) + card_extension(ps1)), ec)) return name;
    }
    return base;
}

}  // namespace nfg::memcard_slots
