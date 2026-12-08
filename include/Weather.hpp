#pragma once

#include <memory>
#include <string>
#include <thread>
#include <vector>

class Weather {
public:
    struct Hour {
        std::string time;
        double temperature = 0.0;
        double precipitation = 0.0;
        int code = 0;
        std::string condition;
    };

    struct Snapshot {
        bool valid = false;
        std::string city;
        std::string country;
        std::string updated;
        double temperature = 0.0;
        double apparent = 0.0;
        double humidity = 0.0;
        double precipitation = 0.0;
        double windSpeed = 0.0;
        std::string windDirection;
        int code = 0;
        std::string condition;
        bool isDay = true;
        std::string sunrise;
        std::string sunset;
        std::vector<Hour> hourly;
        bool airValid = false;
        int airQuality = 0;
        double pm25 = 0.0;
        std::string airLabel;
    };

    Weather();
    ~Weather();

    Weather(const Weather&) = delete;
    Weather& operator=(const Weather&) = delete;

    // Returns a compact string like "WX 14C CLOUD" or "WX --".
    std::string status() const;
    Snapshot snapshot() const;

private:
    struct State;
    static void worker(std::shared_ptr<State> state);

    std::shared_ptr<State> state_;
    std::thread thread_;
};
