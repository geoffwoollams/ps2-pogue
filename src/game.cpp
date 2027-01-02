#include "game.h"

#include "bios.h"
#include "cards.h"
#include "console.h"
#include "crash.h"
#include "discs.h"
#include "graphics.h"
#include "input.h"
#include "lan.h"
#include "netconf.h"
#include "patches.h"
#include "picture.h"
#include "script.h"
#include "settings.h"
#include "states.h"
#include "watch.h"
#include "words.h"

#include "PrecompiledHeader.h"
#include "common/CrashHandler.h"

#include <pogue_overlay_sdl3.h>
#include <SDL3/SDL_system.h>

#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <thread>

// SDL's own pointer to libdecor's function: null where libdecor, which draws the window's frame on some Wayland desktops, isn't used
extern "C" int (*WAYLAND_libdecor_dispatch)(struct libdecor*, int timeout);

namespace pogue {

namespace {

constexpr uint64_t MOUSE_IDLE = 3000; // milliseconds
constexpr uint32_t DISC_ITEM = 1;
constexpr uint64_t LONGEST_QUIET = 30000; // milliseconds in which linked consoles may say nothing in the middle of a match

bool s_hang_at_end; // for tests

struct Runner
{
  SDL_Window* window = nullptr;
  SDL_Surface* icon = nullptr;
  PogueOverlay* overlay = nullptr;
  PogueOverlaySDL3* helper = nullptr;
  std::string name; // for screenshots
  Game game;
  int disc = 0;     // the one in the console
  std::vector<std::string> patches; // chosen, and there
  bool wide = false;                // one of them is for a wider picture
  bool running = true, paused = false;
  bool menu_pauses = false;  // the menu is open
  bool pausing = false;      // and waits for the console to stop for it
  uint64_t linked_at = 0;    // when the game was last being played with other consoles
  bool fast = false; // as fast as it goes: for tests
  uint64_t mouse_at = 0;
  bool mouse_hidden = false;
};
Runner r;

// The player wants out, by what waits to be dealt with while the window's thread waits for something that may be stuck. All of it is
// dealt with as ever if that comes back
void Look(uint64_t waited)
{
  constexpr uint64_t ENOUGH = 1000;    // milliseconds
  constexpr uint64_t FROZEN = 10'000;  // no disk or driver takes that long, so the menu won't open any more
  constexpr uint64_t FOR_MENU = 2'500;
  constexpr float BAR = 32, BUTTON = 46; // the title bar's, before its scale
  if (waited < ENOUGH || watch::Ending()) return;
  // What opens the menu, where quitting is
  if (r.pausing && waited >= FOR_MENU && console::Quiet() >= FROZEN) return watch::End(0, true);
  SDL_PumpEvents();
  if (SDL_HasEvent(SDL_EVENT_QUIT) || SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED)) return watch::End();
  if (!r.overlay || !r.window) return;
  static SDL_Event events[256];
  const int count = SDL_PeepEvents(events, int(std::size(events)), SDL_PEEKEVENT, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_BUTTON_UP);
  int width, height;
  SDL_GetWindowSizeInPixels(r.window, &width, &height);
  const float density = SDL_GetWindowPixelDensity(r.window), bar = float(pogue_overlay_bar_height(r.overlay));
  for (int i = 0; i < count; ++i)
  {
    const SDL_MouseButtonEvent& button = events[i].button;
    const float x = button.x * density, y = button.y * density;
    if (button.button == SDL_BUTTON_LEFT && x >= float(width) - bar * BUTTON / BAR && y < bar) return watch::End();
  }
}

// The menu is held by this thread. The drawing thread has it while it gives it to the driver, where it can get stuck
struct Menu
{
  Menu()
  {
    const uint64_t start = watch::Now();
    while (!picture::g_menu.try_lock_for(std::chrono::milliseconds(100))) Look(watch::Now() - start);
  }
  ~Menu() { picture::g_menu.unlock(); }
  Menu(const Menu&) = delete;
  Menu& operator=(const Menu&) = delete;
};


// The X11 window of another program's that ours is to be in, or null
const char* Parent()
{
  const char* parent = std::getenv("POGUE_WINDOW_PARENT");
  return parent && *parent ? parent : nullptr;
}

void Crashed(int number, siginfo_t* info, void* context)
{
  crashed::Where(number, info, context);
  static const char log[] = "error crashed: the game's program stopped by mistake\n";
  static const char json[] = "{\"error\": {\"code\": \"crashed\", \"message\": \"the emulator stopped by mistake\"}}\n";
  [[maybe_unused]] ssize_t wrote = write(LogFile(), log, sizeof log - 1);
  wrote = write(STDOUT_FILENO, json, sizeof json - 1);
  cards::Rescue();
  crashed::Callers();
  std::signal(number, SIG_DFL);
  raise(number);
}

void HandleSignals()
{
  struct sigaction end{};
  end.sa_handler = [](int) { watch::End(); };
  for (const int number : {SIGTERM, SIGINT, SIGHUP}) sigaction(number, &end, nullptr);
  static uint8_t stack[1 << 16];
  const stack_t alternate{stack, 0, sizeof stack};
  sigaltstack(&alternate, nullptr);
  crashed::Ready();
  struct sigaction crash{};
  crash.sa_sigaction = Crashed;
  crash.sa_flags = SA_ONSTACK | SA_NODEFER | SA_SIGINFO;
  for (const int number : {SIGSEGV, SIGBUS, SIGABRT, SIGFPE, SIGILL}) sigaction(number, &crash, nullptr);
}

std::string FullPath(const std::string& path)
{
  std::error_code error;
  return fs::absolute(path, error).lexically_normal().string();
}

// The set to play, and which of its discs is first
bool ChooseDiscs(const Launch& launch, int* first, Problem* problem)
{
  const std::string wanted = FullPath(launch.path);
  std::vector<Game> games = FindGames(launch.path, problem);
  if (games.empty()) return false;
  if (games.size() > 1)
  {
    *problem = {"several-games", "there are several games in " + wanted + ": info gives the path of each"};
    return false;
  }
  r.game = games[0];
  if (!launch.discs.empty())
  {
    const Disc one = games[0].discs[0];
    r.game.discs.clear();
    for (const std::string& path : launch.discs)
    {
      const std::vector<Game> found = FindGames(path, problem);
      if (found.empty()) return false;
      const std::string full = FullPath(path);
      const auto& discs = found[0].discs;
      const auto it = std::find_if(discs.begin(), discs.end(), [&](const Disc& disc) { return disc.path == full; });
      r.game.discs.push_back(it == discs.end() ? discs[0] : *it);
    }
    const auto& discs = r.game.discs;
    // Not one of the discs named, so it comes before them
    if (std::none_of(discs.begin(), discs.end(), [&](const Disc& disc) { return disc.path == one.path || disc.path == wanted; }))
      r.game.discs.insert(r.game.discs.begin(), one);
  }
  *first = 0;
  for (size_t i = 0; i < r.game.discs.size(); ++i)
    if (r.game.discs[i].path == wanted) *first = int(i);
  return true;
}

int StoredVolume()
{
  const std::string& chosen = Get("volume");
  if (chosen != "last") return std::atoi(chosen.c_str());
  const auto text = ReadFile(DataFolder() / "volume", 8);
  return text && !text->empty() ? std::clamp(std::atoi(std::string(text->begin(), text->end()).c_str()), 0, 100) : 100;
}

void SetVolume(int percent)
{
  console::SetVolume(percent);
  if (Get("volume") != "last") return;
  const std::string text = std::to_string(percent);
  WriteFile(DataFolder() / "volume", text.data(), text.size());
}

std::string OverlayText(const char* english, int number)
{
  char text[256];
  pogue_overlay_text(r.overlay, english, number, text, sizeof text);
  return text;
}

void ShowDiscs()
{
  const int count = int(r.game.discs.size());
  if (count < 2) return;
  std::vector<std::string> names;
  std::vector<const char*> choices;
  for (int i = 0; i < count; ++i)
  {
    const int number = r.game.discs[size_t(i)].number;
    names.push_back(OverlayText("Disc {number}", number ? number : i + 1));
  }
  for (const std::string& each : names) choices.push_back(each.c_str());
  const std::string text = OverlayText("Change Disc", 0);
  PogueOverlayItem item{};
  item.id = DISC_ITEM;
  item.text = text.c_str();
  item.choices = choices.data();
  item.choice_count = int32_t(choices.size());
  item.chosen = r.disc;
  pogue_overlay_set_item(r.overlay, &item);
}

// PCSX2 opens the tray for a second, which games look for
void ChangeDisc(int disc)
{
  if (disc < 0 || disc >= int(r.game.discs.size()) || disc == r.disc) return;
  if (console::ChangeDisc(r.game.discs[size_t(disc)].path)) r.disc = disc;
  Log("disc: %d of %d", r.disc + 1, int(r.game.discs.size()));
  const Menu held;
  ShowDiscs();
}

// With the menu held
void ShowSlot(int slot) { pogue_overlay_set_slot(r.overlay, slot, states::Time(slot)); }

bool SaveState(int slot)
{
  const uint64_t start = SDL_GetTicks();
  bool worked = false;
  console::Do([&] { worked = states::Save(slot); });
  Log("state %d: %s in %d ms", slot + 1, worked ? "saved" : "error not saved", int(SDL_GetTicks() - start));
  const Menu held;
  ShowSlot(slot);
  return worked;
}

bool LoadState(int slot)
{
  const uint64_t start = SDL_GetTicks();
  bool worked = false;
  console::Do([&] { worked = states::Load(slot); });
  Log("state %d: %s in %d ms", slot + 1, worked ? "loaded" : "error not loaded", int(SDL_GetTicks() - start));
  return worked;
}

// Of the game alone, as it is in the window
console::Picture TakePicture()
{
  int32_t x, y, width, height;
  {
    const Menu held;
    pogue_overlay_picture_rect(r.overlay, &x, &y, &width, &height);
  }
  return console::TakePicture(width, height);
}

bool Screenshot()
{
  const char* folder = SDL_GetUserFolder(SDL_FOLDER_SCREENSHOTS);
  if (!folder) folder = SDL_GetUserFolder(SDL_FOLDER_PICTURES);
  const fs::path in = folder ? fs::path(folder) : DataFolder() / "screenshots";
  std::error_code error;
  fs::create_directories(in, error);
  char time[32];
  const std::time_t now = std::time(nullptr);
  std::strftime(time, sizeof time, " %Y-%m-%d %H-%M-%S", std::localtime(&now));
  std::string name = r.name.substr(0, 200);
  while (!ValidUtf8(name)) name.pop_back();
  for (char& c : name)
    if (c == '/' || uint8_t(c) < ' ') c = '_';
  if (name.empty() || name[0] == '.') name = "PlayStation 2" + name;
  fs::path path = in / (name + time + ".png");
  for (int i = 2; fs::exists(path, error); ++i) path = in / (name + time + " " + std::to_string(i) + ".png");
  return console::SavePicture(TakePicture(), path);
}

void Answer(void (*how)(PogueOverlay*, bool), bool worked)
{
  const Menu held;
  how(r.overlay, worked);
}

// The menu pauses the game, but not one played with other consoles: they don't wait, and would drop this one. A match may be
// quiet for a while, and one paused then would stay quiet, so it has to be over for longer than that
void Pause()
{
  const uint64_t now = SDL_GetTicks();
  if (lan::Linked())
  {
    if (!r.linked_at) Log("playing with other consoles");
    r.linked_at = now;
  }
  else if (r.linked_at && now - r.linked_at > LONGEST_QUIET)
  {
    Log("no longer playing with other consoles");
    r.linked_at = 0;
  }
  const bool pause = r.menu_pauses && !r.linked_at;
  if (pause == r.paused) return;
  r.paused = pause;
  r.pausing = pause;
  console::SetPaused(pause);
  r.pausing = false;
}

void DoActions()
{
  while (r.running)
  {
    // The menu isn't held while the console does something: the thread that draws needs it
    PogueOverlayAction action;
    {
      const Menu held;
      if (!pogue_overlay_sdl3_next_action(r.helper, &action)) break;
    }
    switch (action.type)
    {
      case POGUE_OVERLAY_MENU_OPENED: input::LetGo(); break;
      case POGUE_OVERLAY_MENU_CLOSED: input::TakeUp(); break;
      case POGUE_OVERLAY_SET_PAUSED:
        r.menu_pauses = action.a;
        Pause();
        break;
      case POGUE_OVERLAY_SAVE_STATE: Answer(pogue_overlay_state_result, SaveState(action.a)); break;
      case POGUE_OVERLAY_LOAD_STATE: Answer(pogue_overlay_state_result, LoadState(action.a)); break;
      case POGUE_OVERLAY_SET_VOLUME: SetVolume(action.a); break;
      case POGUE_OVERLAY_SCREENSHOT: Answer(pogue_overlay_screenshot_result, Screenshot()); break;
      case POGUE_OVERLAY_HOST_ITEM:
      {
        if (uint32_t(action.a) != DISC_ITEM) break;
        ChangeDisc(action.b);
        const Menu held;
        pogue_overlay_close(r.overlay);
        break;
      }
      case POGUE_OVERLAY_QUIT: r.running = false; break;
      default: break;
    }
  }
}

void DoEvent(const SDL_Event& event)
{
  // Controllers come and go whether or not the menu is open
  if (event.type == SDL_EVENT_GAMEPAD_ADDED || event.type == SDL_EVENT_GAMEPAD_REMOVED) input::Event(event);
  if (!input::Ours(event)) return;
  if (event.type == SDL_EVENT_MOUSE_MOTION)
  {
    r.mouse_at = SDL_GetTicks();
    if (r.mouse_hidden) SDL_ShowCursor(), r.mouse_hidden = false;
  }
  if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) console::SetWindow(r.window);
  if (event.type == SDL_EVENT_KEY_DOWN && (event.key.scancode == SDL_SCANCODE_F11 ||
                                           (event.key.scancode == SDL_SCANCODE_RETURN && event.key.mod & SDL_KMOD_ALT)))
  {
    if (!event.key.repeat && !Parent()) SDL_SetWindowFullscreen(r.window, !(SDL_GetWindowFlags(r.window) & SDL_WINDOW_FULLSCREEN));
    return;
  }
  {
    const Menu held;
    if (pogue_overlay_sdl3_event(r.helper, &event)) return;
  }
  if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) r.running = false;
  if (event.type != SDL_EVENT_GAMEPAD_ADDED && event.type != SDL_EVENT_GAMEPAD_REMOVED) input::Event(event);
}

