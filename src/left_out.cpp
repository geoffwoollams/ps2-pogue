// What stands in for the parts of PCSX2 that aren't built (build.cmake has the list): its own interface, input, achievements,
// recording of films, the game list, disc drives, cameras, microphones, and so on. The rest of PCSX2 calls these.
// POGUE_ARMSX2 is for what only the ARM64 program's core, ARMSX2, has or hasn't.
#include "PrecompiledHeader.h"

#include "Achievements.h"
#include "CDVD/CDVDcommon.h"
#include "DEV9/pcap_io.h"
#ifdef POGUE_ARMSX2
#include "Autosave.h"
#include "DEV9/ACSanwaPrinter.h"
#include "GS/Renderers/Vulkan/VKLibretro.h"
#include "common/SmallString.h"
#include "ImGui/ImGuiOverlays.h"
#include "SIO/Memcard/MemcardBackup.h"
#include "common/CrashHandler.h"
#else
#include "GS/GSCapture.h"
#endif
#include "GSDumpReplayer.h"
#include "GameList.h"
#include "ImGui/FullscreenUI.h"
#include "Input/InputManager.h"
#include "PINE.h"
#include "SaveState.h"

#include "Host/AudioStream.h"
#include "Input/SDLInputSource.h"
#include "R5900.h"
#include "USB/usb-mic/audiodev-cubeb.h"
#include "VMManager.h"

#include "common/DynamicLibrary.h"
#include "common/Error.h"
#include "common/HostSys.h"
#include "common/Image.h"
#include "common/Threading.h"

#include "discord_rpc.h"

#include <SDL3/SDL.h>
#include <png.h>
#include <shaderc/shaderc.h>

#include <dlfcn.h>
#include <time.h>
#include <unistd.h>

// ---- shaderc is linked in; PCSX2 looks for it as a library

static const char SHADERC[] = "libshaderc_shared";
static char s_shaderc;

DynamicLibrary::DynamicLibrary() = default;
DynamicLibrary::DynamicLibrary(const char* filename) { Open(filename, nullptr); }
DynamicLibrary::DynamicLibrary(DynamicLibrary&& move) : m_handle(std::exchange(move.m_handle, nullptr)) {}
DynamicLibrary::~DynamicLibrary() { Close(); }
DynamicLibrary& DynamicLibrary::operator=(DynamicLibrary&& move)
{
  Close();
  m_handle = std::exchange(move.m_handle, nullptr);
  return *this;
}
std::string DynamicLibrary::GetUnprefixedFilename(const char* filename) { return std::string(filename) + ".so"; }
std::string DynamicLibrary::GetVersionedFilename(const char* name, int major, int minor)
{
  std::string file = std::string(std::strncmp(name, "lib", 3) ? "lib" : "") + name + ".so";
  if (major >= 0) file += "." + std::to_string(major);
  if (major >= 0 && minor >= 0) file += "." + std::to_string(minor);
  return file;
}
bool DynamicLibrary::Open(const char* filename, Error* error)
{
  if (std::string_view(filename).starts_with(SHADERC)) m_handle = &s_shaderc;
  else m_handle = dlopen(filename, RTLD_NOW);
  if (!m_handle)
  {
    const char* reason = dlerror();
    Error::SetStringFmt(error, "Loading {} failed: {}", filename, reason ? reason : "");
  }
  return m_handle != nullptr;
}
void DynamicLibrary::Adopt(void* handle)
{
  Close();
  m_handle = handle;
}
void DynamicLibrary::Close()
{
#ifndef POGUE_ARMSX2
  if (m_handle && m_handle != &s_shaderc) dlclose(m_handle);
#endif
  // (Otherwise it stays until the program ends, which is right after the game. Mesa's OpenGL leaves something to do for when the drawing
  // thread ends, which crashes when Mesa is unloaded by then)
  m_handle = nullptr;
}
void* DynamicLibrary::GetSymbolAddress(const char* name) const
{
  if (m_handle != &s_shaderc) return m_handle ? dlsym(m_handle, name) : nullptr;
#define F(function) {#function, reinterpret_cast<void*>(&function)}
  static const std::pair<const char*, void*> functions[] = {
    F(shaderc_compiler_initialize), F(shaderc_compiler_release), F(shaderc_compile_options_initialize),
    F(shaderc_compile_options_release), F(shaderc_compile_options_set_source_language),
    F(shaderc_compile_options_set_generate_debug_info), F(shaderc_compile_options_set_optimization_level),
    F(shaderc_compile_options_set_target_env), F(shaderc_compile_into_spv), F(shaderc_result_release),
    F(shaderc_result_get_length), F(shaderc_result_get_num_warnings), F(shaderc_result_get_bytes),
    F(shaderc_result_get_error_message), F(shaderc_result_get_compilation_status)};
#undef F
  for (const auto& [known, function] : functions)
    if (!std::strcmp(known, name)) return function;
  return nullptr;
}

