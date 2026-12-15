// Written by NFG.
// [BETA] Take From Party (Koudelka, issue #20): in Equip, the game greys out a weapon, armour or accessory another
// character has on and ignores the confirm button on it. With this on, confirm on such a row takes it: the macro
// presses the game's own buttons, the way a player would by hand, so the game itself does the unequipping, the stat
// recalculation and the model change. Close the list, R1 to the holder, pick None (Bare-Handed for weapons) in the
// slot that has the item, R1 back, open the slot the player was in, pick the item. Each press repeats until the game
// shows it took it, and every step checks the screen it expects, so anything unexpected stops the macro where it is.
//
// Measured 2026-12-14 on the maintainer's slot 1 (headless, RAM dumps and frame grabs):
// - Equip: the menu state byte 0x800AE630 is 2 on the slot overview and 3 in an item list; 0x800B4D5C is the
//   character on screen (0 Koudelka, 1 Edward, 2 James). R1 goes to the next character, L1 back.
// - The overview is a list controller (self pointers at +0x1C and +0x24 to +0x28) with +0x30 = 0x10, cursor at +0x20,
//   four rows: weapon, armour, accessory, accessory. An item list has +0x30 = 0x31 and +0x08 = 1. A list row's
//   entry has a disabled flag at +0x00 (1 = greyed: someone has it on) and its label at +0x10.
// - A list holds the bag records of one kind in bag order (bag at *(0x800B4DD0) + 0x238, 0x94 bytes each; +0x04:
//   1 weapon, 2 armour, 3 accessory; +0x06 who has it on: 0 nobody, 1 Koudelka, 2 Edward, 3 James), and ends with
//   "Bare-Handed" (weapons) or "None". Up from the first row goes to that last row.
// - Equipping changes more than +0x06: the character record points at the item (+0x550 for the weapon) and the
//   stats are recalculated. That is why this drives the menus instead of writing memory.
#pragma once

#include "kdl_quick_map.hpp"
#include "kdl_save_hint.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace kdl_equip_swap {

inline constexpr std::uint32_t kStateOffset = 0x000AE630u;
inline constexpr std::uint8_t kOverview = 2u, kList = 3u;
inline constexpr std::uint32_t kCharacterOffset = 0x000B4D5Cu;
inline constexpr std::uint32_t kBagPointer = 0x800B4DD0u;
inline constexpr std::uint32_t kBagFirst = 0x238u, kBagStride = 0x94u, kBagRecords = 64u;
inline constexpr std::uint32_t kOverviewTag = 0x10u, kListTag = 0x31u;
inline constexpr int kRows = 4;

// PS1 pad bits, the same values as psx::kPad*. Pressed = set here.
inline constexpr std::uint16_t kPadR1 = 1u << 11;

namespace detail {
using kdl_quick_map::detail::heap_ptr;
using kdl_quick_map::detail::rd32;

// Equip labels start with a 2-byte icon, then 2 bytes a character (unlike the main menu's, which have no icon).
inline std::string label(const std::uint8_t *ram, std::size_t size, std::uint32_t va) {
    std::string out;
    if (!heap_ptr(va)) return out;
    const std::uint32_t o = va & 0x001FFFFFu;
    for (std::uint32_t i = 2u; i + 1u < 66u && o + i + 1u < size; i += 2u) {
        const std::uint8_t c0 = ram[o + i], c1 = ram[o + i + 1u];
        if (c0 < 0x40u || c0 > 0x4Fu || c1 < 0x40u || c1 > 0x4Fu) break;
        const char ch = static_cast<char>(((c1 - 0x40u) << 4) | (c0 - 0x40u));
        if (ch == '\0') break;
        out.push_back(ch);
    }
    return out;
}

inline bool controller(const std::uint8_t *ram, std::size_t size, std::uint32_t va) {
    return heap_ptr(va) && rd32(ram, size, va + 0x1Cu) == va + 0x28u && rd32(ram, size, va + 0x24u) == va + 0x28u &&
           heap_ptr(rd32(ram, size, va + 0x28u));
}

inline bool none_label(const std::string &l) { return l == "None" || l == "Bare-Handed"; }

// Kind of bag record a slot row takes: 1 weapon, 2 armour, 3 accessory.
inline int kind_of_row(int row) { return row == 0 ? 1 : row == 1 ? 2 : 3; }

}  // namespace detail

struct Row {
    std::string label;
    bool disabled = false;
};