// For tests: what the player does while the console is stuck, and so can't run the script
void DoLater(const std::string& what, double seconds)
{
  static std::string action;
  action = what;
  SDL_AddTimer(Uint32(seconds * 1000), [](void*, SDL_TimerID, Uint32) -> Uint32 {
    SDL_Event event{};
    const SDL_WindowID window = SDL_GetWindowID(r.window);
    if (action == "close")
    {
      event.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
      event.window.windowID = window;
      SDL_PushEvent(&event);
    }
    else if (action == "button")
    {
      int width, height;
      SDL_GetWindowSize(r.window, &width, &height);
      for (const bool down : {true, false})
      {
        event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.windowID = window;
        event.button.button = SDL_BUTTON_LEFT;
        event.button.down = down;
        event.button.x = float(width - 10), event.button.y = 10;
        SDL_PushEvent(&event);
      }
    }
    else if (action == "keys")
      for (const SDL_Scancode code : {SDL_SCANCODE_LSHIFT, SDL_SCANCODE_ESCAPE})
      {
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.windowID = window;
        event.key.scancode = code;
        event.key.mod = SDL_KMOD_LSHIFT;
        event.key.down = true;
        SDL_PushEvent(&event);
      }
    return 0;
  }, nullptr);
}

// For tests: a part of the program gets stuck, as by a mistake in PCSX2 or a driver
void HangHere(const std::string& what)
{
  if (what == "disk") cards::Hang();
  else if (what == "end") s_hang_at_end = true;
  else if (what == "menu") std::thread([] { picture::g_menu.lock(); }).detach();
  // by the names PCSX2 gives its threads
  else if (!console::Hang(what == "console" ? "CPU" : what == "drawing" ? "GS" : what == "vectors" ? "MTVU" : what))
    return Log("error script: there is no %s to hang", what.c_str());
  Log("hang: %s", what.c_str());
}


