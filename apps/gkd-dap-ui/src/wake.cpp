#include "wake.hpp"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>

extern char** environ;

namespace {
constexpr char backlight[] = "/sys/class/backlight/backlight/";
constexpr char idleMarker[] = "/run/gkd-es-idle-brightness";
constexpr char hook[] = "/storage/.config/emulationstation/scripts/90-gkd-idle-backlight.sh";

std::optional<int> integer(std::string str) {
    while (!str.empty() && (str.back() == '\n' || str.back() == '\r')) str.pop_back();
    int number = 0;
    const auto end = str.data() + str.size();
    const auto result = std::from_chars(str.data(), end, number);
    if (result.ec != std::errc{} || result.ptr != end || number < 0) return {};
    return number;
}
std::optional<int> sysfs(const char* name) {
    std::ifstream file(std::string(backlight) + name);
    std::string line;
    if (!std::getline(file, line)) return {};
    return integer(line);
}
bool knownSavedLevel() {
    const int fd = open(idleMarker, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st{};
    char buffer[24];
    const bool valid = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == 0;
    const auto bytes = valid ? read(fd, buffer, sizeof buffer) : -1;
    close(fd);
    if (bytes <= 0 || bytes == static_cast<ssize_t>(sizeof buffer)) return false;
    const auto saved = integer(std::string(buffer, bytes));
    const auto limit = sysfs("max_brightness");
    return saved && limit && *saved > 0 && *saved <= *limit;
}
}
ScreenSample classifyScreen(std::optional<int> brightness, std::optional<int> backlightPower,
                            std::optional<bool> connectorEnabled) {
    if ((connectorEnabled && !*connectorEnabled) || (backlightPower && *backlightPower > 0))
        return {ScreenPower::OutputStopped, false};
    if (!brightness) return {};
    if (*brightness > 0) return {ScreenPower::Lit, false};
    return {ScreenPower::BacklightDark, connectorEnabled == true && backlightPower == 0};
}
WakeDecision WakeGate::press(WakeKey key, bool repeat, ScreenSample screen) {
    const bool dark = screen.power == ScreenPower::BacklightDark || screen.power == ScreenPower::OutputStopped;
    if (held_.empty() && !dark) return {};
    const bool initial = held_.empty();
    held_.insert(key);
    return {true, initial && !repeat && dark && screen.canWake};
}
bool WakeGate::release(WakeKey key) { return held_.erase(key) != 0; }
void WakeGate::disconnected(int device) {
    for (auto i = held_.begin(); i != held_.end();) {
        if (i->controller && i->device == device) i = held_.erase(i);
        else ++i;
    }
}
V37Screen::V37Screen(bool enabled, bool trace) : enabled_(enabled), trace_(trace) {
    if (!enabled_) return;
    std::error_code error;
    unsigned count = 0;
    for (std::filesystem::directory_iterator i("/sys/class/drm", error), end; !error && i != end; i.increment(error)) {
        const auto name = i->path().filename().string();
        if (name.size() >= 6 && name.compare(name.size() - 6, 6, "-DSI-1") == 0) {
            ++count;
            connector_ = (i->path() / "enabled").string();
        }
    }
    if (error || count != 1) connector_.clear();
}
ScreenSample V37Screen::sample() const {
    if (!enabled_) return {};
    std::optional<bool> active;
    if (!connector_.empty()) {
        std::ifstream file(connector_);
        std::string status;
        if (file >> status) {
            if (status == "enabled") active = true;
            else if (status == "disabled") active = false;
        }
    }
    return classifyScreen(sysfs("actual_brightness"), sysfs("bl_power"), active);
}
void V37Screen::request() {
    if (child_ >= 0 || !sample().canWake || !knownSavedLevel()) return;
    posix_spawnattr_t attr;
    if (posix_spawnattr_init(&attr)) return;
    pid_t pid = -1;
    char* args[] = {const_cast<char*>("/bin/sh"), const_cast<char*>(hook),
                    const_cast<char*>("screensaver-stop"), nullptr};
    if (!posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP) &&
        !posix_spawnattr_setpgroup(&attr, 0) &&
        !posix_spawn(&pid, "/bin/sh", nullptr, &attr, args, environ)) {
        child_ = pid;
        deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
        if (trace_) std::cout << "BACKLIGHT_WAKE_REQUEST\n";
    }
    posix_spawnattr_destroy(&attr);
}
bool V37Screen::poll() {
    if (child_ < 0) return false;
    int status = 0;
    const int pid = waitpid(child_, &status, WNOHANG);
    if (pid > 0) {
        child_ = -1;
        const bool lit = sample().power == ScreenPower::Lit;
        if (trace_) std::cout << "BACKLIGHT_WAKE_RESULT lit=" << lit << " status=" << status << '\n';
        return lit;
    }
    if (pid < 0) {
        if (errno != EINTR) child_ = -1;
    } else if (std::chrono::steady_clock::now() >= deadline_) cancel();
    return false;
}
void V37Screen::cancel() {
    if (child_ < 0) return;
    kill(-child_, SIGKILL);
    waitpid(child_, nullptr, WNOHANG);
    child_ = -1;
}
V37Screen::~V37Screen() { cancel(); }
