// Test-only preload: turns "+name" and "-name" lines from a FIFO into gamepad events, and
// the file TEST_CHIP into the mixer control "digital volume" of the sound chip, with
// "Headphone Volume", "HpSpeaker Switch" and "LINEOUT Switch" in files beside it.
#include <SDL.h>

#include <algorithm>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/types.h>
#include <thread>
#include <unistd.h>
#include <time.h>

#include <sound/asound.h>

extern "C" int ioctl(int fd, unsigned long request, ...) noexcept {
    va_list list;
    va_start(list, request);
    void* data = va_arg(list, void*);
    va_end(list);
    const char* chip = std::getenv("TEST_CHIP");
    char path[4096] = {};
    if (chip && _IOC_TYPE(request) == 'U' &&
        readlink(("/proc/self/fd/" + std::to_string(fd)).c_str(), path, sizeof path - 1) > 0 && std::strstr(path, "/controlC0")) {
        if (request == SNDRV_CTL_IOCTL_ELEM_LIST) {
            auto* all = static_cast<snd_ctl_elem_list*>(data);
            const char* names[] = {"DAC Swap", "digital volume", "Headphone Volume", "HpSpeaker Switch", "LINEOUT Switch"};
            all->count = 5;
            all->used = std::min(all->space, 5u);
            for (unsigned i = 0; i < all->used; ++i) {
                all->pids[i].numid = 3 + i;
                std::strcpy(reinterpret_cast<char*>(all->pids[i].name), names[i]);
            }
            return 0;
        }
        if (request == SNDRV_CTL_IOCTL_ELEM_INFO) {
            static_cast<snd_ctl_elem_info*>(data)->value.integer.max = 63;
            return 0;
        }
        auto* value = static_cast<snd_ctl_elem_value*>(data);
        if (value->id.numid < 4 || value->id.numid > 7) return -1;
        const std::string file = value->id.numid == 4 ? chip : std::string(chip) + (value->id.numid == 5 ? ".headphones" : value->id.numid == 6 ? ".speaker" : ".lineout");
        if (request == SNDRV_CTL_IOCTL_ELEM_READ) std::ifstream(file) >> value->value.integer.value[0];
        else std::ofstream(file) << value->value.integer.value[0] << '\n';
        return 0;
    }
    return static_cast<int>(syscall(SYS_ioctl, fd, request, data));
}

// With the file "<TEST_PAD>.slow" the card takes eight seconds to store a file.
extern "C" int fsync(int fd) {
    const char* path = std::getenv("TEST_PAD");
    if (path && access((std::string(path) + ".slow").c_str(), F_OK) == 0) {
        timespec wait{8, 0};
        nanosleep(&wait, nullptr);
    }
    return static_cast<int>(syscall(SYS_fsync, fd));
}

// The file "<TEST_PAD>.id" makes the gamepad of these events one with that vendor and product.
static int padId(int index) {
    const char* path = std::getenv("TEST_PAD");
    std::ifstream file(std::string(path ? path : "") + ".id");
    int id[2] = {};
    return file >> std::hex >> id[0] >> id[1] ? id[index] : 0;
}
extern "C" SDL_GameController* SDL_GameControllerFromInstanceID(SDL_JoystickID) {
    static int pad;
    return padId(0) ? reinterpret_cast<SDL_GameController*>(&pad) : nullptr;
}
extern "C" Uint16 SDL_GameControllerGetVendor(SDL_GameController*) { return static_cast<Uint16>(padId(0)); }
extern "C" Uint16 SDL_GameControllerGetProduct(SDL_GameController*) { return static_cast<Uint16>(padId(1)); }

namespace {
struct Pad {
    Pad() {
        const char* path = std::getenv("TEST_PAD");
        if (!path) return;
        std::thread([path = std::string(path)] {
            for (;;) {
                std::ifstream fifo(path);
                for (std::string line; std::getline(fifo, line);) {
                    if (line.size() < 2) continue;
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
