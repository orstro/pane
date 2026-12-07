// Reads Intel CPU temperature through PawnIO and an elevated helper process.
// MSR math adapted from a1ive/nwinfo (Unlicense), Intel SDM vol. 3.
// PawnIO itself is GPL-2.0 (c) namazso; IntelMSR.bin is LGPL-2.1-or-later.

#include "TempHelper.hpp"

#include "PawnIO.hpp"

#include <shellapi.h>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

constexpr std::uint32_t kMsrTemperatureTarget = 0x1A2;
constexpr std::uint32_t kMsrPackageThermStatus = 0x1B1;
constexpr std::uint32_t kMsrThermStatus = 0x19C;

bool readCpuCelsius(HANDLE device, double& celsius) {
    std::uint64_t target = 0;
    int tjMax = 100;
    if (pawnio::readMsr(device, kMsrTemperatureTarget, target)) {
        const int value = static_cast<int>((target >> 16) & 0xFF);
        if (value > 0 && value <= 125) {
            tjMax = value;
        }
    }

    std::uint64_t status = 0;
    if (pawnio::readMsr(device, kMsrPackageThermStatus, status) &&
        (status & (1ULL << 31)) != 0) {
        const int delta = static_cast<int>((status >> 16) & 0x7F);
        const int value = tjMax - delta;
        if (value >= 0 && value <= 125) {
            celsius = static_cast<double>(value);
            return true;
        }
    }

    if (pawnio::readMsr(device, kMsrThermStatus, status) &&
        (status & (1ULL << 31)) != 0) {
        const int delta = static_cast<int>((status >> 16) & 0x7F);
        const int value = tjMax - delta;
        if (value >= 0 && value <= 125) {
            celsius = static_cast<double>(value);
            return true;
        }
    }
    return false;
}

HANDLE openMappingView(int parentPid, HANDLE& mapping, temphelper::SharedTemps*& shared) {
    const std::wstring name = L"Local\\pane_temps_" + std::to_wstring(parentPid);
    mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str());
    if (mapping == nullptr) {
        return nullptr;
    }
    shared = static_cast<temphelper::SharedTemps*>(
        MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(temphelper::SharedTemps)));
    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(parentPid));
    return parent;
}

void publish(temphelper::SharedTemps* shared, LONG state, LONG tenths) {
    if (shared == nullptr) {
        return;
    }
    InterlockedIncrement(&shared->seq);
    shared->state = state;
    shared->cpuTenths = tenths;
    InterlockedIncrement(&shared->seq);
}

}  // namespace

namespace temphelper {

Client::Client() {
    directory_ = pawnio::executableDirectory();
    if (!startDirect() && !pawnio::isElevated()) {
        startHelper();
    }
}

Client::~Client() {
    pawnio::closeDevice(device_);
    if (shared_ != nullptr) {
        UnmapViewOfFile(shared_);
    }
    if (mapping_ != nullptr) {
        CloseHandle(mapping_);
    }
    if (helperProcess_ != nullptr) {
        CloseHandle(helperProcess_);
    }
}

bool Client::startDirect() {
    HANDLE device = pawnio::openDevice();
    if (device == INVALID_HANDLE_VALUE) {
        if (!pawnio::isElevated()) {
            return false;
        }
        if (!pawnio::ensureDriver(device, directory_)) {
            return false;
        }
    }
    if (!pawnio::loadModule(device, directory_ + L"\\IntelMSR.bin")) {
        pawnio::closeDevice(device);
        return false;
    }
    device_ = device;
    direct_ = true;
    return true;
}

void Client::startHelper() {
    const std::wstring name = L"Local\\pane_temps_" + std::to_wstring(GetCurrentProcessId());
    mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                  sizeof(SharedTemps), name.c_str());
    if (mapping_ == nullptr) {
        return;
    }
    shared_ = static_cast<SharedTemps*>(
        MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedTemps)));
    if (shared_ == nullptr) {
        return;
    }
    shared_->seq = 0;
    shared_->state = kStarting;
    shared_->cpuTenths = 0;

    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const DWORD length =
            GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return;
        }
        if (length < buffer.size()) {
            buffer.resize(length + 1);
            break;
        }
        buffer.resize(buffer.size() * 2);
    }

    const std::wstring parameters =
        L"--temps-helper " + std::to_wstring(GetCurrentProcessId());
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = L"runas";
    info.lpFile = buffer.data();
    info.lpParameters = parameters.c_str();
    info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&info)) {
        return;
    }
    helperProcess_ = info.hProcess;
}

bool Client::readShared(double& celsius) {
    if (shared_ == nullptr) {
        return false;
    }
    if (helperProcess_ != nullptr &&
        WaitForSingleObject(helperProcess_, 0) == WAIT_OBJECT_0) {
        return false;
    }
    const LONG before = shared_->seq;
    if ((before & 1) != 0) {
        return false;
    }
    const LONG state = shared_->state;
    const LONG tenths = shared_->cpuTenths;
    MemoryBarrier();
    if (shared_->seq != before) {
        return false;
    }
    if (state != kReady || tenths <= 0) {
        return false;
    }
    celsius = static_cast<double>(tenths) / 10.0;
    return true;
}

bool Client::read(double& celsius) {
    if (direct_) {
        return readCpuCelsius(device_, celsius);
    }
    return readShared(celsius);
}

int run(int parentPid) {
    HANDLE mapping = nullptr;
    SharedTemps* shared = nullptr;
    HANDLE parent = openMappingView(parentPid, mapping, shared);
    if (parent == nullptr) {
        if (shared != nullptr) {
            UnmapViewOfFile(shared);
        }
        if (mapping != nullptr) {
            CloseHandle(mapping);
        }
        return 1;
    }

    if (!pawnio::isElevated()) {
        publish(shared, kDenied, 0);
        CloseHandle(parent);
        if (shared != nullptr) {
            UnmapViewOfFile(shared);
        }
        CloseHandle(mapping);
        return 1;
    }

    const std::wstring directory = pawnio::executableDirectory();
    HANDLE device = INVALID_HANDLE_VALUE;
    if (!pawnio::ensureDriver(device, directory)) {
        publish(shared, kNoDriver, 0);
        CloseHandle(parent);
        if (shared != nullptr) {
            UnmapViewOfFile(shared);
        }
        CloseHandle(mapping);
        return 1;
    }
    if (!pawnio::loadModule(device, directory + L"\\IntelMSR.bin")) {
        publish(shared, kError, 0);
        pawnio::closeDevice(device);
        CloseHandle(parent);
        if (shared != nullptr) {
            UnmapViewOfFile(shared);
        }
        CloseHandle(mapping);
        return 1;
    }

    SetThreadAffinityMask(GetCurrentThread(), 1);

    for (;;) {
        double celsius = 0.0;
        if (readCpuCelsius(device, celsius)) {
            publish(shared, kReady, static_cast<LONG>(std::llround(celsius * 10.0)));
        } else {
            publish(shared, kError, 0);
        }
        if (WaitForSingleObject(parent, 500) == WAIT_OBJECT_0) {
            break;
        }
    }

    pawnio::closeDevice(device);
    CloseHandle(parent);
    if (shared != nullptr) {
        UnmapViewOfFile(shared);
    }
    CloseHandle(mapping);
    return 0;
}

}  // namespace temphelper
