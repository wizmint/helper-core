#ifndef HELPER_SCREEN_H
#define HELPER_SCREEN_H

#include <signal.h>

#include "markup.h"

extern markup_style REPLY_STYLE, REASONING_STYLE;

extern const char *YOU, *COMMAND, *REASONING, *NOTE, *BOLD, *PLAIN;

extern volatile sig_atomic_t colored;

void use_colors(void);

void repaint_command(const char *line);

void help_entry(const char *name, const char *text);

void clear_screen(void);

#endif
