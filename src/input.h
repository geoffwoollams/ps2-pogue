// Controllers and the keyboard as the console's controllers.
#pragma once

#include "common.h"

#include <pogue_overlay_sdl3.h>

#include <SDL3/SDL.h>

namespace pogue {

// --player's DEVICE=N. Returns whether it makes sense
bool AddPlayer(const std::string& value);
int PrintControllers();

namespace input {

// How many players there are controllers for: as many as --player names, and at least one
int Players();
// The console's place for a player's controller: the first two in its sockets, or more on adapters (multitaps)
int PlaceOf(int player);
// Before SDL looks for controllers, and after the window has its helper, which has SDL keep to those that are this copy's now
void Share(PogueOverlaySDL3* helper);
void Open(bool rumble);
void Close();

// Whether it is from a device this copy listens to: with --only-players just those that --player names
bool Ours(const SDL_Event& event);
void Event(const SDL_Event& event);
// The menu has the input: nothing is held, and nothing shakes
void LetGo();
// The game has it again: the sticks are where they are
void TakeUp();

// Once a turn of the main loop: shakes the controllers as the game last asked
void Update();
// On the thread the console runs on, once a frame: tells the console what is held
void Feed();

// For scripts: the buttons the console was last told of, as PLAYER:BUTTON, and a game that shakes a controller
std::string Held();
void Ask(int player, float strength);

} // namespace input
} // namespace pogue
