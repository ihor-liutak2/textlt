#pragma once

#include <algorithm>

namespace textlt {

struct ScrollbarMetrics {
    int length;
    int max_offset;
    int thumb_length = 0;
    int thumb_start = 0;

    ScrollbarMetrics(int viewport_length, int content_length, int offset)
        : ScrollbarMetrics(viewport_length, viewport_length, content_length, offset) {}

    ScrollbarMetrics(int track_length, int viewport_length, int content_length, int offset)
        : length(track_length), max_offset(std::max(0, content_length - viewport_length)) {
        if (length > 0 && max_offset > 0) {
            thumb_length = std::max(1, static_cast<int>(1LL * length * viewport_length / content_length));
            thumb_start = static_cast<int>(1LL * std::clamp(offset, 0, max_offset) * Travel() / max_offset);
        }
    }

    int Travel() const { return length - thumb_length; }

    int OffsetForThumb(int start) const {
        const int travel = Travel();
        return travel > 0 ? static_cast<int>((1LL * start * max_offset + travel - 1) / travel) : 0;
    }
};

} // namespace textlt
