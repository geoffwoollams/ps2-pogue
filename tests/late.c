// Loaded into the program with LD_PRELOAD: libdecor, which draws the window's frame on some Wayland desktops, comes late to read what the
// desktop sent, so that another thread has always read it before. Each time adds a line to the file LATE_FILE names.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct wl_display;
typedef int Call(struct wl_display*);

int wl_display_prepare_read(struct wl_display* display)
{
  static Call *prepare, *flush;
  static int times;
  if (!prepare)
  {
    void* wayland = dlopen("libwayland-client.so.0", RTLD_LAZY);
    flush = (Call*)dlsym(wayland, "wl_display_flush");
    prepare = (Call*)dlsym(wayland, "wl_display_prepare_read");
  }
  Dl_info caller;
  if (times < 20 && dladdr(__builtin_return_address(0), &caller) && caller.dli_fname && strstr(caller.dli_fname, "libdecor"))
  {
    ++times;
    flush(display); // what the desktop is to answer
    usleep(300000);
    const char* name = getenv("LATE_FILE");
    FILE* file = name ? fopen(name, "a") : NULL;
    if (file) fputs("late\n", file), fclose(file);
  }
  return prepare(display);
}
