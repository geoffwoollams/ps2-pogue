#include "discs.h"

#include "patches.h"

// PCSX2's reader of disc images
#include "PrecompiledHeader.h"
#include "CDVD/CDVDcommon.h"
#include "CDVD/IsoFileFormats.h"
#include "common/Error.h"

#include <zlib.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <vector>

namespace pogue {

namespace {

constexpr int MOST_SECONDS = 20;  // for one image
constexpr size_t MOST_FILES = 20000;
constexpr size_t MOST_DISCS = 32; // in a playlist

constexpr uint32_t SECTOR = 2048;
constexpr uint32_t MOST_PROGRAM = 32 << 20; // the console's memory

const Problem NOT_PLAYSTATION{"not-playstation", "it is not a PlayStation 2 disc"};
const Problem PS1{"ps1-disc", "it is a disc for the first PlayStation"};
const Problem DAMAGED{"damaged", "the disc image is damaged or incomplete"};

// ---- what is on a disc

// SYSTEM.CNF's lines: NAME = VALUE
std::string Line(const std::vector<uint8_t>& text, std::string_view name)
{
  std::string line;
  const auto value = [&]() -> std::string {
    const size_t equals = line.find('=');
    if (equals == line.npos) return {};
    std::string key = Lower(line.substr(0, equals)), rest = line.substr(equals + 1);
    const auto trim = [](std::string& s) {
      s.erase(0, s.find_first_not_of(" \t"));
      s.erase(s.find_last_not_of(" \t") + 1);
    };
    trim(key), trim(rest);
    return key == name ? rest : std::string();
  };
  for (const uint8_t c : text)
  {
    if (c == '\r' || c == '\n' || c == 0)
    {
      if (std::string found = value(); !found.empty()) return found;
      line.clear();
    }
    else line += char(c);
  }
  return value();
}

// cdrom:\DIR\SLES_005.30;1 -> SLES-00530, or nothing
std::string SerialOf(const std::string& boot)
{
  std::string file = boot.substr(0, boot.find(';'));
  file = file.substr(file.find_last_of("\\/:") + 1);
  std::string letters, digits;
  for (const char c : file)
  {
    if (std::isalpha(uint8_t(c)) && digits.empty()) letters += char(std::toupper(uint8_t(c)));
    else if (std::isdigit(uint8_t(c)) && letters.size() == 4) digits += c;
    else if (c != '_' && c != '-' && c != '.') return {};
  }
  return letters.size() == 4 && digits.size() == 5 ? letters + "-" + digits : std::string();
}

uint64_t Hash(const void* data, size_t size, uint64_t hash = 0xcbf29ce484222325)
{
  for (size_t i = 0; i < size; ++i) hash = (hash ^ static_cast<const uint8_t*>(data)[i]) * 0x100000001b3;
  return hash;
}

std::string MakeId(const char* kind, uint64_t hash)
{
  char id[32];
  std::snprintf(id, sizeof id, "%s-%016llX", kind, static_cast<unsigned long long>(hash));
  return id;
}

// The image's sectors, 2048 bytes of each
class Sectors
{
public:
  explicit Sectors(const fs::path& path)
  {
    // PCSX2 would read all of a .gz first, to make an index
    if (Lower(path.extension().string()) == ".gz") good_ = (packed_ = gzopen(path.c_str(), "rbe")) != nullptr;
    else
    {
      Error error;
      good_ = image_.Open(path.string(), &error);
    }
  }
  bool Good() const { return good_; }
  bool Read(uint32_t sector, uint8_t* data)
  {
    if (packed_)
      return sector < MOST_PACKED && gzseek(packed_, z_off_t(sector) * SECTOR, SEEK_SET) >= 0 && gzread(packed_, data, SECTOR) == int(SECTOR);
    if (sector >= image_.GetBlockCount()) return false;
    image_.BeginRead2(sector);
    int got = image_.FinishRead3(data, CDVD_MODE_2048);
#ifdef POGUE_ARMSX2
    // It waits only 2 ms for the disk before it says -2, not ready. (Our own process for this ends after MOST_SECONDS)
    for (; got == -2; got = image_.FinishRead3(data, CDVD_MODE_2048)) usleep(1000);
#endif
    return got == 0;
  }

private:
  static constexpr uint32_t MOST_PACKED = 1 << 18; // half a gigabyte: a game's first files are at the start
  InputIsoFile image_;
  gzFile packed_ = nullptr;
  bool good_ = false;
};

struct Contents
{
  std::string boot, id, region, checksum, problem;
};

Contents ReadContents(const fs::path& path)
{
  Contents contents;
  const auto bad = [&](const Problem& problem) {
    contents.problem = problem.code;
    return contents;
  };
  if (Lower(path.extension().string()) == ".elf")
  {
    // A program for the console without a disc: 32-bit, little-endian, for its processor (MIPS)
    const auto program = ReadFile(path, 64 << 20);
    if (!program || program->size() < 52 || std::memcmp(program->data(), "\x7f" "ELF\1\1", 6) || (*program)[18] != 8 || (*program)[19])
      return bad(NOT_PLAYSTATION);
    contents.id = MakeId("ELF", Hash(program->data(), program->size()));
    return contents;
  }
  Sectors disc(path);
  if (!disc.Good()) return bad(DAMAGED);
  // Enough of ISO 9660 to find SYSTEM.CNF, which every game has
  uint8_t sector[SECTOR + 64], volume[SECTOR];
  const auto number = [](const uint8_t* at) { return uint32_t(at[0]) | at[1] << 8 | at[2] << 16 | uint32_t(at[3]) << 24; };
  if (!disc.Read(16, sector)) return bad(DAMAGED);
  if (std::memcmp(sector + 1, "CD001", 5)) return bad(NOT_PLAYSTATION);
  std::memcpy(volume, sector, SECTOR);
  bool cut = false;
  struct Place { uint32_t start, size; };
  const Place root{number(volume + 156 + 2), number(volume + 156 + 10)};
  const auto find = [&](const Place& folder, const std::string& wanted) -> std::optional<Place> {
    const uint32_t count = std::min<uint32_t>(folder.size / SECTOR + 1, 64);
    for (uint32_t part = 0; part < count; ++part)
    {
      if (!disc.Read(folder.start + part, sector))
      {
        cut = part == 0;
        break;
      }
      for (uint32_t at = 0; at + 34 < SECTOR && sector[at];)
      {
        const uint32_t length = sector[at], name = sector[at + 32];
        if (length < 34 || at + length > SECTOR || 33 + name > length) break;
        const std::string file(reinterpret_cast<char*>(sector + at + 33), name);
        if (Lower(file.substr(0, file.find(';'))) == wanted) return Place{number(sector + at + 2), number(sector + at + 10)};
        at += length;
      }
    }
    return {};
  };
  std::vector<uint8_t> system;
  if (const auto file = find(root, "system.cnf"))
  {
    if (disc.Read(file->start, sector)) system.assign(sector, sector + std::min(file->size, SECTOR));
    else cut = true;
  }
  contents.boot = Line(system, "boot2");
  if (contents.boot.empty())
  {
    if (!Line(system, "boot").empty()) return bad(PS1);
    return bad(cut ? DAMAGED : NOT_PLAYSTATION);
  }
  if (SerialOf(contents.boot).empty())
    contents.id = MakeId("DISC", Hash(volume, SECTOR, Hash(contents.boot.data(), contents.boot.size())));
  // Its picture is for televisions of the country
  if (Lower(Line(system, "vmode")) == "pal") contents.region = "Europe";
  if (HavePatches())
  {
    // Its program: cdrom0:\FOLDER\SLES_123.45;1
    std::string rest = Lower(contents.boot.substr(0, contents.boot.find(';')));
    rest.erase(0, rest.find(':') + 1);
    std::optional<Place> place = root;
    while (place && !rest.empty())
    {
      const size_t end = std::min(rest.find_first_of("\\/"), rest.size());
      if (end) place = find(*place, rest.substr(0, end));
      rest.erase(0, end + 1);
    }
    uint32_t sum = 0, left = place ? place->size / 4 : 0;
    if (left > MOST_PROGRAM / 4) left = 0;
    bool whole = left != 0;
    for (uint32_t part = 0; whole && left; ++part)
    {
      whole = disc.Read(place->start + part, sector);
      for (uint32_t at = 0; at < SECTOR && left; at += 4, --left) sum ^= number(sector + at);
    }
    char text[16];
    std::snprintf(text, sizeof text, "%08X", sum);
    if (whole) contents.checksum = text;
  }
  return contents;
}

// In a process of its own, as these files can be anything: one that breaks the reading takes only that down
Contents ReadSafely(const fs::path& path)
{
  Contents contents;
  contents.problem = DAMAGED.code;
  int ends[2];
  if (pipe2(ends, O_CLOEXEC)) return contents;
  std::fflush(nullptr);
  const pid_t child = fork();
  if (!child)
  {
    close(ends[0]);
    const rlimit memory{rlim_t(4) << 30, rlim_t(4) << 30}, none{0, 0};
    setrlimit(RLIMIT_AS, &memory);
    setrlimit(RLIMIT_CORE, &none);
    const int nowhere = open("/dev/null", O_WRONLY);
    dup2(nowhere, STDERR_FILENO), dup2(nowhere, STDOUT_FILENO);
    alarm(MOST_SECONDS);
    try
    {
      const Contents read = ReadContents(path);
      std::string all;
      for (const std::string& part : {read.problem, read.boot, read.id, read.region, read.checksum})
      {
        all += part.substr(0, 1000);
        all += '\0';
      }
      all += '1';
      [[maybe_unused]] const ssize_t wrote = write(ends[1], all.data(), all.size());
    }
    catch (...)
    {
    }
    _exit(0);
  }
  close(ends[1]);
  std::string all;
  if (child > 0)
  {
    // The child's own alarm ends it; this is for one stuck in the kernel, on a share that is gone
    char part[4096];
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(MOST_SECONDS + 2);
    while (true)
    {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
      pollfd ready{ends[0], POLLIN, 0};
      const int any = left > 0 ? poll(&ready, 1, int(left)) : 0;
      if (any < 0 && errno == EINTR) continue;
      if (any <= 0)
      {
        kill(child, SIGKILL);
        break;
      }
      const ssize_t got = read(ends[0], part, sizeof part);
      if (got <= 0) break;
      all.append(part, size_t(got));
    }
    if (all.empty() && waitpid(child, nullptr, WNOHANG) == 0) kill(child, SIGKILL);
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    if (WIFSIGNALED(status)) std::fprintf(stderr, "reading %s ended with signal %d\n", path.c_str(), WTERMSIG(status));
  }
  close(ends[0]);
  std::vector<std::string> parts(1);
  for (const char c : all)
  {
    if (c) parts.back() += c;
    else parts.emplace_back();
  }
  if (parts.size() == 6 && parts[5].size() == 1)
    contents = {parts[1], parts[2], parts[3], parts[4], parts[0]};
  return contents;
}

// ---- names

struct Known
{
  int number = 0, count = 1;
  std::string first, name, region;
};

// PCSX2's list of games, as text: its own reader would take half a second for it
const std::string& GameIndex()
{
  static const std::string text = [] {
    const auto data = ReadFile(ProgramFolder() / "resources/GameIndex.yaml", 64 << 20);
    return data ? "\n" + std::string(data->begin(), data->end()) : std::string();
  }();
  return text;
}

// `  name: "Shadow Hearts - Covenant [Disc 1 of 2]"` -> what is between the quotes
std::string Field(std::string_view entry, std::string_view name)
{
  const std::string start = "\n  " + std::string(name) + ": \"";
  const size_t at = entry.find(start);
  if (at == entry.npos) return {};
  std::string value;
  for (size_t i = at + start.size(); i < entry.size() && entry[i] != '"' && entry[i] != '\n'; ++i)
  {
    if (entry[i] == '\\' && i + 1 < entry.size()) ++i;
    value += entry[i];
  }
  return value;
}

std::optional<Known> LookUp(const std::string& serial)
{
  const std::string& all = GameIndex();
  const size_t at = serial.empty() ? all.npos : all.find("\n" + serial + ":");
  if (at == all.npos) return {};
  size_t end = at + 1;
  do end = all.find('\n', end + 1);
  while (end != all.npos && end + 1 < all.size() && (all[end + 1] == ' ' || all[end + 1] == '#'));
  const std::string_view entry = std::string_view(all).substr(at, end == all.npos ? all.npos : end - at + 1);
  Known known;
  known.first = serial;
  const std::string english = Field(entry, "name-en"), region = Field(entry, "region");
  known.name = english.empty() ? Field(entry, "name") : english;
  if (known.name.empty()) return {};
  known.region = region.starts_with("PAL") ? "Europe" : region.starts_with("NTSC-U") && region != "NTSC-Unk" ? "America" :
                 region.starts_with("NTSC-J") ? "Japan" : region.starts_with("NTSC-K") ? "Korea" : region.starts_with("NTSC-C") ? "China" :
                 region.starts_with("NTSC-HK") ? "Asia" : "";
  // Name [Disc 1 of 2]
  const size_t bracket = known.name.find(" [Disc ");
  if (int number = 0, count = 0; bracket != known.name.npos && std::sscanf(known.name.c_str() + bracket, " [Disc %d of %d]", &number, &count) == 2 &&
                                 number >= 1 && number <= count && count < 10)
  {
    known.number = number, known.count = count;
    // The first disc has the same name but for its number, and the serial nearest to this one's
    const size_t digit = entry.find(" [Disc ") + 7;
    const size_t open = entry.rfind('"', digit);
    std::string wanted(entry.substr(open, digit - open));
    wanted += "1 of " + std::to_string(count) + "]";
    size_t nearest = all.npos;
    for (size_t found = all.find(wanted); number > 1 && found != all.npos; found = all.find(wanted, found + 1))
    {
      size_t head = found;
      while ((head = all.rfind('\n', head - 1)) != all.npos && head && (all[head + 1] == ' ' || all[head + 1] == '#')) {}
      const std::string other = all.substr(head + 1, all.find(':', head) - head - 1);
      const size_t far = found > at ? found - at : at - found;
      if (other.compare(0, 4, serial, 0, 4) == 0 && (nearest == all.npos || far < nearest)) nearest = far, known.first = other;
    }
    known.name.erase(bracket);
  }
  return known;
}

std::string RegionOf(const std::string& serial)
{
  static const std::map<std::string, std::string> others = {{"SLKA", "Korea"}, {"SCKA", "Korea"}, {"SCAJ", "Asia"}, {"SLAJ", "Asia"}, {"SCCS", "China"}};
  if (serial.size() < 4) return {};
  const auto it = others.find(serial.substr(0, 4));
  if (it != others.end()) return it->second;
  if (serial[0] != 'S') return {};
  return serial[2] == 'U' ? "America" : serial[2] == 'E' ? "Europe" : serial[2] == 'P' ? "Japan" : "";
}

// "Name (Europe) (Disc 2) (NOD)" -> "Name (Europe)" and 2
std::pair<std::string, int> SplitName(const std::string& file)
{
  const std::string lower = Lower(file);
  for (const char* word : {"disc", "disk", "cd"})
  {
    const size_t size = std::strlen(word);
    for (size_t at = lower.find(word); at != lower.npos; at = lower.find(word, at + 1))
    {
      size_t digit = at + size;
      while (digit < lower.size() && (lower[digit] == ' ' || lower[digit] == '_' || lower[digit] == '-')) ++digit;
      const size_t after = digit + 1;
      if (at == 0 || std::isalnum(uint8_t(lower[at - 1])) || digit >= lower.size() || lower[digit] < '1' || lower[digit] > '9' ||
          (after < lower.size() && std::isalnum(uint8_t(lower[after]))))
        continue;
      std::string base = file.substr(0, at);
      base.erase(base.find_last_not_of(" -_([,") + 1);
      return {base, lower[digit] - '0'};
    }
  }
  return {file, 0};
}

// A file's name without what Redump and others add to it
std::string Tidy(const std::string& file)
{
  std::string name;
  int depth = 0;
  for (const char c : SplitName(file).first)
  {
    if (c == '(' || c == '[') ++depth;
    if (!depth) name += c == '_' ? ' ' : c;
    if ((c == ')' || c == ']') && depth) --depth;
  }
  while (name.find("  ") != name.npos) name.erase(name.find("  "), 1);
  name.erase(0, name.find_first_not_of(' '));
  name.erase(name.find_last_not_of(' ') + 1);
  return name.empty() ? file : name;
}

Disc Describe(const fs::path& path, const Contents& contents)
{
  Disc disc;
  disc.path = path;
  disc.serial = SerialOf(contents.boot);
  disc.id = disc.serial.empty() ? contents.id : disc.serial;
  disc.checksum = contents.checksum;
  const std::string file = path.stem().string();
  const int number = SplitName(file).second;
  const std::optional<Known> known = LookUp(disc.serial);
  disc.region = RegionOf(disc.serial);
  if (known && disc.region.empty()) disc.region = known->region;
  if (disc.region.empty()) disc.region = contents.region;
  if (known)
  {
    disc.name = known->name;
    disc.count = known->count;
    disc.set = known->first;
    disc.number = known->number ? known->number : known->count > 1 ? number : 0;
  }
  else
  {
    disc.name = Tidy(file);
    disc.set = disc.id;
    disc.number = number;
    disc.count = std::max(number, 1);
  }
  return disc;
}

// ---- finding the images

bool IsFile(const fs::path& path)
{
  std::error_code error;
  return fs::is_regular_file(path, error);
}

// The files a cue sheet names: they are its tracks, not games of their own
std::vector<std::string> TracksOf(const fs::path& cue)
{
  std::vector<std::string> tracks;
  const auto text = ReadFile(cue, 1 << 20);
  if (!text) return tracks;
  const std::string all(text->begin(), text->end());
  for (size_t at = 0; at < all.size();)
  {
    const size_t end = std::min(all.find_first_of("\r\n", at), all.size());
    std::string line = all.substr(at, end - at);
    at = end + 1;
    line.erase(0, line.find_first_not_of(" \t"));
    if (Lower(line.substr(0, 4)) != "file") continue;
    const size_t open = line.find('"'), close = line.rfind('"');
    if (open == line.npos || close <= open) continue;
    tracks.push_back(fs::path(line.substr(open + 1, close - open - 1)).filename().string());
  }
  return tracks;
}

std::vector<fs::path> ReadPlaylist(const fs::path& path)
{
  std::vector<fs::path> discs;
  const auto text = ReadFile(path, 1 << 16);
  if (!text) return discs;
  std::string all(text->begin(), text->end());
  if (all.compare(0, 3, "\xEF\xBB\xBF") == 0) all.erase(0, 3);
  for (size_t at = 0; at < all.size();)
  {
    const size_t end = std::min(all.find_first_of("\r\n", at), all.size());
    std::string line = all.substr(at, end - at);
    at = end + 1;
    line.erase(0, line.find_first_not_of(" \t"));
    line.erase(line.find_last_not_of(" \t") + 1);
    if (line.empty() || line[0] == '#') continue;
    if (discs.size() < MOST_DISCS) discs.push_back((path.parent_path() / line).lexically_normal());
  }
  return discs;
}

struct Search
{
  std::vector<Disc> discs;
  std::vector<std::vector<Disc>> playlists;
  std::set<fs::path> seen;
  Problem problem;
  size_t files = 0;

