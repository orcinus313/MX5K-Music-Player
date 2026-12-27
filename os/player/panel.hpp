#pragma once
// Switches the light behind the screen, where the kernel lets the player do so: by the usual file of a
// backlight, or by the driver of the Allwinner chips, which has a level instead. Without either there
// is no light to switch, and only a black picture is left.
// Also holds back a firmware that dims, mutes, sleeps or shuts down when no button was pressed for some
// minutes, while music plays. KNULLI waits for as long as there is any *.pause file in its folder,
// and MustardOS for as long as the process runs whose number is in its files.
#include <fcntl.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <algorithm>

class Panel {
public:
    // To be made before any thread and before SDL, for it forks. root is only for tests.
    Panel(const std::string& root, int argc, char** argv) {
        std::error_code error;
        for (std::filesystem::directory_iterator it(root + "/sys/class/backlight", error), end; !error && it != end; it.increment(error)) {
            const auto file = it->path().string() + "/bl_power";
            if (access(file.c_str(), W_OK) == 0) { power_ = file; break; }
        }
        const auto driver = root + "/sys/kernel/debug/dispdbg/";
        if (power_.empty() && access((driver + "start").c_str(), W_OK) == 0) {
            driver_ = driver;
            if (level() <= 0) driver_.clear();
        }
        const auto saver = root + "/var/run/battery-saver";
        if (std::filesystem::is_directory(saver, error) && access(saver.c_str(), W_OK) == 0) {
            pause_ = saver + "/mx5kplayer.pause";
            unlink(pause_.c_str());
        }
        const auto run = root + "/run/muos";
        if (std::filesystem::is_directory(run, error) && access(run.c_str(), W_OK) == 0)
            holds_ = {run + "/idle_sleep_inhibit", run + "/idle_game_inhibit"};  // Sleep, and the screen with the sound.
        if (switchable() || holdsBack()) guard(argc, argv);
    }
    ~Panel() {
        on();
        playing(false);
        if (pipe_ < 0) return;
        close(pipe_);
        waitpid(guard_, nullptr, 0);
    }
    Panel(const Panel&) = delete;
    Panel& operator=(const Panel&) = delete;

    // From 1 to 10, each step about as much as the one before to the eye.
    void brightness(int step) {
        if (power_.empty() || step == step_) return;
        const auto folder = power_.substr(0, power_.rfind('/') + 1);
        const int most = read(folder + "max_brightness");
        if (most <= 0) return;
        step_ = step;
        write(folder + "brightness", std::max(1, static_cast<int>(most * step * step / 100.0)));
    }
    bool switchable() const { return !power_.empty() || !driver_.empty(); }
    const char* name() const { return !power_.empty() ? "backlight" : !driver_.empty() ? "backlight of the display driver" : "black picture"; }
    bool off() {
        if (off_ || !switchable()) return off_;
        int now = 0;
        if (!driver_.empty()) {
            now = level();
            if (now <= 0) return false;
            // A firmware may have dimmed it already because no button was pressed.
            if (now <= dimmed && usual_ > dimmed) now = usual_;
        }
        tell(now);
        off_ = true;
        if (driver_.empty()) {
            write(power_, powerDown);
            if (read(power_) != powerDown) on();
        } else {
            set(0);
        }
        return off_;
    }
    void on() {
        if (!off_) return;
        light(level_);
        off_ = false;
        tell(-1);
    }
    // Something else has lit it. The driver is not asked for that, for it takes one order at a time, and
    // could mix up ours with one of the firmware.
    bool litByFirmware() {
        if (!off_ || !driver_.empty() || read(power_) != 0) return false;
        off_ = false;
        tell(-1);
        return true;
    }
    // After a sleep a firmware with that driver lights the panel itself.
    void woke() {
        if (driver_.empty()) return on();
        off_ = false;
        tell(-1);
    }
    // For a while after a sleep: true if the firmware has left the panel at nothing, which is set right.
    bool relight() {
        if (off_ || driver_.empty() || level() != 0 || usual_ <= 0) return false;
        set(usual_);
        return true;
    }
    // To be told all the time whether music plays.
    void playing(bool now) {
        if (!holdsBack() || now == playing_) return;
        playing_ = now;
        if (now) {
            tell(level_);  // First, so that the file never stays behind.
            if (!pause_.empty()) std::ofstream file(pause_);
            // Those of another program that still runs are left to it.
            for (const auto& hold : holds_)
                if (const int owner = read(hold); owner <= 0 || kill(owner, 0) != 0) write(hold, std::to_string(player_) + "\n");
        } else {
            letGo();
            tell(level_);
        }
    }
    bool holdsBack() const { return !pause_.empty() || !holds_.empty(); }
    // Only for the log.
    int brightness() { return driver_.empty() ? read(power_) : level(); }

