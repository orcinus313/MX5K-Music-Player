#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

struct OutputState {
    std::string name, rate, volume, mute, battery, streamGain;
    bool operator==(const OutputState& b) const {
        return name == b.name && rate == b.rate && volume == b.volume &&
               mute == b.mute && battery == b.battery && streamGain == b.streamGain;
    }
};
class OutputReader {
public:
    OutputReader(std::string pulse, std::string battery);
    ~OutputReader();
    bool read(unsigned& revision, OutputState& state);
private:
    void run(std::string pulse, std::string battery);
    std::atomic<bool> stopping_{false};
    std::mutex mutex_;
    unsigned revision_ = 0;
    OutputState state_;
    std::thread thread_;
};

