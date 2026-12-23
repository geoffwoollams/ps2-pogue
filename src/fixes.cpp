#include "settings.h"

namespace pogue {

namespace {

// Our own fixes, for faults PCSX2's own list of games (GameIndex.yaml) doesn't mend. One line for each game: the serials it was sold
// under, and what is set as if by --set. What the player sets always wins, so use a named setting rather than core. where there is one
// (but memory_cards, which is read before).
//
// EmuCore/GS/UserHacks turns off PCSX2's own fixes of that kind, so a line with it repeats those of the game that GameIndex.yaml has
// under gsHWFixes. log.txt has "Skipping GS Hardware Fix" for each one that is missing.
struct Fix
{
  const char* serials;
  const char* settings;
};

const Fix FIXES[] = {
  // Gran Turismo 4: in split screen the lower half was torn or black, since PCSX2 guesses wrongly how the game clears its picture.
  // UserHacks_Disable_Safe_Features stops the guessing; the two before it are PCSX2's own fixes, for bleeding edges and for glare.
  // The last two lines of the picture have remains of others at more than 1x, which flicker without the guessing: they are cut off
  {"SCUS-97328 SCUS-90682 SCUS-97563 SCES-51719 SCPS-17001 SCPS-19252 PBPX-95601 SCAJ-30006 SCAJ-30007 SCAJ-30008 SCKA-30001 SCKA-30004",
   "core.EmuCore/GS/UserHacks=true core.EmuCore/GS/UserHacks_HalfPixelOffset=4 core.EmuCore/GS/UserHacks_AutoFlushLevel=1 "
   "core.EmuCore/GS/UserHacks_Disable_Safe_Features=true core.EmuCore/GS/CropBottom=2"
#ifdef POGUE_ARMSX2
   // One more of ARMSX2's own (armsx2_overrides.yaml), for all of these: the game doesn't wait for the graphics card to read back its brightness
   " core.EmuCore/GS/HWDownloadMode=5"
#endif
  },
};

} // namespace

std::string FixesFor(const std::string& serial)
{
  for (const Fix& fix : FIXES)
    if (!serial.empty() && (' ' + std::string(fix.serials) + ' ').find(' ' + serial + ' ') != std::string::npos) return fix.settings;
  return {};
}

} // namespace pogue
