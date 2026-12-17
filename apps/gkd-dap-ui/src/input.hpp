#pragma once

#include <SDL.h>

enum class Action { Up, Down, Left, Right, Confirm, Back, TabLeft, TabRight, Transport, X, Y, Quit, None };
Action inputAction(const SDL_Event& event);
