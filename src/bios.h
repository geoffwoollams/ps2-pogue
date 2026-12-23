// The console's BIOS, which the player brings: what a file is, by its contents.
#pragma once

#include "common.h"

namespace pogue {

struct Bios
{
  fs::path path;
  std::string id;      // its ROMVER text: 0160EC20011004
  std::string version; // 1.60
  std::string region;  // America, Europe, Japan, Asia, China
  std::string kind;    // console, or development, arcade, test
  std::string date;    // 2001-10-04
  bool complete = true;
  std::vector<fs::path> files; // that belong to it
  bool Usable() const { return complete && kind == "console"; }
};

std::optional<Bios> ReadBios(const fs::path& path);
// Those at a path, a file or a folder; the best for a region first
std::vector<Bios> FindBioses(const fs::path& path, const std::string& region);
int PrintBioses(const std::string& path, const std::string& region);
// Puts it in a folder of its own among the program's data, as the console writes its clock and settings beside it.
// Returns that folder, in which it is bios.bin, or nothing
std::optional<fs::path> PlaceBios(const Bios& bios);

} // namespace pogue
