#pragma once

#include <windows.h>
#include <string_view>
#include <utility>

class TerminalSession {
public:
    TerminalSession();
    ~TerminalSession();

    // Non-copyable, non-movable resource owner
    TerminalSession(const TerminalSession&) = delete;
    TerminalSession& operator=(const TerminalSession&) = delete;

    void write(std::string_view data) const;
    std::pair<int, int> getWindowSize() const;
    bool readByte(char& outByte) const;

    // Reads up to maxBytes from the console in a single call. Blocks until at
    // least one byte is available. Returns bytes read, or -1 on failure.
    int readInput(char* buffer, int maxBytes) const;

    // Timed variant: timeoutMs < 0 blocks indefinitely. Returns bytes read,
    // 0 if the timeout elapsed, or -1 on failure.
    int readInput(char* buffer, int maxBytes, int timeoutMs) const;

private:
    HANDLE hIn_ = INVALID_HANDLE_VALUE;
    HANDLE hOut_ = INVALID_HANDLE_VALUE;
    DWORD origInMode_ = 0;
    DWORD origOutMode_ = 0;
    UINT origInCodePage_ = 0;
    UINT origOutCodePage_ = 0;
};
