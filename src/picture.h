// What is drawn over the game: the menu, the title bar and the frame rate. PCSX2 draws its own interface with ImGui, in
// Vulkan and OpenGL alike; this takes that interface's place (picture.cpp).
#pragma once

#include "common.h"

#include <pogue_overlay.h>

#include <mutex>

namespace pogue::picture {

// The menu is one thread's at a time: the window's thread and the drawing thread hold this while they use it
extern std::timed_mutex g_menu;
// Null takes it away
void SetMenu(PogueOverlay* menu);
void ShowRate(bool show);

} // namespace pogue::picture
