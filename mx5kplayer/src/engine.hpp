#pragma once
// Plays files through SDL's default output, as games do. Songs follow each other without a gap,
// and every start, stop and jump is faded over ten milliseconds.
#include "chips.hpp"
#include "journal.hpp"
#include "source.hpp"

#include <SDL.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

class Engine {
public:
    struct State {
        int token = 0;        // Of the song that is heard now.
        bool finished = false;  // Everything was played and nothing follows.
        int failed = 0;       // Token of a song that could not be read.
        bool noOutput = false;
        unsigned ms = 0;
        int rate = 0;
        Tags tags;
    };
    Engine();
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Tokens are chosen by the caller, never 0, and different for each start.
    void play(int token, const std::string& path, unsigned ms);
    // What follows the current song. Token 0 for nothing.
    void follow(int token, const std::string& path);
    void pause(bool paused);
    void stop();
    // Nothing is heard for a moment. The song waits meanwhile, and comes back softly.
    void hush();
    void volume(double decibels);
    void gain(GainMode mode);
    // Frames that the output takes at once. They become more on a device whose chip runs empty, which is
    // worth keeping for the next start.
    int block() const { return block_; }
    // Without word from the chip it is not known well enough whether they were needed. More of the sound
    // then comes out of headphones that are put in, as loud as it was for the speaker.
    void block(int frames) { block_ = frames >= largeBlock && !chips_.silent() ? largeBlock : smallBlock; }
    State state();

private:
    // Two of them wait in the output, and are still heard after a pause. PipeWire takes 2048 at most by default.
    static constexpr int smallBlock = 1024, largeBlock = 2048;
    struct Item { int token = 0; std::string path; unsigned ms = 0; };
    struct Mark { std::uint64_t at; Item item; Tags tags; double scale; };
    static void callback(void* self, Uint8* stream, int bytes);
    void fill(std::int16_t* out, int frames);
    void run();
    bool openDevice(int rate = 48000);
    void closeDevice();
    void keepPlace();
    void openAnew(std::unique_lock<std::mutex>& lock, bool stop, bool otherRate);
    bool awaitStop();
    void checkSpeed();
    bool checkClock(std::unique_lock<std::mutex>& lock);
    void checkChips(std::unique_lock<std::mutex>& lock);
    void silence(std::unique_lock<std::mutex>& lock);
    void tellServer();
    bool justWoken() const;
    bool begin(const Item& item);
    void forget();
    unsigned place(const Mark& mark) const;

    Journal journal_;
    std::mutex mutex_;
    std::condition_variable wake_, faded_;
    // Eight seconds of sound, so that a slow card is not heard. Places count frames from the start.
    std::vector<float> ring_;
    std::uint64_t read_ = 0, write_ = 0, calls_ = 0, asked_ = 0;
    std::chrono::steady_clock::time_point askedAt_{};  // When the output asked for sound last.
    std::chrono::steady_clock::duration pause_{};  // The longest time that it asked for nothing, since it was told.
    std::chrono::steady_clock::duration wait_{};   // The same since the last measurement.
    std::size_t capacity_ = 0;
    std::deque<Mark> marks_;
    double volume_ = 1, level_ = 0;
    GainMode mode_ = GainMode::Off;
    bool paused_ = false, fading_ = false, stopping_ = false, ended_ = true, noOutput_ = false;
    bool playRequest_ = false, stopRequest_ = false;
    // Set by the output itself as soon as it asks for sound after a sleep: nothing is heard until it was opened anew.
    bool woke_ = false;
    // The chip was started anew and may crackle: the same, until the output was opened anew.
    bool doubtful_ = false;
    std::chrono::steady_clock::time_point hushUntil_{};
    bool soft_ = false;
    double sleptBefore_ = 0;
    Item wanted_, next_;
    int failed_ = 0, rate_ = 48000;
    std::unique_ptr<Source> source_;
    std::vector<float> piece_;  // Read from the source but not yet in the ring.
    std::size_t used_ = 0;
    // Used by the thread only, as is source_.
    SDL_AudioDeviceID device_ = 0;
    std::chrono::steady_clock::time_point openedAt_{}, measuredFrom_{};
    std::uint64_t askedBefore_ = 0;
    bool toldServer_ = false;
    bool pipewire_ = false;  // The output goes through its library, which keeps the rate of the chip.
    bool measured_ = false, wrongClock_ = false, wrongChip_ = false, smallOutput_ = false;
    // How often the output may still be set right. Once at the start, for some output may never have
    // the rate that it tells; more often after a sleep, or when it has been right for a minute.
    int repairs_ = 1;
    int slow_ = 0;              // Measurements in a row that were a little slow.
    int right_ = 0, told_ = 0;  // Measurements that were right in a row, and wrong ones in the log.
    bool off_ = false;          // The last measurement was a little off.
    Chips chips_;
    std::chrono::steady_clock::time_point chipsFrom_{}, chipsAt_{};  // Which opening they belong to, and the last look.
    // How often the output is opened anew because a chip was. A device whose chip often runs empty
    // would otherwise be interrupted again and again.
    int chipRepairs_ = 3;
    const bool mended_ = chips_.mended();
    // The same for a chip that plays faster than it tells, and for the clock of the system.
    int fastRepairs_ = 3, clockRepairs_ = 3;
    std::optional<Pcm> fast_;  // That one, until the output is opened anew.
    const ChipRate chipRate_;
    SystemClock clock_;
    std::chrono::steady_clock::time_point clockAskedAt_{};
    std::chrono::steady_clock::time_point sleptAt_{};
    std::atomic<int> block_{smallBlock};
    std::thread thread_;
};
