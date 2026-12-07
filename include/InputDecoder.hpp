#pragma once

#include "KeyEvent.hpp"

#include <functional>
#include <string>

// Translates raw terminal bytes (including multi-byte VT escape sequences) into
// a stream of KeyEvent values. The byte source is injected, so the decoder has
// no dependency on Win32 and can be unit-tested with a fake source.
class InputDecoder {
public:
    // Reads up to maxBytes into out. `timeoutMs` < 0 blocks until input is
    // available. Returns bytes read (>0), 0 on timeout, or <0 at end of input.
    using ByteSource = std::function<int(char* out, int maxBytes, int timeoutMs)>;

    explicit InputDecoder(ByteSource source);

    // Waits up to timeoutMs (< 0 = forever) for the next key event. Returns
    // KeyType::Tick when the timeout elapses with no input.
    KeyEvent next(int timeoutMs = -1);

private:
    bool getByte(char& out);
    bool fill(int timeoutMs);

    KeyEvent decodeEscape();
    KeyEvent decodeCSI();
    KeyEvent decodeSS3();
    KeyEvent decodeUtf8(unsigned char lead);

    ByteSource source_;
    std::string buffer_;
};
