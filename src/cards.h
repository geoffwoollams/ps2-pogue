// The memory cards. PCSX2 writes into their files page by page, as the console does; this makes new ones ready for use,
// sees to it that what is written reaches the disk, and keeps the card as it was before.
#pragma once

#include "common.h"

namespace pogue::cards {

// How a card finds mistakes: three bytes for each 128, the parity of their columns, and of their lines both ways
void Check(const uint8_t* data, uint8_t* code);
// The folder they are in, for this program alone: false if another one has it
bool Lock(const fs::path& folder);
// Before the console starts: card1.ps2, and card2.ps2 if `second`. False if one can't be made
bool Prepare(bool second);
// Once a second or so, on the thread the console runs on
void Update();
// After the console has stopped: false if a card isn't on the disk
bool Finish();

} // namespace pogue::cards
