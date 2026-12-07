#include "SystemTemps.hpp"

#include "TempHelper.hpp"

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
#include <cstdio>
#include <cstring>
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

std::string formatCelsius(double celsius) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%.1f", celsius);
    return buffer;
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

bool looksLikeCpu(const char* name) {
    if (name == nullptr) {
        return false;
    }
    std::string lower(name);
    for (char& c : lower) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return lower.find("cpu") != std::string::npos ||
           lower.find("proc") != std::string::npos;
}

// Fast CPU sampler backed by the PDH counter API (no child processes).
// Prefers the tenths-of-Kelvin "High Precision Temperature" counter, picks a
// CPU-named thermal zone when the firmware exposes one, otherwise the hottest
// plausible zone. Some ACPI zones are dummies (absolute zero or fixed values),
// which the plausibility filter and "hottest" fallback discard.
class CpuSampler {
public:
    CpuSampler() {
        if (PdhOpenQueryA(nullptr, 0, &query_) != ERROR_SUCCESS) {
            query_ = nullptr;
            return;
        }
        if (PdhAddEnglishCounterA(query_,
                                  "\\Thermal Zone Information(*)\\High Precision Temperature", 0,
                                  &counter_) == ERROR_SUCCESS) {
            tenthsKelvin_ = true;
        } else if (PdhAddEnglishCounterA(query_,
                                         "\\Thermal Zone Information(*)\\Temperature", 0,
                                         &counter_) == ERROR_SUCCESS) {
            tenthsKelvin_ = false;
        } else {
            PdhCloseQuery(query_);
            query_ = nullptr;
        }
        if (query_ != nullptr) {
            PdhCollectQueryData(query_);  // prime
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

    bool read(double& celsius) {
        if (pawnClient_.read(celsius)) {
            return true;
        }
        if (query_ == nullptr) {
            return false;
        }
        if (PdhCollectQueryData(query_) != ERROR_SUCCESS) {
            return false;
        }

        DWORD size = 0;
        DWORD count = 0;
        PDH_STATUS status = PdhGetFormattedCounterArrayA(counter_, PDH_FMT_DOUBLE, &size, &count,
                                                         nullptr);
        if (static_cast<DWORD>(status) != PDH_MORE_DATA || size == 0) {
            return false;
        }
        buffer_.resize(size);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_A*>(buffer_.data());
        status = PdhGetFormattedCounterArrayA(counter_, PDH_FMT_DOUBLE, &size, &count, items);
        if (status != ERROR_SUCCESS || count == 0) {
            return false;
        }

        bool found = false;
        bool cpuFound = false;
        double hottest = 0.0;
        double cpuTemp = 0.0;
        for (DWORD i = 0; i < count; ++i) {
            if (items[i].FmtValue.CStatus != ERROR_SUCCESS) {
                continue;
            }
            const double value = items[i].FmtValue.doubleValue;
            const double kelvin = tenthsKelvin_ ? value / 10.0 : value;
            const double zoneCelsius = kelvin - 273.15;
            if (zoneCelsius < -40.0 || zoneCelsius > 150.0) {
                continue;  // sentinel / unpopulated zone
            }
            found = true;
            if (zoneCelsius > hottest) {
                hottest = zoneCelsius;
            }
            if (looksLikeCpu(items[i].szName)) {
                if (!cpuFound || zoneCelsius > cpuTemp) {
                    cpuTemp = zoneCelsius;
                    cpuFound = true;
                }
            }
        }

        if (cpuFound) {
            celsius = cpuTemp;
            return true;
        }
        if (found) {
            celsius = hottest;
            return true;
        }
        return false;
    }

private:
    temphelper::Client pawnClient_;
    PDH_HQUERY query_ = nullptr;
    PDH_HCOUNTER counter_ = nullptr;
    bool tenthsKelvin_ = true;
    std::vector<unsigned char> buffer_;
};

// Slow CPU fallback used only if the PDH thermal counter is unavailable.
std::string queryCpuFallback() {
    const std::string command =
        "powershell.exe -NoProfile -NonInteractive -Command "
        "\"try{$c=Get-Counter -Counter '\\Thermal Zone Information(*)\\High Precision "
        "Temperature' -ErrorAction Stop;"
        "$v=@($c.CounterSamples|Where-Object{$_.CookedValue -gt 2300 -and "
        "$_.CookedValue -lt 4300}|Select-Object -ExpandProperty CookedValue);"
        "if($v){[math]::Round((($v|Measure-Object -Maximum).Maximum/10)-273.15,0)}}catch{};"
        "if(-not $v){$t=(Get-CimInstance -Namespace 'root/wmi' -ClassName "
        "MSAcpi_ThermalZoneTemperature -ErrorAction SilentlyContinue|"
        "Select-Object -ExpandProperty CurrentTemperature);"
        "if($t){[math]::Round((($t|Measure-Object -Maximum).Maximum/10)-273.15,0)}}\"";
    return parseTemperature(runHidden(command));
}

template <typename Fn>
Fn loadSymbol(HMODULE module, const char* name) {
    FARPROC proc = GetProcAddress(module, name);
    Fn fn = nullptr;
    static_assert(sizeof(fn) == sizeof(proc), "function pointer size mismatch");
    std::memcpy(&fn, &proc, sizeof(fn));
    return fn;
}

struct nvmlDevice_st;
using nvmlDevice_t = nvmlDevice_st*;

// Reads the GPU temperature through NVIDIA's NVML DLL when present, so the
// per-second refresh does not spawn a process.
class GpuSampler {
public:
    GpuSampler() {
        module_ = LoadLibraryA("nvml.dll");
        if (module_ == nullptr) {
            char systemDir[MAX_PATH] = {};
            if (GetSystemDirectoryA(systemDir, MAX_PATH) > 0) {
                module_ = LoadLibraryA((std::string(systemDir) + "\\nvml.dll").c_str());
            }
        }
        if (module_ == nullptr) {
            return;
        }

        init_ = loadSymbol<InitFn>(module_, "nvmlInit_v2");
        if (init_ == nullptr) {
            init_ = loadSymbol<InitFn>(module_, "nvmlInit");
        }
        shutdown_ = loadSymbol<ShutdownFn>(module_, "nvmlShutdown");
        count_ = loadSymbol<CountFn>(module_, "nvmlDeviceGetCount_v2");
        if (count_ == nullptr) {
            count_ = loadSymbol<CountFn>(module_, "nvmlDeviceGetCount");
        }
        handle_ = loadSymbol<HandleFn>(module_, "nvmlDeviceGetHandleByIndex_v2");
        if (handle_ == nullptr) {
            handle_ = loadSymbol<HandleFn>(module_, "nvmlDeviceGetHandleByIndex");
        }
        temperature_ = loadSymbol<TemperatureFn>(module_, "nvmlDeviceGetTemperature");

        if (init_ == nullptr || count_ == nullptr || handle_ == nullptr ||
            temperature_ == nullptr || init_() != 0) {
            release();
            return;
        }
        initialized_ = true;
    }

    ~GpuSampler() { release(); }

    GpuSampler(const GpuSampler&) = delete;
    GpuSampler& operator=(const GpuSampler&) = delete;

    bool valid() const { return initialized_; }

    bool read(unsigned int& celsius) {
        if (!initialized_) {
            return false;
        }
        unsigned int deviceCount = 0;
        if (count_(&deviceCount) != 0 || deviceCount == 0) {
            return false;
        }
        bool found = false;
        unsigned int hottest = 0;
        for (unsigned int i = 0; i < deviceCount; ++i) {
            nvmlDevice_t device = nullptr;
            if (handle_(i, &device) != 0 || device == nullptr) {
                continue;
            }
            unsigned int value = 0;
            // 0 == NVML_TEMPERATURE_GPU
            if (temperature_(device, 0, &value) != 0) {
                continue;
            }
            if (value < 150 && (!found || value > hottest)) {
                hottest = value;
                found = true;
            }
        }
        if (found) {
            celsius = hottest;
        }
        return found;
    }

private:
    using InitFn = int (*)();
    using ShutdownFn = int (*)();
    using CountFn = int (*)(unsigned int*);
    using HandleFn = int (*)(unsigned int, nvmlDevice_t*);
    using TemperatureFn = int (*)(nvmlDevice_t, int, unsigned int*);

    void release() {
        if (initialized_ && shutdown_ != nullptr) {
            shutdown_();
        }
        initialized_ = false;
        if (module_ != nullptr) {
            FreeLibrary(module_);
            module_ = nullptr;
        }
    }

    HMODULE module_ = nullptr;
    InitFn init_ = nullptr;
    ShutdownFn shutdown_ = nullptr;
    CountFn count_ = nullptr;
    HandleFn handle_ = nullptr;
    TemperatureFn temperature_ = nullptr;
    bool initialized_ = false;
};

std::string queryGpuFallback() {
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
    GpuSampler gpuSampler;
    std::string lastCpu;
    std::string lastGpu;
    unsigned long iteration = 0;

    for (;;) {
        double cpuCelsius = 0.0;
        if (cpuSampler.read(cpuCelsius)) {
            lastCpu = formatCelsius(cpuCelsius);
        } else if (!cpuSampler.valid() && (iteration % 10 == 0)) {
            const std::string fallback = queryCpuFallback();
            if (!fallback.empty()) {
                lastCpu = fallback;
            }
        }

        unsigned int gpuCelsius = 0;
        if (gpuSampler.read(gpuCelsius)) {
            lastGpu = formatCelsius(static_cast<double>(gpuCelsius));
        } else if (!gpuSampler.valid() && (iteration % 5 == 0)) {
            const std::string fallback = queryGpuFallback();
            if (!fallback.empty()) {
                lastGpu = fallback;
            }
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
