// What a disc image is: read from its contents, never from its name.
#pragma once

#include "common.h"

namespace pogue {

struct Disc
{
  fs::path path;         // the file the console reads: for a .cue, the track with the game
  std::string serial;    // SLUS-21041; empty for the few discs without one, and for programs
  std::string id;        // the serial, or made from the disc
  std::string checksum;  // of its program, as PCSX2 names game patches after: 77E61C8A
  std::string region;    // America, Europe, Japan, Asia, Korea or China
  std::string name;
  int number = 0;        // in its set; 0 if it isn't known
  int count = 1;         // of the set
  std::string set;       // the id of the set's first disc
};

struct Problem
{
  std::string code;
  std::string message;
};

struct Game
{
  std::vector<Disc> discs; // in order
  bool IsProgram() const;  // an .elf, not a disc
};

// The games at a path: an image, a playlist, or a folder with any of them somewhere inside
std::vector<Game> FindGames(const fs::path& path, Problem* problem);
int PrintGames(const std::string& path);

// The folder this program is in
fs::path ProgramFolder();

} // namespace pogue
