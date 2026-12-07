// PawnIO user-mode client.
// Device path and IOCTL values come from the PawnIO public interface
// (Copyright (C) namazso, GPL-2.0; used here as interface facts under the
// driver's independent-module exception). This client is released as Unlicense,
// adapted from a1ive/nwinfo (Unlicense).

#include "PawnIO.hpp"

#include <shellapi.h>
#include <winioctl.h>

#include <cstdio>
#include <vector>

namespace {

constexpr ULONG kDeviceType = 41394;
constexpr wchar_t kDevicePath[] = L"\\\\?\\GLOBALROOT\\Device\\PawnIO";
constexpr wchar_t kDosDevicePath[] = L"\\\\.\\PawnIO";

constexpr DWORD kIoctlLoadBinary =
    CTL_CODE(kDeviceType, 0x821, METHOD_BUFFERED, FILE_ANY_ACCESS);
constexpr DWORD kIoctlExecuteFn =
    CTL_CODE(kDeviceType, 0x841, METHOD_BUFFERED, FILE_ANY_ACCESS);

constexpr std::size_t kFnNameLen = 32;

#pragma pack(push, 1)
struct ExecInput {
    char fn[kFnNameLen];
    std::uint64_t params[1];
};
#pragma pack(pop)

HANDLE openPath(const wchar_t* path) {
    return CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
}

}  // namespace

namespace pawnio {

bool isElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const BOOL ok =
        GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
}

HANDLE openDevice() {
    HANDLE device = openPath(kDevicePath);
    if (device == INVALID_HANDLE_VALUE) {
        device = openPath(kDosDevicePath);
    }
    return device;
}

void closeDevice(HANDLE device) {
    if (device != INVALID_HANDLE_VALUE && device != nullptr) {
        CloseHandle(device);
    }
}

bool loadModule(HANDLE device, const std::wstring& path) {
    if (device == INVALID_HANDLE_VALUE || device == nullptr) {
        return false;
    }
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    const DWORD size = GetFileSize(file, nullptr);
    if (size == INVALID_FILE_SIZE || size == 0) {
        CloseHandle(file);
        return false;
    }
    std::vector<unsigned char> blob(size);
    DWORD read = 0;
    const BOOL ok = ReadFile(file, blob.data(), size, &read, nullptr) && read == size;
    CloseHandle(file);
    if (!ok) {
        return false;
    }
    DWORD returned = 0;
    return DeviceIoControl(device, kIoctlLoadBinary, blob.data(), size, nullptr, 0, &returned,
                           nullptr) != FALSE;
}

bool readMsr(HANDLE device, std::uint32_t index, std::uint64_t& value) {
    if (device == INVALID_HANDLE_VALUE || device == nullptr) {
        return false;
    }
    ExecInput input{};
    std::snprintf(input.fn, sizeof(input.fn), "ioctl_read_msr");
    input.params[0] = index;

    std::uint64_t output = 0;
    DWORD returned = 0;
    if (!DeviceIoControl(device, kIoctlExecuteFn, &input, sizeof(input), &output, sizeof(output),
                         &returned, nullptr)) {
        return false;
    }
    if (returned < sizeof(output)) {
        return false;
    }
    value = output;
    return true;
}

std::wstring executableDirectory() {
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
                                                static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return L".";
        }
        if (length < buffer.size()) {
            std::wstring path(buffer.data(), length);
            const std::size_t slash = path.find_last_of(L"\\/");
            if (slash != std::wstring::npos) {
                path.resize(slash);
            }
            return path;
        }
        buffer.resize(buffer.size() * 2);
    }
}

bool installDriver(const std::wstring& installer) {
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"open";
    info.lpFile = installer.c_str();
    info.lpParameters = L"-install -silent";
    info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&info)) {
        return false;
    }
    if (info.hProcess == nullptr) {
        return true;
    }
    WaitForSingleObject(info.hProcess, 120000);
    CloseHandle(info.hProcess);
    return true;
}

bool ensureDriver(HANDLE& device, const std::wstring& directory) {
    device = openDevice();
    if (device != INVALID_HANDLE_VALUE) {
        return true;
    }
    const std::wstring installer = directory + L"\\PawnIOSetup.exe";
    if (!installDriver(installer)) {
        return false;
    }
    for (int attempt = 0; attempt < 40; ++attempt) {
        device = openDevice();
        if (device != INVALID_HANDLE_VALUE) {
            return true;
        }
        Sleep(250);
    }
    return false;
}

}  // namespace pawnio
