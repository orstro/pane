#pragma once

#include <cstdint>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace pawnio {

bool isElevated();
HANDLE openDevice();
void closeDevice(HANDLE device);
bool loadModule(HANDLE device, const std::wstring& path);
bool readMsr(HANDLE device, std::uint32_t index, std::uint64_t& value);
std::wstring executableDirectory();
bool installDriver(const std::wstring& installer);
bool ensureDriver(HANDLE& device, const std::wstring& directory);

}  // namespace pawnio