void DoScript(const std::vector<std::string>& words)
{
  const std::string &what = words[0], &value = words.size() > 1 ? words[1] : what;
  const int number = std::atoi(value.c_str());
  if (what == "quit") r.running = false;
  else if (what == "shot") console::SavePicture(words.size() > 2 ? console::TakePicture(std::atoi(words[2].c_str()), 4096) : TakePicture(), value);
  else if (what == "save") SaveState(number - 1);
  else if (what == "load") LoadState(number - 1);
  else if (what == "disc") ChangeDisc(number - 1);
  else if (what == "fast") r.fast = value == "on", console::SetFast(r.fast);
  else if (what == "run") [[maybe_unused]] const int status = std::system(value.c_str());
  else if (what == "menu")
  {
    const Menu held;
    pogue_overlay_open(r.overlay);
  }
  else if (what == "held") Log("held:%s", input::Held().c_str());
  else if (what == "shake") input::Ask(number - 1, words.size() > 2 ? 0 : 1);
  else if (what == "crash") *static_cast<volatile int*>(nullptr) = 0;
  else if (what == "term") raise(SIGTERM);
  else if (what == "hang") HangHere(value);
  else if (what == "later" && words.size() > 2) DoLater(words[2], std::atof(value.c_str()));
  else if (what == "card") console::WriteCard();
  else if (what == "report")
  {
    const console::Report now = console::Measure();
    Log("report: %.2f frames a second, %.1f %% speed, longest %.1f ms; busy: console %.0f %%, drawing %.0f %%, vectors %.0f %%, card %.0f %%",
        now.fps, now.speed, now.longest, now.console, now.drawing, now.vector, now.card);
  }
  else Log("error script: %s?", what.c_str());
}

