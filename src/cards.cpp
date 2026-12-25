#include "cards.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <atomic>
#include <cstring>
#include <ctime>
#include <mutex>
#include <thread>

namespace pogue::cards {

namespace {

// An 8 MB card: pages of 512 bytes and 16 for finding mistakes, two to a cluster, sixteen to a block
constexpr uint32_t PAGE = 512, SPARE = 16, PAGES = 16384, CLUSTER = 1024, CLUSTERS = PAGES / 2;
constexpr size_t SIZE = size_t(PAGES) * (PAGE + SPARE);
// Where its parts are, as the console's own formatting has them
constexpr uint32_t INDEX = 8, TABLE = 9, FIRST = 41, LAST = 8135, BACKUP_1 = 1023, BACKUP_2 = 1022;
constexpr uint32_t FREE = 0x7FFFFFFF, END = 0xFFFFFFFF;
constexpr char MARK[] = "Sony PS2 Memory Card Format ";

struct Card
{
  std::string path;
  timespec written{}; // the file's time, as of the last look
  bool dirty = false; // changed since it was last sent to the disk
};
std::vector<Card> s_cards;
fs::path s_folder;

} // namespace

void Check(const uint8_t* data, uint8_t* code)
{
  uint8_t columns = 0x77, line_0 = 0x7F, line_1 = 0x7F;
  for (int i = 0; i < 128; ++i)
  {
    const uint8_t b = data[i];
    static const uint8_t masks[] = {0x55, 0x33, 0x0F, 0x00, 0xAA, 0xCC, 0xF0};
    uint8_t parity = 0;
    for (int bit = 0; bit < 7; ++bit)
      if (bit != 3 && __builtin_parity(b & masks[bit])) parity |= uint8_t(1 << bit);
    columns ^= parity;
    if (__builtin_parity(b))
    {
      line_0 ^= uint8_t(~i);
      line_1 ^= uint8_t(i);
    }
  }
  code[0] = columns, code[1] = line_0 & 0x7F, code[2] = line_1;
}

namespace {

// A formatted, empty card
std::vector<uint8_t> NewCard()
{
  std::vector<uint8_t> flat(size_t(PAGES) * PAGE, 0xFF);
  const auto put = [&](size_t at, uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) flat[at + size_t(i)] = uint8_t(value >> (8 * i));
  };
  std::memset(flat.data(), 0, CLUSTER);
  std::memcpy(flat.data(), MARK, sizeof MARK - 1);
  std::memcpy(&flat[0x1C], "1.2.0.0", 7);
  put(0x28, PAGE, 2), put(0x2A, 2, 2), put(0x2C, 16, 2), put(0x2E, 0xFF00, 2);
  put(0x30, CLUSTERS, 4), put(0x34, FIRST, 4), put(0x38, LAST, 4), put(0x3C, 0, 4);
  put(0x40, BACKUP_1, 4), put(0x44, BACKUP_2, 4);
  put(0x50, INDEX, 4);
  std::memset(&flat[0xD0], 0xFF, 32 * 4);
  put(0x150, 2, 1), put(0x151, 0x2B, 1);
  // The clusters of the table, and the table: all free but the first, which has the root folder
  for (uint32_t i = 0; i < 256; ++i) put(INDEX * CLUSTER + i * 4, i < FIRST - TABLE ? TABLE + i : END, 4);
  for (uint32_t i = 0; i < (FIRST - TABLE) * 256; ++i) put(TABLE * CLUSTER + i * 4, i == 0 ? END : i < LAST ? FREE : END, 4);
  // Its two entries: itself and the folder above
  const size_t root = FIRST * CLUSTER;
  std::memset(&flat[root], 0, CLUSTER);
  static const uint8_t time[8] = {0, 0, 0, 0, 1, 1, 0xD0, 0x07}; // 2000-01-01
  for (int entry = 0; entry < 2; ++entry)
  {
    const size_t at = root + size_t(entry) * 512;
    put(at, entry ? 0xA426 : 0x8427, 2);
    put(at + 4, entry ? 0 : 2, 4);
    std::memcpy(&flat[at + 8], time, 8), std::memcpy(&flat[at + 24], time, 8);
    std::memcpy(&flat[at + 64], "..", size_t(entry) + 1);
  }
  std::vector<uint8_t> card(SIZE);
  for (uint32_t page = 0; page < PAGES; ++page)
  {
    const uint8_t* from = &flat[size_t(page) * PAGE];
    uint8_t* to = &card[size_t(page) * (PAGE + SPARE)];
    std::memcpy(to, from, PAGE);
    // Blocks nothing was written to are erased, spare bytes and all
    bool erased = true;
    for (uint32_t i = page / 16 * 16 * PAGE; erased && i < (page / 16 + 1) * 16 * PAGE; ++i) erased = flat[i] == 0xFF;
    if (erased) std::memset(to + PAGE, 0xFF, SPARE);
    else
      for (int part = 0; part < 4; ++part) Check(from + part * 128, to + PAGE + part * 3);
  }
  return card;
}

int s_lock = -1;
std::atomic<bool> s_hang;
std::thread s_sync;
std::atomic<bool> s_syncing;

bool Sync(const std::string& path)
{
  while (s_hang) sleep(1);
  const int file = open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (file < 0) return false;
  const bool good = fsync(file) == 0;
  return close(file) == 0 && good;
}

} // namespace

