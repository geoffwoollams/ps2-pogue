#include "netconf.h"
#include "cards.h"

#include <array>
#include <cstdlib>
#include <cstring>

namespace pogue::netconf {

namespace {

using Bytes = std::vector<uint8_t>;
using Id = std::array<uint8_t, 8>;

// Gran Turismo 4
constexpr char GAMES[] = " SCUS-97328 SCUS-90682 SCUS-97563 SCES-51719 SCPS-17001 SCPS-19252 PBPX-95601 SCAJ-30006 SCAJ-30007 SCAJ-30008 SCKA-30001 SCKA-30004 ";

constexpr char FOLDER[] = "BWNETCNF";
constexpr uint32_t PAGE = 512, SPARE = 16, CLUSTER = 1024, ENTRY = 512;
constexpr uint32_t FREE = 0x7FFFFFFF, END = 0xFFFFFFFF, USED = 0x80000000;
constexpr uint32_t EXISTS = 0x8000, IS_FOLDER = 0x20;

uint32_t Get(const uint8_t* at, int bytes = 4)
{
  uint32_t value = 0;
  for (int i = bytes; i-- > 0;) value = value << 8 | at[i];
  return value;
}

void Put(uint8_t* at, uint32_t value, int bytes = 4)
{
  for (int i = 0; i < bytes; ++i) at[i] = uint8_t(value >> (8 * i));
}

// A memory card's file system. Anything unexpected makes it bad, and then nothing is written
class Card
{
public:
  explicit Card(Bytes& data) : data_(data), page_(data.size() % (PAGE + SPARE) ? PAGE : PAGE + SPARE)
  {
    if (data_.size() < 64 * page_ || std::memcmp(data_.data(), "Sony PS2 Memory Card Format ", 28)) return;
    const uint8_t* const head = data_.data();
    if (Get(head + 0x28, 2) != PAGE || Get(head + 0x2A, 2) != 2) return;
    clusters_ = uint32_t(data_.size() / page_ / 2);
    first_ = Get(head + 0x34), last_ = Get(head + 0x38);
    for (int i = 0; i < 32; ++i) index_[size_t(i)] = Get(head + 0x50 + i * 4);
    good_ = Get(head + 0x30) <= clusters_ && first_ < clusters_ && last_ <= clusters_ - first_ && Get(head + 0x3C) == 0;
  }
  bool Good() const { return good_; }
  void Refuse() { good_ = false; }

  Bytes Read(uint32_t cluster) { return ReadAt(first_ + cluster); }
  void Write(uint32_t cluster, const Bytes& data) { WriteAt(first_ + cluster, data); }

  uint32_t Next(uint32_t cluster)
  {
    const auto [table, at] = Place(cluster);
    return good_ ? Get(ReadAt(table).data() + at) : END;
  }
  void SetNext(uint32_t cluster, uint32_t next)
  {
    const auto [table, at] = Place(cluster);
    if (!good_) return;
    Bytes data = ReadAt(table);
    Put(data.data() + at, next);
    WriteAt(table, data);
  }

  std::vector<uint32_t> Chain(uint32_t cluster)
  {
    std::vector<uint32_t> chain;
    while (good_)
    {
      if (cluster >= last_ || chain.size() > last_) { good_ = false; break; }
      chain.push_back(cluster);
      const uint32_t next = Next(cluster);
      if (next == END) break;
      if (!(next & USED)) good_ = false;
      cluster = next & ~USED;
    }
    return chain;
  }

