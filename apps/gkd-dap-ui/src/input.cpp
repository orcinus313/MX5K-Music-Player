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
        default: return Action::None;
        }
    }
    return Action::None;
}
