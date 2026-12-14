// Written by NFG.
#pragma once

// Tells host/button_prompts.hpp which device the player touches, from SDL events.

#include "button_prompts.hpp"

#include <SDL.h>

namespace nocturne::prompts {

inline Family family_of(SDL_GameController *pad) {
    switch (pad ? SDL_GameControllerGetType(pad) : SDL_CONTROLLER_TYPE_UNKNOWN) {
    case SDL_CONTROLLER_TYPE_XBOX360:
    case SDL_CONTROLLER_TYPE_XBOXONE:
    case SDL_CONTROLLER_TYPE_AMAZON_LUNA:   // these three print A, B, X and Y where an Xbox pad does
    case SDL_CONTROLLER_TYPE_GOOGLE_STADIA:
    case SDL_CONTROLLER_TYPE_NVIDIA_SHIELD: return Family::Xbox;
    case SDL_CONTROLLER_TYPE_PS3: return Family::PS3;
    case SDL_CONTROLLER_TYPE_PS4: return Family::PS4;
    case SDL_CONTROLLER_TYPE_PS5: return Family::PS5;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return Family::Nintendo;
    default: return Family::Generic;
    }
}

// True when the prompts on screen need drawing again. Moving the mouse does not count: a nudged mouse must not take the
// icons away from someone on a controller. A stick counts once it is pushed well past its rest position.
inline bool note_event(const SDL_Event &e) {
    switch (e.type) {
    case SDL_KEYDOWN:
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEWHEEL: return used_keyboard();
    case SDL_CONTROLLERAXISMOTION:
        if (e.caxis.value > -16000 && e.caxis.value < 16000) return false;
        return used_controller(family_of(SDL_GameControllerFromInstanceID(e.caxis.which)));
    case SDL_CONTROLLERBUTTONDOWN:
        detail::g_nintendo_by_position.store(SDL_GetHintBoolean(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, SDL_TRUE) == SDL_FALSE,
                                             std::memory_order_relaxed);
        return used_controller(family_of(SDL_GameControllerFromInstanceID(e.cbutton.which)));
    default: return false;
    }
}

}  // namespace nocturne::prompts
