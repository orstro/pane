#pragma once

#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace temphelper {

struct SharedTemps {
    volatile LONG seq;
    volatile LONG state;
    volatile LONG cpuTenths;
};

enum : LONG {
    kStarting = 0,
    kReady = 1,
    kNoDriver = 2,
    kDenied = 3,
    kError = 4,
};

int run(int parentPid);

class Client {
public:
    Client();
    ~Client();

    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    bool valid() const { return direct_ || shared_ != nullptr; }
    bool read(double& celsius);

private:
    bool readDirect(double& celsius) const;
    bool readShared(double& celsius);
    bool startDirect();
    void startHelper();

    HANDLE device_ = INVALID_HANDLE_VALUE;
    HANDLE mapping_ = nullptr;
    HANDLE helperProcess_ = nullptr;
    SharedTemps* shared_ = nullptr;
    bool direct_ = false;
    std::wstring directory_;
};

}  // namespace temphelper
