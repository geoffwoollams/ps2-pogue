// The network configuration on the memory card. Some games play with other consoles only with one, which on a console the player makes once.
#pragma once

#include "common.h"

namespace pogue::netconf {

// Before the console starts: puts one on the card, if the game needs it and there is none. One that is there stays as it is.
// `bios` is the folder with the console's settings, `bios_id` starts with its version
void Add(const std::string& serial, const fs::path& card, const fs::path& bios, const std::string& bios_id);

} // namespace pogue::netconf
