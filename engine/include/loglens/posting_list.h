#pragma once

#include "loglens/log_entry.h"

#include <algorithm>
#include <span>
#include <vector>

namespace loglens {

// A posting list is a strictly increasing vector of DocIds.
// Sorted vectors beat sets/bitmaps here: they are cache-friendly, cheap to
// append (ids are monotonic) and trivially serialisable into segments.
using PostingList = std::vector<DocId>;
using PostingSpan = std::span<const DocId>;

namespace postings {

// When one list is much smaller, galloping (exponential search) into the
// larger list is O(small * log(large)) instead of O(small + large).
inline constexpr std::size_t kGallopRatio = 32;

inline PostingList intersect(PostingSpan a, PostingSpan b) {
    if (a.size() > b.size()) std::swap(a, b);
    PostingList out;
    out.reserve(a.size());
    if (a.empty()) return out;

    if (b.size() / a.size() >= kGallopRatio) {
        auto it = b.begin();
        for (DocId id : a) {
            // Gallop: double the step until we pass `id`, then binary search.
            std::size_t step = 1;
            auto lo = it;
            auto hi = it;
            while (hi != b.end() && *hi < id) {
                lo = hi;
                const auto remaining = static_cast<std::size_t>(b.end() - hi);
                hi += static_cast<std::ptrdiff_t>(std::min(step, remaining));
                step *= 2;
            }
            it = std::lower_bound(lo, hi == b.end() ? b.end() : hi + 1, id);
            if (it == b.end()) break;
            if (*it == id) out.push_back(id);
        }
        return out;
    }

    std::set_intersection(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(out));
    return out;
}

inline PostingList unite(PostingSpan a, PostingSpan b) {
    PostingList out;
    out.reserve(a.size() + b.size());
    std::set_union(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(out));
    return out;
}

// a \ b
inline PostingList subtract(PostingSpan a, PostingSpan b) {
    PostingList out;
    out.reserve(a.size());
    std::set_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(out));
    return out;
}

inline bool is_valid(PostingSpan list) {
    return std::adjacent_find(list.begin(), list.end(),
                              [](DocId x, DocId y) { return x >= y; }) == list.end();
}

}  // namespace postings
}  // namespace loglens
