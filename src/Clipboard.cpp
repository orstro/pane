#include "Clipboard.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstring>
#include <cwchar>
#include <string>

namespace {

std::wstring toWide(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(),
                                            static_cast<int>(utf8.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                        wide.data(), length);
    return wide;
}

std::string fromWide(const wchar_t* wide, int length) {
    if (wide == nullptr || length <= 0) {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide, length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string utf8(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, length, utf8.data(), size, nullptr, nullptr);
    return utf8;
}

std::string fromAnsi(const char* text, int length) {
    if (text == nullptr || length <= 0) {
        return {};
    }
    const int wideLen = MultiByteToWideChar(CP_ACP, 0, text, length, nullptr, 0);
    if (wideLen <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(wideLen), L'\0');
    MultiByteToWideChar(CP_ACP, 0, text, length, wide.data(), wideLen);
    return fromWide(wide.data(), wideLen);
}

}  // namespace

bool clipboard::setText(const std::string& utf8) {
    const std::wstring wide = toWide(utf8);
    if (!OpenClipboard(nullptr)) {
        return false;
    }
    EmptyClipboard();

    const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory == nullptr) {
        CloseClipboard();
        return false;
    }
    void* target = GlobalLock(memory);
    if (target == nullptr) {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }
    std::memcpy(target, wide.c_str(), bytes);
    GlobalUnlock(memory);

    if (SetClipboardData(CF_UNICODETEXT, memory) == nullptr) {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

std::string clipboard::getText() {
    if (!OpenClipboard(nullptr)) {
        return {};
    }

    std::string result;
    if (HANDLE handle = GetClipboardData(CF_UNICODETEXT)) {
        const auto* wide = static_cast<const wchar_t*>(GlobalLock(handle));
        if (wide != nullptr) {
            result = fromWide(wide, static_cast<int>(std::wcslen(wide)));
            GlobalUnlock(handle);
        }
    } else if (HANDLE handle = GetClipboardData(CF_TEXT)) {
        const auto* text = static_cast<const char*>(GlobalLock(handle));
        if (text != nullptr) {
            result = fromAnsi(text, static_cast<int>(std::strlen(text)));
            GlobalUnlock(handle);
        }
    }

    CloseClipboard();
    return result;
}