// What the Equip screen shows, read from RAM. Empty lists when it is not up.
struct Screen {
    std::uint8_t state = 0u;
    int character = -1;                   // 0 Koudelka, 1 Edward, 2 James
    int slot = -1;                        // overview cursor: 0 weapon, 1 armour, 2 and 3 accessories
    std::vector<std::string> slots;       // overview labels, kRows of them
    int cursor = -1;                      // list cursor
    std::vector<Row> rows;                // list rows, ending with None / Bare-Handed
};

// Finds the overview and the open item list. Keeps the last ones and scans the heap only when they are gone.
class Finder {
public:
    Screen read(const std::uint8_t *ram, std::size_t size) {
        Screen s;
        if (!ram || size < 0x00200000u) return s;
        s.state = ram[kStateOffset];
        if (s.state != kOverview && s.state != kList) { overview_ = list_ = 0u; wait_ = 0; return s; }
        const std::uint8_t c = ram[kCharacterOffset];
        if (c > 2u) return s;
        if (!overview_ok(ram, size, overview_) || (s.state == kList && !list_ok(ram, size, list_))) {
            // Other screens share these state values (the map, Status, Items): after a miss, look again only now and then.
            if (wait_ > 0) { --wait_; return s; }
            scan(ram, size, s.state);
            if (!overview_ok(ram, size, overview_)) wait_ = kRescanWait;
        }
        if (!overview_ok(ram, size, overview_)) return s;
        s.character = c;
        s.slot = static_cast<int>(detail::rd32(ram, size, overview_ + 0x20u));
        const std::uint32_t ol = detail::rd32(ram, size, overview_ + 0x28u);
        for (int i = 0; i < kRows; ++i)
            s.slots.push_back(detail::label(ram, size, detail::rd32(ram, size, detail::rd32(ram, size, ol + 4u * i) + 0x10u)));
        if (s.state == kList && list_ok(ram, size, list_)) {
            s.cursor = static_cast<int>(detail::rd32(ram, size, list_ + 0x20u));
            const std::uint32_t ll = detail::rd32(ram, size, list_ + 0x28u);
            for (std::uint32_t i = 0u; i < kBagRecords + 1u; ++i) {
                const std::uint32_t e = detail::rd32(ram, size, ll + 4u * i);
                if (!detail::heap_ptr(e)) break;
                Row r{detail::label(ram, size, detail::rd32(ram, size, e + 0x10u)), detail::rd32(ram, size, e) == 1u};
                if (r.label.empty()) break;
                const bool last = detail::none_label(r.label);
                s.rows.push_back(std::move(r));
                if (last) break;
            }
            if (s.rows.empty() || !detail::none_label(s.rows.back().label)) s.rows.clear();
        }
        return s;
    }
    void reset() { overview_ = list_ = 0u; wait_ = 0; }

private:
    static constexpr int kRescanWait = 15;  // calls between heap scans while no Equip screen is found
    static bool overview_ok(const std::uint8_t *ram, std::size_t size, std::uint32_t va) {
        if (!detail::controller(ram, size, va) || detail::rd32(ram, size, va + 0x30u) != kOverviewTag) return false;
        const std::uint32_t cur = detail::rd32(ram, size, va + 0x20u);
        if (cur >= static_cast<std::uint32_t>(kRows)) return false;
        const std::uint32_t l = detail::rd32(ram, size, va + 0x28u);
        for (int i = 0; i < kRows; ++i) {
            const std::uint32_t e = detail::rd32(ram, size, l + 4u * i);
            if (!detail::heap_ptr(e) || detail::label(ram, size, detail::rd32(ram, size, e + 0x10u)).empty()) return false;
        }
        return true;
    }
    static bool list_ok(const std::uint8_t *ram, std::size_t size, std::uint32_t va) {
        return detail::controller(ram, size, va) && detail::rd32(ram, size, va + 0x30u) == kListTag &&
               detail::rd32(ram, size, va + 0x08u) == 1u;
    }
    void scan(const std::uint8_t *ram, std::size_t size, std::uint8_t state) {
        overview_ = list_ = 0u;
        for (std::uint32_t off = 0x00100000u; off + 0x40u < 0x001FA000u && off + 0x40u < size; off += 4u) {
            const std::uint32_t tag = detail::rd32(ram, size, 0x80000000u + off + 0x30u);
            if (tag != kOverviewTag && tag != kListTag) continue;
            const std::uint32_t va = 0x80000000u + off;
            if (tag == kOverviewTag && overview_ok(ram, size, va)) overview_ = va;
            else if (tag == kListTag && state == kList && list_ok(ram, size, va)) list_ = va;
        }
    }

