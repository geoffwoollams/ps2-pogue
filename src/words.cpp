#include "words.h"

#include <pogue_overlay.h>

#include <algorithm>
#include <cstdlib>

namespace pogue {

namespace {

constexpr struct
{
  const char *language, *name;
} WORDS[] = {
  {"en", "PlayStation 2 game"},
  {"mi", "Kēmu PlayStation 2"},
  {"zh-CN", "PlayStation 2 游戏"},
  {"zh-TW", "PlayStation 2 遊戲"},
  {"fr", "Jeu PlayStation 2"},
  {"ru", "Игра для PlayStation 2"},
  {"es", "Juego de PlayStation 2"},
  {"pt-BR", "Jogo de PlayStation 2"},
  {"de", "PlayStation-2-Spiel"},
  {"ja", "PlayStation 2 ゲーム"},
  {"ko", "PlayStation 2 게임"},
  {"it", "Gioco PlayStation 2"},
  {"pl", "Gra na PlayStation 2"},
  {"uk", "Гра для PlayStation 2"},
  {"tr", "PlayStation 2 oyunu"},
  {"hi", "PlayStation 2 गेम"},
  {"id", "Game PlayStation 2"},
  {"vi", "Game PlayStation 2"},
  {"th", "เกม PlayStation 2"},
  {"ar", "لعبة PlayStation 2"},
  {"en-x-pirate", "PlayStation 2 game"},
};

} // namespace

std::string NameForNone()
{
  PogueOverlaySettings settings;
  pogue_overlay_settings_init(&settings);
  std::string wanted = settings.language ? settings.language : "";
  for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"})
    if (const char* value = std::getenv(name); value && wanted.empty()) wanted = value;
  std::replace(wanted.begin(), wanted.end(), '_', '-');
  wanted = wanted.substr(0, wanted.find_first_of(".@"));
  const std::string first = wanted.substr(0, wanted.find('-'));
  if (first == "zh")
  {
    const bool traditional = wanted.starts_with("zh-TW") || wanted.starts_with("zh-HK") || wanted.starts_with("zh-MO") || wanted.starts_with("zh-Hant");
    wanted = traditional ? "zh-TW" : "zh-CN";
  }
  else if (first == "pt") wanted = "pt-BR";
  else if (first == "in") wanted = "id";
  for (const std::string& name : {wanted, first})
    for (const auto& each : WORDS)
      if (name == each.language) return each.name;
  return WORDS[0].name;
}

} // namespace pogue