void Loop()
{
  while (r.running && !watch::Ending())
  {
    if (!console::Running())
    {
      Log("error the console has stopped");
      break;
    }
    SDL_Event event;
    bool turn = false, moved = false;
    if (script::Active())
    {
      // A turn is a frame of the game, however fast, or a sixtieth of a second while it is paused
      turn = console::BeginTurn(16);
      if (turn || r.paused) script::Run(DoScript);
    }
    else
    {
      int32_t change;
      {
        const Menu held;
        change = pogue_overlay_next_change(r.overlay);
      }
      // Input goes to the game at once; nothing else moves but the menu
      if (SDL_WaitEventTimeout(&event, change < 0 ? 100 : std::clamp(change, 4, 100))) DoEvent(event), moved = true;
      moved |= change >= 0;
    }
    while (SDL_PollEvent(&event)) DoEvent(event), moved = true;
    {
      const Menu held;
      pogue_overlay_sdl3_update(r.helper);
    }
    DoActions();
    Pause();
    input::Update();
    if (r.paused && (moved || script::Active())) console::Present();
    if (turn) console::EndTurn();
    bool in_menu;
    {
      const Menu held;
      in_menu = pogue_overlay_has_input(r.overlay);
    }
    if (!r.mouse_hidden && !in_menu && SDL_GetTicks() - r.mouse_at > MOUSE_IDLE) SDL_HideCursor(), r.mouse_hidden = true;
  }
}