    std::uint32_t overview_ = 0u, list_ = 0u;
    int wait_ = 0;
};

// Who has on the item in list row `row` of slot `slot`: 1 Koudelka, 2 Edward, 3 James, 0 nobody, -1 unknown. Rows are
// the bag records of the slot's kind in bag order; the label is checked against the record's name.
inline int holder(const std::uint8_t *ram, std::size_t size, int slot, const std::vector<Row> &rows, int row) {
    if (slot < 0 || slot >= kRows || row < 0 || row >= static_cast<int>(rows.size())) return -1;
    if (detail::none_label(rows[row].label)) return -1;
    const std::uint32_t bag = detail::rd32(ram, size, kBagPointer);
    if (!detail::heap_ptr(bag)) return -1;
    const int kind = detail::kind_of_row(slot);
    int seen = 0;
    for (std::uint32_t i = 0u; i < kBagRecords; ++i) {
        const std::uint32_t r = (bag + kBagFirst + i * kBagStride) & 0x001FFFFFu;
        if (r + kBagStride > size) return -1;
        if (ram[r + 0x04u] != kind || (kind == 1 && (ram[r] != 3u || ram[r + 1u] != 0u))) continue;
        if (kind != 1 && ram[r + 0x05u] != 2u) continue;
        if (seen++ != row) continue;
        std::string name;
        for (std::uint32_t k = 0u; k < 31u && ram[r + 0x0Au + k]; ++k) name.push_back(static_cast<char>(ram[r + 0x0Au + k]));
        if (name != rows[row].label) return -1;
        return ram[r + 0x06u];
    }
    return -1;
}

// The item under the list cursor, when another character has it on: their number (1 to 3), else 0.
inline int taken_by_other(const std::uint8_t *ram, std::size_t size, const Screen &s) {
    if (s.state != kList || s.cursor < 0 || s.cursor >= static_cast<int>(s.rows.size())) return 0;
    if (!s.rows[s.cursor].disabled) return 0;
    const int h = holder(ram, size, s.slot, s.rows, s.cursor);
    return (h >= 1 && h <= 3 && h != s.character + 1) ? h : 0;
}

class Macro {
public:
    enum class Step { Idle, CloseList, ToHolder, HolderSlot, OpenHolder, ToNone, PickNone, Back, OwnSlot, OpenOwn, ToItem, PickItem };
    static constexpr int kPeriod = kdl_quick_map::Macro::kPeriod, kHold = kdl_quick_map::Macro::kHold;
    static constexpr int kGiveUp = 60 * 8;  // frames one step may take before the macro gives up

