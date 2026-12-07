#pragma once

#include <cstddef>
#include <string_view>

namespace search {

// Finds needle at or after start, wrapping once to the beginning of the text.
// Returns false for an empty needle or no match.
inline bool next(std::string_view text, std::string_view needle, std::size_t start,
                 std::size_t& found) {
    found = std::string_view::npos;
    if (needle.empty()) {
        return false;
    }
    if (start > text.size()) {
        start = text.size();
    }

    found = text.find(needle, start);
    if (found == std::string_view::npos && start > 0) {
        found = text.find(needle, 0);
    }
    return found != std::string_view::npos;
}

}  // namespace search
