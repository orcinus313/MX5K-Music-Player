#pragma once
// Plays files on the sound chip of the device with the rate and the samples that they have. Nothing is
// calculated between the file and the chip, except for ten milliseconds at a start, a stop or a jump. The
// volume and ReplayGain are set in the chip. Songs of the same rate follow each other without a gap.
#include "journal.hpp"
#include "output.hpp"
#include "source.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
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
        int rate = 0, bits = 0;  // Of the chip; 0 while it is closed.
        bool exact = false;      // The chip gets each sample as it is in the file.
        Tags tags;
    };
    Engine();
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Tokens are chosen by the caller, never 0, and different for each start. The gain is that of the album, for a
    // song whose tags do not have it.
    void play(int token, const std::string& path, unsigned ms, double albumGain);
    // What follows the current song. Token 0 for nothing.
    void follow(int token, const std::string& path, double albumGain);
    void pause(bool paused);
    void stop();
    // Nothing is heard for a moment. The song waits meanwhile.
    void hush();
    void volume(double decibels);
    // Another output: the chip here, or a USB DAC. What was playing has to be started again. The volume belongs to
    // the new one, and nothing is heard there before it has it.
    void route(bool external, double decibels);
    void gain(GainMode mode);
    State state();

private:
    using Clock = std::chrono::steady_clock;
    struct Item { int token = 0; std::string path; unsigned ms = 0; double albumGain = NAN; };
    struct Mark { std::uint64_t at; Item item; Tags tags; double gain; int rate; bool exact; };
    void read();   // The thread that reads the files.
    void write();  // The thread that feeds the chip.
    int mix(std::int32_t* out, int frames);
    bool begin(std::unique_lock<std::mutex>& lock, const Item& item);
    void silence(std::unique_lock<std::mutex>& lock);
    void forget();
    double wanted() const;
    std::size_t room() const;
    unsigned place(const Mark& mark) const;

    Journal journal_;
    std::mutex mutex_;
    std::condition_variable readerWake_, writerWake_, faded_;
    // Eight seconds of sound, so that a slow card is not heard. Places count frames from the start.
    static constexpr std::size_t capacity = 8 * 192000;
    std::vector<std::int32_t> ring_ = std::vector<std::int32_t>(capacity * 2);
    std::uint64_t read_ = 0, write_ = 0;
    std::deque<Mark> marks_;
    double volume_ = -40, level_ = 0;
    GainMode mode_ = GainMode::Off;
    bool paused_ = false, fading_ = false, stopping_ = false, ended_ = true, noOutput_ = false;
    bool playRequest_ = false, stopRequest_ = false;
    bool filling_ = true;   // Some sound has to wait first.
    bool running_ = false;  // The chip asks for sound.
    Clock::time_point hushUntil_{};
    Item wanted_, next_;
    int opening_ = 0;     // Token of the song whose file is being opened.
    unsigned epoch_ = 0;  // Changes when what is being read is not needed any more.
    int failed_ = 0, outRate_ = 0, outBits_ = 0;
    bool soft_ = false;   // The chip has no volume of its own.
    std::unique_ptr<Source> source_;  // Used by the reading thread only.
    Output output_;                   // Used by the writing thread only.
    std::vector<int> rates_;          // Those that it knows.
    bool external_ = false;           // Which output is wanted.
    std::atomic<bool> found_{false};  // It is there.
    std::thread reader_, writer_;
};