  std::vector<uint32_t> Take(size_t count)
  {
    std::vector<uint32_t> found;
    for (uint32_t i = 0; good_ && i < last_ && found.size() < count; ++i)
      if (Next(i) == FREE) found.push_back(i);
    if (found.size() < count) good_ = false;
    for (const uint32_t i : found) SetNext(i, END);
    return good_ ? found : std::vector<uint32_t>(count);
  }

private:
  Bytes ReadAt(uint32_t cluster)
  {
    Bytes data(CLUSTER);
    if (cluster >= clusters_) good_ = false;
    for (uint32_t i = 0; good_ && i < 2; ++i) std::memcpy(&data[i * PAGE], &data_[size_t(cluster * 2 + i) * page_], PAGE);
    return data;
  }
  void WriteAt(uint32_t cluster, const Bytes& data)
  {
    if (cluster >= clusters_) good_ = false;
    for (uint32_t i = 0; good_ && i < 2; ++i)
    {
      uint8_t* const to = &data_[size_t(cluster * 2 + i) * page_];
      std::memcpy(to, &data[i * PAGE], PAGE);
      if (page_ == PAGE) continue;
      std::memset(to + PAGE, 0, SPARE);
      for (uint32_t part = 0; part < 4; ++part) cards::Check(to + part * 128, to + PAGE + part * 3);
    }
  }
  std::pair<uint32_t, uint32_t> Place(uint32_t cluster)
  {
    const uint32_t part = cluster / 256;
    if (part / 256 >= index_.size()) { good_ = false; return {}; }
    const Bytes list = ReadAt(index_[part / 256]);
    return {Get(&list[part % 256 * 4]), cluster % 256 * 4};
  }

