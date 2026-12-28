#pragma once
// The device as a Bluetooth loudspeaker: a phone sends its sound here. BlueZ and BlueALSA do the radio and the
// decoding; they run only while this is on. Nothing but sound is taken, and only from devices that the user of
// this one has allowed.
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

struct ReceiverState {
    enum class Stage { Off, Starting, Waiting, Asking, Connected, Failed } stage = Stage::Off;
    std::string device, code;  // Who is connected or asks, and the number that both screens show.
    std::string title, artist, album, codec;
    unsigned rate = 0;
    bool playing = false;  // What the phone says about its player.
    bool sounds = false;   // Something is heard here.
    bool operator==(const ReceiverState& o) const {
        return stage == o.stage && device == o.device && code == o.code && title == o.title && artist == o.artist && album == o.album &&
               codec == o.codec && rate == o.rate && playing == o.playing && sounds == o.sounds;
    }
};

class Receiver {
public:
    enum class Order { Allow, Refuse, Toggle, Pause, Next, Previous };
    Receiver();
    ~Receiver();
    Receiver(const Receiver&) = delete;
    Receiver& operator=(const Receiver&) = delete;
    void start();
    void stop();
    // Until all of it is off, after stop().
    void wait(int ms);
    void order(Order what);
    // Whether to play on a USB DAC, and decibels below its full level or that of the chip.
    void output(bool external, double decibels);
    // The headphones are out: silence, until the phone or the user begins again.
    void mute(bool on);
    bool read(unsigned& revision, ReceiverState& state);

private:
    // The sound of one connection, as BlueALSA gives it.
    struct Stream {
        int sound = -1, control = -1;
        int rate = 0, channels = 0, format = 0;
    };
    class Link;  // The talk with BlueZ and BlueALSA.

    void run();
    bool script(const char* what, bool canStop);
    void tell(const ReceiverState& state);
    bool wanted() { std::lock_guard<std::mutex> lock(mutex_); return on_ && !ending_; }
    void hand(const Stream& stream);
    void play();
    void sound(Stream stream, unsigned number);

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Order> orders_;
    ReceiverState state_;
    Stream stream_;
    unsigned revision_ = 0, streamNumber_ = 0;
    bool on_ = false, ending_ = false, idle_ = true;
    bool streaming_ = false;  // The thread of the sound holds a stream or is about to.
    bool sounds_ = false, muted_ = false;
    bool external_ = false;
    double volume_ = -80, level_ = 1;  // Of the chip, and what the phone has set for itself.
    std::thread control_, player_;
};
