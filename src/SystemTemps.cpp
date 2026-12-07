#include "SystemTemps.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <pdh.h>
#include <pdhmsg.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cctype>
#include <mutex>
#include <string>
#include <vector>

struct SystemTemps::State {
    mutable std::mutex mutex;
    std::string status = "CPU --C  GPU --C";
    std::atomic<bool> stop{false};
    std::mutex waitMutex;
    std::condition_variable cv;
};

namespace {

std::string trim(const std::string& text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return text.substr(begin, end - begin);
}

// Returns the first line that is a plain integer (e.g. "61"), ignoring any
// diagnostic lines a tool may print.
std::string parseTemperature(const std::string& text) {
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t end = text.find_first_of("\r\n", pos);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string line = trim(text.substr(pos, end - pos));
        pos = end + 1;

        std::size_t i = 0;
        if (i < line.size() && line[i] == '-') {
            ++i;
        }
        const std::size_t digitsStart = i;
        while (i < line.size() && std::isdigit(static_cast<unsigned char>(line[i]))) {
            ++i;
        }
        if (i > digitsStart && i == line.size() && line.size() <= 4) {
            return line;
        }
    }
    return {};
}

std::string runHidden(const std::string& command) {
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    attributes.bInheritHandle = TRUE;

    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &attributes, 0)) {
        return {};
    }
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    HANDLE nullInput =
        CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &attributes,
                    OPEN_EXISTING, 0, nullptr);

    STARTUPINFOA startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = writePipe;
    startup.hStdError = writePipe;
    startup.hStdInput =
        (nullInput != INVALID_HANDLE_VALUE) ? nullInput : GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION process{};
    std::string mutableCommand = command;
    mutableCommand.push_back('\0');
    const BOOL started =
        CreateProcessA(nullptr, mutableCommand.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                       nullptr, nullptr, &startup, &process);
    CloseHandle(writePipe);
    if (nullInput != INVALID_HANDLE_VALUE) {
        CloseHandle(nullInput);
    }
    if (!started) {
        CloseHandle(readPipe);
        return {};
    }

    const DWORD wait = WaitForSingleObject(process.hProcess, 6000);
    if (wait == WAIT_TIMEOUT) {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 1000);
    }

    std::string output;
    char buffer[256];
    DWORD read = 0;
    while (ReadFile(readPipe, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
        output.append(buffer, read);
    }

    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CloseHandle(readPipe);
    return output;
}

// Fast CPU sampler backed by the PDH counter API (no child processes). It
// reports the hottest valid thermal zone, since some zones are dummies.
class CpuSampler {
public:
    CpuSampler() {
        if (PdhOpenQueryA(nullptr, 0, &query_) != ERROR_SUCCESS) {
            query_ = nullptr;
            return;
        }
        if (PdhAddEnglishCounterA(query_, "\\Thermal Zone Information(*)\\Temperature", 0,
                                  &counter_) != ERROR_SUCCESS) {
            PdhCloseQuery(query_);
            query_ = nullptr;
        }
    }

    ~CpuSampler() {
        if (query_ != nullptr) {
            PdhCloseQuery(query_);
        }
    }

    CpuSampler(const CpuSampler&) = delete;
    CpuSampler& operator=(const CpuSampler&) = delete;

    bool valid() const { return query_ != nullptr; }

    std::string read() {
        if (query_ == nullptr) {
            return {};
        }
        if (PdhCollectQueryData(query_) != ERROR_SUCCESS) {
            return {};
        }

        DWORD size = 0;
        DWORD count = 0;
        PDH_STATUS status = PdhGetFormattedCounterArrayA(counter_, PDH_FMT_DOUBLE, &size, &count,
                                                         nullptr);
        if (static_cast<DWORD>(status) != PDH_MORE_DATA || size == 0) {
            return {};
        }
        buffer_.resize(size);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_A*>(buffer_.data());
        status = PdhGetFormattedCounterArrayA(counter_, PDH_FMT_DOUBLE, &size, &count, items);
        if (status != ERROR_SUCCESS || count == 0) {
            return {};
        }

        double hottest = 0.0;
        for (DWORD i = 0; i < count; ++i) {
            if (items[i].FmtValue.CStatus != ERROR_SUCCESS) {
                continue;
            }
            const double value = items[i].FmtValue.doubleValue;
            if (value > 250.0 && value < 400.0 && value > hottest) {
                hottest = value;
            }
        }
        if (hottest <= 0.0) {
            return {};
        }
        return std::to_string(static_cast<int>(std::lround(hottest - 273.15)));
    }

private:
    PDH_HQUERY query_ = nullptr;
    PDH_HCOUNTER counter_ = nullptr;
    std::vector<unsigned char> buffer_;
};

