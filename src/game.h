// Runs a game in a window until it is closed.
#pragma once

#include "common.h"

#include <SDL3/SDL.h>

namespace pogue {

struct Launch
{
  std::string path, title, bios;
  std::vector<std::string> discs, patches;
  bool windowed = false;
};

// Returns the program's exit status
int Play(const Launch& launch);
SDL_Window* Window();

} // namespace pogue