// Xlib's XErrorEvent
struct WindowError
{
  int type;
  void* display;
  unsigned long id, serial; // of the window or whatever it is about; of the request
  unsigned char code, request, minor;
};
std::atomic<unsigned long> s_inside_as; // our window, once it is in the other program's
std::atomic<bool> s_no_parent, s_gone; // s_gone: our window is, and the other program's with it

// Xlib ends the program at any error, if it isn't told otherwise. Once our window is in the other one, that it is gone means that the
// other program is: the game then ends as at SIGTERM, its cards written
int OnWindowError(void*, WindowError* error)
{
  constexpr int BAD_WINDOW = 3, BAD_DRAWABLE = 9;
  const unsigned long ours = s_inside_as;
  if (!ours) s_no_parent = true;
  else if (error->id == ours && (error->code == BAD_WINDOW || error->code == BAD_DRAWABLE)) s_gone = true, watch::End();
  return 0;
}

// Xlib's XDestroyWindowEvent
struct WindowGone
{
  int type;
  unsigned long serial;
  int sent;
  void* display;
  unsigned long told, window;
};

// Drawing into a window that is gone needn't be an error
bool OnWindowEvent(void*, XEvent* event)
{
  constexpr int DESTROY_NOTIFY = 17;
  const auto* gone = reinterpret_cast<const WindowGone*>(event);
  if (gone->type == DESTROY_NOTIFY && gone->window == s_inside_as) s_gone = true, watch::End();
  return true;
}

