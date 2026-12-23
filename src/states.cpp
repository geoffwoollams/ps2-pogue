#include "states.h"
#include "lan.h"

#include "PrecompiledHeader.h"
#include "VMManager.h"
#include "common/Error.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace pogue::states {

namespace {

fs::path s_folder;
fs::path File(int slot) { return s_folder / ("slot" + std::to_string(slot + 1) + ".p2s"); }
fs::path Adapter(int slot) { return s_folder / ("slot" + std::to_string(slot + 1) + ".lan"); }

bool Write(const fs::path& path)
{
  bool good = true;
  VMManager::SaveState(path.c_str(), false, false, [&](const std::string& reason) {
    Log("error state: %s", reason.c_str());
    good = false;
  });
  return good;
}

} // namespace

void Open(const fs::path& folder)
{
  s_folder = folder;
  std::error_code error;
  fs::remove(s_folder / "now.p2s", error);
}

bool Save(int slot)
{
  // The old one stays until the new one is on the disk
  const fs::path draft = s_folder / "new.p2s";
  std::error_code error;
  bool good = Write(draft);
  const int file = good ? open(draft.c_str(), O_RDONLY | O_CLOEXEC) : -1;
  good = file >= 0 && fsync(file) == 0;
  if (file >= 0) close(file);
  if (good) fs::rename(draft, File(slot), error);
  if (good && !error)
  {
    const std::vector<uint8_t> adapter = lan::Adapter();
    if (adapter.empty()) fs::remove(Adapter(slot), error);
    else WriteFile(Adapter(slot), adapter.data(), adapter.size());
    return true;
  }
  fs::remove(draft, error);
  return false;
}

bool Load(int slot)
{
  std::error_code error;
  if (!fs::exists(File(slot), error)) return false;
  // Should it fail half way, the game goes on from where it was
  const fs::path now = s_folder / "now.p2s";
  if (!Write(now)) return false;
  Error problem;
  const bool worked = VMManager::LoadState(File(slot).c_str(), &problem);
  if (!worked)
  {
    Log("error state %d: %s", slot + 1, problem.GetDescription().c_str());
    if (!VMManager::LoadState(now.c_str(), &problem)) Log("error state: the game starts anew: %s", problem.GetDescription().c_str());
  }
  fs::remove(now, error);
  if (worked) lan::SetAdapter(ReadFile(Adapter(slot), 1 << 20).value_or(std::vector<uint8_t>()));
  return worked;
}

int64_t Time(int slot)
{
  struct stat info;
  return stat(File(slot).c_str(), &info) == 0 ? int64_t(info.st_mtime) : 0;
}

} // namespace pogue::states
