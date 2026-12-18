/* The terminal chat's screen: colors and styles, set once by use_colors, and the drawings that are more than
 * printing. Everything here only draws. */
#ifndef HELPER_SCREEN_H
#define HELPER_SCREEN_H

#include <signal.h>

#include "markup.h"

/* Markdown styles for a reply and for its reasoning (screen.c says what they are). */
extern markup_style REPLY_STYLE, REASONING_STYLE;

/* The colors, as terminal escapes; all "" without color. */
extern const char *YOU, *COMMAND, *REASONING, *NOTE, *BOLD, *PLAIN;

/* Colors are on: the terminal may be in one, to be put back before quitting (read in the Ctrl-C handler). */
extern volatile sig_atomic_t colored;

/* Turns colors on when the output is a terminal (or CLICOLOR_FORCE is set) and NO_COLOR is not set. */
void use_colors(void);

/* Shows the line just typed again in the command color, over the blue it was typed in. */
void repaint_command(const char *line);

/* One /help entry, its description wrapped in its own column (screen.c). */
void help_entry(const char *name, const char *text);

/* Wipes the screen and its scrollback, when the output is a terminal. */
void clear_screen(void);

#endif
