/* Everything the terminal shell needs from the operating system that differs between systems, in one place, so
 * the rest of the shell is the same code everywhere. Two implementations: platform_posix.c (macOS, Linux, the BSDs)
 * and platform_windows.c. A new need goes here, in both, and nowhere else. */
#ifndef HELPER_PLATFORM_H
#define HELPER_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* Once at the start: on Windows, UTF-8 and the terminal's escape codes in the console, and stdout in binary mode,
 * so the output is byte for byte the same as elsewhere. Nothing to do on POSIX. */
void platform_setup(void);

/* The computer's memory in bytes; 0 when unknown. */
uint64_t platform_ram(void);

/* Whether standard input or output is a terminal (not a file or a pipe). */
bool platform_stdin_is_terminal(void);
bool platform_stdout_is_terminal(void);

/* The terminal's width in columns; when output is not a terminal, $COLUMNS if set, else 80. */
int platform_columns(void);

/* Drops what was typed in the terminal and not read yet. */
void platform_drop_typed_ahead(void);

/* Calls `handler` on Ctrl-C, from a signal handler or (on Windows) another thread: it may only set flags, call
 * platform_write_now and platform_quit_now. */
void platform_on_interrupt(void (*handler)(void));

/* Writes to standard output at once, unbuffered; safe in an interrupt handler. */
void platform_write_now(const char *text, size_t n);

/* Ends the program at once with this status, without flushing anything; safe in an interrupt handler. */
_Noreturn void platform_quit_now(int status);

/* The names of the files in a folder, one by one; NULL at the end. */
typedef struct platform_dir platform_dir;
platform_dir *platform_dir_open(const char *path);
const char *platform_dir_next(platform_dir *d);
void platform_dir_close(platform_dir *d);

/* Where the user's settings file is, its folder made if missing: $XDG_CONFIG_HOME/helper/settings.json or
 * ~/.config/helper/settings.json on POSIX, %APPDATA%\helper\settings.json on Windows. False when there is no home
 * folder or it does not fit in `n` bytes. */
bool platform_settings_path(char *out, size_t n);

/* The local time; false when it cannot be known. */
bool platform_local_time(time_t t, struct tm *out);

#endif