// Puts our window into it before it is ever seen. That program decides from then on where it is and how large
bool EnterParent()
{
  using Id = unsigned long;
  char* end = nullptr;
  const Id parent = std::strtoul(Parent(), &end, 10);
  if (!parent || *end) return SDL_SetError("POGUE_WINDOW_PARENT isn't a window's number: %s", Parent());
  const SDL_PropertiesID all = SDL_GetWindowProperties(r.window);
  void* display = SDL_GetPointerProperty(all, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
  const Id window = Id(SDL_GetNumberProperty(all, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
  if (!display) return SDL_SetError("POGUE_WINDOW_PARENT is for X11 only");
  void* library = dlopen("libX11.so.6", RTLD_NOW); // SDL has it open too
  const auto find = [&](const char* name) { return library ? dlsym(library, name) : nullptr; };
  using Handler = int (*)(void*, WindowError*);
  const auto handle = reinterpret_cast<Handler (*)(Handler)>(find("XSetErrorHandler"));
  const auto measure = reinterpret_cast<int (*)(void*, Id, Id*, int*, int*, unsigned*, unsigned*, unsigned*, unsigned*)>(find("XGetGeometry"));
  const auto move = reinterpret_cast<int (*)(void*, Id, Id, int, int)>(find("XReparentWindow"));
  const auto sync = reinterpret_cast<int (*)(void*, int)>(find("XSync"));
  if (!handle || !measure || !move || !sync) return SDL_SetError("libX11.so.6 can't be used");
  sync(display, 0);
  handle(OnWindowError);
  Id root;
  int x, y;
  unsigned width, height, border, depth;
  if (measure(display, parent, &root, &x, &y, &width, &height, &border, &depth)) move(display, window, parent, 0, 0);
  else s_no_parent = true;
  sync(display, 0);
  if (s_no_parent) return SDL_SetError("there is no window %lu to be in", parent);
  s_inside_as = window;
  SDL_SetX11EventHook(OnWindowEvent, nullptr);
  SDL_ShowWindow(r.window);
  SDL_SyncWindow(r.window);
  SDL_GetWindowSizeInPixels(r.window, &x, &y);
  Log("window: in %lu, %dx%d", parent, x, y);
  return true;
}

// SDL waits without a time limit for the window's first event. If its thread for the pointer has read that one already, libdecor handles
// it and waits for another, which never comes. With a limit SDL looks again whether the window is ready
void LimitLibdecor()
{
  static decltype(WAYLAND_libdecor_dispatch) s_dispatch;
  if (!WAYLAND_libdecor_dispatch || s_dispatch) return;
  s_dispatch = WAYLAND_libdecor_dispatch;
  WAYLAND_libdecor_dispatch = [](struct libdecor* context, int timeout) { return s_dispatch(context, timeout < 0 ? 50 : timeout); };
}

bool OpenWindow(const Launch& launch)
{
  LimitLibdecor();
  // Two thirds of the display, where 720 lines are too few or too many
  int height = 720;
  SDL_Rect display;
  if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &display)) height = std::clamp(display.h * 2 / 3, 240, 1440);
  const bool wide = r.wide || On("widescreen") || Get("picture_shape") == "16:9";
  const SDL_PropertiesID all = SDL_CreateProperties();
  SDL_SetStringProperty(all, SDL_PROP_WINDOW_CREATE_TITLE_STRING, r.name.c_str());
  SDL_SetNumberProperty(all, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, wide ? height * 16 / 9 : height * 4 / 3);
  SDL_SetNumberProperty(all, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, height);
  SDL_SetNumberProperty(all, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, Sint64(SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                        (Parent() ? SDL_WINDOW_HIDDEN | SDL_WINDOW_BORDERLESS : launch.windowed ? 0 : SDL_WINDOW_FULLSCREEN) | pogue_overlay_sdl3_window_flags(r.overlay)));
  // PCSX2 draws in it, not SDL
  SDL_SetBooleanProperty(all, SDL_PROP_WINDOW_CREATE_EXTERNAL_GRAPHICS_CONTEXT_BOOLEAN, true);
  r.window = SDL_CreateWindowWithProperties(all);
  SDL_DestroyProperties(all);
  return r.window && (!Parent() || EnterParent());
}

void ChoosePatches(const Launch& launch)
{
  if (launch.patches.empty()) return;
  const std::vector<Patch> all = PatchesToChoose(r.game.discs);
  for (const std::string& name : launch.patches)
  {
    const auto it = std::find_if(all.begin(), all.end(), [&](const Patch& patch) { return patch.name == name; });
    Log("patch: %s%s", name.c_str(), it == all.end() ? ": left out, this game has none of that name" : "");
    if (it == all.end()) continue;
    r.patches.push_back(name);
    r.wide |= it->kind == "widescreen";
  }
}

void MakeOverlay(const Launch& launch)
{
  PogueOverlaySettings settings;
  pogue_overlay_settings_init(&settings);
  if (!launch.title.empty() || !settings.title) settings.title = r.name.c_str();
  else r.name = settings.title;
  if (r.name.find_first_not_of(" \t\r\n") == r.name.npos) r.name = NameForNone(), settings.title = r.name.c_str();
  if (Parent()) settings.bar = false; // nothing there would do anything
  settings.log = [](void*, const char* line) { Log("menu: %s", line); };
  r.overlay = pogue_overlay_new(&settings);
  if (settings.icon)
    r.icon = SDL_LoadPNG(settings.icon);
}

// What the desktop knows the window by: POGUE_OVERLAY_APP_ID, the name of the game's own desktop entry, else "pogue-game".
// Not Pogue's own, as its entry's picture would then stand for every game
const char* AppId()
{
  const char* given = std::getenv("POGUE_OVERLAY_APP_ID");
  const size_t length = given ? std::strlen(given) : 0;
  const auto fine = [](unsigned char c) { return std::isalnum(c) || c == '.' || c == '-' || c == '_'; };
  const bool fits = length && length <= 200 && std::all_of(given, given + length, fine);
  return fits ? given : "pogue-game";
}

// What a desktop calls the program: in its volume mixer, and where it lists what keeps the computer awake. Before SDL_Init, which asks
// for that. (SDLAudioStream.cpp in the core still sets the hint SDL 2 had for the mixer, to "PCSX2": SDL 3 doesn't know it.)
void NameForDesktop()
{
  SDL_SetAppMetadata(r.name.c_str(), nullptr, AppId());
  SDL_SetHint(SDL_HINT_AUDIO_DEVICE_STREAM_NAME, r.name.c_str());
}

int End(int status)
{
  watch::End(status);
  while (s_hang_at_end) SDL_Delay(100);
  picture::SetMenu(nullptr);
  input::Close();
  if (r.helper) pogue_overlay_sdl3_detach(r.helper);
  if (r.overlay) pogue_overlay_free(r.overlay);
  // SDL would wait until a window that is gone is hidden: for ever, or not, as it happens
  if (s_gone) return status;
  if (r.window) SDL_DestroyWindow(r.window);
  SDL_Quit();
  return status;
}

} // namespace

