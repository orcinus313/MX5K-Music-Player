#pragma once

#include "input.hpp"
#include "panel.hpp"

#include <chrono>
#include <set>
#include <utility>

// Darkens the screen while the music goes on. When it went dark by itself, the next button of the player
// lights it again and does nothing else. Holding SELECT also locks the buttons, for a pocket: L2/R2
// change the song in the dark, only SELECT and START light the screen, and the others do nothing. The backlight is switched where the kernel lets the
// player do so. Elsewhere the screen is painted black, which the main loop does while dark() is true.
class Blank {
public:
    enum class Result { Pass, Drop, Woke, Control };
    explicit Blank(Panel& panel) : panel_(panel) {}
    ~Blank() { light(); }
    Blank(const Blank&) = delete;
    Blank& operator=(const Blank&) = delete;

    bool dark() {
        if (off_ && panel_.litByFirmware()) off_ = false;
        return off_;
    }
    void light() {
        panel_.on();
        off_ = waiting_ = false;
    }
    // The device has slept. Whoever wakes it wants to see something.
    void woke() {
        panel_.woke();
        off_ = waiting_ = false;
    }
    void blank(bool lock) {
        off_ = waiting_ = true;
        locked_ = lock;
        settle();
    }
    // SELECT and START together end the player at once, by gptokeyb2. So the backlight stays on until
    // SELECT is let go, or nothing would light it again.
    void settle() {
        if (!waiting_ || holding_) return;
        waiting_ = false;
        panel_.off();
    }
    Result filter(const SDL_Event& event) {
        if (event.type == SDL_CONTROLLERDEVICEREMOVED ||
            (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) {
            holding_ = false;
            swallowed_.clear();
            light();
            return Result::Woke;
        }
        const bool pad = event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_CONTROLLERBUTTONUP;
        const bool key = event.type == SDL_KEYDOWN || event.type == SDL_KEYUP;
        if (!pad && !key)
            return (event.type == SDL_TEXTINPUT || event.type == SDL_TEXTEDITING) && dark() ? Result::Drop : Result::Pass;
        const std::pair<bool, int> code{pad, pad ? static_cast<int>(event.cbutton.button) :
                                                   static_cast<int>(event.key.keysym.scancode)};
        // Some handhelds send this hotkey together with SELECT. It must not end the hold.
        if (pad && event.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE) return dark() ? Result::Drop : Result::Pass;
        const bool select = pad && event.cbutton.button == SDL_CONTROLLER_BUTTON_BACK;
        if (event.type == SDL_CONTROLLERBUTTONUP || event.type == SDL_KEYUP) {
            if (select) {
                // While the screen was drawn nobody asked due(), so the time counts here too.
                late_ = due();
                holding_ = false;
            }
            return swallowed_.erase(code) ? Result::Drop : Result::Pass;
        }
        // SELECT+START still leaves the app when SELECT was held long enough to darken the screen.
        if (holding_ && pad && event.cbutton.button == SDL_CONTROLLER_BUTTON_START) {
            light();
            return Result::Pass;
        }
        if (swallowed_.count(code)) return Result::Drop;
        if (dark()) {
            // Volume and other system keys reach the app too. They must not light the screen.
            if (!select && inputAction(event) == Action::None) return Result::Drop;
            const auto action = inputAction(event);
            if (locked_ && !select && action != Action::Transport) {
                if (action == Action::PreviousSong || action == Action::NextSong) return Result::Control;
                swallowed_.insert(code);
                return Result::Drop;
            }
            holding_ = false;
            swallowed_.insert(code);
            light();
            return Result::Woke;
        }
        holding_ = select;
        if (select) since_ = std::chrono::steady_clock::now();
        fired_ = false;
        return Result::Pass;
    }
    // True once, when SELECT has been held long enough.
    bool due() {
        if (std::exchange(late_, false)) return true;
        if (!holding_ || fired_ || std::chrono::steady_clock::now() - since_ < std::chrono::milliseconds(800))
            return false;
        return fired_ = true;
    }

private:
    Panel& panel_;
    bool off_ = false, waiting_ = false, holding_ = false, fired_ = false, late_ = false;
    bool locked_ = false;  // Counts only while it is dark.
    std::chrono::steady_clock::time_point since_{};
    std::set<std::pair<bool, int>> swallowed_;
};
