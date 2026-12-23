// Game patches in the data folder's patches/: PCSX2's .pnach files, which the player brings or Pogue downloads. Nobody has
// checked what is in them.
#pragma once

#include "common.h"

namespace pogue {

struct Disc;

struct Patch
{
  std::string name, description, author;
  std::string kind; // widescreen, frame rate, picture, fix, cheat or other
};

// --set turns these two on; PCSX2 knows them by exactly these names
inline constexpr char WIDESCREEN[] = "Widescreen 16:9", NO_INTERLACING[] = "No-Interlacing";

// If there are any at all. Without, the checksum of a game's program isn't needed
bool HavePatches();
// All that fit a disc's program, those two too
std::vector<Patch> PatchesFor(const Disc& disc);
// The ones --patch takes, for all the game's discs
std::vector<Patch> PatchesToChoose(const std::vector<Disc>& discs);
int PrintPatches(const std::string& path);

} // namespace pogue
