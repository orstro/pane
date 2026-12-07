#pragma once

#include <memory>
#include <string>
#include <thread>

class SystemTemps {
public:
    SystemTemps();
    ~SystemTemps();

    SystemTemps(const SystemTemps&) = delete;
    SystemTemps& operator=(const SystemTemps&) = delete;

    // Returns a compact status string like "CPU 52C  GPU 61C".
    std::string status() const;

private:
    struct State;
    static void worker(std::shared_ptr<State> state);
    static std::string queryOnce();

    std::shared_ptr<State> state_;
    std::thread thread_;
};
