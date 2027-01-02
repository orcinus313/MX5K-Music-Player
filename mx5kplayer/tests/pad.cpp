// Test-only preload: turns "+name" and "-name" lines from the FIFO $TEST_PAD into gamepad events.
// The line "sleep" lets ten seconds pass in a sleep, after which the output runs too fast at 48 kHz
// until it has been opened twice at 44.1 kHz. The line "drift" makes the output take three percent more
// than it plays, until it is opened at 44.1 kHz, as a sound server does that has lost its measure.
// "starve" lets five blocks go missing within a moment, "starving" one in forty until blocks of 2048 come.
// "slow" is a sleep after which it runs too slow by a few percent, until it was opened twice at 44.1 kHz.
// "stall" lets the output ask for nothing for a while, as in a sleep that the clocks do not count.
// "slew" makes the clock of the system run nine percent slower than the raw one, until "steady".
// The file $TEST_PAD.map, if there is one, holds the numbers of A, B, X and Y of a gamepad that seems to
// be connected, its GUID and its name.
#include <SDL.h>

#include <dlfcn.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <string>
#include <thread>

namespace {
std::atomic<int> slept{0}, broken{0}, slowed{0};
std::atomic<bool> drifting{false}, starving{false}, stalled{false};
std::atomic<int> starve{0};
std::atomic<long long> slewedFrom{0};
SDL_AudioCallback player = nullptr;
std::atomic<int> loud{-1};  // Blocks with sound since a sleep, until the output is opened again.
std::atomic<Uint32> blindUntil{0};  // A picture shown before the display has woken up is lost.
std::atomic<SDL_AudioDeviceID> opened{0};
SDL_AudioSpec spec{};
void drift() {
    std::string lost(static_cast<std::size_t>(spec.samples) * 4, 0);
    while (drifting) {
        SDL_Delay(static_cast<Uint32>(spec.samples / (spec.freq * 0.03) * 1000));
        SDL_LockAudioDevice(opened);
        if (drifting) spec.callback(spec.userdata, reinterpret_cast<Uint8*>(lost.data()), static_cast<int>(lost.size()));
        SDL_UnlockAudioDevice(opened);
    }
}
void feed(void* self, Uint8* stream, int bytes) {
    static int count = 0;
    ++count;
    if (stalled.exchange(false)) SDL_Delay(1500);
    if ((starve > 0 && count % 3 == 0) || (starving && count % 40 == 0)) {
        if (starve > 0) --starve;
        SDL_memset(stream, 0, static_cast<std::size_t>(bytes));
        return;
    }
    player(self, stream, bytes);
    for (int i = 0; loud >= 0 && i < bytes; ++i)
        if (stream[i]) { ++loud; break; }
}
struct Pad {
    Pad() {
        const char* path = std::getenv("TEST_PAD");
        if (!path) return;
        std::thread([path = std::string(path)] {
            // Open for writing too, so that it never ends. Between closing and opening it again a line
            // could get lost.
            std::fstream fifo(path, std::ios::in | std::ios::out);
            {
                for (std::string line; std::getline(fifo, line);) {
                    if (line.size() < 2) continue;
                    std::printf("PAD %s\n", line.c_str());
                    if (line == "drift") {
                        drifting = true;
                        std::thread(drift).detach();
                        continue;
                    }
                    if (line == "starve" || line == "starving") {
                        if (line == "starve") starve = 5;
                        else starving = true;
                        continue;
                    }
                    if (line == "slew" || line == "steady") {
                        timespec time{};
                        syscall(SYS_clock_gettime, CLOCK_MONOTONIC_RAW, &time);
                        slewedFrom = line == "slew" ? time.tv_sec * 1000000000LL + time.tv_nsec : 0;
                        continue;
                    }
                    if (line == "stall") {
                        stalled = true;
                        continue;
                    }
                    if (line == "slow") {
                        slowed = 2;
                        slept += 10;
                        continue;
                    }
                    if (line == "sleep") {
                        broken = 2;
                        loud = 0;
                        slept += 10;
                        blindUntil = SDL_GetTicks() + 1500;
                        continue;
                    }
                    SDL_Event event{};
                    const bool down = line[0] == '+';
                    const auto axis = SDL_GameControllerGetAxisFromString(line.c_str() + 1);
                    if (axis != SDL_CONTROLLER_AXIS_INVALID) {
                        // L2 and R2 move in steps and waver on the way, as analog ones do.
                        for (const int value : {4000, 20000, 12000, 20000, down ? 32767 : 0}) {
                            if (!down && value == 4000) continue;
                            SDL_Event motion{};
                            motion.type = SDL_CONTROLLERAXISMOTION;
                            motion.caxis.axis = static_cast<Uint8>(axis);
                            motion.caxis.value = static_cast<Sint16>(value);
                            SDL_PushEvent(&motion);
                        }
                        continue;
                    }
                    event.type = down ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
                    event.cbutton.state = down ? SDL_PRESSED : SDL_RELEASED;
                    event.cbutton.button = static_cast<Uint8>(SDL_GameControllerGetButtonFromString(line.c_str() + 1));
                    SDL_PushEvent(&event);
                }
            }
        }).detach();
    }
} pad;
}

