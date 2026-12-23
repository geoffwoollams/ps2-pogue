#include "bios.h"

#include <algorithm>
#include <cstring>

namespace pogue {

namespace {

constexpr size_t LEAST = 1 << 20, MOST = 16 << 20;
constexpr size_t WHOLE = 4 << 20; // every console's is this large
constexpr size_t MOST_FILES = 5000;

// The list of files in the ROM
struct Entry
{
  char name[10];
  uint16_t extra;
  uint32_t size;
};
static_assert(sizeof(Entry) == 16);

bool Digits(std::string_view text)
{
  return std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::string RegionOf(char letter)
{
  switch (letter)
  {
    case 'J': return "Japan";
    case 'A': return "America";
    case 'E': return "Europe";
    case 'H': return "Asia";
    case 'C': return "China";
    default: return "";
  }
}

// The files beside a BIOS that were read from the same console: NAME.rom1 or NAME.bin.rom1, in capitals or not
std::vector<fs::path> FilesOf(const fs::path& path)
{
  std::vector<fs::path> files;
  const std::string name = Lower(path.filename().string()), stem = Lower(path.stem().string());
  std::error_code error;
  fs::directory_iterator entries(path.parent_path(), fs::directory_options::skip_permission_denied, error);
  for (size_t count = 0; !error && entries != fs::directory_iterator() && count < MOST_FILES; entries.increment(error), ++count)
  {
    const std::string other = Lower(entries->path().filename().string());
    for (const char* kind : {".rom1", ".rom2", ".erom", ".nvm", ".mec"})
      if (other == stem + kind || other == name + kind) files.push_back(entries->path());
  }
  std::sort(files.begin(), files.end());
  return files;
}

} // namespace

std::optional<Bios> ReadBios(const fs::path& path)
{
  std::error_code error;
  if (!fs::is_regular_file(path, error)) return {};
  const uintmax_t size = fs::file_size(path, error);
  if (error || size < LEAST || size > MOST) return {};
  const auto rom = ReadFile(path, MOST);
  if (!rom) return {};
  const std::vector<uint8_t>& data = *rom;

  // The list starts with RESET, the file at the very start of the ROM
  size_t at = 0;
  const auto entry = [&](size_t offset) {
    Entry e;
    std::memcpy(&e, &data[offset], sizeof e);
    return e;
  };
  for (;; at += sizeof(Entry))
  {
    if (at + sizeof(Entry) > data.size()) return {};
    if (!std::memcmp(&data[at], "RESET\0\0\0\0", 10)) break;
  }
  uint64_t offset = 0;
  std::string text;
  for (; at + sizeof(Entry) <= data.size(); at += sizeof(Entry))
  {
    const Entry e = entry(at);
    if (!e.name[0] || strnlen(e.name, sizeof e.name) == sizeof e.name) break;
    if (!std::strcmp(e.name, "ROMVER") && offset + 14 <= data.size()) text.assign(reinterpret_cast<const char*>(&data[offset]), 14);
    offset += (uint64_t(e.size) + 15) & ~uint64_t(15);
  }
  // 0160EC20011004: version, region, C for a console, date
  if (text.size() != 14 || !Digits(text.substr(0, 4)) || !Digits(text.substr(6))) return {};
  Bios bios;
  bios.path = path;
  bios.id = text;
  bios.version = std::to_string(std::stoi(text.substr(0, 2))) + "." + text.substr(2, 2);
  bios.region = RegionOf(text[4]);
  bios.kind = text[4] == 'T' ? "arcade" : text[4] == 'X' || text[4] == 'P' ? "test" : text[5] == 'C' ? "console" : "development";
  bios.date = text.substr(6, 4) + "-" + text.substr(10, 2) + "-" + text.substr(12, 2);
  bios.complete = data.size() >= WHOLE && offset <= data.size();
  bios.files = FilesOf(path);
  return bios;
}

std::vector<Bios> FindBioses(const fs::path& given, const std::string& region)
{
  std::error_code error;
  const fs::path path = fs::absolute(given, error).lexically_normal();
  std::vector<Bios> all;
  if (fs::is_directory(path, error))
  {
    fs::recursive_directory_iterator entries(path, fs::directory_options::skip_permission_denied, error);
    for (size_t count = 0; !error && entries != fs::recursive_directory_iterator() && count < MOST_FILES; entries.increment(error), ++count)
    {
      if (entries.depth() >= 4) entries.disable_recursion_pending();
      if (ValidUtf8(entries->path().string()))
        if (auto bios = ReadBios(entries->path())) all.push_back(std::move(*bios));
    }
  }
  else if (auto bios = ReadBios(path)) all.push_back(std::move(*bios));
  // One that works, for the region, the newest, with the most of its files
  const auto rank = [&](const Bios& b) { return std::make_tuple(b.Usable(), b.region == region, b.id.substr(0, 4), b.files.size()); };
  std::stable_sort(all.begin(), all.end(), [&](const Bios& a, const Bios& b) {
    return rank(a) != rank(b) ? rank(a) > rank(b) : a.path < b.path;
  });
  return all;
}

int PrintBioses(const std::string& path, const std::string& region)
{
  std::error_code error;
  if (!fs::exists(path, error)) return Fail("missing", "there is nothing at " + path);
  const std::vector<Bios> all = FindBioses(path, region);
  if (all.empty()) return Fail("not-a-bios", "there is no PlayStation 2 BIOS at " + path);
  Json json;
  json.Open('[');
  for (const Bios& bios : all)
  {
    json.Open('{').Key("path").Text(bios.path.string());
    json.Key("name").Text((bios.region.empty() ? bios.kind : bios.region) + " " + bios.version);
    json.Key("id").Text(bios.id).Key("region").Text(bios.region).Key("version").Text(bios.version).Key("date").Text(bios.date);
    json.Key("kind").Text(bios.kind).Key("complete").Bool(bios.complete).Key("usable").Bool(bios.Usable());
    json.Key("files").Open('[');
    for (const fs::path& file : bios.files) json.Text(file.string());
    json.Close(']').Close('}');
  }
  json.Close(']').Print();
  return 0;
}

std::optional<fs::path> PlaceBios(const Bios& bios)
{
  std::error_code error;
  const fs::path folder = DataFolder() / "bios" / bios.id;
  fs::create_directories(folder, error);
  const auto place = [&](const fs::path& from, const std::string& name, bool link) {
    const fs::path to = folder / name;
    if (link)
    {
      fs::remove(to, error);
      fs::create_symlink(from, to, error);
      return !error;
    }
    // The console's own settings: the player's to begin with, and this program's from then on
    if (fs::exists(to, error)) return true;
    const auto data = ReadFile(from, 1 << 16);
    return data && WriteFile(to, data->data(), data->size());
  };
  for (const char* name : {"bios.rom1", "bios.rom2"}) fs::remove(folder / name, error);
  error.clear();
  if (!place(bios.path, "bios.bin", true)) return {};
  for (const fs::path& file : bios.files)
  {
    const std::string kind = Lower(file.extension().string());
    if (kind == ".rom1" || kind == ".rom2") place(file, "bios" + kind, true);
    if (kind == ".nvm" || kind == ".mec") place(file, "bios" + kind, false);
  }
  return folder;
}

} // namespace pogue