bool Lock(const fs::path& folder)
{
  s_folder = folder;
  // Held until the program ends
  s_lock = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  return s_lock >= 0 && flock(s_lock, LOCK_EX | LOCK_NB) == 0;
}

bool Prepare(bool second)
{
  for (int slot = 1; slot <= 1 + second; ++slot)
  {
    const std::string path = (s_folder / ("card" + std::to_string(slot) + ".ps2")).string();
    std::error_code error;
    auto old = ReadFile(path, 256 << 20);
    // Whole megabytes, with or without check codes, are a card. What isn't is kept, and the game gets a new one
    if (old && !old->empty() && old->size() % (8 << 20) && old->size() % SIZE)
    {
      Log("warning card %d: not a memory card, kept as %s.damaged", slot, fs::path(path).filename().c_str());
      fs::rename(path, path + ".damaged", error);
      if (error) return false;
      old.reset();
    }
    if (!old || old->empty())
    {
      const std::vector<uint8_t> card = NewCard();
      if (fs::exists(path, error) && fs::file_size(path, error)) return false; // there, but it can't be read
      if (!WriteFile(path, card.data(), card.size())) return false;
    }
    // As it was before this game, should the power go while the console writes: only a card with something on it
    else if (old->size() >= sizeof MARK && !std::memcmp(old->data(), MARK, sizeof MARK - 1))
    {
      const auto before = ReadFile(path + ".before", old->size());
      if ((!before || *before != *old) && !WriteFile(path + ".before", old->data(), old->size())) Log("warning card %d: no copy of it can be kept", slot);
    }
    if (access(path.c_str(), W_OK)) return false;
    struct stat info{};
    stat(path.c_str(), &info);
    s_cards.push_back({path, info.st_mtim, false});
  }
  return true;
}

void Update()
{
  // The last bytes can still be in this program
  std::fflush(nullptr);
  for (Card& card : s_cards)
  {
    struct stat info{};
    if (stat(card.path.c_str(), &info)) continue;
    if (info.st_mtim.tv_sec != card.written.tv_sec || info.st_mtim.tv_nsec != card.written.tv_nsec)
    {
      card.written = info.st_mtim;
      card.dirty = true;
    }
    // Not written to since the last look: the game is done
    else if (card.dirty)
    {
      // On a busy disk this takes a while, and the game shouldn't wait for it
      if (s_syncing) continue;
      if (s_sync.joinable()) s_sync.join();
      card.dirty = false;
      s_syncing = true;
      s_sync = std::thread([path = card.path] {
        const bool good = Sync(path);
        Log(good ? "card: %s is on the disk" : "error %s can't be written to the disk", fs::path(path).filename().c_str());
        s_syncing = false;
      });
    }
  }
}

bool Finish()
{
  static std::mutex s_finishing;
  std::lock_guard lock(s_finishing);
  std::fflush(nullptr);
  if (s_sync.joinable()) s_sync.join();
  bool good = true;
  for (const Card& card : s_cards) good = Sync(card.path) && good;
  return good;
}

void Rescue()
{
  constexpr int MOST_FILES = 4096;
  constexpr long PATIENCE = 700;
  if (s_cards.empty()) return;
  // (fork would wait for malloc's locks)
  const long child = syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0);
  if (child == 0)
  {
    // A stuck thread may hold the lock of a card's file: then this never gets to write it, and is ended by the alarm
    signal(SIGALRM, SIG_DFL);
    for (const int crash : {SIGSEGV, SIGBUS, SIGABRT}) signal(crash, SIG_DFL);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, nullptr);
    alarm(20);
    // It keeps the cards and their lock, but not the window, nor what the launcher reads
    for (int file = 0; file < MOST_FILES; ++file)
    {
      struct stat info;
      if (file != s_lock && (file <= STDERR_FILENO || (fstat(file, &info) == 0 && !S_ISREG(info.st_mode)))) close(file);
    }
    std::fflush(nullptr);
    for (const Card& card : s_cards)
      if (const int file = open(card.path.c_str(), O_RDONLY | O_CLOEXEC); file >= 0) fsync(file), close(file);
    _exit(0);
  }
  for (long waited = 0; child > 0 && waited < PATIENCE && waitpid(pid_t(child), nullptr, WNOHANG) == 0; waited += 10)
  {
    const timespec time{0, 10'000'000};
    nanosleep(&time, nullptr);
  }
}

void Hang() { s_hang = true; }

} // namespace pogue::cards
