#ifndef HELPER_COMMANDS_H
#define HELPER_COMMANDS_H

#include "chat_shell.h"

int is_command(const char *line);

int is_quit(const char *line);

int command(shell *sh, helper_core *core, char *line);

#endif
