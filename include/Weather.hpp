#pragma once

#include <memory>
#include <string>
#include <thread>

class Weather {
public:
    Weather();
    ~Weather();

    Weather(const Weather&) = delete;
    Weather& operator=(const Weather&) = delete;

    // Returns a compact string like "WX 14C CLOUD" or "WX --".
    std::string status() const;

private:
    struct State;
    static void worker(std::shared_ptr<State> state);

    std::shared_ptr<State> state_;
    std::thread thread_;
};
