#include "InputDecoder.hpp"

#include <utility>

namespace {
constexpr int kReadChunkSize = 64;

// CSI modifier parameter is 1 + bitmask (shift=1, alt=2, ctrl=4). Only the
// Shift bit is needed by the editor. Parameters look like "1;2" or "5;2".
bool csiShift(const std::string& params) {
    const std::size_t semi = params.find(';');
    if (semi == std::string::npos) {
        return false;
    }
    int modifier = 0;
    bool any = false;
    for (std::size_t i = semi + 1; i < params.size(); ++i) {
        const char c = params[i];
        if (c < '0' || c > '9') {
            break;
        }
        modifier = modifier * 10 + (c - '0');
        any = true;
    }
    return any && modifier > 1 && (((modifier - 1) & 1) != 0);
}
}  // namespace

InputDecoder::InputDecoder(ByteSource source) : source_(std::move(source)) {}

bool InputDecoder::fill(int timeoutMs) {
    char chunk[kReadChunkSize];
    int count = source_(chunk, kReadChunkSize, timeoutMs);
    if (count <= 0) {
        return false;
    }
    buffer_.append(chunk, static_cast<std::size_t>(count));
    return true;
}

bool InputDecoder::getByte(char& out) {
    if (buffer_.empty() && !fill(-1)) {
        return false;
    }
    out = buffer_.front();
    buffer_.erase(buffer_.begin());
    return true;
}

KeyEvent InputDecoder::next(int timeoutMs) {
    if (buffer_.empty()) {
        char chunk[kReadChunkSize];
        const int count = source_(chunk, kReadChunkSize, timeoutMs);
        if (count == 0) {
            return {KeyType::Tick, 0};
        }
        if (count < 0) {
            return {KeyType::EndOfInput, 0};
        }
        buffer_.append(chunk, static_cast<std::size_t>(count));
    }

    char b = 0;
    if (!getByte(b)) {
        return {KeyType::EndOfInput, 0};
    }

    const unsigned char u = static_cast<unsigned char>(b);

    if (u == 0x1b) {
        return decodeEscape();
    }

    switch (u) {
        case '\r':
        case '\n':
            return {KeyType::Enter, 0};
        case '\t':
            return {KeyType::Tab, 0};
        case 0x7f:
        case 0x08:
            return {KeyType::Backspace, 0};
        case 0x11:  // Ctrl+Q
            return {KeyType::Quit, 0};
        case 0x13:  // Ctrl+S
            return {KeyType::Save, 0};
        case 0x06:  // Ctrl+F
            return {KeyType::Find, 0};
        case 0x07:  // Ctrl+G
            return {KeyType::GoToLine, 0};
        case 0x1a:  // Ctrl+Z
            return {KeyType::Undo, 0};
        case 0x19:  // Ctrl+Y
            return {KeyType::Redo, 0};
        case 0x01:  // Ctrl+A
            return {KeyType::SelectAll, 0};
        case 0x03:  // Ctrl+C
            return {KeyType::Copy, 0};
        case 0x18:  // Ctrl+X
            return {KeyType::Cut, 0};
        case 0x16:  // Ctrl+V
            return {KeyType::Paste, 0};
        default:
            break;
    }

    if (u >= 0x20 && u < 0x80) {
        return {KeyType::Character, static_cast<char32_t>(u)};
    }
    if (u >= 0x80) {
        return decodeUtf8(u);
    }
    return {KeyType::Unknown, 0};
}

