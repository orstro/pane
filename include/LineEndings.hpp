#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace lineending {

// Returns the dominant line ending ("\r\n", "\n", or "\r"), or empty if the
// text has none.
inline std::string detect(std::string_view text) {
    if (text.find("\r\n") != std::string_view::npos) {
        return "\r\n";
    }
    if (text.find('\n') != std::string_view::npos) {
        return "\n";
    }
    if (text.find('\r') != std::string_view::npos) {
        return "\r";
    }
    return {};
}

// Converts CRLF and lone CR to LF so the editor works with one internal form.
inline std::string normalize(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') {
                ++i;
            }
            out.push_back('\n');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

// Converts internal LF newlines to the requested on-disk line ending.
inline std::string serialize(std::string_view text, std::string_view eol) {
    if (eol.empty() || eol == "\n") {
        return std::string(text);
    }
    std::string out;
    out.reserve(text.size() + text.size() / 16);
    for (char c : text) {
        if (c == '\n') {
            out.append(eol);
        } else {
            out.push_back(c);
        }
    }
    return out;
}

}  // namespace lineending
