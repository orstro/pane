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
#include <vector>

struct Weather::State {
    mutable std::mutex mutex;
    std::string status = "WX --";
    Snapshot snapshot;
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

std::size_t valuePosition(const std::string& text, const char* key) {
    const std::size_t found = text.find(key);
    if (found == std::string::npos) {
        return std::string::npos;
    }
    std::size_t pos = found + std::strlen(key);
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) {
        ++pos;
    }
    return pos;
}

bool jsonNumber(const std::string& text, const char* key, double& value) {
    std::size_t pos = valuePosition(text, key);
    if (pos == std::string::npos || pos >= text.size() || text[pos] == '"') {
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

bool jsonString(const std::string& text, const char* key, std::string& value) {
    std::size_t pos = valuePosition(text, key);
    if (pos == std::string::npos || pos >= text.size() || text[pos] != '"') {
        return false;
    }
    ++pos;
    std::string parsed;
    while (pos < text.size()) {
        const char c = text[pos++];
        if (c == '"') {
            value = std::move(parsed);
            return true;
        }
        if (c == '\\' && pos < text.size()) {
            parsed.push_back(text[pos++]);
        } else {
            parsed.push_back(c);
        }
    }
    return false;
}

std::vector<std::string> jsonArray(const std::string& text, const char* key) {
    std::vector<std::string> values;
    const std::size_t pos = valuePosition(text, key);
    if (pos == std::string::npos || pos >= text.size() || text[pos] != '[') {
        return values;
    }

    std::size_t end = pos + 1;
    bool inString = false;
    int depth = 1;
    for (; end < text.size(); ++end) {
        const char c = text[end];
        if (inString) {
            if (c == '\\') {
                ++end;
            } else if (c == '"') {
                inString = false;
            }
            continue;
        }
        if (c == '"') {
            inString = true;
        } else if (c == '[') {
            ++depth;
        } else if (c == ']') {
            --depth;
            if (depth == 0) {
                break;
            }
        }
    }
    if (end >= text.size()) {
        return values;
    }

    std::size_t start = pos + 1;
    bool quoted = false;
    for (std::size_t i = start; i <= end; ++i) {
        const char c = (i == end) ? ',' : text[i];
        if (quoted) {
            if (c == '\\') {
                ++i;
            } else if (c == '"') {
                quoted = false;
            }
            continue;
        }
        if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            std::size_t first = start;
            std::size_t last = i;
            while (first < last && std::isspace(static_cast<unsigned char>(text[first]))) {
                ++first;
            }
            while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1]))) {
                --last;
            }
            if (first < last) {
                std::string token = text.substr(first, last - first);
                if (token.size() >= 2 && token.front() == '"' && token.back() == '"') {
                    token = token.substr(1, token.size() - 2);
                }
                values.push_back(std::move(token));
            }
            start = i + 1;
        }
    }
    return values;
}