SDL_Window* Window() { return r.window; }

int Play(const Launch& launch)
{
  const uint64_t started = SDL_GetTicks();
  std::error_code error;
  const fs::path data = DataFolder();
  Problem problem;
  int first = 0;
  if (!ChooseDiscs(launch, &first, &problem)) return Fail(problem.code.c_str(), problem.message);
  if (!script::Read()) return Fail("bad-script", "PS2_POGUE_SCRIPT can't be read");
  if (launch.bios.empty()) return Fail("no-bios", "a PlayStation 2 BIOS is needed: --bios PATH");
  if (!fs::exists(launch.bios, error)) return Fail("no-bios", "there is no BIOS at " + launch.bios);
  const std::vector<Bios> bioses = FindBioses(launch.bios, r.game.discs[0].region);
  if (bioses.empty() || !bioses[0].Usable()) return Fail("bad-bios", "not a console's whole PlayStation 2 BIOS: " + launch.bios);

  const std::string id = r.game.discs[0].set;
  const fs::path states_folder = data / "states" / id, cards_folder = data / "cards" / (Get("memory_cards") == "shared" ? "shared" : id);
  for (const fs::path& folder : {data / "core", data / "patches", states_folder, cards_folder}) fs::create_directories(folder, error);
  if (error || access(data.c_str(), W_OK) || access(states_folder.c_str(), W_OK) || access(cards_folder.c_str(), W_OK))
    return Fail("data-folder", "can't write to " + data.string());
  if (!cards::Lock(cards_folder)) return Fail("already-running", "the game is running already");
  StartLog();
  Log("ps2-pogue %s", PS2_POGUE_VERSION);
  UseFixes(r.game.discs[0].serial);
  ChoosePatches(launch);
  Log("bios: %s, %s", bioses[0].id.c_str(), bioses[0].path.c_str());
  const std::optional<fs::path> bios_folder = PlaceBios(bioses[0]);
  if (!bios_folder) return Fail("data-folder", "can't write to " + data.string());
  if (!cards::Prepare(On("second_card"))) return Fail("card-failed", "a memory card in " + cards_folder.string() + " can't be used");
  if (On("lan_play")) netconf::Add(r.game.discs[0].serial, cards_folder / "card1.ps2", *bios_folder, bioses[0].id);
  r.name = !launch.title.empty() ? launch.title : r.game.discs[0].name;
  r.disc = first;

  watch::Start();
  HandleSignals();
  console::WhileWaiting(Look);
  SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
  MakeOverlay(launch);
  NameForDesktop();
  // With --only-players other copies run beside this one: it plays on while it isn't in front. The menu opens every controller there is
  // when it starts, so they come after it then
  const bool only = On("only_players");
  if (only) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1"),
            SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
  if (!SDL_Init(SDL_INIT_VIDEO | (only ? 0 : SDL_INIT_GAMEPAD))) return Fail("no-window", std::string("no window can be shown: ") + SDL_GetError());
  if (!OpenWindow(launch))
  {
    const std::string reason = SDL_GetError();
    return Fail("no-window", "no window can be shown: " + reason), End(1);
  }
  r.helper = pogue_overlay_sdl3_attach(r.overlay, r.window);
  input::Share(r.helper);
  if (r.icon) SDL_SetWindowIcon(r.window, r.icon), SDL_DestroySurface(r.icon);
  SDL_SyncWindow(r.window);

  if (only && !SDL_InitSubSystem(SDL_INIT_GAMEPAD)) Log("warning controllers: %s", SDL_GetError());
  script::Start();
  input::Open(On("rumble"));
  const SDL_DisplayMode* mode = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(r.window));
  const graphics::Card card = graphics::Choose(Get("graphics_card") == "saving");
  Display display{mode ? int(float(mode->h) * mode->pixel_density) : 1080, mode && mode->refresh_rate > 0 ? mode->refresh_rate : 60, card.strong};
  if (int width, height; Parent() && SDL_GetWindowSizeInPixels(r.window, &width, &height))
    display.lines = std::min(height, r.wide || On("widescreen") || Get("picture_shape") == "16:9" ? width * 9 / 16 : width * 3 / 4); // of the picture in its part
  console::Start start;
  start.game = r.game.discs[size_t(first)].path;
  start.program = r.game.IsProgram();
  start.bios_folder = *bios_folder;
  start.cards_folder = cards_folder;
  start.settings = CoreOptions(display);
  start.patches = r.patches;
  start.card = card.name;
  start.fast = !On("frame_limit");
  start.lock_step = script::Active();
  const int volume = StoredVolume();
  for (const char* name : {"StandardVolume", "FastForwardVolume"}) start.settings[{"SPU2/Output", name}] = std::to_string(volume);
  if (On("lan_play")) lan::Identify(id);
  const std::string& renderer = Get("renderer");
  if (renderer != "auto") start.renderers = {renderer};
  else if (card.name.empty()) start.renderers = {"opengl", "software"};
  else start.renderers = {"vulkan", "opengl", "software"};
  console::SetWindow(r.window);
  picture::SetMenu(r.overlay);
  picture::ShowRate(On("show_fps"));
  if (const std::string reason = console::Boot(start); !reason.empty())
  {
    Fail("core-failed", "the game can't be started: " + reason);
    watch::End(1);
    console::Stop();
    return End(1);
  }
  Log("game: %s, %s, %d disc(s), %s, %d times the resolution, display %d lines at %.2f Hz, %s", id.c_str(), r.game.discs[0].name.c_str(),
      int(r.game.discs.size()), console::Renderer().c_str(), ResolutionScale(display), display.lines, display.rate, SDL_GetCurrentVideoDriver());
  console::Do([&] { states::Open(states_folder); });
  {
    const Menu held;
    pogue_overlay_set_state_slots(r.overlay, states::SLOTS);
    for (int slot = 0; slot < states::SLOTS; ++slot) ShowSlot(slot);
    pogue_overlay_set_volume(r.overlay, volume);
    pogue_overlay_set_screenshot(r.overlay, true);
    ShowDiscs();
  }
  r.mouse_at = SDL_GetTicks();
  Log("started in %d ms", int(SDL_GetTicks() - started));

  Loop();

  Log(watch::Ending() ? "told to end" : "ended");
  const bool by_itself = r.running && !watch::Ending();
  if (by_itself) Fail("core-failed", "the game stopped by itself: log.txt says why");
  watch::End(by_itself);
  picture::SetMenu(nullptr);
  console::Stop();
  if (!cards::Finish()) return Fail("card-not-saved", "a memory card can't be written to " + cards_folder.string()), End(1);
  Log("stopped");
  return End(by_itself);
}

} // namespace pogue

// PCSX2 looks at every SIGSEGV first, since it uses them to watch the console's memory, and gives the others here
bool CrashHandler::Install() { return true; }
void CrashHandler::SetWriteDirectory(std::string_view) {}
void CrashHandler::WriteDumpForCaller() {}
void CrashHandler::CrashSignalHandler(int signal, siginfo_t* info, void* context) { pogue::Crashed(signal, info, context); }