// ---- pictures: PNG only

RGBA8Image::RGBA8Image() = default;
RGBA8Image::RGBA8Image(u32 width, u32 height) : Image<u32>(width, height) {}
RGBA8Image::RGBA8Image(u32 width, u32 height, const u32* pixels) : Image<u32>(width, height, pixels) {}
RGBA8Image::RGBA8Image(u32 width, u32 height, std::vector<u32> pixels) : Image<u32>(width, height, std::move(pixels)) {}
RGBA8Image::RGBA8Image(const RGBA8Image& copy) : Image<u32>(copy) {}
RGBA8Image::RGBA8Image(RGBA8Image&& move) : Image<u32>(std::move(move)) {}
RGBA8Image& RGBA8Image::operator=(const RGBA8Image& copy)
{
  Image<u32>::operator=(copy);
  return *this;
}
RGBA8Image& RGBA8Image::operator=(RGBA8Image&& move)
{
  Image<u32>::operator=(std::move(move));
  return *this;
}
bool RGBA8Image::LoadFromFile(const char*) { return false; }
bool RGBA8Image::LoadFromFile(const char*, std::FILE*) { return false; }
bool RGBA8Image::LoadFromBuffer(const char*, const void*, size_t) { return false; }
static png_image Describe(const RGBA8Image& image)
{
  png_image png{};
  png.version = PNG_IMAGE_VERSION;
  png.width = image.GetWidth(), png.height = image.GetHeight();
  png.format = PNG_FORMAT_RGBA;
  png.flags = PNG_IMAGE_FLAG_FAST;
  return png;
}
bool RGBA8Image::SaveToFile(const char* filename, u8 quality) const
{
  std::FILE* file = std::fopen(filename, "wbe");
  if (!file) return false;
  const bool good = SaveToFile(filename, file, quality);
  return std::fclose(file) == 0 && good;
}
bool RGBA8Image::SaveToFile(const char*, std::FILE* file, u8) const
{
  png_image png = Describe(*this);
  return png_image_write_to_stdio(&png, file, 0, GetPixels(), 0, nullptr) != 0;
}
std::optional<std::vector<u8>> RGBA8Image::SaveToBuffer(const char*, u8) const
{
  png_image png = Describe(*this);
  png_alloc_size_t size = PNG_IMAGE_PNG_SIZE_MAX(png);
  std::vector<u8> file(size);
  if (!png_image_write_to_memory(&png, file.data(), &size, 0, GetPixels(), 0, nullptr)) return {};
  file.resize(size);
  return file;
}

// ---- the computer

u64 GetPhysicalMemory() { return u64(sysconf(_SC_PHYS_PAGES)) * u64(getpagesize()); }
u64 GetAvailablePhysicalMemory()
{
  u64 kilobytes = 0;
  if (std::FILE* file = std::fopen("/proc/meminfo", "re"))
  {
    char line[256];
    while (std::fgets(line, sizeof line, file))
      if (std::sscanf(line, "MemAvailable: %lu kB", &kilobytes) == 1) break;
    std::fclose(file);
  }
  return kilobytes * 1024;
}
u64 GetTickFrequency() { return 1'000'000'000; }
u64 GetCPUTicks()
{
  timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return u64(now.tv_sec) * 1'000'000'000 + u64(now.tv_nsec);
}
std::string GetOSVersionString() { return "Linux"; }
void Threading::Sleep(int ms) { usleep(useconds_t(ms) * 1000); }
void Threading::SleepUntil(u64 ticks)
{
  const timespec until{time_t(ticks / 1'000'000'000), long(ticks % 1'000'000'000)};
  clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &until, nullptr);
}
// SDL keeps the display on by itself
bool Common::InhibitScreensaver(bool) { return true; }
bool Common::PlaySoundAsync(const char*) { return false; }
void Common::SetMousePosition(int, int) {}
bool Common::AttachMousePositionCb(std::function<void(int, int)>) { return false; }
void Common::DetachMousePositionCb() {}

// ---- achievements

