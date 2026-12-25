// PCSX2's ImGuiManager, with our menu's pictures in place of its interface. All of it is on the drawing thread.
#include "picture.h"

#include "PrecompiledHeader.h"
#include "GS/Renderers/Common/GSDevice.h"
#include "Host.h"
#include "ImGui/FullscreenUI.h"
#include "ImGui/ImGuiFullscreen.h"
#include "ImGui/ImGuiManager.h"
#include "ImGui/ImGuiOverlays.h"
#include "PerformanceMetrics.h"

#include <array>
#include <atomic>

// Where the game's picture starts: under the title bar (patches/pcsx2)
extern int g_pogue_picture_top;

namespace pogue::picture {

std::timed_mutex g_menu;

namespace {

PogueOverlay* s_menu;
std::atomic<bool> s_show_rate;

struct Layer
{
  GSTexture* texture = nullptr;
  uint32_t generation = 0;
  bool shown = false;
  float x = 0, y = 0, width = 0, height = 0, opacity = 0;
};
std::array<Layer, POGUE_OVERLAY_LAYER_COUNT> s_layers;
std::vector<uint32_t> s_pixels;

// Premultiplied 0xAARRGGBB to what ImGui's drawing takes: red, green, blue, alpha, not premultiplied
uint32_t Convert(uint32_t pixel)
{
  const uint32_t alpha = pixel >> 24;
  if (!alpha) return 0;
  uint32_t red = pixel >> 16 & 255, green = pixel >> 8 & 255, blue = pixel & 255;
  if (alpha != 255)
  {
    const auto divide = [&](uint32_t value) { return std::min<uint32_t>((value * 255 + alpha / 2) / alpha, 255); };
    red = divide(red), green = divide(green), blue = divide(blue);
  }
  return red | green << 8 | blue << 16 | alpha << 24;
}

void Upload(Layer& layer, const PogueOverlayLayer& from, int x, int y, int width, int height)
{
  s_pixels.resize(size_t(width) * size_t(height));
  for (int row = 0; row < height; ++row)
  {
    const uint32_t* line = from.pixels + size_t(y + row) * size_t(from.pixel_width) + x;
    std::transform(line, line + width, &s_pixels[size_t(row) * size_t(width)], Convert);
  }
  layer.texture->Update(GSVector4i(x, y, x + width, y + height), s_pixels.data(), width * 4);
}

void Forget()
{
  for (Layer& layer : s_layers)
  {
    if (layer.texture) g_gs_device->Recycle(layer.texture);
    layer = {};
  }
}

// What the menu looks like now, before the picture is drawn: textures can't be changed during that
void Take()
{
  std::lock_guard lock(g_menu);
  for (Layer& layer : s_layers) layer.shown = false;
  if (!s_menu || !g_gs_device)
  {
    g_pogue_picture_top = 0;
    return;
  }
  int32_t x, y, width, height;
  pogue_overlay_picture_rect(s_menu, &x, &y, &width, &height);
  g_pogue_picture_top = y;
  PogueOverlayLayer layers[POGUE_OVERLAY_LAYER_COUNT];
  const int32_t count = pogue_overlay_layers(s_menu, layers);
  for (int32_t i = 0; i < count; ++i)
  {
    const PogueOverlayLayer& from = layers[i];
    if (from.id < 0 || from.id >= POGUE_OVERLAY_LAYER_COUNT || from.pixel_width <= 0 || from.pixel_height <= 0) continue;
    Layer& layer = s_layers[size_t(from.id)];
    if (!layer.texture || layer.generation != from.generation)
    {
      if (layer.texture) g_gs_device->Recycle(layer.texture);
      layer.texture = g_gs_device->CreateTexture(from.pixel_width, from.pixel_height, 1, GSTexture::Format::Color);
      if (!layer.texture) continue;
      layer.generation = from.generation;
      Upload(layer, from, 0, 0, from.pixel_width, from.pixel_height);
    }
    else if (from.changed_width > 0 && from.changed_height > 0)
      Upload(layer, from, from.changed_x, from.changed_y, from.changed_width, from.changed_height);
    layer.shown = true;
    layer.x = float(from.x), layer.y = float(from.y), layer.width = float(from.width), layer.height = float(from.height);
    layer.opacity = from.opacity;
  }
}

void Draw()
{
  ImDrawList* list = ImGui::GetForegroundDrawList();
  if (s_show_rate)
  {
    char text[16];
    std::snprintf(text, sizeof text, "%d", int(std::lround(PerformanceMetrics::GetFPS())));
    const float size = std::max(ImGui::GetIO().DisplaySize.y / 30, 13.0f);
    const ImVec2 at(size / 2, float(g_pogue_picture_top) + size / 3);
    list->AddText(nullptr, size, ImVec2(at.x + size / 12, at.y + size / 12), IM_COL32(0, 0, 0, 200), text);
    list->AddText(nullptr, size, at, IM_COL32(255, 255, 255, 255), text);
  }
  for (const Layer& layer : s_layers)
  {
    if (!layer.shown || layer.opacity <= 0) continue;
    list->AddImage(ImTextureID(reinterpret_cast<uintptr_t>(layer.texture->GetNativeHandle())), ImVec2(layer.x, layer.y),
                   ImVec2(layer.x + layer.width, layer.y + layer.height), ImVec2(0, 0), ImVec2(1, 1),
                   IM_COL32(255, 255, 255, int(std::lround(std::min(layer.opacity, 1.0f) * 255))));
  }
}

} // namespace

void SetMenu(PogueOverlay* menu)
{
  std::lock_guard lock(g_menu);
  s_menu = menu;
}

void ShowRate(bool show) { s_show_rate = show; }

} // namespace pogue::picture

// ---- what PCSX2 calls

void Host::BeginPresentFrame() { pogue::picture::Take(); }
void FullscreenUI::Render() {}

namespace ImGuiManager {

static void SetSize()
{
  ImGui::GetIO().DisplaySize = ImVec2(float(g_gs_device->GetWindowWidth()), float(g_gs_device->GetWindowHeight()));
}
bool Initialize()
{
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;
  io.Fonts->AddFontDefault();
  SetSize();
  NewFrame();
  return true;
}
bool InitializeFullscreenUI() { return false; }
void Shutdown(bool)
{
  if (!ImGui::GetCurrentContext()) return;
  pogue::picture::Forget();
  ImGui::EndFrame();
  g_gs_device->DestroyImGuiTextures();
  ImGui::DestroyContext();
}
void NewFrame()
{
  ImGui::GetIO().DeltaTime = 1.0f / 60;
  ImGui::NewFrame();
}
void SkipFrame()
{
  ImGui::EndFrame();
  NewFrame();
}
void RenderOSD() { pogue::picture::Draw(); }
void WindowResized()
{
  if (ImGui::GetCurrentContext()) SetSize();
}
void RequestScaleUpdate() {}
void ReloadFonts() {}
float GetGlobalScale() { return 1; }
float GetWindowWidth() { return ImGui::GetIO().DisplaySize.x; }
float GetWindowHeight() { return ImGui::GetIO().DisplaySize.y; }
ImFont* GetFixedFont() { return ImGui::GetFont(); }
ImFont* GetStandardFont() { return ImGui::GetFont(); }
float GetFontSizeStandard() { return 13; }
void SetSoftwareCursor(u32, std::string, float, u32) {}
void ClearSoftwareCursor(u32) {}
void SetSoftwareCursorPosition(u32, float, float) {}

} // namespace ImGuiManager

InputRecordingUI::InputRecordingData g_InputRecordingData;
void SaveStateSelectorUI::Clear() {}
