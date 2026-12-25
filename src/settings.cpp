#include "settings.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace pogue {

namespace {

struct Setting
{
  const char* name;
  const char* fallback;
  std::vector<const char*> values; // empty: a number from `least` to `most`, or a text if both are 0
  int least, most;
  const char* about;
  bool IsText() const { return values.empty() && !most; }
};

constexpr size_t LONGEST_TEXT = 4000;

const std::vector<const char*> SWITCH = {"on", "off"};

const Setting SETTINGS[] = {
  {"resolution", "auto", {"auto", "1", "2", "3", "4", "5", "6", "7", "8"}, 0, 0,
   "Times the console's resolution the picture is drawn at; auto fits the display and the graphics card"},
  {"widescreen", "off", SWITCH, 0, 0, "3D scenes fill a 16:9 picture, in games that have a patch for it"},
  {"no_interlacing", "on", SWITCH, 0, 0, "Whole pictures in place of every other line, in games that have a patch for it"},
  {"picture_shape", "auto", {"auto", "4:3", "16:9", "stretch"}, 0, 0,
   "auto: 4:3, or 16:9 with widescreen on; 16:9 is for games with a widescreen option of their own"},
  {"texture_filter", "game", {"game", "smooth", "sharp"}, 0, 0, "How textures look close up; game: as each was made to"},
  {"anisotropic_filter", "auto", {"auto", "off", "2", "4", "8", "16"}, 0, 0, "Keeps the ground sharp far away"},
  {"accuracy", "normal", {"fast", "normal", "high", "full"}, 0, 0, "How exactly see-through things and light are drawn; higher needs a faster graphics card"},
  {"screen", "smooth", {"smooth", "sharp", "pixels"}, 0, 0, "How the picture is made larger"},
  {"frame_limit", "on", SWITCH, 0, 0, "off: as fast as the computer can"},
  {"speed", "100", {}, 25, 400, "The game's speed in percent"},
  {"fast_boot", "on", SWITCH, 0, 0, "Straight to the game, without the console's start"},
  {"fast_loading", "off", SWITCH, 0, 0, "The disc is read faster; a few games have trouble with it"},
  {"rumble", "on", SWITCH, 0, 0, "The controller shakes"},
  {"only_players", "off", SWITCH, 0, 0, "Nothing but the devices --player names is used, in front or not; the same as --only-players"},
  {"lan_play", "on", SWITCH, 0, 0, "Games with a mode for several consoles find the others on this computer's networks, VPNs too"},
  {"lan_peers", "", {}, 0, 0, "Addresses or names of other computers to play with that can't be found by themselves, separated by commas"},
  {"memory_cards", "game", {"game", "shared"}, 0, 0, "A memory card for each game, or one for all"},
  {"second_card", "off", SWITCH, 0, 0, "A memory card in the second slot too"},
  {"show_fps", "off", SWITCH, 0, 0, "Frames a second in a corner of the picture"},
  {"volume", "last", {}, 0, 100, "0 to 100; without it, as it was last time"},
  {"renderer", "auto", {"auto", "vulkan", "opengl", "software"}, 0, 0, "software: the processor draws, slowly but exactly as the console"},
  {"graphics_card", "auto", {"auto", "fast", "saving"}, 0, 0, "With two of them: the fast one, or the one that saves power; auto: the fast one"},
};

std::map<std::string, std::string> g_set;

const Setting* Find(const std::string& name)
{
  for (const Setting& setting : SETTINGS)
    if (name == setting.name) return &setting;
  return nullptr;
}

} // namespace

std::string Set(const std::string& text)
{
  const size_t equals = text.find('=');
  if (equals == text.npos) return "--set takes NAME=VALUE, not " + text;
  const std::string name = text.substr(0, equals), value = text.substr(equals + 1);
  if (name.compare(0, 5, "core.") != 0)
  {
    const Setting* setting = Find(name);
    if (!setting) return "there is no setting " + name;
    if (!setting->values.empty())
    {
      if (std::none_of(setting->values.begin(), setting->values.end(), [&](const char* v) { return value == v; }))
        return name + " can't be " + value;
    }
    else if (setting->IsText())
    {
      if (value.size() > LONGEST_TEXT || std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < ' ' || c > '~'; }))
        return name + " can't be that";
    }
    else if (value.empty() || value.size() > 3 || value.find_first_not_of("0123456789") != value.npos ||
             std::atoi(value.c_str()) < setting->least || std::atoi(value.c_str()) > setting->most)
      return name + " can't be " + value;
  }
  else if (name.find('/') == name.npos) return "core. settings are core.SECTION/NAME, not " + name;
  g_set[name] = value;
  return {};
}

const std::string& Get(const std::string& name)
{
  const auto it = g_set.find(name);
  if (it != g_set.end()) return it->second;
  // (more than one thread asks)
  static const std::map<std::string, std::string> fallbacks = [] {
    std::map<std::string, std::string> all;
    for (const Setting& setting : SETTINGS) all[setting.name] = setting.fallback;
    return all;
  }();
  return fallbacks.at(name);
}

bool On(const std::string& name) { return Get(name) == "on"; }

