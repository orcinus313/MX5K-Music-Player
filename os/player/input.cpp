#include "input.hpp"

Action inputAction(const SDL_Event& event) {
    if (event.type == SDL_QUIT) return Action::Quit;
    if (event.type == SDL_KEYDOWN) {
        const auto key = event.key.keysym.sym;
        if (event.key.repeat && key != SDLK_UP && key != SDLK_DOWN &&
            key != SDLK_LEFT && key != SDLK_RIGHT) return Action::None;
        switch (key) {
        case SDLK_UP: return Action::Up;
        case SDLK_DOWN: return Action::Down;
        case SDLK_LEFT: return Action::Left;
        case SDLK_RIGHT: return Action::Right;
        case SDLK_RETURN: case SDLK_KP_ENTER: return Action::Confirm;
        case SDLK_ESCAPE: case SDLK_BACKSPACE: return Action::Back;
        case SDLK_q: return Action::TabLeft;
        case SDLK_e: return Action::TabRight;
        case SDLK_SPACE: return Action::Transport;
        case SDLK_x: return Action::X;
        case SDLK_y: return Action::Y;
        case SDLK_F10: return Action::Quit;
        default: return Action::None;
        }
    }
    if (event.type == SDL_CONTROLLERBUTTONDOWN) {
        switch (event.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: return Action::Up;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return Action::Down;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return Action::Left;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return Action::Right;
        case SDL_CONTROLLER_BUTTON_A: return Action::Confirm;
        case SDL_CONTROLLER_BUTTON_B: return Action::Back;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return Action::TabLeft;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return Action::TabRight;
        case SDL_CONTROLLER_BUTTON_START: return Action::Transport;
        case SDL_CONTROLLER_BUTTON_X: return Action::X;
        case SDL_CONTROLLER_BUTTON_Y: return Action::Y;
        case ButtonL2: return Action::PreviousSong;
        case ButtonR2: return Action::NextSong;
        case SDL_CONTROLLER_BUTTON_GUIDE: return Action::Home;
        case ButtonMenu: return Action::Menu;
        default: return Action::None;
        }
    }
    return Action::None;
}

bool Triggers::translate(SDL_Event& event) {
    if (event.type == SDL_CONTROLLERDEVICEREMOVED) {
        for (const int axis : {SDL_CONTROLLER_AXIS_TRIGGERLEFT, SDL_CONTROLLER_AXIS_TRIGGERRIGHT})
            held_.erase({event.cdevice.which, axis});
        return true;
    }
    if (event.type != SDL_CONTROLLERAXISMOTION ||
        (event.caxis.axis != SDL_CONTROLLER_AXIS_TRIGGERLEFT &&
         event.caxis.axis != SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) return true;
    const auto motion = event.caxis;
    const std::pair<SDL_JoystickID, int> trigger{motion.which, motion.axis};
    const bool held = held_.count(trigger) != 0;
    // Two thresholds keep an analog trigger from pressing twice around one of them.
    const bool down = motion.value > (held ? 8000 : 16000);
    if (down == held) return false;
    if (down) held_.insert(trigger);
    else held_.erase(trigger);
    event = {};
    event.type = down ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
    event.cbutton.timestamp = motion.timestamp;
    event.cbutton.which = motion.which;
    event.cbutton.button = motion.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT ? ButtonL2 : ButtonR2;
    event.cbutton.state = down ? SDL_PRESSED : SDL_RELEASED;
    return true;
}
