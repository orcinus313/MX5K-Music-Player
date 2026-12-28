#pragma once

#include <SDL.h>
#include <chrono>
#include <set>
#include <string>
#include <utility>

enum class Action { Up, Down, Left, Right, Confirm, Back, TabLeft, TabRight, Transport, X, Y, Quit, None, PreviousSong, NextSong, Home, Menu };
Action inputAction(const SDL_Event& event);

// SDL reports L2 and R2 as axes. This turns each pull into one press and one release of a
// button of our own, so that they take the same way as every other button.
constexpr Uint8 ButtonL2 = 200, ButtonR2 = 201, ButtonMenu = 202;
class Triggers {
public:
    // False for movement in between, which is not worth an event.
    bool translate(SDL_Event& event);
private:
    std::set<std::pair<SDL_JoystickID, int>> held_;
};

// Chosen in Settings: A and B, X and Y change places.
inline void swapButtons(SDL_Event& event) {
    if (event.type != SDL_CONTROLLERBUTTONDOWN && event.type != SDL_CONTROLLERBUTTONUP) return;
    switch (event.cbutton.button) {
    case SDL_CONTROLLER_BUTTON_A: event.cbutton.button = SDL_CONTROLLER_BUTTON_B; break;
    case SDL_CONTROLLER_BUTTON_B: event.cbutton.button = SDL_CONTROLLER_BUTTON_A; break;
    case SDL_CONTROLLER_BUTTON_X: event.cbutton.button = SDL_CONTROLLER_BUTTON_Y; break;
    case SDL_CONTROLLER_BUTTON_Y: event.cbutton.button = SDL_CONTROLLER_BUTTON_X; break;
    default: break;
    }
}

// Holding one button does something else than pressing it, so a press counts when the
// button is let go.
class Hold {
public:
    explicit Hold(int ms = 500) : ms_(ms) {}
    // True while the event has to wait; pressed is set when a short press is complete.
    bool take(const SDL_Event& event, Uint8 button, bool& pressed) {
        pressed = false;
        if (event.type == SDL_CONTROLLERDEVICEREMOVED ||
            (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) held_ = false;
        const bool down = event.type == SDL_CONTROLLERBUTTONDOWN;
        if ((!down && event.type != SDL_CONTROLLERBUTTONUP) || event.cbutton.button != button) return false;
        if (down) {
            held_ = true;
            press_ = event;
        } else if (held_) {
            // While the screen was drawn nobody asked due(), so the time counts here too: that between the two
            // events, for a short press during a slow picture is still a short one.
            late_ = event.cbutton.timestamp - press_.cbutton.timestamp >= static_cast<Uint32>(ms_);
            held_ = false;
            pressed = !late_;
        }
        return true;
    }
    const SDL_Event& press() const { return press_; }
    // Another button was pressed meanwhile, so that this one does nothing any more.
    void cancel() { held_ = false; }
    // True once, when the button has been held long enough.
    bool due() {
        if (std::exchange(late_, false)) return true;
        if (!held_ || SDL_GetTicks() - press_.cbutton.timestamp < static_cast<Uint32>(ms_)) return false;
        held_ = false;
        return true;
    }
private:
    const int ms_;
    bool held_ = false, late_ = false;
    SDL_Event press_{};
};

// Holding up or down on the gamepad goes on through a list, left or right along the position.
class Repeat {
public:
    // Every other button, and letting go, ends it.
    void stop(const SDL_Event& event) {
        if (event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_CONTROLLERDEVICEREMOVED ||
            (event.type == SDL_CONTROLLERBUTTONUP && event.cbutton.button == press_.cbutton.button) ||
            (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) held_ = false;
    }
    void start(const SDL_Event& event) {
        if (event.type != SDL_CONTROLLERBUTTONDOWN || event.cbutton.button < SDL_CONTROLLER_BUTTON_DPAD_UP ||
            event.cbutton.button > SDL_CONTROLLER_BUTTON_DPAD_RIGHT) return;
        held_ = true;
        press_ = event;
        next_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
    }
    void end() { held_ = false; }
    const SDL_Event& press() const { return press_; }
    bool sideways() const { return press_.cbutton.button >= SDL_CONTROLLER_BUTTON_DPAD_LEFT; }
    bool due() {
        const auto now = std::chrono::steady_clock::now();
        if (!held_ || now < next_) return false;
        next_ = now + std::chrono::milliseconds(sideways() ? 120 : 80);
        return true;
    }
    // How long the main loop may sleep.
    int wait(int longest) const {
        if (!held_) return longest;
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(next_ - std::chrono::steady_clock::now()).count();
        return left < 1 ? 1 : left < longest ? static_cast<int>(left) : longest;
    }
private:
    bool held_ = false;
    SDL_Event press_{};
    std::chrono::steady_clock::time_point next_{};
};
