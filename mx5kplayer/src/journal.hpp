#pragma once
// Tells in the log what the output does, and beside it what the kernel says about the sound chips and
// the speed of the processor. It only reads. Everything is written by a thread of its own, at once to
// the card, so that it is there when the device is switched off while the sound is bad.
#include "chips.hpp"

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

class Journal {
public:
    Journal() : root_(std::getenv("MX5KPLAYER_TEST_ROOT") ? std::getenv("MX5KPLAYER_TEST_ROOT") : ""), thread_(&Journal::run, this) {}
    ~Journal() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_one();
        thread_.join();
    }
    Journal(const Journal&) = delete;
    Journal& operator=(const Journal&) = delete;
    // With watch, the chips are looked at more often for a while.
    void note(std::string line, bool watch = false) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (lines_.size() < 100) lines_.push_back(std::move(line));
            if (watch) watchUntil_ = Clock::now() + std::chrono::seconds(40);
            fresh_ = fresh_ || watch;
        }
        wake_.notify_one();
    }

private:
    using Clock = std::chrono::steady_clock;
    struct Place { long long frames = 0; int rate = 0; Clock::time_point at{}; };
    // How fast a chip plays while it runs, which its position alone does not tell when it is started again and again.
    struct Pace {
        std::string begun;
        long long first = 0, last = 0, frames = 0;
        double from = 0, to = 0, seconds = 0;
        void end() {
            if (to > from) frames += last - first, seconds += to - from;
            from = to = 0;
        }
    };

    static std::map<std::string, std::string> fields(const std::string& path) {
        std::map<std::string, std::string> found;
        std::ifstream file(path);
        for (std::string row; std::getline(file, row);) {
            const auto colon = row.find(':');
            if (colon == row.npos || colon == 0) continue;
            const auto from = row.find_first_not_of(' ', colon + 1);
            if (from != row.npos) found[row.substr(0, row.find_last_not_of(' ', colon - 1) + 1)] = row.substr(from, row.find(' ', from) - from);
        }
        return found;
    }

    static std::string field(const std::string& path, const std::string& name) {
        std::ifstream file(path);
        for (std::string row; std::getline(file, row);) {
            const auto colon = row.find(':');
            if (colon == row.npos || row.substr(0, row.find_last_not_of(' ', colon - 1) + 1) != name) continue;
            const auto from = row.find_first_not_of(' ', colon + 1);
            return from == row.npos ? "" : row.substr(from, row.find(' ', from) - from);
        }
        return {};
    }
    std::string word(const std::string& path) const {
        std::string value;
        std::ifstream(root_ + path) >> value;
        return value.empty() ? "?" : value;
    }
    // True when it is worth telling even when nobody has asked.
    bool look(std::string& told) {
        bool odd = false;
        for (int card = 0; card < 4; ++card)
            for (int device = 0; device < 4; ++device) {
                const auto name = "card" + std::to_string(card) + "/pcm" + std::to_string(device) + "p";
                const auto folder = root_ + "/proc/asound/" + name + "/sub0";
                const auto state = field(folder + "/status", "state");
                if (state.empty()) { places_.erase(name); continue; }
                const Place now{std::atoll(field(folder + "/status", "hw_ptr").c_str()),
                                std::atoi(field(folder + "/hw_params", "rate").c_str()), Clock::now()};
                std::string speed;
                const auto before = places_.find(name);
                if (before != places_.end() && before->second.rate == now.rate && now.rate && now.frames >= before->second.frames) {
                    const double seconds = std::chrono::duration<double>(now.at - before->second.at).count();
                    const double percent = seconds > 0 ? static_cast<double>(now.frames - before->second.frames) / seconds / now.rate * 100 : 0;
                    char text[40];
                    std::snprintf(text, sizeof text, ", moves at %.1f %%", percent);
                    speed = text;
                    odd = odd || (state == "RUNNING" && std::abs(percent - 100) > 2);
                }
                places_[name] = now;
                // It starts anew each time after it ran empty.
                const double begun = std::atof(field(folder + "/status", "trigger_time").c_str());
                const double read = std::atof(field(folder + "/status", "tstamp").c_str());
                char since[40] = "";
                if (begun > 0 && read >= begun) std::snprintf(since, sizeof since, ", started %.1f s ago", read - begun);
                told += "Chip: " + name + " " + state + ", " + std::to_string(now.rate) + " Hz " + field(folder + "/hw_params", "format") +
                        ", " + field(folder + "/hw_params", "period_size") + " of " + field(folder + "/hw_params", "buffer_size") +
                        " frames, delay " + field(folder + "/status", "delay") + speed + since;
                if (const auto range = waits_.find(name); range != waits_.end()) {
                    told += ", waited " + std::to_string(range->second.first) + " to " + std::to_string(range->second.second);
                    waits_.erase(range);
                    const int times = std::exchange(starts_[name].second, 0);
                    if (times) told += ", began again " + std::to_string(times) + " times";
                    bad_ = bad_ || times >= 5;
                    good_ = good_ || (times == 0 && state == "RUNNING");
                }
                if (auto& pace = paces_[name]; true) {
                    pace.end();
                    char text[60] = "";
                    if (pace.seconds > 1) std::snprintf(text, sizeof text, ", plays %.0f frames a second", static_cast<double>(pace.frames) / pace.seconds);
                    told += text;
                    pace = {};
                }
                told += "\n";
            }
        // One that records may share the clock of the one that plays.
        for (int card = 0; card < 4; ++card)
            for (int device = 0; device < 4; ++device) {
                const auto name = "card" + std::to_string(card) + "/pcm" + std::to_string(device) + "c";
                const auto folder = root_ + "/proc/asound/" + name + "/sub0";
                if (const auto state = field(folder + "/status", "state"); !state.empty())
                    told += "Recording: " + name + " " + state + ", " + field(folder + "/hw_params", "rate") + " Hz\n";
            }
        if (ticks_ >= 4) {
            char text[80];
            std::snprintf(text, sizeof text, "Time: %.2f s by the system in %lld s of the battery clock\n",
                          std::chrono::duration<double>(tickTo_ - tickFrom_).count(), ticks_);
            told += text;
            tickFrom_ = tickTo_;
            ticks_ = 0;
        }
        const auto governor = word("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor");
        odd = odd || governor != governor_;
        governor_ = governor;
        told += "Processor: " + governor + ", " + word("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq") + " of " +
                word("/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq") + " kHz, online " + word("/sys/devices/system/cpu/online") +
                ", load " + word("/proc/loadavg") + "\n";
        return odd;
    }
    // How much sound waits in the chips that run, at the least and at the most since it was told.
    void sample() {
        long long second = 0;
        if (std::ifstream(root_ + "/sys/class/rtc/rtc0/since_epoch") >> second && second != second_) {
            const auto now = Clock::now();
            // It went on alone during a sleep, and only a step that was seen tells when a second begins.
            if (second != second_ + 1) tickFrom_ = {}, ticks_ = 0;
            else if (tickFrom_ == Clock::time_point{}) tickFrom_ = now;
            else ++ticks_;
            tickTo_ = now;
            second_ = second;
        }
        for (int card = 0; card < 4; ++card) {
            const auto name = "card" + std::to_string(card) + "/pcm0p";
            const auto status = root_ + "/proc/asound/" + name + "/sub0/status";
            auto told = fields(status);  // Read at once, for the position belongs to its time.
            auto& pace = paces_[name];
            if (told["state"] != "RUNNING" || told["trigger_time"] != pace.begun) pace.end();
            if (told["state"] != "RUNNING") continue;
            const double at = std::atof(told["tstamp"].c_str());
            pace.begun = told["trigger_time"];
            pace.last = std::atoll(told["hw_ptr"].c_str());
            pace.to = at;
            if (pace.from == 0) pace.first = pace.last, pace.from = at;
            auto& [begun, times] = starts_[name];
            const auto start = told["trigger_time"];
            if (!begun.empty() && begun != start) ++times;
            begun = start;
            const long long now = std::atoll(told["delay"].c_str());
            const auto [range, fresh] = waits_.try_emplace(name, now, now);
            range->second = {std::min(range->second.first, now), std::max(range->second.second, now)};
        }
    }
    // What the sound server and the kernel know, once while all is well and some times while the chip runs empty
    // again and again. It only reads, and the player does not wait for it.
    void ask() {
        const bool bad = std::exchange(bad_, false), good = std::exchange(good_, false);
        const auto now = Clock::now();
        if (bad ? askedBad_ >= 3 || (askedBad_ && now - askedAt_ < std::chrono::seconds(15)) : !good || askedGood_) return;
        if (bad) ++askedBad_;
        else askedGood_ = true;
        askedAt_ = now;
        const std::string command = std::string("( echo 'Asked while the sound is ") + (bad ? "bad" : "good") + "'; "
            "export LC_ALL=C; timeout 4 pw-top -b -n 2 2>/dev/null | tail -n 12; "
            "grep -iE 'audio|pll_com|codec|i2s' '" + root_ + "/sys/kernel/debug/clk/clk_summary' 2>/dev/null | head -n 30; "
            "dmesg 2>/dev/null | grep -iE 'audio|codec|pll|pcm|xrun' | tail -n 15; "
            "echo 'End of the answers' ) </dev/null &";
        std::fflush(stdout);
        if (std::system(command.c_str()) != 0) std::printf("The system was not asked\n");
    }
    void run() {
        if (const auto server = soundServer(root_); !server.empty()) note("Sound server: " + server);
        auto next = Clock::now() + std::chrono::seconds(5);
        std::unique_lock<std::mutex> lock(mutex_);
        while (!stop_) {
            const auto soon = Clock::now() + std::chrono::milliseconds(50);
            if (!wake_.wait_until(lock, Clock::now() < watchUntil_ ? std::min(next, soon) : next, [this] { return stop_ || !lines_.empty(); }) &&
                Clock::now() < next) {
                lock.unlock();
                sample();
                lock.lock();
                continue;
            }
            auto lines = std::exchange(lines_, {});
            const bool watched = Clock::now() < watchUntil_, asked = std::exchange(fresh_, false);
            lock.unlock();
            std::string told;
            for (const auto& line : lines) told += line + "\n";
            if (asked || Clock::now() >= next) {
                std::string chips;
                if (look(chips) || watched || asked) told += chips;
                next = Clock::now() + std::chrono::seconds(watched ? 5 : 10);
            }
            if (!told.empty()) {
                const auto time = std::chrono::duration<double>(Clock::now() - begun_).count();
                const std::time_t now = std::time(nullptr);
                std::tm local{};
                localtime_r(&now, &local);
                char clock[16] = "";
                std::strftime(clock, sizeof clock, "%H:%M:%S", &local);
                std::printf("[%.1f s, %s]\n%s", time, clock, told.c_str());
                std::fflush(stdout);
                fdatasync(STDOUT_FILENO);
            }
            const bool bad = bad_;
            ask();
            lock.lock();
            if (bad) watchUntil_ = std::max(watchUntil_, Clock::now() + std::chrono::seconds(10));
        }
    }

    const std::string root_;
    const Clock::time_point begun_ = Clock::now();
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::string> lines_;
    Clock::time_point watchUntil_{};
    bool fresh_ = false, stop_ = false;
    std::map<std::string, Place> places_;  // Used by the thread only, as is governor_.
    std::map<std::string, std::pair<long long, long long>> waits_;
    std::map<std::string, std::pair<std::string, int>> starts_;
    std::map<std::string, Pace> paces_;
    std::string governor_;
    bool bad_ = false, good_ = false, askedGood_ = false;
    int askedBad_ = 0;
    long long second_ = 0, ticks_ = 0;
    Clock::time_point askedAt_{}, tickFrom_{}, tickTo_{};
    std::thread thread_;
};
