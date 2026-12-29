#include "input.h"
#include "script.h"
#include "settings.h"

// PCSX2's controllers
#include "PrecompiledHeader.h"
#include "Input/InputManager.h"
#include "SIO/Pad/Pad.h"
#include "SIO/Pad/PadDualshock2.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <regex>

namespace pogue {

namespace {

using Pad2 = PadDualshock2;

constexpr int PORTS = 8;

struct Key
{
  SDL_Scancode code;
  int button;       // of the console, or -1
  int axis, toward; // of the sticks
};

// By a key's place, so that WASD stays together on every keyboard
const Key KEYS[] = {
  {SDL_SCANCODE_UP, Pad2::PAD_UP, 0, 0},        {SDL_SCANCODE_DOWN, Pad2::PAD_DOWN, 0, 0},
  {SDL_SCANCODE_LEFT, Pad2::PAD_LEFT, 0, 0},    {SDL_SCANCODE_RIGHT, Pad2::PAD_RIGHT, 0, 0},
  {SDL_SCANCODE_SPACE, Pad2::PAD_CROSS, 0, 0},      {SDL_SCANCODE_C, Pad2::PAD_CIRCLE, 0, 0},
  {SDL_SCANCODE_R, Pad2::PAD_SQUARE, 0, 0},          {SDL_SCANCODE_F, Pad2::PAD_TRIANGLE, 0, 0},
  {SDL_SCANCODE_Q, Pad2::PAD_L1, 0, 0},          {SDL_SCANCODE_E, Pad2::PAD_R1, 0, 0},
  {SDL_SCANCODE_Z, Pad2::PAD_L2, 0, 0},         {SDL_SCANCODE_X, Pad2::PAD_R2, 0, 0},
  {SDL_SCANCODE_LSHIFT, Pad2::PAD_L3, 0, 0},    {SDL_SCANCODE_V, Pad2::PAD_R3, 0, 0},
  {SDL_SCANCODE_RETURN, Pad2::PAD_START, 0, 0}, {SDL_SCANCODE_ESCAPE, Pad2::PAD_START, 0, 0},
  {SDL_SCANCODE_TAB, Pad2::PAD_SELECT, 0, 0},
  {SDL_SCANCODE_A, -1, SDL_GAMEPAD_AXIS_LEFTX, -1},          {SDL_SCANCODE_D, -1, SDL_GAMEPAD_AXIS_LEFTX, 1},
  {SDL_SCANCODE_W, -1, SDL_GAMEPAD_AXIS_LEFTY, -1},          {SDL_SCANCODE_S, -1, SDL_GAMEPAD_AXIS_LEFTY, 1},
  {SDL_SCANCODE_J, -1, SDL_GAMEPAD_AXIS_RIGHTX, -1},         {SDL_SCANCODE_L, -1, SDL_GAMEPAD_AXIS_RIGHTX, 1},
  {SDL_SCANCODE_I, -1, SDL_GAMEPAD_AXIS_RIGHTY, -1},         {SDL_SCANCODE_K, -1, SDL_GAMEPAD_AXIS_RIGHTY, 1},
};

// By its place too: the lowest of the four is the cross, whatever it is called on this controller
int ButtonFor(int button)
{
  switch (button)
  {
    case SDL_GAMEPAD_BUTTON_SOUTH: return Pad2::PAD_CROSS;
    case SDL_GAMEPAD_BUTTON_EAST: return Pad2::PAD_CIRCLE;
    case SDL_GAMEPAD_BUTTON_WEST: return Pad2::PAD_SQUARE;
    case SDL_GAMEPAD_BUTTON_NORTH: return Pad2::PAD_TRIANGLE;
    case SDL_GAMEPAD_BUTTON_BACK: return Pad2::PAD_SELECT;
    case SDL_GAMEPAD_BUTTON_START: return Pad2::PAD_START;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return Pad2::PAD_L3;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return Pad2::PAD_R3;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return Pad2::PAD_L1;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return Pad2::PAD_R1;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return Pad2::PAD_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return Pad2::PAD_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return Pad2::PAD_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return Pad2::PAD_RIGHT;
    default: return -1;
  }
}

struct Device
{
  SDL_Gamepad* gamepad = nullptr; // null: the keyboard
  std::string id;
  int port = 0;
  uint32_t buttons = 0;
  int axes[SDL_GAMEPAD_AXIS_COUNT] = {};
  uint16_t shake[2] = {};
  uint64_t shaken_at = 0;
};

std::map<std::string, int> s_players; // a device's id: its port
std::map<SDL_JoystickID, Device> s_devices; // 0: the keyboard
std::mutex s_lock;  // for the two above and the two below: the console asks on a thread of its own
bool s_rumble;
bool s_only; // --only-players: a device that wasn't named is another copy's
uint16_t s_asked[PORTS][2]; // how strongly the game wants each to shake
bool s_told; // the window's thread, which may be waiting for an event, that this has changed
PogueOverlaySDL3* s_helper;

int PortOf(const std::string& id)
{
  const auto it = s_players.find(id);
  return it == s_players.end() ? 0 : it->second;
}

bool Named(const std::string& id) { return !s_only || s_players.count(id); }

// What tells a controller from others of its model, in every program and after it was unplugged. (SDL's own order is that in which a
// program came to know them.)
struct Mark
{
  std::string at;     // where it is plugged in
  std::string serial; // its own number or address, if it tells one
  int number = 0;     // the system's for it, which is another each time: only for those with nothing else

