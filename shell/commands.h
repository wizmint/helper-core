/* The chat's commands: /help, /memory, /tools, /new, /forget, /remember and the quit words. */
#ifndef HELPER_COMMANDS_H
#define HELPER_COMMANDS_H

#include "chat_shell.h"

/* Any line starting with "/" and a letter: it never goes to the model. */
int is_command(const char *line);

/* /quit, /exit, quit or exit, in any case. */
int is_quit(const char *line);

/* Carries out a command line (not a quit word); 0 when the shell cannot go on. */
int command(shell *sh, helper_core *core, char *line);

#endif
