#pragma once
#include <atomic>
#include <memory>
#include <string>
struct Audio {
    struct Engine;
    std::unique_ptr<Engine> engine;
    std::atomic<bool> mic{false}, send[2]{true, true}, cross[2]{}, listen[2]{true, true};
    std::atomic<int> gain[5]{100, 100, 100, 100, 100}, peak[3]{};
    std::atomic<bool> metering{true};
    std::atomic<bool> failed{false}, normalize[2]{};
    Audio();
    ~Audio();
    bool start(std::string input, std::string output);
    void stop();
    float mix(int dest, float left, float right, float voice) const;
    static int test();
};
