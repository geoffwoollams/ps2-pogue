#include "watch.h"

#include "cards.h"
#include "common.h"

#include <semaphore.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <string_view>
#include <thread>

namespace pogue::watch {

namespace {

// Milliseconds from the wish to end until it is done by force. Pogue waits eight seconds
uint64_t s_patience = 2000, s_patience_with_disk_or_driver = 6000;

sem_t s_wanted;
std::atomic<bool> s_ending, s_stuck;
std::atomic<int> s_status;
std::atomic<Stage> s_stage;
static_assert(std::atomic<bool>::is_always_lock_free && std::atomic<int>::is_always_lock_free && std::atomic<Stage>::is_always_lock_free);

void Write(int file, std::string_view text) { [[maybe_unused]] const ssize_t wrote = write(file, text.data(), text.size()); }

// Another thread may hold any lock there is, malloc's too: only what a signal handler may do from here on
void WaitForEnd()
{
  while (sem_wait(&s_wanted)) {}
  const uint64_t start = Now();
  while (!s_stuck)
  {
    const Stage stage = s_stage;
    if (Now() - start >= (stage == Stage::Keeping || stage == Stage::Closing ? s_patience_with_disk_or_driver : s_patience)) break;
    const timespec time{0, 20'000'000};
    nanosleep(&time, nullptr);
  }
  const Stage stage = s_stage;
  const int status = s_status;
  if (stage == Stage::Starting) Write(LogFile(), "error the console doesn't start, and should end\n");
  else if (stage == Stage::Kept || stage == Stage::Closing) Write(LogFile(), "error the console doesn't stop, but the memory cards and its settings are written\n");
  else
  {
    Write(LogFile(), "error the console doesn't stop\n");
    cards::Rescue();
    if (!status) Write(STDOUT_FILENO, "{\"error\": {\"code\": \"core-failed\", \"message\": \"the game doesn't stop: log.txt says why\"}}\n");
    _exit(1);
  }
  _exit(status);
}

} // namespace

void Start()
{
#ifdef POGUE_ARMSX2
  // More for tests/aarch64.sh, where the processor is a hundred times too slow
  if (const char* longer = std::getenv("PS2_POGUE_STOP_SECONDS")) s_patience = s_patience_with_disk_or_driver = uint64_t(std::atol(longer)) * 1000;
#endif
  sem_init(&s_wanted, 0, 0);
  // Signals are for the other threads
  sigset_t all, before;
  sigfillset(&all);
  for (const int crash : {SIGSEGV, SIGBUS, SIGABRT, SIGFPE, SIGILL}) sigdelset(&all, crash);
  pthread_sigmask(SIG_SETMASK, &all, &before);
  std::thread(WaitForEnd).detach();
  pthread_sigmask(SIG_SETMASK, &before, nullptr);
}

void Reached(Stage stage) { s_stage = stage; }

void End(int status, bool stuck)
{
  const int error = errno;
  s_status = status;
  if (stuck) s_stuck = true;
  if (!s_ending.exchange(true)) sem_post(&s_wanted);
  errno = error;
}

bool Ending() { return s_ending; }

uint64_t Now()
{
  timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return uint64_t(now.tv_sec) * 1000 + uint64_t(now.tv_nsec) / 1'000'000;
}

} // namespace pogue::watch