namespace Achievements {
static std::recursive_mutex s_lock;
std::unique_lock<std::recursive_mutex> GetLock() { return std::unique_lock(s_lock); }
bool Initialize() { return true; }
void UpdateSettings(const Pcsx2Config::AchievementsOptions&) {}
void ResetClient() {}
bool ConfirmSystemReset() { return true; }
bool Shutdown(bool) { return true; }
void OnVMPaused(bool) {}
void FrameUpdate() {}
void IdleUpdate() {}
void LoadState(std::span<const u8>) {}
void SaveState(SaveStateBase&) {}
void GameChanged(u32, u32) {}
bool ResetHardcoreMode(bool) { return false; }
void DisableHardcoreMode() {}
const char* GetHardcoreModeDisableTitle() { return ""; }
std::string GetHardcoreModeDisableText(const char*) { return {}; }
bool IsHardcoreModeActive() { return false; }
bool IsUsingRAIntegration() { return false; }
bool IsActive() { return false; }
bool HasActiveGame() { return false; }
bool HasRichPresence() { return false; }
bool HasAchievementsOrLeaderboards() { return false; }
const std::string& GetRichPresenceString()
{
  static const std::string none;
  return none;
}
const std::string& GetGameIconURL() { return GetRichPresenceString(); }
const std::string& GetGameTitle() { return GetRichPresenceString(); }
} // namespace Achievements

// ---- the desktop program's interface. FullscreenUI::Render is in picture.cpp

namespace FullscreenUI {
bool Initialize() { return false; }
bool IsInitialized() { return false; }
bool HasActiveWindow() { return false; }
void CheckForConfigChanges(const Pcsx2Config&) {}
void OnVMStarted() {}
void OnVMDestroyed() {}
void OnVMResumed() {}
void GameChanged(std::string, std::string, std::string, u32, u32) {}
void Shutdown(bool) {}
void ReportStateLoadError(const std::string& message, std::optional<s32>, bool) { Console.ErrorFmt("{}", message); }
void ReportStateSaveError(const std::string& message, std::optional<s32>) { Console.ErrorFmt("{}", message); }
} // namespace FullscreenUI

void Discord_Initialize(const char*, DiscordEventHandlers*, int, const char*) {}
void Discord_Shutdown() {}
void Discord_RunCallbacks() {}
void Discord_UpdatePresence(const DiscordRichPresence*) {}
void Discord_ClearPresence() {}

// ---- controllers are input.cpp's

const HotkeyInfo g_common_hotkeys[] = {{}};
const HotkeyInfo g_host_hotkeys[] = {{}};

namespace InputManager {
InputSource* GetInputSourceInterface(InputSourceType) { return nullptr; }
const char* InputSourceToString(InputSourceType) { return ""; }
bool GetInputSourceDefaultEnabled(InputSourceType) { return false; }
std::optional<u32> GetIndexFromPointerBinding(const std::string_view) { return {}; }
void ReloadBindings(SettingsInterface&, SettingsInterface&, SettingsInterface&, bool, bool) {}
void ReloadSources(SettingsInterface&, std::unique_lock<std::mutex>&) {}
void CloseSources() {}
void PollSources() {}
void SetUSBVibrationIntensity(u32, float, float) {}
std::pair<float, float> GetPointerAbsolutePosition(u32) { return {}; }
void UpdateHostMouseMode() {}
std::optional<u32> ConvertHostKeyboardStringToCode(const std::string_view) { return {}; }
GenericInputBindingMapping GetGenericBindingMapping(const std::string_view) { return {}; }
} // namespace InputManager
SDL_Joystick* SDLInputSource::GetJoystickForDevice(const std::string_view) { return nullptr; }
void SDLInputSource::ResetRGBForAllPlayers(SettingsInterface&) {}
void VMManager::Internal::ResetVMHotkeyState() {}

// ---- films, dumps, remote control

#ifndef POGUE_ARMSX2
namespace GSCapture {
bool BeginCapture(float, GSVector2i, float, std::string) { return false; }
bool DeliverVideoFrame(GSTexture*) { return false; }
void DeliverAudioPacket(const float*) {}
void EndCapture() {}
bool IsCapturing() { return false; }
bool IsCapturingVideo() { return false; }
bool IsCapturingAudio() { return false; }
const Threading::ThreadHandle& GetEncoderThreadHandle()
{
  static const Threading::ThreadHandle none;
  return none;
}
GSVector2i GetSize() { return GSVector2i(0, 0); }
std::string GetNextCaptureFileName() { return {}; }
void Flush() {}
} // namespace GSCapture
#endif

