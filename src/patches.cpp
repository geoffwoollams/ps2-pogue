#include "patches.h"

#include "discs.h"

#include <algorithm>
#include <sstream>

namespace pogue {

// By name: the files don't say. Only for showing them in order, so a wrong guess does no harm. The first that fits
static std::string KindOf(const std::string& name)
{
  static const std::pair<const char*, std::vector<const char*>> kinds[] = {
    {"widescreen", {"widescreen", "aspect ratio - "}},
    {"frame rate", {"0 fps", "0fps", "ntsc", "pal60"}},
    {"fix", {"fix", "bug", "glitch", "silentpatch", "failsafe", "correct"}},
    {"cheat", {"cheat", "unlock", "infinite", "unlimited", "invincib", "no time limit", "deck master", "burger king"}},
    {"picture", {"480p", "1080i", "240p", "progressive", "interlac", "high-res", "full frame", "full height", "10:7", "aspect ratio",
                 "blur", "bloom", "filter", "effect", "post-process", "noise", "dither", "depth of field", "fog", "brume", "rain", "flash", "flare",
                 "brightness", "shadow", "particles", "distance", "black bar", "blackbar", "blackborder", "letterbox", "16:9", "upscaling",
                 "graphics", "rgb", "car models", "headlight", "wireframe"}},
  };
  const std::string lower = Lower(name);
  for (const auto& [kind, words] : kinds)
    if (std::any_of(words.begin(), words.end(), [&](const char* word) { return lower.find(word) != lower.npos; })) return kind;
  return "other";
}

static std::string Trim(std::string text)
{
  text.erase(0, std::min(text.find_first_not_of(" \t\r"), text.size()));
  text.erase(text.find_last_not_of(" \t\r") + 1);
  return text;
}

bool HavePatches()
{
  std::error_code error;
  return fs::directory_iterator(DataFolder() / "patches", error) != fs::directory_iterator();
}

// As PCSX2 looks for them: by serial and checksum or by checksum alone, without what is behind //, the first of each name, and
// only what has something to write
std::vector<Patch> PatchesFor(const Disc& disc)
{
  std::vector<Patch> all;
  std::error_code error;
  if (disc.checksum.empty()) return all;
  std::vector<fs::path> files;
  for (const auto& entry : fs::directory_iterator(DataFolder() / "patches", error))
  {
    const std::string file = entry.path().filename().string();
    if (((!disc.serial.empty() && file.starts_with(disc.serial + "_" + disc.checksum)) || file.starts_with(disc.checksum)) && file.ends_with(".pnach"))
      files.push_back(entry.path());
  }
  std::sort(files.begin(), files.end());
  for (const fs::path& file : files)
  {
    const auto data = ReadFile(file, 1 << 20);
    if (!data) continue;
    std::istringstream text(std::string(data->begin(), data->end()));
    Patch patch;
    bool works = false;
    const auto add = [&] {
      const bool known = std::any_of(all.begin(), all.end(), [&](const Patch& other) { return other.name == patch.name; });
      // One that isn't UTF-8 couldn't be told in JSON
      if (works && !patch.name.empty() && !known && ValidUtf8(patch.name)) patch.kind = KindOf(patch.name), all.push_back(patch);
      patch = {}, works = false;
    };
    for (std::string line; std::getline(text, line);)
    {
      line = Trim(line);
      line = line.substr(0, line.find("//"));
      if (line.size() > 2 && line.front() == '[' && line.back() == ']')
      {
        add();
        patch.name = line.substr(1, line.size() - 2);
        continue;
      }
      const size_t equals = line.find('=');
      if (equals == line.npos) continue;
      const std::string key = Trim(line.substr(0, equals)), value = Trim(line.substr(equals + 1));
      if (key == "author") patch.author = value;
      else if (key == "description") patch.description = value;
      else if (key == "comment" && patch.description.empty()) patch.description = value;
      else if (key == "patch") works |= std::count(value.begin(), value.end(), ',') == 4;
      else if (key == "dpatch") works |= std::count(value.begin(), value.end(), ',') > 4;
    }
    add();
  }
  return all;
}

std::vector<Patch> PatchesToChoose(const std::vector<Disc>& discs)
{
  std::vector<Patch> all;
  for (const Disc& disc : discs)
    for (Patch& patch : PatchesFor(disc))
    {
      const bool known = std::any_of(all.begin(), all.end(), [&](const Patch& other) { return other.name == patch.name; });
      if (!known && patch.name != WIDESCREEN && patch.name != NO_INTERLACING) all.push_back(std::move(patch));
    }
  return all;
}

int PrintPatches(const std::string& path)
{
  Problem problem;
  const std::vector<Game> games = FindGames(path, &problem);
  if (games.empty()) return Fail(problem.code.c_str(), problem.message);
  if (games.size() > 1) return Fail("several-games", "there are several games in " + path + ": info gives the path of each");
  Json json;
  json.Open('[');
  for (const Patch& patch : PatchesToChoose(games[0].discs))
  {
    json.Open('{').Key("name").Text(patch.name).Key("description").Text(patch.description).Key("author").Text(patch.author);
    // No name or description says for certain that a patch only mends something, so none is on by itself
    json.Key("kind").Text(patch.kind).Key("default").Bool(false).Close('}');
  }
  json.Close(']').Print();
  return 0;
}

} // namespace pogue
