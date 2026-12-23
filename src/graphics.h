// The computer's graphics cards, as Vulkan has them.
#pragma once

#include "common.h"

namespace pogue::graphics {

struct Card
{
  std::string name; // empty: there is none
  bool strong = false;   // a card of its own, not part of the processor
  bool pretended = false; // the processor pretends to be one
};
// The one to use: the fast one of two, or the one that saves power
Card Choose(bool saving);

} // namespace pogue::graphics