namespace GSDumpReplayer {
bool IsReplayingDump() { return false; }
bool IsRunner() { return false; }
bool Initialize(const char*, Error*) { return false; }
bool ChangeDump(const char*) { return false; }
void Shutdown() {}
std::string GetDumpSerial() { return {}; }
u32 GetDumpCRC() { return 0; }
void RenderUI() {}
} // namespace GSDumpReplayer
R5900cpu GSDumpReplayerCpu{};

namespace PINEServer {
bool IsInitialized() { return false; }
int GetSlot() { return 0; }
bool Initialize(int) { return false; }
void Deinitialize() {}
} // namespace PINEServer

namespace GameList {
bool GetSerialAndCRCForFilename(const char*, std::string*, u32*) { return false; }
void AddPlayedTimeForSerial(const std::string&, std::time_t, std::time_t) {}
std::string GetCustomTitleForPath(const std::string&) { return {}; }
} // namespace GameList

// ---- devices

// Disc drives. Never chosen: games come from image files
const CDVD_API CDVDapi_Disc = CDVDapi_NoDisc;

PCAPAdapter::PCAPAdapter() = default;
PCAPAdapter::~PCAPAdapter() = default;
bool PCAPAdapter::blocks() { return false; }
bool PCAPAdapter::isInitialised() { return false; }
bool PCAPAdapter::recv(NetPacket*) { return false; }
bool PCAPAdapter::send(NetPacket*) { return false; }
void PCAPAdapter::reloadSettings() {}
std::vector<AdapterEntry> PCAPAdapter::GetAdapters() { return {}; }
AdapterOptions PCAPAdapter::GetAdapterOptions() { return AdapterOptions::None; }

namespace usb_mic::audiodev_cubeb {
CubebAudioDevice::CubebAudioDevice(AudioDir direction, u32 channels, std::string name, s32) : AudioDevice(direction, channels), mDeviceName(std::move(name)) {}
CubebAudioDevice::~CubebAudioDevice() = default;
std::vector<std::pair<std::string, std::string>> CubebAudioDevice::GetDeviceList(bool) { return {}; }
uint32_t CubebAudioDevice::GetBuffer(short* buffer, uint32_t frames)
{
  std::memset(buffer, 0, frames * sizeof(short) * mChannels);
  return frames;
}
uint32_t CubebAudioDevice::SetBuffer(short*, uint32_t frames) { return frames; }
bool CubebAudioDevice::GetFrames(uint32_t* size)
{
  *size = 0;
  return true;
}
void CubebAudioDevice::SetResampling(int) {}
bool CubebAudioDevice::Start() { return true; }
void CubebAudioDevice::Stop() {}
} // namespace usb_mic::audiodev_cubeb
// Sound goes out by SDL
std::unique_ptr<AudioStream> AudioStream::CreateCubebAudioStream(u32, const AudioStreamParameters&, const char*, const char*, bool, Error* error)
{
  Error::SetString(error, "there is only SDL's sound");
  return {};
}

bool CompressCamJPEG(std::vector<u8>*, const u8*, u32, u32, int) { return false; }
bool DecompressCamJPEG(std::vector<u8>*, u32*, u32*, const u8*, size_t) { return false; }

// ---- what only ARMSX2 has

#ifdef POGUE_ARMSX2
// cards.cpp and states.cpp keep the player's files
void Autosave::OnPollInput() {}
void Autosave::OnShutdown(bool) {}
bool MemcardBackup::AutoBackupDefault() { return false; }
void MemcardBackup::OnCardsReopening() {}

void SaveStateSelectorUI::DestroyTextures() {}
void VMManager::Internal::CancelTurboHold() {}
void CrashHandler::RecordReplacedHandler(int, const struct sigaction&) {}

// For another program that shows its picture
namespace VKLibretro {
bool Active = false;
InitInfo Init;
void PublishFrame(const Frame&) {}
void SkipFrame() {}
} // namespace VKLibretro

// The printer of an arcade machine
struct SanwaPrinter::Font {};
SanwaPrinter::SanwaPrinter() = default;
SanwaPrinter::~SanwaPrinter() = default;
void SanwaPrinter::InsertCard(RGBA8Image) {}
RGBA8Image SanwaPrinter::RemoveCard() { return {}; }
void SanwaPrinter::RegisterFont(std::span<const u8>) {}
void SanwaPrinter::QueuePrintImage(std::span<const u8>) {}
void SanwaPrinter::QueuePrintLine(std::span<const u8>) {}
void SanwaPrinter::Erase(u8, u8) {}
#endif