  // The most telling problem is the one to report: a disc that is something else before a damaged file
  void Report(const std::string& code)
  {
    const Problem* all[] = {&PS1, &DAMAGED, &NOT_PLAYSTATION};
    for (const Problem* p : all)
    {
      if (problem.code == p->code) return;
      if (code == p->code)
      {
        problem = *p;
        return;
      }
    }
  }

  std::optional<Disc> Read(const fs::path& given)
  {
    fs::path path = given;
    // The game is on the first track; the others are music, which few games have
    if (Lower(given.extension().string()) == ".cue")
    {
      const std::vector<std::string> tracks = TracksOf(given);
      if (!tracks.empty()) path = given.parent_path() / tracks[0];
    }
    if (!IsFile(path))
    {
      Report(DAMAGED.code);
      return {};
    }
    // Each disc of a set is looked for more than once while a game starts
    static std::map<fs::path, Contents> read;
    auto known = read.find(path);
    if (known == read.end()) known = read.emplace(path, ReadSafely(path)).first;
    const Contents& contents = known->second;
    if (!contents.problem.empty())
    {
      Report(contents.problem);
      return {};
    }
    return Describe(path, contents);
  }

  void Add(const fs::path& path)
  {
    const std::string extension = Lower(path.extension().string());
    std::error_code error;
    if (!seen.insert(fs::weakly_canonical(path, error)).second) return;
    if (extension == ".m3u")
    {
      std::vector<Disc> set;
      for (const fs::path& entry : ReadPlaylist(path))
      {
        if (Lower(entry.extension().string()) == ".m3u") continue;
        seen.insert(fs::weakly_canonical(entry, error));
        if (auto disc = Read(entry)) set.push_back(std::move(*disc));
      }
      if (!set.empty()) playlists.push_back(std::move(set));
      else Report(DAMAGED.code);
    }
    else if (auto disc = Read(path)) discs.push_back(std::move(*disc));
  }

