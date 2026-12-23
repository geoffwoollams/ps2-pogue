// Other consoles. The console's network adapter sends its Ethernet frames to the ps2-pogues on this computer, on the networks it is on,
// VPNs too, and at the addresses the player gave, so all of them are on one wire of their own. Nothing else is on it, and no way out.
#pragma once

#include "common.h"

namespace pogue::lan {

// Before the console starts: gives it an address no other has. `game` is the game's id
void Identify(const std::string& game);

// The adapter as the game has set it up, which PCSX2 leaves out of states: nothing if it wasn't used yet. Both on the console's thread
std::vector<uint8_t> Adapter();
// After loading a state, with what Adapter() said when it was saved
void SetAdapter(const std::vector<uint8_t>& saved);

// Whether the game is talking with another console just now
bool Linked();

} // namespace pogue::lan