extern "C" int clock_gettime(clockid_t clock, timespec* time) noexcept {
    const long result = syscall(SYS_clock_gettime, clock, time);
    if (clock == CLOCK_BOOTTIME) time->tv_sec += slept;
    if (const long long from = slewedFrom; from && clock == CLOCK_MONOTONIC_RAW) {
        const long long all = time->tv_sec * 1000000000LL + time->tv_nsec;
        time->tv_sec = (all + (all - from) / 11) / 1000000000;
        time->tv_nsec = (all + (all - from) / 11) % 1000000000;
    }
    return static_cast<int>(result);
}
extern "C" SDL_AudioDeviceID SDL_OpenAudioDevice(const char* name, int capture, const SDL_AudioSpec* want, SDL_AudioSpec* have, int allowed) {
    static const auto real = reinterpret_cast<decltype(&SDL_OpenAudioDevice)>(dlsym(RTLD_NEXT, "SDL_OpenAudioDevice"));
    SDL_AudioSpec changed = *want;
    player = want->callback;
    if (const int count = loud.exchange(-1); count >= 0) std::printf("PAD %d loud blocks after the sleep\n", count);
    changed.callback = feed;
    if (want->samples == 2048) starving = false;
    const char* props = std::getenv("PIPEWIRE_PROPS");
    std::printf("PAD opens %d with %s\n", want->samples, props ? props : "nothing");
    if (want->freq == 44100) drifting = false;
    const bool fast = broken > 0 && want->freq == 48000;
    const bool slow = slowed > 0 && want->freq == 48000;
    if (slow) changed.freq = 46700;
    else if (slowed > 0 && want->freq == 44100) --slowed;
    if (fast) changed.freq = 52000;
    else if (broken > 0 && want->freq == 44100) --broken;
    const auto device = real(name, capture, &changed, have, allowed);
    if ((fast || slow) && have) have->freq = 48000;
    if (want->freq == 48000) {
        spec = *want;
        opened = device;
    }
    return device;
}
extern "C" void SDL_RenderPresent(SDL_Renderer* renderer) {
    static const auto real = reinterpret_cast<decltype(&SDL_RenderPresent)>(dlsym(RTLD_NEXT, "SDL_RenderPresent"));
    if (SDL_GetTicks() < blindUntil) {
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
    }
    real(renderer);
}
namespace {
struct Fake {
    int buttons[4]{};
    std::string guid, name;
    bool there = false;
    Fake() {
        const char* path = std::getenv("TEST_PAD");
        std::ifstream file(std::string(path ? path : "") + ".map");
        there = file >> buttons[0] >> buttons[1] >> buttons[2] >> buttons[3] >> guid && std::getline(file >> std::ws, name);
    }
};
const Fake& fake() {
    static const Fake one;
    return one;
}
char place;  // Its address stands for the gamepad.
}
extern "C" int SDL_NumJoysticks() { return fake().there; }
extern "C" SDL_bool SDL_IsGameController(int) { return fake().there ? SDL_TRUE : SDL_FALSE; }
extern "C" SDL_JoystickID SDL_JoystickGetDeviceInstanceID(int) { return 0; }
extern "C" SDL_JoystickID SDL_JoystickInstanceID(SDL_Joystick*) { return 0; }
extern "C" SDL_GameController* SDL_GameControllerOpen(int) { return reinterpret_cast<SDL_GameController*>(&place); }
extern "C" void SDL_GameControllerClose(SDL_GameController*) {}
extern "C" SDL_Joystick* SDL_GameControllerGetJoystick(SDL_GameController*) { return reinterpret_cast<SDL_Joystick*>(&place); }
extern "C" Uint16 SDL_GameControllerGetVendor(SDL_GameController*) { return 0x045e; }
extern "C" Uint16 SDL_GameControllerGetProduct(SDL_GameController*) { return 0x028e; }
extern "C" const char* SDL_JoystickName(SDL_Joystick*) { return fake().name.c_str(); }
extern "C" SDL_JoystickGUID SDL_JoystickGetGUID(SDL_Joystick*) { return SDL_JoystickGetGUIDFromString(fake().guid.c_str()); }
extern "C" SDL_GameControllerButtonBind SDL_GameControllerGetBindForButton(SDL_GameController*, SDL_GameControllerButton button) {
    SDL_GameControllerButtonBind bind{};
    if (button < SDL_CONTROLLER_BUTTON_A || button > SDL_CONTROLLER_BUTTON_Y) return bind;
    bind.bindType = SDL_CONTROLLER_BINDTYPE_BUTTON;
    bind.value.button = fake().buttons[button];
    return bind;
}
extern "C" SDL_PowerState SDL_GetPowerInfo(int* seconds, int* percent) {
    if (seconds) *seconds = -1;
    if (percent) *percent = 73;
    return SDL_POWERSTATE_ON_BATTERY;
}