// Slow fallback used only if the PDH counter is unavailable.
std::string queryCpuFallback() {
    const std::string command =
        "powershell.exe -NoProfile -NonInteractive -Command "
        "\"$t=(Get-CimInstance -Namespace 'root/wmi' -ClassName "
        "MSAcpi_ThermalZoneTemperature -ErrorAction SilentlyContinue|"
        "Select-Object -ExpandProperty CurrentTemperature);"
        "if($t){[math]::Round((($t|Measure-Object -Maximum).Maximum/10)-273.15)}\"";
    return parseTemperature(runHidden(command));
}

std::string queryGpu() {
    std::string commands[3];

    char systemDir[MAX_PATH] = {};
    const UINT systemLen = GetSystemDirectoryA(systemDir, MAX_PATH);
    if (systemLen > 0 && systemLen < MAX_PATH) {
        commands[0] = "\"" + std::string(systemDir) +
                      "\\nvidia-smi.exe\" --query-gpu=temperature.gpu "
                      "--format=csv,noheader,nounits";
    }

    char programFiles[MAX_PATH] = {};
    const DWORD programLen =
        GetEnvironmentVariableA("ProgramFiles", programFiles, MAX_PATH);
    if (programLen > 0 && programLen < MAX_PATH) {
        commands[1] = "\"" + std::string(programFiles) +
                      "\\NVIDIA Corporation\\NVSMI\\nvidia-smi.exe\" "
                      "--query-gpu=temperature.gpu --format=csv,noheader,nounits";
    }

    commands[2] =
        "nvidia-smi.exe --query-gpu=temperature.gpu --format=csv,noheader,nounits";

    for (const std::string& command : commands) {
        if (command.empty()) {
            continue;
        }
        const std::string value = parseTemperature(runHidden(command));
        if (!value.empty()) {
            return value;
        }
    }
    return {};
}

}  // namespace

SystemTemps::SystemTemps() : state_(std::make_shared<State>()) {
    std::shared_ptr<State> state = state_;
    thread_ = std::thread([state] { worker(state); });
}

SystemTemps::~SystemTemps() {
    {
        std::lock_guard<std::mutex> lock(state_->waitMutex);
        state_->stop.store(true);
    }
    state_->cv.notify_all();
    if (thread_.joinable()) {
        // Detach rather than join so quitting is never blocked by a slow
        // probe. The shared state keeps the worker safe.
        thread_.detach();
    }
}

std::string SystemTemps::status() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->status;
}

void SystemTemps::worker(std::shared_ptr<State> state) {
    CpuSampler cpuSampler;
    std::string lastCpu;
    std::string lastGpu;
    unsigned long iteration = 0;

    for (;;) {
        std::string cpu = cpuSampler.read();
        if (cpu.empty() && !cpuSampler.valid() && (iteration % 10 == 0)) {
            cpu = queryCpuFallback();
        }
        if (!cpu.empty()) {
            lastCpu = cpu;
        }

        const std::string gpu = queryGpu();
        if (!gpu.empty()) {
            lastGpu = gpu;
        }

        const std::string result =
            "CPU " + (lastCpu.empty() ? std::string("--") : lastCpu) + "C  GPU " +
            (lastGpu.empty() ? std::string("--") : lastGpu) + "C";
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->status = result;
        }

        ++iteration;
        std::unique_lock<std::mutex> lock(state->waitMutex);
        if (state->cv.wait_for(lock, std::chrono::milliseconds(1000),
                               [&state] { return state->stop.load(); })) {
            break;
        }
    }
}
