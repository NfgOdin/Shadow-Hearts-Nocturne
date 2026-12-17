// Written by NFG.
// Koudelka rewind: a ring of recent in-memory save states. The newest point is kept whole; each older point is kept
// as the difference that turns the point after it back into it, so 20 seconds of points cost a few MB instead of
// one 3.7 MB state each. Taking the newest point back out rebuilds the one before it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <utility>
#include <vector>

namespace psx_rewind {

class Ring {
public:
    explicit Ring(std::size_t max_points = 40, std::size_t max_bytes = 96u << 20)
        : max_points_(max_points < 1 ? 1 : max_points), max_bytes_(max_bytes) {}

    void clear() {
        latest_.clear();
        deltas_.clear();
        has_latest_ = false;
        delta_bytes_ = 0;
    }

    std::size_t points() const { return has_latest_ ? deltas_.size() + 1 : 0; }
    std::size_t bytes() const { return latest_.size() + delta_bytes_; }

    // Adds a new newest point. The old newest point stays reachable through a difference.
    void push(std::vector<std::uint8_t> &&state) {
        if (has_latest_) {
            deltas_.push_back(encode(state, latest_));
            delta_bytes_ += deltas_.back().size();
        }
        latest_ = std::move(state);
        has_latest_ = true;
        while (!deltas_.empty() && (deltas_.size() + 1 > max_points_ || bytes() > max_bytes_)) {
            delta_bytes_ -= deltas_.front().size();
            deltas_.pop_front();
        }
    }

    // Takes the newest point out into `out` and makes the point before it the newest. False when the ring is empty.
    bool pop(std::vector<std::uint8_t> &out) {
        if (!has_latest_) return false;
        out = latest_;
        if (deltas_.empty()) {
            clear();
            return true;
        }
        std::vector<std::uint8_t> prev;
        if (!apply(latest_, deltas_.back(), prev)) {
            clear();  // a difference that does not fit its base would rebuild garbage; drop the older points instead
            return true;
        }
        delta_bytes_ -= deltas_.back().size();
        deltas_.pop_back();
        latest_ = std::move(prev);
        return true;
    }

    // Difference format: tag 0, then runs of [u32 skip][u32 length][length bytes] that turn `from` into `to`;
    // or tag 1 and all of `to` when the two sizes differ.
    static std::vector<std::uint8_t> encode(const std::vector<std::uint8_t> &from, const std::vector<std::uint8_t> &to) {
        std::vector<std::uint8_t> d;
        if (from.size() != to.size()) {
            d.reserve(to.size() + 1);
            d.push_back(1);
            d.insert(d.end(), to.begin(), to.end());
            return d;
        }
        d.push_back(0);
        constexpr std::size_t kJoin = 16;  // equal gaps shorter than this ride along, so headers stay rare
        const std::size_t n = to.size();
        std::size_t pos = 0;  // end of the last run written
        std::size_t i = 0;
        while (i < n) {
            if (from[i] == to[i]) {
                ++i;
                continue;
            }
            const std::size_t start = i;
            std::size_t end = i + 1;
            for (;;) {
                while (end < n && from[end] != to[end]) ++end;
                std::size_t gap = end;
                while (gap < n && gap - end < kJoin && from[gap] == to[gap]) ++gap;
                if (gap < n && gap - end < kJoin) {
                    end = gap;
                    continue;
                }
                break;
            }
            put32(d, static_cast<std::uint32_t>(start - pos));
            put32(d, static_cast<std::uint32_t>(end - start));
            d.insert(d.end(), to.begin() + static_cast<std::ptrdiff_t>(start), to.begin() + static_cast<std::ptrdiff_t>(end));
            pos = end;
            i = end;
        }
        return d;
    }

    static bool apply(const std::vector<std::uint8_t> &from, const std::vector<std::uint8_t> &d, std::vector<std::uint8_t> &to) {
        if (d.empty()) return false;
        if (d[0] == 1) {
            to.assign(d.begin() + 1, d.end());
            return true;
        }
        to = from;
        std::size_t pos = 0;
        std::size_t k = 1;
        while (k < d.size()) {
            if (d.size() - k < 8) return false;
            const std::uint32_t skip = get32(d, k);
            const std::uint32_t len = get32(d, k + 4);
            k += 8;
            if (len > d.size() - k || skip > to.size() - pos || len > to.size() - pos - skip) return false;
            pos += skip;
            std::memcpy(to.data() + pos, d.data() + k, len);
            pos += len;
            k += len;
        }
        return true;
    }

private:
    static void put32(std::vector<std::uint8_t> &d, std::uint32_t v) {
        for (int b = 0; b < 4; ++b) d.push_back(static_cast<std::uint8_t>(v >> (8 * b)));
    }
    static std::uint32_t get32(const std::vector<std::uint8_t> &d, std::size_t k) {
        return static_cast<std::uint32_t>(d[k]) | (static_cast<std::uint32_t>(d[k + 1]) << 8) |
               (static_cast<std::uint32_t>(d[k + 2]) << 16) | (static_cast<std::uint32_t>(d[k + 3]) << 24);
    }

    std::size_t max_points_;
    std::size_t max_bytes_;
    std::vector<std::uint8_t> latest_;
    std::deque<std::vector<std::uint8_t>> deltas_;
    std::size_t delta_bytes_ = 0;
    bool has_latest_ = false;
};

}  // namespace psx_rewind
