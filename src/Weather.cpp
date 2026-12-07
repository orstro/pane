#include "Weather.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <winhttp.h>

#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <string>

struct Weather::State {
    mutable std::mutex mutex;
    std::string status = "WX --";
    std::atomic<bool> stop{false};
    std::mutex waitMutex;
    std::condition_variable cv;
};

namespace {

std::string httpGet(const std::wstring& host, const std::wstring& path) {
    HINTERNET session =
        WinHttpOpen(L"pane/1.5", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (session == nullptr) {
        return {};
    }
    WinHttpSetTimeouts(session, 3000, 3000, 3000, 6000);

    std::string output;
    HINTERNET connection =
        WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (connection == nullptr) {
        WinHttpCloseHandle(session);
        return {};
    }

    HINTERNET request =
        WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                           WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (request == nullptr) {
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        return {};
    }

    const BOOL sent = WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                         WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (sent && WinHttpReceiveResponse(request, nullptr)) {
        DWORD available = 0;
        while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
            std::string chunk(available, '\0');
            DWORD read = 0;
            if (!WinHttpReadData(request, chunk.data(), available, &read) || read == 0) {
                break;
            }
            output.append(chunk.data(), read);
            if (output.size() > 65536) {
                break;
            }
        }
    }

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return output;
}

bool jsonNumber(const std::string& text, const char* key, double& value) {
    const std::size_t found = text.find(key);
    if (found == std::string::npos) {
        return false;
    }
    std::size_t pos = found + std::strlen(key);
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) {
        ++pos;
    }
    if (pos >= text.size() || text[pos] == '"') {
        return false;
    }
    char* end = nullptr;
    const double parsed = std::strtod(text.c_str() + pos, &end);
    if (end == text.c_str() + pos) {
        return false;
    }
    value = parsed;
    return true;
}

bool locate(double& latitude, double& longitude) {
    struct Endpoint {
        const wchar_t* host;
        const wchar_t* path;
    } endpoints[] = {
        {L"ipwho.is", L"/"},
        {L"ipapi.co", L"/json/"},
    };

    for (const Endpoint& endpoint : endpoints) {
        const std::string json = httpGet(endpoint.host, endpoint.path);
        if (json.empty() || json.find("\"success\":false") != std::string::npos) {
            continue;
        }
        double lat = 0.0;
        double lon = 0.0;
        if (jsonNumber(json, "\"latitude\":", lat) &&
            jsonNumber(json, "\"longitude\":", lon)) {
            latitude = lat;
            longitude = lon;
            return true;
        }
    }
    return false;
}

bool fetchWeather(double latitude, double longitude, double& celsius, int& code) {
    wchar_t path[512] = {};
    std::swprintf(path, sizeof(path) / sizeof(path[0]),
                  L"/v1/forecast?latitude=%.4f&longitude=%.4f"
                  L"&current=temperature_2m,weather_code&temperature_unit=celsius",
                  latitude, longitude);
    const std::string json = httpGet(L"api.open-meteo.com", path);
    const std::size_t current = json.find("\"current\":");
    if (current == std::string::npos) {
        return false;
    }
    const std::string section = json.substr(current);
    double temperature = 0.0;
    double weatherCode = 0.0;
    if (!jsonNumber(section, "\"temperature_2m\":", temperature) ||
        !jsonNumber(section, "\"weather_code\":", weatherCode)) {
        return false;
    }
    celsius = temperature;
    code = static_cast<int>(weatherCode);
    return true;
}

const char* condition(int code) {
    if (code == 0) {
        return "CLEAR";
    }
    if (code >= 1 && code <= 3) {
        return "CLOUD";
    }
    if (code == 45 || code == 48) {
        return "FOG";
    }
    if (code >= 51 && code <= 57) {
        return "DRIZ";
    }
    if (code >= 61 && code <= 67) {
        return "RAIN";
    }
    if (code >= 71 && code <= 77) {
        return "SNOW";
    }
    if (code >= 80 && code <= 82) {
        return "SHWR";
    }
    if (code >= 85 && code <= 86) {
        return "SNOW";
    }
    if (code >= 95) {
        return "TSTM";
    }
    return "";
}

std::string formatWeather(double celsius, int code) {
    char buffer[32];
    const char* label = condition(code);
    if (*label == '\0') {
        std::snprintf(buffer, sizeof(buffer), "WX %dC", static_cast<int>(std::lround(celsius)));
    } else {
        std::snprintf(buffer, sizeof(buffer), "WX %dC %s", static_cast<int>(std::lround(celsius)),
                      label);
    }
    return buffer;
}

}  // namespace

Weather::Weather() : state_(std::make_shared<State>()) {
    std::shared_ptr<State> state = state_;
    thread_ = std::thread([state] { worker(state); });
}

Weather::~Weather() {
    {
        std::lock_guard<std::mutex> lock(state_->waitMutex);
        state_->stop.store(true);
    }
    state_->cv.notify_all();
    if (thread_.joinable()) {
        thread_.detach();
    }
}

std::string Weather::status() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->status;
}

void Weather::worker(std::shared_ptr<State> state) {
    double latitude = 0.0;
    double longitude = 0.0;
    bool located = false;

    for (;;) {
        bool refreshed = false;
        if (!located) {
            located = locate(latitude, longitude);
        }
        if (located) {
            double celsius = 0.0;
            int code = 0;
            if (fetchWeather(latitude, longitude, celsius, code)) {
                const std::string value = formatWeather(celsius, code);
                std::lock_guard<std::mutex> lock(state->mutex);
                state->status = value;
                refreshed = true;
            }
        }

        const auto delay =
            refreshed ? std::chrono::minutes(10) : std::chrono::minutes(2);
        std::unique_lock<std::mutex> lock(state->waitMutex);
        if (state->cv.wait_for(lock, delay, [&state] { return state->stop.load(); })) {
            break;
        }
    }
}