  // `like` is for finding the rest of a set: only files whose name starts like that
  void Folder(const fs::path& folder, int depth, const std::string& like = {})
  {
    std::vector<fs::path> files_here, folders;
    std::error_code error;
    fs::directory_iterator entries(folder, fs::directory_options::skip_permission_denied, error);
    for (; !error && entries != fs::directory_iterator(); entries.increment(error))
    {
      std::error_code no;
      if (++files > MOST_FILES) break;
      // A path that isn't UTF-8 couldn't be given as JSON
      if (!ValidUtf8(entries->path().string())) continue;
      if (entries->is_directory(no))
      {
        // A link can lead anywhere, such as a Wine prefix's z: to the whole disk
        if (!entries->is_symlink(no)) folders.push_back(entries->path());
      }
      else if (entries->is_regular_file(no)) files_here.push_back(entries->path());
    }
    std::sort(files_here.begin(), files_here.end());
    std::sort(folders.begin(), folders.end());
    std::set<std::string> tracks;
    const auto starts_alike = [&](const fs::path& path) {
      return like.empty() || SplitName(path.stem().string()).first == like;
    };
    // Playlists first, then what describes a whole disc, then plain images nothing else names
    for (const std::vector<std::string>& kinds : {std::vector<std::string>{".m3u"}, {".cue", ".chd", ".cso", ".zso"}, {".iso", ".bin", ".img", ".mdf", ".gz"}})
    {
      for (const fs::path& file : files_here)
      {
        const std::string extension = Lower(file.extension().string());
        if (std::find(kinds.begin(), kinds.end(), extension) == kinds.end()) continue;
        if (extension == ".cue")
          for (const std::string& track : TracksOf(file)) tracks.insert(Lower(track));
        if (extension == ".m3u" && !like.empty()) continue;
        if (tracks.count(Lower(file.filename().string())) || !starts_alike(file)) continue;
        // Under a megabyte there is no disc
        if (kinds[0] == ".iso" && extension != ".gz" && fs::file_size(file, error) < (1 << 20)) continue;
        Add(file);
      }
    }
    if (depth > 0)
      for (const fs::path& next : folders)
        if (like.empty() || SplitName(next.filename().string()).first == like) Folder(next, depth - 1, like);
  }
};

// The discs of a set are one game, wherever they are
std::vector<Game> Group(std::vector<Disc>& discs)
{
  std::vector<Game> games;
  for (Disc& disc : discs)
  {
    const auto base = [](const Disc& d) { return SplitName(d.path.stem().string()).first; };
    auto same = std::find_if(games.begin(), games.end(), [&](const Game& game) {
      const Disc& first = game.discs[0];
      const bool set = disc.number && first.number &&
                       (disc.set == first.set || (disc.region == first.region && base(disc) == base(first)));
      return set && std::none_of(game.discs.begin(), game.discs.end(), [&](const Disc& d) { return d.number == disc.number; });
    });
    if (same == games.end()) games.push_back({{std::move(disc)}});
    else same->discs.push_back(std::move(disc));
  }
  for (Game& game : games)
  {
    std::stable_sort(game.discs.begin(), game.discs.end(), [](const Disc& a, const Disc& b) { return a.number < b.number; });
    int count = int(game.discs.size());
    for (const Disc& disc : game.discs) count = std::max(count, disc.count);
    for (Disc& disc : game.discs) disc.count = count;
  }
  return games;
}

} // namespace

bool Game::IsProgram() const { return discs[0].id.starts_with("ELF-"); }

fs::path ProgramFolder()
{
  std::error_code error;
  return fs::read_symlink("/proc/self/exe", error).parent_path();
}

std::vector<Game> FindGames(const fs::path& given, Problem* problem)
{
  std::error_code error;
  const fs::path path = fs::absolute(given, error).lexically_normal();
  if (!fs::exists(path, error))
  {
    *problem = {"missing", "there is nothing at " + path.string()};
    return {};
  }
  Search search;
  if (fs::is_directory(path, error)) search.Folder(path, 12);
  else if (!IsFile(path) || !ValidUtf8(path.string()))
  {
    *problem = NOT_PLAYSTATION;
    return {};
  }
  else
  {
    static const char* const kinds[] = {".iso", ".chd", ".cso", ".zso", ".gz", ".cue", ".bin", ".img", ".mdf", ".m3u", ".elf"};
    const std::string extension = Lower(path.extension().string());
    if (std::none_of(std::begin(kinds), std::end(kinds), [&](const char* kind) { return extension == kind; }))
    {
      *problem = {"unsupported-image", "it is not a disc image: .iso, .chd, .cso, .zso, .gz, .cue, .bin, .img, .mdf or .m3u"};
      return {};
    }
    search.Add(path);
  }

  // A disc on its own can have the others beside it, or in folders beside its own
  if (search.discs.size() == 1 && search.playlists.empty() && search.discs[0].number)
  {
    const Disc disc = search.discs[0];
    const std::string like = SplitName(disc.path.stem().string()).first;
    const fs::path folder = disc.path.parent_path();
    if (SplitName(disc.path.stem().string()).second)
    {
      Search others;
      others.seen = search.seen;
      others.Folder(folder, 0, like);
      if (SplitName(folder.filename().string()).second) others.Folder(folder.parent_path(), 1, like);
      for (Disc& other : others.discs)
        if (other.number && other.number != disc.number) search.discs.push_back(std::move(other));
    }
  }
  std::vector<Game> games = Group(search.discs);
  for (std::vector<Disc>& set : search.playlists)
  {
    int number = 0;
    for (Disc& disc : set) disc.number = ++number, disc.count = std::max(disc.count, int(set.size()));
    games.push_back({std::move(set)});
  }
  if (games.empty()) *problem = search.problem.code.empty() ? NOT_PLAYSTATION : search.problem;
  return games;
}

int PrintGames(const std::string& path)
{
  Problem problem;
  const std::vector<Game> games = FindGames(path, &problem);
  if (games.empty()) return Fail(problem.code.c_str(), problem.message);
  Json json;
  json.Open('[');
  for (const Game& game : games)
  {
    const Disc& first = game.discs[0];
    json.Open('{');
    json.Key("path").Text(first.path.string());
    json.Key("name").Text(first.name);
    json.Key("id").Text(first.set);
    json.Key("serial").Text(first.serial);
    json.Key("region").Text(first.region);
    json.Key("discs").Open('[');
    for (const Disc& disc : game.discs) json.Text(disc.path.string());
    json.Close(']');
    json.Key("disc_count").Number(first.count);
    json.Key("patches").Open('[');
    const std::vector<Patch> patches = PatchesFor(first);
    for (const auto& [setting, name] : {std::pair{"widescreen", WIDESCREEN}, std::pair{"no_interlacing", NO_INTERLACING}})
      if (std::any_of(patches.begin(), patches.end(), [&](const Patch& patch) { return patch.name == name; })) json.Text(setting);
    json.Close(']');
    json.Close('}');
  }
  json.Close(']').Print();
  return 0;
}

} // namespace pogue
