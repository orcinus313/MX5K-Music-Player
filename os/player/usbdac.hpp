#pragma once
// The device as a USB DAC: a computer or a phone at its USB port sends its sound to the chip here. The other end is
// told to keep the pace of the chip, so its samples arrive there as they are, without any calculation.
#include <condition_variable>
#include <mutex>
#include <thread>

struct UsbDacState {
    enum class Stage { Off, Starting, Waiting, Connected, Failed } stage = Stage::Off;
    int rate = 0;         // While the other end sends something.
    bool sounds = false;  // It is heard here.
    bool muted = false;   // The headphones came out.
    bool operator==(const UsbDacState& o) const { return stage == o.stage && rate == o.rate && sounds == o.sounds && muted == o.muted; }
};

class UsbDac {
public:
    UsbDac();
    ~UsbDac();
    UsbDac(const UsbDac&) = delete;
    UsbDac& operator=(const UsbDac&) = delete;
    void start();
    void stop();
    // Until all of it is off, after stop().
    void wait(int ms);
    // Decibels below the full level of the chip.
    void volume(double decibels);
    void mute(bool on);
    bool read(unsigned& revision, UsbDacState& state);

private:
    void run();
    void sound(int rate);
    void tell(UsbDacState::Stage stage, int rate, bool sounds);
    bool wanted() { std::lock_guard<std::mutex> lock(mutex_); return on_ && !ending_; }

    std::mutex mutex_;
    std::condition_variable wake_;
    UsbDacState state_;
    unsigned revision_ = 0;
    bool on_ = false, ending_ = false, idle_ = true;
    double volume_ = -80;
    std::thread thread_;
};
