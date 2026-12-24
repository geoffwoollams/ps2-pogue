// For tests: plays a game by itself, from the file PS2_POGUE_SCRIPT names.
// Its controllers are SDL's virtual ones, which no other program sees.
#pragma once

#include "common.h"

#include <SDL3/SDL_joystick.h>

namespace pogue::script {

// Before SDL starts. False if there is a script and it can't be read
bool Read();
bool Active();
void Start();
// Where one of its controllers is said to be plugged in; empty for any other
std::string SocketOf(SDL_JoystickID joystick);
// The commands due now, at the start of each turn of the main loop: those for the controllers are done here, and `other`
// is called with the rest
void Run(void (*other)(const std::vector<std::string>& words));

} // namespace pogue::script
