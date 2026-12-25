// Ends the program when it should end and doesn't get there: the console, its drawing, a driver or a disk is stuck.
#pragma once

#include <cstdint>

namespace pogue::watch {

// How far the game is. What it has written isn't lost by ending the program, except while Playing and Keeping
enum class Stage
{
  Starting,
  Playing,
  Keeping, // the memory cards and the console's settings are being written
  Kept,    // they are on the disk
  Closing, // and the drawing thread is closing the graphics: a driver can take seconds for that
};

// Before there is a window
void Start();
void Reached(Stage stage);

// The program should be gone soon, with this status. It is ended if it isn't in two seconds, or six while it is Keeping or Closing, or
// at once if it is known to be `stuck`. That is an error when something may not be written. For signal handlers too
void End(int status = 0, bool stuck = false);
bool Ending();

// Milliseconds on a clock that only goes forward
uint64_t Now();

} // namespace pogue::watch