  auto All() const { return std::tie(at, serial, number); }
};

std::string FirstLine(const fs::path& path)
{
  std::string line;
  std::ifstream file(path);
  std::getline(file, line);
  return line;
}

Mark MarkOf(SDL_JoystickID joystick)
{
  Mark mark;
  mark.at = script::SocketOf(joystick);
  if (!mark.at.empty()) return mark;
  const char* path = SDL_GetJoystickPathForID(joystick);
  if (!path) return mark;
  mark.at = path;
  const std::string name = fs::path(path).filename().string();
  const size_t digit = name.find_first_of("0123456789");
  if (digit == name.npos) return mark;
  const std::string kind = name.substr(0, digit);
  if (kind != "event" && kind != "hidraw") return mark;
  mark.number = std::atoi(name.c_str() + digit);
  const fs::path device = fs::path("/sys/class") / (kind == "event" ? "input" : kind) / name / "device";
  if (kind == "event") mark.at = FirstLine(device / "phys"), mark.serial = FirstLine(device / "uniq");
  else
  {
    mark.at.clear();
    std::ifstream file(device / "uevent");
    for (std::string line; std::getline(file, line);)
      if (line.rfind("HID_PHYS=", 0) == 0) mark.at = line.substr(9);
      else if (line.rfind("HID_UNIQ=", 0) == 0) mark.serial = line.substr(9);
  }
  // A receiver for several has one name for all of them, but each is an interface of its own (1-2:1.0)
  std::error_code error;
  const std::string full = fs::canonical(device, error).string();
  static const std::regex interface("/[0-9]+-[0-9.]+:[0-9]+\\.[0-9]+");
  std::string last;
  for (std::sregex_iterator it(full.begin(), full.end(), interface), end; it != end; ++it) last = it->str();
  mark.at += last;
  return mark;
}

struct Twin
{
  Mark mark;
  SDL_JoystickID joystick; // 0: not plugged in now
};
std::map<std::string, std::vector<Twin>> s_twins; // the controllers there are or were, by model: the first is ID, the next ID#2
std::map<std::string, std::vector<Twin>> s_unsure; // plugged in, but which of the missing ones each is can't be told yet

bool Before(const Twin& a, const Twin& b) { return a.mark.All() < b.mark.All(); }

std::string ModelOf(SDL_JoystickID joystick)
{
  char guid[33];
  SDL_GUIDToString(SDL_GetJoystickGUIDForID(joystick), guid, sizeof guid);
  return guid;
}

// Those there are at the start, in an order that is the same in every program
void Number(const SDL_JoystickID* all, int count)
{
  for (int i = 0; i < count; ++i) s_twins[ModelOf(all[i])].push_back({MarkOf(all[i]), all[i]});
  for (auto& [model, twins] : s_twins)
    std::stable_sort(twins.begin(), twins.end(), Before);
}

// The model, and which of several alike it is. Empty while that can't be told
std::string IdOf(SDL_JoystickID joystick)
{
  const std::string model = ModelOf(joystick);
  const std::vector<Twin>& twins = s_twins[model];
  for (size_t i = 0; i < twins.size(); ++i)
    if (twins[i].joystick == joystick) return i ? model + "#" + std::to_string(i + 1) : model;
  return {};
}

// Finds the place of one that was plugged in: that of the one it was, or a new one. With --only-players it could otherwise be given to
// another player, so where several are missing and nothing tells which it is, it waits until as many are back. They then have the order
// they had before. Returns those that have a place now
std::vector<SDL_JoystickID> Place(SDL_JoystickID joystick)
{
  const std::string model = ModelOf(joystick);
  std::vector<Twin>&twins = s_twins[model], &unsure = s_unsure[model];
  const auto is = [&](const Twin& twin) { return twin.joystick == joystick; };
  if (std::any_of(twins.begin(), twins.end(), is)) return {joystick};
  if (std::any_of(unsure.begin(), unsure.end(), is)) return {};
  const Mark mark = MarkOf(joystick);
  std::vector<SDL_JoystickID> placed;
  const auto take = [&](auto like) {
    const auto it = std::find_if(twins.begin(), twins.end(), [&](const Twin& twin) { return !twin.joystick && like(twin.mark); });
    if (it == twins.end()) return false;
    *it = {mark, joystick};
    placed.push_back(joystick);
    return true;
  };
  // Two with numbers of their own that differ are surely not the same
  const auto missing = [&] {
    std::vector<Twin*> all;
    for (Twin& twin : twins)
      if (!twin.joystick && (mark.serial.empty() || twin.mark.serial.empty())) all.push_back(&twin);
    return all;
  };
  if (take([&](const Mark& gone) { return gone.at == mark.at && gone.serial == mark.serial; }) ||
      take([&](const Mark& gone) { return !mark.serial.empty() && gone.serial == mark.serial; }) ||
      (!s_only && take([](const Mark&) { return true; })))
    ;
  else if (s_only && !missing().empty()) unsure.push_back({mark, joystick});
  else twins.push_back({mark, joystick}), placed.push_back(joystick);
  if (std::vector<Twin*> gone = missing(); !unsure.empty() && unsure.size() >= gone.size())
  {
    std::stable_sort(gone.begin(), gone.end(), [](const Twin* a, const Twin* b) { return a->mark.All() < b->mark.All(); });
    std::stable_sort(unsure.begin(), unsure.end(), Before);
    for (size_t i = 0; i < unsure.size(); ++i)
    {
      if (i < gone.size()) *gone[i] = unsure[i];
      else twins.push_back(unsure[i]);
      placed.push_back(unsure[i].joystick);
    }
    unsure.clear();
  }
  return placed;
}

void Open(SDL_JoystickID joystick)
{
  if (s_devices.count(joystick)) return;
  Device device;
  device.id = IdOf(joystick);
  if (!Named(device.id))
  {
    Log("controller: %s, not for this copy", device.id.c_str());
    return;
  }
  device.gamepad = SDL_OpenGamepad(joystick);
  if (!device.gamepad) return;
  device.port = PortOf(device.id);
  const char* name = SDL_GetGamepadName(device.gamepad);
  Log("controller: %s, %s, player %d", device.id.c_str(), name ? name : "", device.port + 1);
  s_devices[joystick] = device;
}

void Add(SDL_JoystickID joystick)
{
  const std::vector<SDL_JoystickID> placed = Place(joystick);
  if (placed.empty()) Log("controller: %s, one of several that are missing", ModelOf(joystick).c_str());
  for (const SDL_JoystickID each : placed)
  {
    Open(each);
    if (each == joystick) continue;
    // The menu wasn't told of it when it came, as it was nobody's then
    SDL_Event event{};
    event.gdevice.type = SDL_EVENT_GAMEPAD_ADDED, event.gdevice.which = each;
    SDL_PushEvent(&event);
  }
}

void Shake(Device& device, uint16_t strong, uint16_t weak)
{
  // (one that another program has now is that one's to shake)
  if (device.gamepad && !pogue_overlay_sdl3_hears(s_helper, SDL_GetGamepadID(device.gamepad))) strong = weak = 0;
  // The controller stops by itself after a while, should this program be gone
  const uint64_t now = SDL_GetTicks();
  if (strong == device.shake[0] && weak == device.shake[1] && (!(strong | weak) || now - device.shaken_at < 1000)) return;
  device.shake[0] = strong, device.shake[1] = weak;
  device.shaken_at = now;
  if (device.gamepad) SDL_RumbleGamepad(device.gamepad, strong, weak, strong | weak ? 2000 : 0);
}

} // namespace

bool AddPlayer(const std::string& value)
{
  const size_t equals = value.rfind('=');
  if (equals == value.npos || !equals || equals + 2 != value.size()) return false;
  const int player = value[equals + 1] - '0';
  if (player < 1 || player > PORTS) return false;
  s_players[value.substr(0, equals)] = player - 1;
  return true;
}

int PrintControllers()
{
  SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
  if (!SDL_Init(SDL_INIT_GAMEPAD)) return Fail("controllers-failed", std::string("the controllers can't be read: ") + SDL_GetError());
  Json json;
  json.Open('[');
  int count = 0;
  SDL_JoystickID* all = SDL_GetGamepads(&count);
  Number(all, count);
  for (int i = 0; i < count; ++i)
  {
    const char* name = SDL_GetGamepadNameForID(all[i]);
    json.Open('{').Key("id").Text(IdOf(all[i])).Key("name").Text(name ? name : "").Close('}');
  }
  SDL_free(all);
  json.Close(']').Print();
  SDL_Quit();
  return 0;
}

namespace input {

int Players()
{
  int most = 1;
  for (const auto& [id, port] : s_players) most = std::max(most, port + 1);
  return most;
}

void Share(PogueOverlaySDL3* helper)
{
  s_helper = helper;
  if (!On("only_players")) return;
  std::vector<const char*> ids;
  for (const auto& [id, port] : s_players) ids.push_back(id.c_str());
  static const char* none;
  pogue_overlay_sdl3_give(helper, ids.empty() ? &none : ids.data(), int(ids.size()));
}

void Open(bool rumble)
{
  std::lock_guard lock(s_lock);
  s_rumble = rumble;
  s_only = On("only_players");
  s_devices[0].id = "keyboard";
  s_devices[0].port = PortOf("keyboard");
  if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) Log("warning controllers: %s", SDL_GetError());
  int count = 0;
  SDL_JoystickID* all = SDL_GetGamepads(&count);
  Number(all, count);
  for (int i = 0; i < count; ++i) Add(all[i]);
  SDL_free(all);
}

void Close()
{
  LetGo();
  std::lock_guard lock(s_lock);
  for (auto& [id, device] : s_devices)
    if (device.gamepad) SDL_CloseGamepad(device.gamepad);
  s_devices.clear();
  s_twins.clear(), s_unsure.clear();
}

bool Ours(const SDL_Event& event)
{
  if (event.type >= SDL_EVENT_GAMEPAD_AXIS_MOTION && event.type <= SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED)
  {
    std::lock_guard lock(s_lock);
    return !s_only || event.type == SDL_EVENT_GAMEPAD_REMOVED || s_devices.count(event.gdevice.which);
  }
  // Keys, the mouse, fingers and pens: they go together
  const bool typed = event.type >= SDL_EVENT_KEY_DOWN && event.type < SDL_EVENT_JOYSTICK_AXIS_MOTION;
  const bool touched = event.type >= SDL_EVENT_FINGER_DOWN && event.type <= SDL_EVENT_FINGER_CANCELED;
  const bool drawn = event.type >= SDL_EVENT_PEN_PROXIMITY_IN && event.type <= SDL_EVENT_PEN_AXIS;
  return !(typed || touched || drawn) || Named("keyboard");
}

void Event(const SDL_Event& event)
{
  std::lock_guard lock(s_lock);
  switch (event.type)
  {
    case SDL_EVENT_GAMEPAD_ADDED: Add(event.gdevice.which); break;
    case SDL_EVENT_GAMEPAD_REMOVED:
      for (auto& [model, twins] : s_twins)
        for (Twin& twin : twins)
          if (twin.joystick == event.gdevice.which) twin.joystick = 0;
      for (auto& [model, unsure] : s_unsure)
        std::erase_if(unsure, [&](const Twin& twin) { return twin.joystick == event.gdevice.which; });
      if (const auto it = s_devices.find(event.gdevice.which); it != s_devices.end())
      {
        SDL_CloseGamepad(it->second.gamepad);
        s_devices.erase(it);
      }
      break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
      if (const auto it = s_devices.find(event.gbutton.which); it != s_devices.end())
        if (const int button = ButtonFor(event.gbutton.button); button >= 0)
        {
          if (event.gbutton.down) it->second.buttons |= 1u << button;
          else it->second.buttons &= ~(1u << button);
        }
      break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
      if (const auto it = s_devices.find(event.gaxis.which); it != s_devices.end() && event.gaxis.axis < SDL_GAMEPAD_AXIS_COUNT)
        it->second.axes[event.gaxis.axis] = event.gaxis.value;
      break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
    {
      if (event.key.repeat) break;
      Device& keyboard = s_devices[0];
      for (const Key& key : KEYS)
      {
        if (key.code != event.key.scancode) continue;
        if (key.button >= 0)
        {
          if (event.key.down) keyboard.buttons |= 1u << key.button;
          else keyboard.buttons &= ~(1u << key.button);
        }
        // The key pressed last counts, and letting go of the other one changes nothing
        else if (event.key.down) keyboard.axes[key.axis] = key.toward * 32767;
        else if (keyboard.axes[key.axis] == key.toward * 32767) keyboard.axes[key.axis] = 0;
      }
      break;
    }
    default: break;
  }
}

void LetGo()
{
  std::lock_guard lock(s_lock);
  for (auto& [id, device] : s_devices)
  {
    device.buttons = 0;
    std::fill(std::begin(device.axes), std::end(device.axes), 0);
    Shake(device, 0, 0);
  }
}

void TakeUp()
{
  std::lock_guard lock(s_lock);
  for (auto& [id, device] : s_devices)
    for (int axis = 0; device.gamepad && axis < SDL_GAMEPAD_AXIS_COUNT; ++axis)
      device.axes[axis] = SDL_GetGamepadAxis(device.gamepad, SDL_GamepadAxis(axis));
}

int PlaceOf(int player)
{
  static const int adapters[PORTS] = {0, 2, 3, 4, 1, 5, 6, 7};
  return Players() > 2 ? adapters[player] : player;
}

void Update()
{
  std::lock_guard lock(s_lock);
  s_told = false;
  if (!s_rumble) return;
  for (auto& [id, device] : s_devices)
    if (device.gamepad) Shake(device, s_asked[device.port][0], s_asked[device.port][1]);
}

static float before[PORTS][Pad2::LENGTH]; // what the console was last told

std::string Held()
{
  std::string text;
  for (int player = 0; player < Players(); ++player)
    for (int button = 0; button < Pad2::LENGTH; ++button)
      if (before[player][button] > 0.5f) text += " " + std::to_string(player + 1) + ":" + std::to_string(button);
  return text.empty() ? " nothing" : text;
}

void Ask(int player, float strength) { InputManager::SetPadVibrationIntensity(u32(PlaceOf(player)), strength, strength); }

void Feed()
{
  float held[PORTS][Pad2::LENGTH] = {};
  {
    std::lock_guard lock(s_lock);
    for (const auto& [id, device] : s_devices)
    {
      float* pad = held[device.port];
      const auto press = [&](int button, float value) { pad[button] = std::max(pad[button], std::min(value, 1.0f)); };
      // This console's buttons know how hard they are pressed; ours are pressed all the way, but for the triggers
      for (int button = 0; button < Pad2::PAD_ANALOG; ++button)
        if (device.buttons >> button & 1) press(button, 1);
      const auto axis = [&](int which) { return float(device.axes[which]) / 32767; };
      press(Pad2::PAD_L2, axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER)), press(Pad2::PAD_R2, axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
      const auto stick = [&](int which, int less, int more) { press(less, -axis(which)), press(more, axis(which)); };
      stick(SDL_GAMEPAD_AXIS_LEFTX, Pad2::PAD_L_LEFT, Pad2::PAD_L_RIGHT);
      stick(SDL_GAMEPAD_AXIS_LEFTY, Pad2::PAD_L_UP, Pad2::PAD_L_DOWN);
      stick(SDL_GAMEPAD_AXIS_RIGHTX, Pad2::PAD_R_LEFT, Pad2::PAD_R_RIGHT);
      stick(SDL_GAMEPAD_AXIS_RIGHTY, Pad2::PAD_R_UP, Pad2::PAD_R_DOWN);
    }
  }
  const int players = Players();
  for (int player = 0; player < players; ++player)
    for (int button = 0; button < Pad2::LENGTH; ++button)
      if (held[player][button] != before[player][button])
        Pad::SetControllerState(u32(PlaceOf(player)), u32(button), before[player][button] = held[player][button]);
}

} // namespace input
} // namespace pogue

// The console shakes a controller
void InputManager::SetPadVibrationIntensity(u32 place, float large, float small)
{
  using namespace pogue;
  const uint16_t strength[2] = {uint16_t(std::clamp(large, 0.0f, 1.0f) * 65535), uint16_t(std::clamp(small, 0.0f, 1.0f) * 65535)};
  bool tell = false;
  {
    std::lock_guard lock(s_lock);
    for (int player = 0; player < input::Players(); ++player)
    {
      if (input::PlaceOf(player) != int(place) || !std::memcmp(s_asked[player], strength, sizeof strength)) continue;
      std::memcpy(s_asked[player], strength, sizeof strength);
      tell |= std::any_of(s_devices.begin(), s_devices.end(), [&](const auto& each) { return each.second.gamepad && each.second.port == player; });
    }
    tell = tell && s_rumble && !s_told;
    s_told |= tell;
  }
  if (!tell) return;
  SDL_Event event{};
  event.type = SDL_EVENT_USER;
  SDL_PushEvent(&event);
}

void InputManager::PauseVibration()
{
  using namespace pogue;
  std::lock_guard lock(s_lock);
  std::memset(s_asked, 0, sizeof s_asked);
}