void UseFixes(const std::string& serial)
{
  std::istringstream fixes(FixesFor(serial));
  for (std::string fix; fixes >> fix;)
  {
    const bool chosen = g_set.count(fix.substr(0, fix.find('='))) != 0;
    const std::string wrong = chosen ? "" : Set(fix);
    Log("fix for %s: %s%s%s", serial.c_str(), fix.c_str(), chosen ? ", but the player has set it" : "", wrong.empty() ? "" : (" error " + wrong).c_str());
  }
}

int PrintSettings()
{
  Json json;
  json.Open('[');
  for (const Setting& setting : SETTINGS)
  {
    json.Open('{').Key("name").Text(setting.name).Key("default").Text(setting.fallback);
    if (setting.IsText()) json.Key("text").Bool(true);
    else if (setting.values.empty()) json.Key("least").Number(setting.least).Key("most").Number(setting.most);
    else
    {
      json.Key("values").Open('[');
      for (const char* value : setting.values) json.Text(value);
      json.Close(']');
    }
    json.Key("about").Text(setting.about).Close('}');
  }
  json.Close(']').Print();
  return 0;
}

int ResolutionScale(const Display& display)
{
  const std::string& chosen = Get("resolution");
  if (chosen != "auto") return std::atoi(chosen.c_str());
  // The console's picture is 448 lines, or 512 in Europe
  const int fits = std::clamp((display.lines + 447) / 448, 2, 6);
  return display.strong_graphics ? fits : std::min(fits, 2);
}

CoreSettings CoreOptions(const Display& display)
{
  const auto yes = [](bool on) { return on ? "true" : "false"; };
  static const std::map<std::string, std::string> shapes = {
    {"auto", "Auto 4:3/3:2"}, {"4:3", "4:3"}, {"16:9", "16:9"}, {"stretch", "Stretch"}};
  static const std::map<std::string, std::string> filters = {{"game", "2"}, {"smooth", "1"}, {"sharp", "0"}};
  static const std::map<std::string, std::string> accuracies = {{"fast", "0"}, {"normal", "1"}, {"high", "3"}, {"full", "5"}};
  static const std::map<std::string, std::string> screens = {{"smooth", "1"}, {"sharp", "2"}, {"pixels", "0"}};
  const std::string& anisotropy = Get("anisotropic_filter");
  // Only a display with nearly the console's rate can set the pace
  const bool same_rate = std::abs(display.rate / 59.94 - 1) < 0.01 || std::abs(display.rate / 50 - 1) < 0.01;
  CoreSettings core = {
    {{"EmuCore/GS", "upscale_multiplier"}, std::to_string(ResolutionScale(display))},
    {{"EmuCore/GS", "AspectRatio"}, shapes.at(Get("picture_shape"))},
    {{"EmuCore/GS", "filter"}, filters.at(Get("texture_filter"))},
    {{"EmuCore/GS", "MaxAnisotropy"}, anisotropy == "auto" ? (display.strong_graphics ? "16" : "0") : anisotropy == "off" ? "0" : anisotropy},
    {{"EmuCore/GS", "accurate_blending_unit"}, accuracies.at(Get("accuracy"))},
    {{"EmuCore/GS", "linear_present_mode"}, screens.at(Get("screen"))},
    {{"EmuCore/GS", "VsyncEnable"}, "true"},
    {{"EmuCore/GS", "SyncToHostRefreshRate"}, yes(same_rate)},
    {{"EmuCore/GS", "UseVSyncForTiming"}, "false"},
    {{"EmuCore", "EnablePatches"}, "true"},
    {{"EmuCore", "EnableGameFixes"}, "true"},
    {{"EmuCore", "EnableWideScreenPatches"}, yes(On("widescreen"))},
    {{"EmuCore", "EnableNoInterlacingPatches"}, yes(On("no_interlacing"))},
    {{"EmuCore", "EnableFastBoot"}, yes(On("fast_boot"))},
    {{"EmuCore", "WarnAboutUnsafeSettings"}, "false"},
    {{"EmuCore", "InhibitScreensaver"}, "false"},
    {{"EmuCore", "EnableDiscordPresence"}, "false"},
    {{"EmuCore", "BackupSavestate"}, "false"},
    {{"EmuCore/Speedhacks", "fastCDVD"}, yes(On("fast_loading"))},
    {{"Framerate", "NominalScalar"}, std::to_string(std::atoi(Get("speed").c_str()) / 100.0)},
    // (what PCSX2 calls that is lan.cpp here)
    {{"DEV9/Eth", "EthEnable"}, yes(On("lan_play"))},
    {{"DEV9/Eth", "EthApi"}, "PCAP Switched"},
    {{"SPU2/Output", "Backend"}, "SDL"},
    // PCSX2's 50 can run dry
    {{"SPU2/Output", "BufferMS"}, "100"},
    {{"MemoryCards", "Slot1_Enable"}, "true"},
    {{"MemoryCards", "Slot1_Filename"}, "card1.ps2"},
    {{"MemoryCards", "Slot2_Enable"}, yes(On("second_card"))},
    {{"MemoryCards", "Slot2_Filename"}, "card2.ps2"},
    {{"Logging", "EnableSystemConsole"}, "false"},
    {{"Logging", "EnableFileLogging"}, "false"},
    {{"Logging", "EnableVerbose"}, "false"},
  };
  for (const auto& [name, value] : g_set)
    if (name.compare(0, 5, "core.") == 0) core[{name.substr(5, name.rfind('/') - 5), name.substr(name.rfind('/') + 1)}] = value;
  return core;
}

} // namespace pogue
