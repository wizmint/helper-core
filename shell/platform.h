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
int platform_rows(void);

/* Raw input for the line editor: every key as the terminal sends it, nothing echoed, Ctrl-C as a byte, and what
   was typed before it dropped. Off again while a reply is written, so Ctrl-C stops it, but still with nothing
   echoed, so typing then cannot run into the reply. Leaving the program puts the terminal back as it was. */
bool platform_raw(bool on);
long platform_read_input(char *buf, size_t n);

void platform_drop_typed_ahead(void);

void platform_on_interrupt(void (*handler)(void));

/* A thread for work that runs while the chat waits for input. Ctrl-C always goes to the thread that reads input. */
typedef struct platform_thread platform_thread;
platform_thread *platform_thread_start(void (*run)(void *), void *arg);
void platform_thread_join(platform_thread *t);
void platform_sleep_ms(int ms);

typedef struct platform_dir platform_dir;
platform_dir *platform_dir_open(const char *path);
const char *platform_dir_next(platform_dir *d);
void platform_dir_close(platform_dir *d);

bool platform_settings_path(char *out, size_t n);

bool platform_local_time(time_t t, struct tm *out);

bool platform_private_file(const char *path);

#endif
