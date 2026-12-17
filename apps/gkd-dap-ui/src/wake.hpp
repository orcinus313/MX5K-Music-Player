#pragma once

#include <chrono>
#include <optional>
#include <set>
#include <string>
#include <tuple>

enum class ScreenPower { Unknown, Lit, BacklightDark, OutputStopped };

struct ScreenSample {
    ScreenPower power = ScreenPower::Unknown;
    bool canWake = false;
};

ScreenSample classifyScreen(std::optional<int> brightness, std::optional<int> backlightPower,
                            std::optional<bool> connectorEnabled);

struct WakeKey {
    bool controller;
    int device;
    int code;
    bool operator<(const WakeKey& other) const {
        return std::tie(controller, device, code) < std::tie(other.controller, other.device, other.code);
    }
};

struct WakeDecision {
    bool consume = false;
    bool request = false;
};

class WakeGate {
public:
    WakeDecision press(WakeKey key, bool repeat, ScreenSample screen);
    bool release(WakeKey key);
    void disconnected(int device);
    bool blocksText() const { return !held_.empty(); }
private:
    std::set<WakeKey> held_;
};

class V37Screen {
public:
    explicit V37Screen(bool enabled, bool trace);
    ~V37Screen();
    bool enabled() const { return enabled_; }
    ScreenSample sample() const;
    void request();
    bool poll();
private:
    bool enabled_, trace_;
    std::string connector_;
    int child_ = -1;
    std::chrono::steady_clock::time_point deadline_;
    void cancel();
};
