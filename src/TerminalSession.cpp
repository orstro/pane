#include "TerminalSession.hpp"
#include <stdexcept>

TerminalSession::TerminalSession() {
    hIn_ = GetStdHandle(STD_INPUT_HANDLE);
    hOut_ = GetStdHandle(STD_OUTPUT_HANDLE);

    if (hIn_ == INVALID_HANDLE_VALUE || hOut_ == INVALID_HANDLE_VALUE) {
        throw std::runtime_error("Failed to acquire standard console handles.");
    }

    if (!GetConsoleMode(hIn_, &origInMode_) || !GetConsoleMode(hOut_, &origOutMode_)) {
        throw std::runtime_error("Failed to read current console mode.");
    }

    // Raw input: disable line buffering, echo, and Ctrl+C signal interception
    DWORD rawIn = origInMode_ & ~(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT);
    rawIn |= ENABLE_VIRTUAL_TERMINAL_INPUT;

    // ANSI output: enable escape sequences and disable auto-wrapping at edge
    DWORD rawOut = origOutMode_ | ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN;

    if (!SetConsoleMode(hIn_, rawIn) || !SetConsoleMode(hOut_, rawOut)) {
        throw std::runtime_error("Failed to configure raw terminal mode.");
    }

    // Use UTF-8 for both directions so ReadConsoleA/WriteConsoleA pass through
    // multi-byte text verbatim.
    origInCodePage_ = GetConsoleCP();
    origOutCodePage_ = GetConsoleOutputCP();
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);

    // Switch to Alternate Screen Buffer & hide cursor until ready
    write("\x1b[?1049h\x1b[2J\x1b[H");
}

TerminalSession::~TerminalSession() {
    // Restore main screen buffer and cursor visibility
    write("\x1b[?25h\x1b[?1049l");
    SetConsoleMode(hIn_, origInMode_);
    SetConsoleMode(hOut_, origOutMode_);
    if (origOutCodePage_ != 0) {
        SetConsoleOutputCP(origOutCodePage_);
    }
    if (origInCodePage_ != 0) {
        SetConsoleCP(origInCodePage_);
    }
}

void TerminalSession::write(std::string_view data) const {
    DWORD written = 0;
    WriteConsoleA(hOut_, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
}

std::pair<int, int> TerminalSession::getWindowSize() const {
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (GetConsoleScreenBufferInfo(hOut_, &csbi)) {
        int cols = csbi.srWindow.Right - csbi.srWindow.Left + 1;
        int rows = csbi.srWindow.Bottom - csbi.srWindow.Top + 1;
        return {rows, cols};
    }
    return {24, 80};
}

bool TerminalSession::readByte(char& outByte) const {
    DWORD bytesRead = 0;
    return ReadConsoleA(hIn_, &outByte, 1, &bytesRead, nullptr) && bytesRead == 1;
}

int TerminalSession::readInput(char* buffer, int maxBytes) const {
    return readInput(buffer, maxBytes, -1);
}

namespace {
bool keyProducesInput(const KEY_EVENT_RECORD& key) {
    if (key.uChar.UnicodeChar != 0) {
        return true;
    }
    switch (key.wVirtualKeyCode) {
        case VK_SHIFT:
        case VK_LSHIFT:
        case VK_RSHIFT:
        case VK_CONTROL:
        case VK_LCONTROL:
        case VK_RCONTROL:
        case VK_MENU:
        case VK_LMENU:
        case VK_RMENU:
        case VK_CAPITAL:
        case VK_NUMLOCK:
        case VK_SCROLL:
        case VK_LWIN:
        case VK_RWIN:
        case VK_APPS:
            return false;
        default:
            return true;
    }
}
}  // namespace

int TerminalSession::readInput(char* buffer, int maxBytes, int timeoutMs) const {
    if (maxBytes <= 0) {
        return 0;
    }

    const DWORD start = GetTickCount();
    DWORD remaining = (timeoutMs < 0) ? INFINITE : static_cast<DWORD>(timeoutMs);

    for (;;) {
        const DWORD waitResult = WaitForSingleObject(hIn_, remaining);
        if (waitResult == WAIT_TIMEOUT) {
            return 0;
        }
        if (waitResult != WAIT_OBJECT_0) {
            return -1;
        }

        DWORD available = 0;
        if (!GetNumberOfConsoleInputEvents(hIn_, &available) || available == 0) {
            return 0;
        }

        INPUT_RECORD record;
        DWORD peeked = 0;
        if (!PeekConsoleInputA(hIn_, &record, 1, &peeked) || peeked == 0) {
            return 0;
        }

        if (record.EventType != KEY_EVENT || !record.Event.KeyEvent.bKeyDown ||
            !keyProducesInput(record.Event.KeyEvent)) {
            DWORD consumed = 0;
            ReadConsoleInputA(hIn_, &record, 1, &consumed);
            if (timeoutMs < 0) {
                remaining = INFINITE;
            } else {
                const DWORD elapsed = GetTickCount() - start;
                if (elapsed >= static_cast<DWORD>(timeoutMs)) {
                    return 0;
                }
                remaining = static_cast<DWORD>(timeoutMs) - elapsed;
            }
            continue;
        }

        DWORD bytesRead = 0;
        if (!ReadConsoleA(hIn_, buffer, static_cast<DWORD>(maxBytes), &bytesRead, nullptr)) {
            return -1;
        }
        return static_cast<int>(bytesRead);
    }
}
