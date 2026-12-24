// Loaded into the program with LD_PRELOAD: the graphics never finish closing. They write what they made for Vulkan then, and wait here
// for ever. That adds a line to the file STUCK_FILE names.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef FILE* Open(const char*, const char*);

static FILE* open_file(const char* path, const char* mode, const char* symbol)
{
  if (*mode == 'w' && strstr(path, "vulkan_pipelines"))
  {
    const char* name = getenv("STUCK_FILE");
    FILE* file = name ? fopen(name, "a") : NULL;
    if (file) fputs("stuck\n", file), fclose(file);
    for (;;) pause();
  }
  return ((Open*)dlsym(RTLD_NEXT, symbol))(path, mode);
}

FILE* fopen64(const char* path, const char* mode) { return open_file(path, mode, "fopen64"); }
FILE* fopen(const char* path, const char* mode) { return open_file(path, mode, "fopen"); }
