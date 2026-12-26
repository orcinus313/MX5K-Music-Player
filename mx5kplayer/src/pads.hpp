#pragma once
// Some systems name the buttons for a port by their place, as on an Xbox pad, whatever is printed on
// them. EmulationStation, the menu of many systems, knows them by their print. Where the two have A and
// B, or X and Y, the other way round, the menu is right.
#include <SDL.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

class Pads {
public:
    explicit Pads(const std::string& root) {
        // What the user has set in the menu comes first.
        files_ = {root + "/userdata/system/configs/emulationstation/es_input.cfg", root + "/storage/.config/emulationstation/es_input.cfg"};
        if (const char* home = std::getenv("HOME")) files_.push_back(root + home + "/.emulationstation/es_input.cfg");
        files_.push_back(root + "/usr/share/emulationstation/es_input.cfg");
    }
    void add(SDL_GameController* pad) {
        auto* joystick = SDL_GameControllerGetJoystick(pad);
        if (!joystick) return;
        char guid[33]{};
        SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(joystick), guid, sizeof guid);
        const char* name = SDL_JoystickName(joystick);
        const auto menu = inMenu(plain(guid), name ? name : "");
        const Exchange each{exchanged(pad, menu, "a", SDL_CONTROLLER_BUTTON_A, "b", SDL_CONTROLLER_BUTTON_B),
                            exchanged(pad, menu, "x", SDL_CONTROLLER_BUTTON_X, "y", SDL_CONTROLLER_BUTTON_Y)};
        pads_[SDL_JoystickInstanceID(joystick)] = each;
        std::printf("Buttons: %s%s%s\n", menu.empty() ? "not in the menu of the system" : "compared with the menu of the system",
                    each.ab ? ", A and B exchanged" : "", each.xy ? ", X and Y exchanged" : "");
    }
    // Gives a button the name that is printed on it.
    void translate(SDL_Event& event) const {
        if (event.type != SDL_CONTROLLERBUTTONDOWN && event.type != SDL_CONTROLLERBUTTONUP) return;
        const auto pad = pads_.find(event.cbutton.which);
        if (pad == pads_.end()) return;
        auto& button = event.cbutton.button;
        if (pad->second.ab && (button == SDL_CONTROLLER_BUTTON_A || button == SDL_CONTROLLER_BUTTON_B))
            button = button == SDL_CONTROLLER_BUTTON_A ? SDL_CONTROLLER_BUTTON_B : SDL_CONTROLLER_BUTTON_A;
        else if (pad->second.xy && (button == SDL_CONTROLLER_BUTTON_X || button == SDL_CONTROLLER_BUTTON_Y))
            button = button == SDL_CONTROLLER_BUTTON_X ? SDL_CONTROLLER_BUTTON_Y : SDL_CONTROLLER_BUTTON_X;
    }

private:
    struct Exchange { bool ab, xy; };
    using Numbers = std::map<std::string, int>;  // The number of each button, by its name in the menu.

    static std::string attribute(const std::string& tag, const std::string& name) {
        const auto at = tag.find(" " + name + "=\"");
        if (at == std::string::npos) return {};
        const auto begin = at + name.size() + 3;
        const auto end = tag.find('"', begin);
        return end == std::string::npos ? "" : tag.substr(begin, end - begin);
    }
    // Newer versions of SDL put a checksum of the name in there.
    static std::string plain(std::string guid) { return guid.size() == 32 ? guid.replace(4, 4, "0000") : guid; }

    // Several gamepads may share a GUID, so the one that has the name too is the best.
    Numbers inMenu(const std::string& guid, const std::string& name) const {
        Numbers best;
        for (const auto& file : files_) {
            std::ifstream in(file);
            std::stringstream all;
            all << in.rdbuf();
            Numbers* into = nullptr;
            Numbers exact, similar;
            for (std::string tag; std::getline(all, tag, '>');) {
                const auto begin = tag.find('<');
                if (begin == std::string::npos) continue;
                tag.erase(0, begin);
                for (char& c : tag) if (c == '\n' || c == '\t' || c == '\r') c = ' ';
                if (tag.rfind("<inputConfig ", 0) == 0) {
                    into = plain(attribute(tag, "deviceGUID")) != guid ? nullptr : attribute(tag, "deviceName") == name ? &exact : &similar;
                    // The first one counts.
                    if (into && !into->empty()) into = nullptr;
                } else if (tag.rfind("</inputConfig", 0) == 0) {
                    into = nullptr;
                } else if (into && tag.rfind("<input ", 0) == 0 && attribute(tag, "type") == "button") {
                    into->emplace(attribute(tag, "name"), std::atoi(attribute(tag, "id").c_str()));
                }
            }
            if (!exact.empty()) return exact;
            if (best.empty()) best = similar;
        }
        return best;
    }
    static bool exchanged(SDL_GameController* pad, const Numbers& menu, const char* one, SDL_GameControllerButton sdlOne,
                          const char* other, SDL_GameControllerButton sdlOther) {
        const auto is = [&](const char* name, SDL_GameControllerButton button) {
            const auto number = menu.find(name);
            const auto bind = SDL_GameControllerGetBindForButton(pad, button);
            return number != menu.end() && bind.bindType == SDL_CONTROLLER_BINDTYPE_BUTTON && bind.value.button == number->second;
        };
        return is(one, sdlOther) && is(other, sdlOne);
    }

    std::vector<std::string> files_;
    std::map<SDL_JoystickID, Exchange> pads_;
};