  Bytes& data_;
  const uint32_t page_;
  uint32_t clusters_ = 0, first_ = 0, last_ = 0;
  std::array<uint32_t, 32> index_{};
  bool good_ = false;
};

// The number each console has, as PCSX2 tells it to the game (cdvdReadILinkID, and what it does without one)
Id ConsoleId(const fs::path& bios, const std::string& bios_id)
{
  const Id common = {0x00, 0xAC, 0xFF, 0xFF, 0xFF, 0xFF, 0xB9, 0x86};
  const auto settings = ReadFile(bios / "bios.nvm", 1 << 16);
  if (!settings || settings->size() < 1024 || bios_id.size() < 4) return common;
  const bool later = std::atoi(bios_id.substr(0, 4).c_str()) >= 170;
  const Bytes none(16);
  if (!std::memcmp(settings->data() + (later ? 0x2C0 : 0x310), none.data(), 16)) return common;
  Id id;
  std::memcpy(id.data(), settings->data() + (later ? 0x1E0 : 0x1C0), 8);
  return id[2] || id[3] ? id : common;
}

// These files are for one console: every two bytes are turned round and rotated, by numbers its Id is made of
Bytes Lock(const std::string& text, const Id& id)
{
  std::array<int, 24> turns;
  for (size_t i = 0; i < id.size(); ++i) turns[i * 3] = (id[i] >> 5) + 1, turns[i * 3 + 1] = (id[i] >> 2 & 7) + 1, turns[i * 3 + 2] = (id[i] & 3) + 1;
  Bytes out(text.begin(), text.end());
  for (size_t i = 0; i < out.size(); i += 2)
  {
    const int turn = turns[i / 2 % 24], bytes = i + 1 < out.size() ? 2 : 1, bits = bytes * 8;
    const uint32_t value = ~Get(&out[i], bytes) & ((1u << bits) - 1);
    Put(&out[i], value << turn | value >> (bits - turn), bytes);
  }
  return out;
}

struct File
{
  std::string name;
  Bytes data;
};

// An address by DHCP, which lan.cpp answers. A console takes no file without the first line
std::vector<File> Files(const Id& id)
{
  const std::string first = "# <Sony Computer Entertainment Inc.>\n\n";
  const auto plain = [](const std::string& text) { return Bytes(text.begin(), text.end()); };
  return {
    {FOLDER, plain("0,1,net000.cnf,Combination1\n1,1,ifc000.dat,LAN\n2,1,dev000.dat,SCE/Ethernet (Network Adaptor)\n")},
    {"net000.cnf", plain(first + "interface \"ifc000.dat + dev000.dat\" \"ifc000.dat\" \"dev000.dat\"\n")},
    {"ifc000.dat", Lock(first + "type nic\ndhcp\n", id)},
    {"dev000.dat", Lock(first + "type nic\nvendor \"SCE\"\nproduct \"Ethernet (Network Adaptor)\"\nphy_config auto\n", id)},
  };
}

void PutEntry(uint8_t* at, uint32_t mode, uint32_t length, uint32_t cluster, uint32_t parent_entry, const std::string& name)
{
  static const uint8_t time[8] = {0, 0, 0, 0, 1, 1, 0xD0, 0x07}; // 2000-01-01
  std::memset(at, 0, ENTRY);
  Put(at, mode, 2), Put(at + 4, length), std::memcpy(at + 8, time, 8), Put(at + 16, cluster), Put(at + 20, parent_entry), std::memcpy(at + 24, time, 8);
  std::memcpy(at + 64, name.data(), name.size());
}

struct Found
{
  uint32_t cluster, length; // of what it is
};

std::string NameOf(const uint8_t* entry) { return std::string(reinterpret_cast<const char*>(entry + 64), strnlen(reinterpret_cast<const char*>(entry + 64), 32)); }

std::optional<Found> Find(Card& card, const Found& folder, const std::string& name)
{
  const auto chain = card.Chain(folder.cluster);
  for (uint32_t i = 0; card.Good() && i < folder.length && i / 2 < chain.size(); ++i)
  {
    const Bytes data = card.Read(chain[i / 2]);
    const uint8_t* const entry = &data[i % 2 * ENTRY];
    if (Get(entry, 2) & EXISTS && NameOf(entry) == name) return Found{Get(entry + 16), Get(entry + 4)};
  }
  return {};
}

void AddFolder(Card& card, uint32_t entries, const std::vector<File>& files)
{
  // Its place in the root folder: at the end
  auto root = card.Chain(0);
  // It says it is longer than it is
  if (entries > root.size() * 2) card.Refuse();
  if (!card.Good()) return;
  if (entries / 2 >= root.size())
  {
    const uint32_t more = card.Take(1)[0];
    card.SetNext(root.back(), more | USED);
    root.push_back(more);
    card.Write(more, Bytes(CLUSTER));
  }
  const uint32_t count = uint32_t(files.size()) + 2;
  const auto folder = card.Take((count + 1) / 2);
  for (size_t i = 0; i + 1 < folder.size(); ++i) card.SetNext(folder[i], folder[i + 1] | USED);
  Bytes data((count + 1) / 2 * CLUSTER);
  PutEntry(&data[0], 0x8427, 0, 0, entries, "."), PutEntry(&data[ENTRY], 0x8427, 0, 0, 0, "..");
  for (size_t i = 0; i < files.size(); ++i)
  {
    const uint32_t at = card.Take(1)[0];
    Bytes whole = files[i].data;
    PutEntry(&data[(i + 2) * ENTRY], 0x8497, uint32_t(whole.size()), at, 0, files[i].name);
    whole.resize(CLUSTER);
    card.Write(at, whole);
  }
  for (size_t i = 0; i < folder.size(); ++i) card.Write(folder[i], Bytes(data.begin() + long(i * CLUSTER), data.begin() + long((i + 1) * CLUSTER)));
  Bytes last = card.Read(root[entries / 2]);
  PutEntry(&last[entries % 2 * ENTRY], 0x8427, count, folder[0], 0, FOLDER);
  card.Write(root[entries / 2], last);
  Bytes start = card.Read(0);
  Put(&start[4], entries + 1);
  card.Write(0, start);
}

} // namespace

void Add(const std::string& serial, const fs::path& path, const fs::path& bios, const std::string& bios_id)
{
  if (serial.empty() || !std::strstr(GAMES, (" " + serial + " ").c_str())) return;
  auto data = ReadFile(path, 256 << 20);
  if (!data) return;
  Card card(*data);
  if (!card.Good()) return;
  const Found root{0, Get(&card.Read(0)[4])};
  if (root.length < 2 || root.length > 1024) return;
  const auto files = Files(ConsoleId(bios, bios_id));
  if (const auto folder = Find(card, root, FOLDER); !folder) AddFolder(card, root.length, files);
  else
  {
    // One of a console's has an icon, one from here none and these two lists: its rest is made anew if the player has another BIOS now
    if (Find(card, *folder, "icon.sys")) return;
    bool same = true;
    for (const File& file : files)
    {
      const auto there = Find(card, *folder, file.name);
      if (!there || there->length != file.data.size()) return;
      Bytes whole = file.data;
      whole.resize(CLUSTER);
      if (card.Read(there->cluster) == whole) continue;
      if (&file < &files[2]) return;
      same = false;
      card.Write(there->cluster, whole);
    }
    if (same) return;
  }
  if (!card.Good()) Log("warning card: no room for a network configuration, or not in order");
  else if (WriteFile(path, data->data(), data->size(), true)) Log("card: a network configuration is on it now");
}

} // namespace pogue::netconf
