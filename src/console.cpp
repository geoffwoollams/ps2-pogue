#include "console.h"

#include "cards.h"
#include "discs.h"
#include "input.h"
#include "script.h"
#include "watch.h"

#include "PrecompiledHeader.h"
#include "CDVD/CDVD.h"
#include "CDVD/CDVDcommon.h"
#include "Config.h"
#include "GS/GS.h"
#include "Host.h"
#include "ImGui/ImGuiManager.h"
#include "Input/InputManager.h"
#include "MTGS.h"
#include "MTVU.h"
#include "PerformanceMetrics.h"
#include "R5900.h"
#include "SIO/Memcard/MemoryCardFile.h"
#include "SPU2/spu2.h"
#include "VMManager.h"

#include "common/Console.h"
#include "common/Error.h"
#include "common/Image.h"
#include "common/MemorySettingsInterface.h"
#include "common/ProgressCallback.h"
#include "common/WindowInfo.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <deque>
#include <fstream>
#include <mutex>
#include <random>
#include <thread>
#include <utility>

namespace pogue::console {

namespace {

using Clock = std::chrono::steady_clock;

std::thread s_thread;
std::thread::id s_id;
MemorySettingsInterface s_settings;

std::mutex s_lock; // for all of these
std::condition_variable s_to_console, s_to_window;
std::deque<std::function<void()>> s_queue;
bool s_booted, s_ended, s_stop, s_lock_step, s_turn;
std::string s_problem;
WindowInfo s_window;

std::atomic<float> s_display_rate{60};
std::atomic<bool> s_presenting;
std::atomic<uint64_t> s_alive; // when the console was last seen to do something
void (*s_look)(uint64_t waited);
std::string s_last_error; // the console's thread
bool s_cold; // and this: no game has begun yet, nor a state been loaded

// The window's thread waits, and still sees when the player wants out
template <typename Ready>
void WaitForConsole(std::unique_lock<std::mutex>& lock, Ready ready)
{
  const uint64_t start = watch::Now();
  while (!s_to_window.wait_for(lock, std::chrono::milliseconds(100), ready))
  {
    if (!s_look) continue;
    lock.unlock();
    s_look(watch::Now() - start);
    lock.lock();
  }
}

bool RunQueue()
{
  s_alive = watch::Now();
  bool any = false;
  while (true)
  {
    std::function<void()> next;
    {
      std::lock_guard lock(s_lock);
      if (s_queue.empty()) return any;
      next = std::move(s_queue.front());
      s_queue.pop_front();
    }
    next();
    any = true;
  }
}

// Once a frame, from PCSX2
void EveryFrame()
{
  if (s_lock_step)
  {
    std::unique_lock lock(s_lock);
    s_turn = true;
    s_to_window.notify_all();
    while (s_turn && !s_stop)
    {
      if (s_queue.empty()) s_to_console.wait(lock);
      lock.unlock();
      RunQueue();
      lock.lock();
    }
  }
  RunQueue();
  input::Feed();
  static Clock::time_point looked = Clock::now();
  if (Clock::now() - looked > std::chrono::seconds(1))
  {
    cards::Update();
    looked = Clock::now();
  }
}

void PutSettings(const Start& start, const std::string& renderer)
{
  auto lock = Host::GetSettingsLock();
  for (const auto& [name, value] : start.settings) s_settings.SetStringValue(name.first.c_str(), name.second.c_str(), value.c_str());
  const GSRendererType type = renderer == "vulkan" ? GSRendererType::VK : renderer == "opengl" ? GSRendererType::OGL : GSRendererType::SW;
  s_settings.SetIntValue("EmuCore/GS", "Renderer", int(type));
  s_settings.SetStringValue("EmuCore/GS", "Adapter", start.card.c_str());
}

std::string BootOnThread(const Start& start)
{
  if (!VMManager::Internal::CPUThreadInitialize()) return s_last_error.empty() ? "there isn't enough memory" : s_last_error;
#ifdef POGUE_ARMSX2
  GSSetPortraitRenderTopAlign(false); // for telephones: the picture was at the top of a window that is taller than wide
#endif
  std::string problem = "nothing can draw it";
  for (const std::string& renderer : start.renderers)
  {
    PutSettings(start, renderer);
    VMManager::ApplySettings();
    VMBootParameters parameters;
    if (start.program) parameters.elf_override = start.game.string(), parameters.source_type = CDVD_SourceType::NoDisc;
    else parameters.filename = start.game.string(), parameters.source_type = CDVD_SourceType::Iso;
    parameters.start_unlimited = start.fast;
    Error error;
    if (VMManager::Initialize(parameters, &error) == VMBootResult::StartupSuccess)
    {
      s_cold = true;
      VMManager::SetState(VMState::Running);
      return {};
    }
    problem = error.GetDescription();
    Log("warning %s: %s", renderer.c_str(), problem.c_str());
  }
  return problem;
}

// PCSX2 writes the console's settings only when the graphics have closed, which can take long or never end
bool Keep(const fs::path& settings)
{
  FileMcd_EmuClose();
  cdvdSaveNVRAM();
  const int file = open(settings.c_str(), O_RDWR | O_CLOEXEC);
  struct stat info{};
  bool good = file >= 0 && fstat(file, &info) == 0 && info.st_size >= 1024 && fsync(file) == 0;
  if (file >= 0) close(file);
  if (!good) Log("error the console's settings can't be written to %s", settings.c_str());
  return cards::Finish() && good;
}

void Main(Start start)
{
  s_id = std::this_thread::get_id();
  const std::string problem = BootOnThread(start);
  {
    std::lock_guard lock(s_lock);
    s_problem = problem;
    s_booted = problem.empty();
    s_ended = !s_booted;
    watch::Reached(s_booted ? watch::Stage::Playing : watch::Stage::Closing);
    s_to_window.notify_all();
  }
  while (problem.empty())
  {
    RunQueue();
    {
      std::unique_lock lock(s_lock);
      if (s_stop) break;
      if (VMManager::GetState() == VMState::Paused)
      {
        s_to_console.wait_for(lock, std::chrono::milliseconds(500), [] { return s_stop || !s_queue.empty(); });
        lock.unlock();
        cards::Update();
        continue;
      }
    }
    const VMState state = VMManager::GetState();
    if (state == VMState::Running) VMManager::Execute();
    else if (state == VMState::Resetting) VMManager::Reset();
    else break;
  }
  {
    std::lock_guard lock(s_lock);
    s_ended = true;
    s_queue.clear();
    s_to_window.notify_all();
  }
  if (problem.empty())
  {
    watch::Reached(watch::Stage::Keeping);
    if (Keep(start.bios_folder / "bios.nvm"))
    {
      watch::Reached(watch::Stage::Kept);
      // Not reached if one of the two threads is stuck
      if (THREAD_VU1) vu1Thread.WaitVU();
      MTGS::RunOnGSThread([] { watch::Reached(watch::Stage::Closing); });
    }
    VMManager::Shutdown(false);
  }
  VMManager::Internal::CPUThreadShutdown();
}

void OnLog(LOGLEVEL level, ConsoleColors, std::string_view message)
{
  Log("%s%.*s", level == LOGLEVEL_ERROR ? "error core: " : level == LOGLEVEL_WARNING ? "warning core: " : "core: ", int(message.size()), message.data());
}

} // namespace

void SetWindow(SDL_Window* window)
{
  WindowInfo info;
  int width = 0, height = 0;
  SDL_GetWindowSizeInPixels(window, &width, &height);
  info.surface_width = u32(std::max(width, 1)), info.surface_height = u32(std::max(height, 1));
  info.surface_scale = SDL_GetWindowDisplayScale(window);
  const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
  if (mode && mode->refresh_rate > 0) s_display_rate = mode->refresh_rate;
  info.surface_refresh_rate = s_display_rate;
  const SDL_PropertiesID all = SDL_GetWindowProperties(window);
  const std::string_view driver = SDL_GetCurrentVideoDriver();
  if (driver == "wayland")
  {
    info.type = WindowInfo::Type::Wayland;
    info.display_connection = SDL_GetPointerProperty(all, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
    info.window_handle = SDL_GetPointerProperty(all, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
  }
  else if (driver == "x11")
  {
    info.type = WindowInfo::Type::X11;
    info.display_connection = SDL_GetPointerProperty(all, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
    info.window_handle = reinterpret_cast<void*>(uintptr_t(SDL_GetNumberProperty(all, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0)));
  }
  bool resized;
  {
    std::lock_guard lock(s_lock);
    resized = s_booted && (info.surface_width != s_window.surface_width || info.surface_height != s_window.surface_height ||
                           info.surface_scale != s_window.surface_scale);
    s_window = info;
  }
  if (resized)
    Later([info] { MTGS::ResizeDisplayWindow(info.surface_width, info.surface_height, info.surface_scale); });
}

std::string Boot(const Start& start)
{
  Log::SetHostOutputLevel(LOGLEVEL_INFO, OnLog);
  EmuFolders::AppRoot = ProgramFolder().string();
  EmuFolders::DataRoot = DataFolder().string();
  EmuFolders::Settings = (DataFolder() / "core").string();
  if (!EmuFolders::SetResourcesDirectory()) return "the program's resources folder is missing";
  Host::Internal::SetBaseSettingsLayer(&s_settings);
  VMManager::SetDefaultSettings(s_settings, true, true, true, true, true);
  const auto folder = [&](const char* name, const fs::path& path) { s_settings.SetStringValue("Folders", name, path.c_str()); };
  // All of it is under "core", but for what players and Pogue have to do with
  for (const char* name : {"Snapshots", "Savestates", "Logs", "Cheats", "Cache", "Covers", "GameSettings", "UserResources", "Textures",
                           "InputProfiles", "Videos", "DebuggerLayouts", "DebuggerSettings"})
    folder(name, DataFolder() / "core" / Lower(name));
  folder("Bios", start.bios_folder);
  folder("MemoryCards", start.cards_folder);
  folder("Patches", DataFolder() / "patches");
  s_settings.SetStringValue("Filenames", "BIOS", "bios.bin");
  // Beside the game otherwise
  s_settings.SetStringValue("EmuCore", "GzipIsoIndexTemplate", (DataFolder() / "core/cache/$(f).index").c_str());
  const int players = input::Players();
  for (int player = 0; player < players; ++player)
    s_settings.SetStringValue(("Pad" + std::to_string(input::PlaceOf(player) + 1)).c_str(), "Type", "DualShock2");
  s_settings.SetBoolValue("Pad", "MultitapPort1", players > 2);
  s_settings.SetBoolValue("Pad", "MultitapPort2", players > 5);
  s_settings.SetStringList("Patches", "Enable", start.patches);
  PutSettings(start, start.renderers[0]);
  VMManager::Internal::LoadStartupSettings();
  s_lock_step = start.lock_step;
  s_thread = std::thread(Main, start);
  std::unique_lock lock(s_lock);
  WaitForConsole(lock, [] { return s_booted || s_ended; });
  return s_problem;
}

void Stop()
{
  if (!s_thread.joinable()) return;
  {
    std::lock_guard lock(s_lock);
    s_stop = true;
    s_to_console.notify_all();
  }
  Later([] { VMManager::SetState(VMState::Stopping); });
  s_thread.join();
}

bool Running()
{
  std::lock_guard lock(s_lock);
  return s_booted && !s_ended;
}

void Later(std::function<void()> what)
{
  std::lock_guard lock(s_lock);
  if (s_ended) return;
  s_queue.push_back(std::move(what));
  s_to_console.notify_all();
}

bool Do(const std::function<void()>& what)
{
  if (std::this_thread::get_id() == s_id)
  {
    what();
    return true;
  }
  auto done = std::make_shared<bool>(false);
  Later([&what, done] {
    what();
    std::lock_guard lock(s_lock);
    *done = true;
    s_to_window.notify_all();
  });
  std::unique_lock lock(s_lock);
  WaitForConsole(lock, [&] { return *done || s_ended; });
  return *done;
}

uint64_t Quiet() { return watch::Now() - s_alive; }
void WhileWaiting(void (*look)(uint64_t waited)) { s_look = look; }

void SetPaused(bool paused)
{
  Do([paused] {
    const VMState state = VMManager::GetState();
    if (state == (paused ? VMState::Running : VMState::Paused)) VMManager::SetPaused(paused);
  });
}

void SetFast(bool fast)
{
  Do([fast] { VMManager::SetLimiterMode(fast ? LimiterModeType::Unlimited : LimiterModeType::Nominal); });
}

void SetVolume(int percent)
{
  Later([percent] {
    // Kept twice: for the console's own speed, and for any other
    EmuConfig.SPU2.StandardVolume = EmuConfig.SPU2.FastForwardVolume = u32(percent);
    SPU2::SetOutputVolume(u32(percent));
  });
}

void Present()
{
  if (s_presenting.exchange(true)) return;
  Later([] {
    MTGS::PresentCurrentFrame();
    MTGS::RunOnGSThread([] { s_presenting = false; });
  });
}

Picture TakePicture(int width, int height)
{
  Picture picture;
  Do([&] {
    if (!MTGS::SaveMemorySnapshot(u32(width), u32(height), true, true, &picture.width, &picture.height, &picture.pixels)) picture = {};
  });
  return picture;
}

bool SavePicture(const Picture& picture, const fs::path& path)
{
  if (picture.pixels.empty()) return false;
  std::vector<uint32_t> pixels = picture.pixels;
  for (uint32_t& pixel : pixels) pixel |= 0xFF000000u;
  const RGBA8Image image(picture.width, picture.height, pixels.data());
  const auto file = image.SaveToBuffer("a.png");
  return file && WriteFile(path, file->data(), file->size());
}

bool ChangeDisc(const fs::path& image)
{
  bool worked = false;
  Do([&] { worked = VMManager::ChangeDisc(CDVD_SourceType::Iso, image.string()); });
  return worked;
}

bool BeginTurn(int milliseconds)
{
  std::unique_lock lock(s_lock);
  return s_to_window.wait_for(lock, std::chrono::milliseconds(milliseconds), [] { return s_turn || s_ended; }) && s_turn;
}

void EndTurn()
{
  std::lock_guard lock(s_lock);
  s_turn = false;
  s_to_console.notify_all();
}

bool Hang(const std::string& thread)
{
  struct sigaction stuck{};
  stuck.sa_handler = [](int) { for (;;) {} };
  sigaction(SIGUSR2, &stuck, nullptr);
  std::error_code error;
  for (const fs::directory_entry& task : fs::directory_iterator("/proc/self/task", error))
  {
    std::ifstream file(task.path() / "comm");
    std::string name;
    if (std::getline(file, name) && name.rfind(thread, 0) == 0)
      return syscall(SYS_tgkill, getpid(), std::atoi(task.path().filename().c_str()), SIGUSR2) == 0;
  }
  return false;
}

void WriteCard()
{
  Do([] {
    const u8 zeros[16]{};
    FileMcd_Save(0, 0, zeros, (8 << 20) / 512 * 528 - 16, sizeof zeros);
  });
}


Report Measure()
{
  Report report{};
  Do([&] {
    using namespace PerformanceMetrics;
    report = {GetFPS(), GetSpeed(), GetMaximumFrameTime(), GetCPUThreadUsage(), GetGSThreadUsage(), GetVUThreadUsage(), GetGPUUsage()};
  });
  return report;
}

std::string Renderer()
{
  std::string name;
  Do([&] {
    const GSRendererType type = GSGetCurrentRenderer();
    name = type == GSRendererType::VK ? "Vulkan" : type == GSRendererType::OGL ? "OpenGL" : "software";
  });
  return name;
}

} // namespace pogue::console

// ---- what PCSX2 asks of the program around it

using namespace pogue;

void Host::PumpMessagesOnCPUThread() { console::EveryFrame(); }
void Host::RunOnCPUThread(std::function<void()> function, bool block)
{
  if (block) console::Do(function);
  else console::Later(std::move(function));
}
std::optional<WindowInfo> Host::AcquireRenderWindow(bool)
{
  std::lock_guard lock(console::s_lock);
  return console::s_window;
}
std::optional<float> WindowInfo::QueryRefreshRateForWindow(const WindowInfo&) { return console::s_display_rate; }
void Host::ReportErrorAsync(const std::string_view title, const std::string_view message)
{
  pogue::Log("error core: %.*s: %.*s", int(title.size()), title.data(), int(message.size()), message.data());
  console::s_last_error = message;
}
void Host::ReportInfoAsync(const std::string_view title, const std::string_view message)
{
  pogue::Log("core: %.*s: %.*s", int(title.size()), title.data(), int(message.size()), message.data());
}
void Host::AddOSDMessage(std::string message, float) { pogue::Log("core: %s", message.c_str()); }
void Host::AddKeyedOSDMessage(std::string, std::string message, float) { pogue::Log("core: %s", message.c_str()); }
void Host::AddIconOSDMessage(std::string, const char*, const std::string_view message, float)
{
  pogue::Log("core: %.*s", int(message.size()), message.data());
}
void Host::RemoveKeyedOSDMessage(std::string) {}
void Host::ClearOSDMessages() {}
s32 Host::Internal::GetTranslatedStringImpl(const std::string_view, const std::string_view message, char* text, size_t space)
{
  if (message.size() > space) return -1;
  std::memcpy(text, message.data(), message.size());
  return s32(message.size());
}
std::string Host::TranslatePluralToString(const char*, const char* message, const char*, int count)
{
  std::string text = message;
  if (const size_t at = text.find("%n"); at != text.npos) text.replace(at, 2, std::to_string(count));
  return text;
}
int Host::LocaleSensitiveCompare(std::string_view a, std::string_view b) { return a.compare(b); }
std::unique_ptr<ProgressCallback> Host::CreateHostProgressCallback() { return ProgressCallback::CreateNullProgressCallback(); }
void Host::RequestVMShutdown(bool, bool, bool) { VMManager::SetState(VMState::Stopping); }
bool Host::InBatchMode() { return true; }
bool Host::InNoGUIMode() { return true; }

// Nothing to do for the rest
void Host::ReleaseRenderWindow() {}
void Host::RequestResizeHostDisplay(s32, s32) {}
void Host::CommitBaseSettingChanges() {}
void Host::LoadSettings(SettingsInterface&, std::unique_lock<std::mutex>&) {}
void Host::CheckForSettingsChanges(const Pcsx2Config&) {}
bool Host::RequestResetSettings(bool, bool, bool, bool, bool) { return false; }
void Host::SetDefaultUISettings(SettingsInterface&) {}
void Host::OpenURL(const std::string_view) {}
bool Host::CopyTextToClipboard(const std::string_view) { return false; }
std::string Host::GetTextFromClipboard() { return {}; }
void Host::OnVMStarting() {}
void Host::OnVMStarted() {}
void Host::OnVMDestroyed() {}
void Host::OnVMPaused() {}
void Host::OnVMResumed() {}
void Host::OnGameChanged(const std::string&, const std::string&, const std::string&, const std::string&, u32, u32 crc)
{
  // At the game's first instruction. No two consoles count their cycles level, and games start their random numbers from this
  // counter: consoles switched on together would draw the same ones, and in LAN play the same connection numbers. Not sooner,
  // since the BIOS sets it to 0.
  if (crc && std::exchange(console::s_cold, false)) cpuRegs.CP0.n.Count += std::random_device{}();
}
void Host::OnPerformanceMetricsUpdated() {}
void Host::OnSaveStateLoading(const std::string_view) { console::s_cold = false; }
void Host::OnSaveStateLoaded(const std::string_view, bool) {}
void Host::OnSaveStateSaved(const std::string_view) {}
void Host::RefreshGameListAsync(bool) {}
void Host::CancelGameListRefresh() {}