std::string clockTime(const std::string& iso) {
    const std::size_t t = iso.find('T');
    if (t != std::string::npos && iso.size() >= t + 6) {
        return iso.substr(t + 1, 5);
    }
    return iso;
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

const char* conditionShort(int code) {
    if (code == 0) {
        return "CLR";
    }
    if (code >= 1 && code <= 3) {
        return "CLD";
    }
    if (code == 45 || code == 48) {
        return "FOG";
    }
    if (code >= 51 && code <= 57) {
        return "DRI";
    }
    if (code >= 61 && code <= 67) {
        return "RAN";
    }
    if (code >= 71 && code <= 77) {
        return "SNW";
    }
    if (code >= 80 && code <= 82) {
        return "SHR";
    }
    if (code >= 85 && code <= 86) {
        return "SNW";
    }
    if (code >= 95) {
        return "TST";
    }
    return "---";
}

std::string windDirection(double degrees) {
    static const char* directions[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    int index = static_cast<int>(std::lround(degrees / 45.0)) % 8;
    if (index < 0) {
        index += 8;
    }
    return directions[index];
}

std::string airQualityLabel(int aqi) {
    if (aqi <= 20) {
        return "Good";
    }
    if (aqi <= 40) {
        return "Fair";
    }
    if (aqi <= 60) {
        return "Moderate";
    }
    if (aqi <= 80) {
        return "Poor";
    }
    if (aqi <= 100) {
        return "Very poor";
    }
    return "Extremely poor";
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

bool locate(double& latitude, double& longitude, std::string& city, std::string& country) {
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
        if (!jsonNumber(json, "\"latitude\":", lat) ||
            !jsonNumber(json, "\"longitude\":", lon)) {
            continue;
        }
        latitude = lat;
        longitude = lon;
        city.clear();
        country.clear();
        jsonString(json, "\"city\":", city);
        if (!jsonString(json, "\"country_code\":", country)) {
            jsonString(json, "\"country\":", country);
        }
        return true;
    }
    return false;
}

bool fetchForecast(double latitude, double longitude, Weather::Snapshot& snapshot) {
    wchar_t path[1024] = {};
    std::swprintf(path, sizeof(path) / sizeof(path[0]),
                  L"/v1/forecast?latitude=%.4f&longitude=%.4f"
                  L"&current=temperature_2m,relative_humidity_2m,apparent_temperature,"
                  L"precipitation,weather_code,wind_speed_10m,wind_direction_10m,is_day"
                  L"&hourly=temperature_2m,precipitation_probability,weather_code"
                  L"&daily=sunrise,sunset&timezone=auto&forecast_days=2"
                  L"&temperature_unit=celsius",
                  latitude, longitude);
    const std::string json = httpGet(L"api.open-meteo.com", path);
    const std::size_t current = json.find("\"current\":");
    if (current == std::string::npos) {
        return false;
    }
    const std::string section = json.substr(current);
    double temperature = 0.0;
    double code = 0.0;
    if (!jsonNumber(section, "\"temperature_2m\":", temperature) ||
        !jsonNumber(section, "\"weather_code\":", code)) {
        return false;
    }
    snapshot.temperature = temperature;
    snapshot.code = static_cast<int>(code);
    snapshot.condition = condition(snapshot.code);
    jsonNumber(section, "\"apparent_temperature\":", snapshot.apparent);
    jsonNumber(section, "\"relative_humidity_2m\":", snapshot.humidity);
    jsonNumber(section, "\"precipitation\":", snapshot.precipitation);
    jsonNumber(section, "\"wind_speed_10m\":", snapshot.windSpeed);
    double windDegrees = 0.0;
    jsonNumber(section, "\"wind_direction_10m\":", windDegrees);
    snapshot.windDirection = windDirection(windDegrees);
    double isDay = 1.0;
    jsonNumber(section, "\"is_day\":", isDay);
    snapshot.isDay = isDay >= 1.0;

    const std::size_t hourly = json.find("\"hourly\":");
    if (hourly != std::string::npos) {
        const std::string hourlyJson = json.substr(hourly);
        const std::vector<std::string> times = jsonArray(hourlyJson, "\"time\":");
        const std::vector<std::string> temperatures =
            jsonArray(hourlyJson, "\"temperature_2m\":");
        const std::vector<std::string> precipitation =
            jsonArray(hourlyJson, "\"precipitation_probability\":");
        const std::vector<std::string> codes = jsonArray(hourlyJson, "\"weather_code\":");
        SYSTEMTIME now = {};
        GetLocalTime(&now);
        char prefix[20];
        std::snprintf(prefix, sizeof(prefix), "%04u-%02u-%02uT%02u", now.wYear, now.wMonth,
                      now.wDay, now.wHour);
        const std::size_t prefixLength = std::strlen(prefix);
        std::size_t first = times.size();
        for (std::size_t i = 0; i < times.size(); ++i) {
            if (times[i].size() >= prefixLength &&
                times[i].compare(0, prefixLength, prefix) >= 0) {
                first = i;
                break;
            }
        }
        if (first == times.size()) {
            first = 0;
        }
        for (std::size_t i = first; i < times.size() && snapshot.hourly.size() < 12; ++i) {
            Weather::Hour hour;
            hour.time = clockTime(times[i]);
            if (i < temperatures.size()) {
                hour.temperature = std::strtod(temperatures[i].c_str(), nullptr);
            }
            if (i < precipitation.size()) {
                hour.precipitation = std::strtod(precipitation[i].c_str(), nullptr);
            }
            if (i < codes.size()) {
                hour.code = static_cast<int>(std::strtod(codes[i].c_str(), nullptr));
            }
            hour.condition = conditionShort(hour.code);
            snapshot.hourly.push_back(std::move(hour));
        }
    }

    const std::size_t daily = json.find("\"daily\":");
    if (daily != std::string::npos) {
        const std::string dailyJson = json.substr(daily);
        const std::vector<std::string> sunrise = jsonArray(dailyJson, "\"sunrise\":");
        const std::vector<std::string> sunset = jsonArray(dailyJson, "\"sunset\":");
        if (!sunrise.empty()) {
            snapshot.sunrise = clockTime(sunrise.front());
        }
        if (!sunset.empty()) {
            snapshot.sunset = clockTime(sunset.front());
        }
    }
    return true;
}

void fetchAirQuality(double latitude, double longitude, Weather::Snapshot& snapshot) {
    wchar_t path[512] = {};
    std::swprintf(path, sizeof(path) / sizeof(path[0]),
                  L"/v1/air-quality?latitude=%.4f&longitude=%.4f"
                  L"&current=european_aqi,pm2_5",
                  latitude, longitude);
    const std::string json = httpGet(L"air-quality-api.open-meteo.com", path);
    const std::size_t current = json.find("\"current\":");
    if (current == std::string::npos) {
        return;
    }
    const std::string section = json.substr(current);
    double aqi = 0.0;
    double pm25 = 0.0;
    if (!jsonNumber(section, "\"european_aqi\":", aqi)) {
        return;
    }
    snapshot.airQuality = static_cast<int>(std::lround(aqi));
    snapshot.airLabel = airQualityLabel(snapshot.airQuality);
    if (jsonNumber(section, "\"pm2_5\":", pm25)) {
        snapshot.pm25 = pm25;
    }
    snapshot.airValid = true;
}

std::string updatedClock() {
    SYSTEMTIME now = {};
    GetLocalTime(&now);
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%02u:%02u", now.wHour, now.wMinute);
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

Weather::Snapshot Weather::snapshot() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->snapshot;
}

void Weather::worker(std::shared_ptr<State> state) {
    double latitude = 0.0;
    double longitude = 0.0;
    std::string city;
    std::string country;
    bool located = false;

    for (;;) {
        bool refreshed = false;
        if (!located) {
            located = locate(latitude, longitude, city, country);
        }
        if (located) {
            Snapshot next;
            if (fetchForecast(latitude, longitude, next)) {
                fetchAirQuality(latitude, longitude, next);
                next.city = city;
                next.country = country;
                next.updated = updatedClock();
                next.valid = true;
                const std::string value = formatWeather(next.temperature, next.code);
                std::lock_guard<std::mutex> lock(state->mutex);
                state->status = value;
                state->snapshot = std::move(next);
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