    // How long the device has slept since it was started, in seconds.
    static double asleep() {
        timespec all{}, awake{};
        clock_gettime(CLOCK_BOOTTIME, &all);
        clock_gettime(CLOCK_MONOTONIC, &awake);
        return static_cast<double>(all.tv_sec - awake.tv_sec) + static_cast<double>(all.tv_nsec - awake.tv_nsec) / 1e9;
    }

private:
    static constexpr int powerDown = 4;  // FB_BLANK_POWERDOWN
    static constexpr int dimmed = 10;
    struct Left { int level; int playing; };  // What is to be put right after the player.

    static int read(const std::string& name) {
        std::ifstream file(name);
        int value = -1;
        return file >> value ? value : -1;
    }
    void letGo() const {
        if (!pause_.empty()) unlink(pause_.c_str());
        for (const auto& hold : holds_) if (read(hold) == player_) unlink(hold.c_str());
    }
    static bool stopped(const std::string& stat) {
        std::ifstream file(stat);
        std::string line;
        std::getline(file, line);
        const auto end = line.rfind(") ");
        return end != line.npos && end + 2 < line.size() && line[end + 2] == 'T';
    }
    template <class Value> static void write(const std::string& name, const Value& value) { std::ofstream(name) << value; }
    int level() {
        write(driver_ + "name", "disp0");
        write(driver_ + "command", "getbl");
        write(driver_ + "start", "1\n");
        const int now = read(driver_ + "info");
        if (now > dimmed) usual_ = now;
        return now;
    }
    void set(int level) const {
        write(driver_ + "name", "disp0");
        write(driver_ + "command", "setbl");
        write(driver_ + "param", level);
        write(driver_ + "start", "1\n");
    }
    void light(int level) const {
        if (driver_.empty()) write(power_, 0);
        else set(level);
    }
    void tell(int level) {
        level_ = level;
        const Left left{level, playing_};
        if (pipe_ >= 0 && ::write(pipe_, &left, sizeof left) < 0) {}
    }
    // A process that lights the panel again, and lets the firmware save power again, should the player be
    // killed, or crash, meanwhile. Also when it is stopped in the dark, for then the firmware shows a menu,
    // which nobody could see. Once each time, for the firmware may darken the screen itself after that. A
    // display driver is left alone, for it takes one order at a time.
    void guard(int argc, char** argv) {
        int ends[2];
        if (pipe2(ends, O_CLOEXEC) != 0) return;
        const auto stat = "/proc/" + std::to_string(getpid()) + "/stat";
        guard_ = fork();
        if (guard_ != 0) {
            close(ends[0]);
            if (guard_ > 0) pipe_ = ends[1];
            else close(ends[1]);
            return;
        }
        close(ends[1]);
        for (const int each : {SIGTERM, SIGINT, SIGHUP}) std::signal(each, SIG_IGN);
        // gptokeyb2 ends the player by its name. This one has to outlive it.
        if (argc > 0) {
            std::memset(argv[0], 0, static_cast<std::size_t>(argv[argc - 1] + std::strlen(argv[argc - 1]) - argv[0]));
            std::memcpy(argv[0], "light", 5);
        }
        prctl(PR_SET_NAME, "light");
        Left now{}, last{-1, 0};
        for (bool held = false;;) {
            pollfd in{ends[0], POLLIN, 0};
            const int ready = poll(&in, 1, last.level >= 0 && !power_.empty() ? 200 : -1);
            if (ready < 0 && errno == EINTR) continue;
            if (ready == 0) {
                const bool still = stopped(stat);
                if (still && !held) light(last.level);
                held = still;
                continue;
            }
            if (::read(ends[0], &now, sizeof now) != static_cast<ssize_t>(sizeof now)) break;
            last = now;
        }
        if (last.level >= 0) light(last.level);
        if (last.playing) letGo();
        _exit(0);
    }

    std::string power_, driver_, pause_;
    std::vector<std::string> holds_;
    const pid_t player_ = getpid();  // Also known to the guard, which is another process.
    bool off_ = false, playing_ = false;
    int level_ = -1, usual_ = 0, pipe_ = -1, step_ = 0;
    pid_t guard_ = -1;
};
