// PCSX2 as this program uses it: the console on a thread of its own, and what the two ask of each other.
#pragma once

#include "common.h"
#include "settings.h"

#include <SDL3/SDL.h>

#include <functional>

namespace pogue::console {

struct Start
{
  fs::path game;        // an image, or a program (.elf)
  bool program = false;
  fs::path bios_folder, cards_folder;
  CoreSettings settings;
  std::vector<std::string> patches; // names of game patches to use
  std::vector<std::string> renderers; // in the order to try: vulkan, opengl, software
  std::string card;     // the Vulkan graphics card's name
  bool fast = false;    // as fast as it goes
  bool lock_step = false; // each frame waits for the window's thread (script.h)
};

// The window it draws in. Before Boot, and whenever its size or display changes
void SetWindow(SDL_Window* window);
// Starts the thread and the game. Returns what went wrong, or nothing
std::string Boot(const Start& start);
// Ends both. The program itself ends with this status should that get stuck, or with 1 if what the player keeps isn't written by then
void Stop(int status = 0);
bool Running();

// Does something on the console's thread, between two frames, and waits for it. False if the console has ended
bool Do(const std::function<void()>& what);
// The same without waiting
void Later(std::function<void()> what);

void SetPaused(bool paused);
void SetFast(bool fast);
void SetVolume(int percent);
// The picture again, with the menu as it is now: for while the game is paused
void Present();
// Of the game alone: as large as `width` and `height` allow. RGBA
struct Picture
{
  uint32_t width = 0, height = 0;
  std::vector<uint32_t> pixels;
};
Picture TakePicture(int width, int height);
bool SavePicture(const Picture& picture, const fs::path& path);
bool ChangeDisc(const fs::path& image);

// With lock_step: waits up to so many milliseconds for the console to finish a frame. True if it did, and then it waits
// until EndTurn
bool BeginTurn(int milliseconds);
void EndTurn();

struct Report
{
  float fps, speed, longest; // pictures a second, percent, milliseconds
  double console, drawing, vector; // how busy each thread is, in percent
  float card;                 // and the graphics card
};
Report Measure();
std::string Renderer();

} // namespace pogue::console
