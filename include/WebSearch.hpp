#pragma once

#include <string>
#include <string_view>

namespace websearch {

// Percent-encodes a UTF-8 query for use in a URL; spaces become '+'.
inline std::string encodeQuery(std::string_view text) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size() * 3);
    for (unsigned char c : text) {
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                                c == '.' || c == '~';
        if (unreserved) {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

// Builds a Google search URL for the given UTF-8 query.
inline std::string buildUrl(std::string_view query) {
    return "https://www.google.com/search?q=" + encodeQuery(query);
}

// Opens the query in the user's default browser.
bool open(const std::string& query);

}  // namespace websearch
