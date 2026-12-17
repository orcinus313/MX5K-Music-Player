// Test-only preload: turns "+name" and "-name" lines from a FIFO into gamepad events.
#include <SDL.h>

#include <cstdlib>
#include <fstream>
#include <string>
#include <thread>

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
