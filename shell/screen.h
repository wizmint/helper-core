#ifndef HELPER_SCREEN_H
#define HELPER_SCREEN_H

#include <signal.h>

#include "markup.h"

extern markup_style REPLY_STYLE, REASONING_STYLE;

extern const char *YOU, *COMMAND, *REASONING, *NOTE, *BOLD, *PLAIN;

extern volatile sig_atomic_t colored;

void use_colors(void);

int help_entry(const char *name, const char *text);
int prompt_rows(const char *line);
void erase_above(int rows, const char *line);

void clear_screen(void);

#endif