    // Once per emulated frame, before the game runs it. `confirm_pressed`: the player pressed the confirm button
    // this frame (a fresh press). Returns the pad bits to hold this frame.
    std::uint16_t update(const std::uint8_t *ram, std::size_t size, bool confirm_pressed) {
        if (!ram || size < 0x00200000u) { reset(); return 0u; }
        if (step_ == Step::Idle && !confirm_pressed) return 0u;
        const Screen s = finder_.read(ram, size);
        const std::uint16_t close = kdl_quick_map::pad_bit(kdl_save_hint::config_button(ram, size, 0, kdl_save_hint::Face::Triangle));
        const std::uint16_t confirm = kdl_quick_map::pad_bit(kdl_save_hint::config_button(ram, size, 2, kdl_save_hint::Face::Cross));

        if (step_ == Step::Idle) {
            if (!confirm_pressed) return 0u;
            const int h = taken_by_other(ram, size, s);
            if (h == 0) return 0u;
            me_ = s.character;
            them_ = h - 1;
            slot_ = s.slot;
            item_ = s.rows[s.cursor].label;
            go(Step::CloseList);
            return 0u;
        }
        if (++t_ > kGiveUp || s.character < 0) { reset(); return 0u; }

        switch (step_) {
        case Step::CloseList:
            if (s.state == kOverview) { go(Step::ToHolder); break; }
            return pulse(close);
        case Step::ToHolder:
            if (s.state != kOverview) { reset(); return 0u; }
            if (s.character == them_) { go(Step::HolderSlot); break; }
            return pulse(kPadR1);
        case Step::HolderSlot: {
            if (s.state != kOverview || s.character != them_) { reset(); return 0u; }
            const int want = holder_slot(s);
            if (want < 0) { reset(); return 0u; }  // they no longer have it on
            if (s.slot == want) { go(Step::OpenHolder); break; }
            return move(s.slot, want);
        }
        case Step::OpenHolder:
            if (s.state == kList && !s.rows.empty()) { go(Step::ToNone); break; }
            if (s.state != kOverview && s.state != kList) { reset(); return 0u; }
            return pulse(confirm);
        case Step::ToNone: {
            if (s.state != kList || s.rows.empty()) { reset(); return 0u; }
            const int last = static_cast<int>(s.rows.size()) - 1;
            if (s.cursor == last) { go(Step::PickNone); break; }
            // Up from the first row wraps to the last; from anywhere else Down is the short way.
            return move(s.cursor, s.cursor == 0 ? -1 : last);
        }
        case Step::PickNone:
            if (s.state == kOverview) { go(Step::Back); break; }
            if (s.state != kList) { reset(); return 0u; }
            return pulse(confirm);
        case Step::Back:
            if (s.state != kOverview) { reset(); return 0u; }
            if (s.character == me_) { go(Step::OwnSlot); break; }
            return pulse(kPadR1);
        case Step::OwnSlot:
            if (s.state != kOverview || s.character != me_) { reset(); return 0u; }
            if (s.slot == slot_) { go(Step::OpenOwn); break; }
            return move(s.slot, slot_);
        case Step::OpenOwn:
            if (s.state == kList && !s.rows.empty()) { go(Step::ToItem); break; }
            if (s.state != kOverview && s.state != kList) { reset(); return 0u; }
            return pulse(confirm);
        case Step::ToItem: {
            if (s.state != kList || s.rows.empty()) { reset(); return 0u; }
            const int want = free_row(s);
            if (want < 0) { reset(); return 0u; }
            if (s.cursor == want) { go(Step::PickItem); break; }
            return move(s.cursor, want);
        }
        case Step::PickItem:
            if (s.state == kOverview) { done_ = true; reset(); return 0u; }
            if (s.state != kList) { reset(); return 0u; }
            return pulse(confirm);
        case Step::Idle: break;
        }
        return 0u;
    }
    void reset() { step_ = Step::Idle; t_ = 0; last_cursor_ = -1; finder_.reset(); }
    Step step() const { return step_; }
    bool busy() const { return step_ != Step::Idle; }
    // True once after a swap went all the way through.
    bool take_done() { const bool d = done_; done_ = false; return d; }
    const std::string &item() const { return item_; }
    int from() const { return them_; }
    Finder &finder() { return finder_; }

private:
    void go(Step s) { step_ = s; t_ = 0; last_cursor_ = -1; }
    std::uint16_t pulse(std::uint16_t bit) const { return ((t_ - 1) % kPeriod) < kHold ? bit : 0u; }
    // Up or Down towards `want` (-1: Up). Once the cursor moves the menu takes presses, so the next comes sooner.
    std::uint16_t move(int cur, int want) {
        if (cur != last_cursor_ && last_cursor_ >= 0 && t_ > kHold) t_ = kPeriod - 2;
        last_cursor_ = cur;
        return pulse(want < 0 || want < cur ? kdl_quick_map::kPadUp : kdl_quick_map::kPadDown);
    }
    // The holder's slot showing the item: the weapon or armour slot, or whichever accessory slot has it.
    int holder_slot(const Screen &s) const {
        if (slot_ <= 1) return s.slots.size() > static_cast<std::size_t>(slot_) && s.slots[slot_] == item_ ? slot_ : -1;
        for (int r = 2; r < kRows && r < static_cast<int>(s.slots.size()); ++r)
            if (s.slots[r] == item_) return r;
        return -1;
    }
    // A row with the item that nobody has on any more.
    int free_row(const Screen &s) const {
        for (int r = 0; r < static_cast<int>(s.rows.size()); ++r)
            if (s.rows[r].label == item_ && !s.rows[r].disabled) return r;
        return -1;
    }

    Step step_ = Step::Idle;
    int t_ = 0;
    int last_cursor_ = -1;
    int me_ = -1, them_ = -1, slot_ = -1;
    std::string item_;
    bool done_ = false;
    Finder finder_;
};

}  // namespace kdl_equip_swap