KeyEvent InputDecoder::decodeUtf8(unsigned char lead) {
    int length = 0;
    char32_t codepoint = 0;
    if ((lead & 0xE0) == 0xC0) {
        length = 2;
        codepoint = lead & 0x1F;
    } else if ((lead & 0xF0) == 0xE0) {
        length = 3;
        codepoint = lead & 0x0F;
    } else if ((lead & 0xF8) == 0xF0) {
        length = 4;
        codepoint = lead & 0x07;
    } else {
        // Stray continuation or invalid lead byte: surface it as-is.
        return {KeyType::Character, static_cast<char32_t>(lead)};
    }

    for (int i = 1; i < length; ++i) {
        char continuation = 0;
        if (!getByte(continuation)) {
            return {KeyType::Character, static_cast<char32_t>(0xFFFD)};
        }
        const unsigned char cu = static_cast<unsigned char>(continuation);
        if ((cu & 0xC0) != 0x80) {
            // Not a valid continuation: replay it and emit a replacement.
            buffer_.insert(buffer_.begin(), continuation);
            return {KeyType::Character, static_cast<char32_t>(0xFFFD)};
        }
        codepoint = static_cast<char32_t>((codepoint << 6) | (cu & 0x3F));
    }

    if (codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
        codepoint = 0xFFFD;
    }
    return {KeyType::Character, codepoint};
}

KeyEvent InputDecoder::decodeEscape() {
    // A lone Escape key arrives as a single byte; a real sequence arrives as a
    // contiguous chunk (ESC '[' ...). If nothing follows in the current chunk,
    // treat it as the Escape key.
    if (buffer_.empty()) {
        return {KeyType::Escape, 0};
    }

    char b = 0;
    if (!getByte(b)) {
        return {KeyType::Escape, 0};
    }

    if (b == '[') {
        return decodeCSI();
    }
    if (b == 'O') {
        return decodeSS3();
    }

    // Alt+<key> or an unexpected byte: emit Escape and replay the byte.
    buffer_.insert(buffer_.begin(), b);
    return {KeyType::Escape, 0};
}

KeyEvent InputDecoder::decodeCSI() {
    std::string params;
    char final = 0;
    bool gotFinal = false;

    while (getByte(final)) {
        const unsigned char u = static_cast<unsigned char>(final);
        if (u >= 0x40 && u <= 0x7e) {
            gotFinal = true;
            break;
        }
        params.push_back(final);
    }

    if (!gotFinal) {
        return {KeyType::Unknown, 0};
    }

    const bool shift = csiShift(params);

    switch (final) {
        case 'A':
            return {KeyType::ArrowUp, 0, shift};
        case 'B':
            return {KeyType::ArrowDown, 0, shift};
        case 'C':
            return {KeyType::ArrowRight, 0, shift};
        case 'D':
            return {KeyType::ArrowLeft, 0, shift};
        case 'H':
            return {KeyType::Home, 0, shift};
        case 'F':
            return {KeyType::End, 0, shift};
        case 'R':
            return {shift ? KeyType::FindPrev : KeyType::FindNext, 0, shift};
        case '~': {
            int code = 0;
            for (char c : params) {
                if (c >= '0' && c <= '9') {
                    code = code * 10 + (c - '0');
                } else {
                    break;
                }
            }
            switch (code) {
                case 1:
                case 7:
                    return {KeyType::Home, 0, shift};
                case 2:
                    return {KeyType::Insert, 0, shift};
                case 3:
                    return {KeyType::Delete, 0, shift};
                case 4:
                case 8:
                    return {KeyType::End, 0, shift};
                case 5:
                    return {KeyType::PageUp, 0, shift};
                case 6:
                    return {KeyType::PageDown, 0, shift};
                case 13:
                    return {shift ? KeyType::FindPrev : KeyType::FindNext, 0, shift};
                case 20:
                    return {KeyType::Weather, 0};
                case 21:
                    return {KeyType::WebSearch, 0};
                default:
                    return {KeyType::Unknown, 0, shift};
            }
        }
        default:
            return {KeyType::Unknown, 0, shift};
    }
}

KeyEvent InputDecoder::decodeSS3() {
    char b = 0;
    if (!getByte(b)) {
        return {KeyType::Unknown, 0};
    }
    switch (b) {
        case 'A':
            return {KeyType::ArrowUp, 0};
        case 'B':
            return {KeyType::ArrowDown, 0};
        case 'C':
            return {KeyType::ArrowRight, 0};
        case 'D':
            return {KeyType::ArrowLeft, 0};
        case 'H':
            return {KeyType::Home, 0};
        case 'F':
            return {KeyType::End, 0};
        case 'R':
            return {KeyType::FindNext, 0};
        default:
            return {KeyType::Unknown, 0};
    }
}
