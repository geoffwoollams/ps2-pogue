// The settings --set takes. A few have names of their own, for players; core.SECTION/NAME is any of PCSX2's.
#pragma once

#include "common.h"

#include <map>

namespace pogue {

// Takes NAME=VALUE; returns what is wrong with it, or nothing
std::string Set(const std::string& text);
const std::string& Get(const std::string& name);
bool On(const std::string& name);
int PrintSettings();

// Our own fixes for a game (fixes.cpp): NAME=VALUE, with spaces between them, or nothing
std::string FixesFor(const std::string& serial);
// Uses them, but for what the player has set
void UseFixes(const std::string& serial);

// What the core is told: {section, name}: value
using CoreSettings = std::map<std::pair<std::string, std::string>, std::string>;
struct Display
{
  int lines;             // its height in pixels
  double rate;           // pictures a second
  bool strong_graphics;  // a graphics card of its own, not one in the processor
};
CoreSettings CoreOptions(const Display& display);
int ResolutionScale(const Display& display);

} // namespace pogue
