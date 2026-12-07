#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

// Small, dependency-free UTF-8 helpers shared by the buffer, input decoder,
// and renderer.
namespace utf8 {

// Number of bytes in the sequence starting with `lead` (1 for ASCII/invalid).
inline int sequenceLength(unsigned char lead) {
    if (lead < 0x80) {
        return 1;
    }
    if ((lead & 0xE0) == 0xC0) {
        return 2;
    }
    if ((lead & 0xF0) == 0xE0) {
        return 3;
    }
    if ((lead & 0xF8) == 0xF0) {
        return 4;
    }
    return 1;
}

inline bool isContinuation(unsigned char b) {
    return (b & 0xC0) == 0x80;
}

// Decodes the codepoint at `pos`; returns bytes consumed (0 if at end).
inline std::size_t decode(std::string_view s, std::size_t pos, char32_t& cp) {
    if (pos >= s.size()) {
        cp = 0;
        return 0;
    }
    const unsigned char lead = static_cast<unsigned char>(s[pos]);
    const int len = sequenceLength(lead);
    if (len == 1 || pos + static_cast<std::size_t>(len) > s.size()) {
        cp = static_cast<char32_t>(lead);
        return 1;
    }

    std::uint32_t value = 0;
    switch (len) {
        case 2:
            value = lead & 0x1F;
            break;
        case 3:
            value = lead & 0x0F;
            break;
        case 4:
            value = lead & 0x07;
            break;
        default:
            cp = static_cast<char32_t>(lead);
            return 1;
    }
    for (int i = 1; i < len; ++i) {
        const unsigned char b =
            static_cast<unsigned char>(s[pos + static_cast<std::size_t>(i)]);
        if (!isContinuation(b)) {
            cp = static_cast<char32_t>(lead);
            return 1;
        }
        value = (value << 6) | (b & 0x3F);
    }
    if (value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
        cp = static_cast<char32_t>(0xFFFD);
        return static_cast<std::size_t>(len);
    }
    cp = static_cast<char32_t>(value);
    return static_cast<std::size_t>(len);
}

// Encodes `cp` into `out`; returns bytes written (1-4).
inline int encode(char32_t cp, char out[4]) {
    std::uint32_t v = static_cast<std::uint32_t>(cp);
    if (v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) {
        v = 0xFFFD;
    }
    if (v < 0x80) {
        out[0] = static_cast<char>(v);
        return 1;
    }
    if (v < 0x800) {
        out[0] = static_cast<char>(0xC0 | (v >> 6));
        out[1] = static_cast<char>(0x80 | (v & 0x3F));
        return 2;
    }
    if (v < 0x10000) {
        out[0] = static_cast<char>(0xE0 | (v >> 12));
        out[1] = static_cast<char>(0x80 | ((v >> 6) & 0x3F));
        out[2] = static_cast<char>(0x80 | (v & 0x3F));
        return 3;
    }
    out[0] = static_cast<char>(0xF0 | (v >> 18));
    out[1] = static_cast<char>(0x80 | ((v >> 12) & 0x3F));
    out[2] = static_cast<char>(0x80 | ((v >> 6) & 0x3F));
    out[3] = static_cast<char>(0x80 | (v & 0x3F));
    return 4;
}

// Approximate terminal display width: wide East-Asian codepoints are 2.
inline int codepointWidth(char32_t cp) {
    const std::uint32_t c = static_cast<std::uint32_t>(cp);
    if (c == 0) {
        return 0;
    }
    if (c < 0x20 || (c >= 0x7F && c < 0xA0)) {
        return 1;
    }
    if ((c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0x303E) ||
        (c >= 0x3041 && c <= 0x33FF) || (c >= 0x3400 && c <= 0x4DBF) ||
        (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xA000 && c <= 0xA4CF) ||
        (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) ||
        (c >= 0xFE10 && c <= 0xFE19) || (c >= 0xFE30 && c <= 0xFE6F) ||
        (c >= 0xFF00 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6) ||
        (c >= 0x1F300 && c <= 0x1FAFF) || (c >= 0x20000 && c <= 0x3FFFD)) {
        return 2;
    }
    return 1;
}

}  // namespace utf8
