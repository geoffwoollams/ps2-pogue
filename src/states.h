// Saved states: a file for each slot, in PCSX2's format. All on the thread the console runs on.
#pragma once

#include "common.h"

namespace pogue::states {

constexpr int SLOTS = 10;

void Open(const fs::path& folder);
bool Save(int slot);
bool Load(int slot);
// When it was saved, in seconds since 1970; 0: never. From any thread
int64_t Time(int slot);

} // namespace pogue::states
