#ifndef HELPER_PLATFORM_H
#define HELPER_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

void platform_setup(void);

uint64_t platform_ram(void);

bool platform_stdin_is_terminal(void);
bool platform_stdout_is_terminal(void);

int platform_columns(void);

void platform_drop_typed_ahead(void);

void platform_on_interrupt(void (*handler)(void));

void platform_write_now(const char *text, size_t n);

_Noreturn void platform_quit_now(int status);

typedef struct platform_dir platform_dir;
platform_dir *platform_dir_open(const char *path);
const char *platform_dir_next(platform_dir *d);
void platform_dir_close(platform_dir *d);

bool platform_settings_path(char *out, size_t n);

bool platform_local_time(time_t t, struct tm *out);

bool platform_private_file(const char *path);

#endif
