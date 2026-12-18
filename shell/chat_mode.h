/* The terminal shell's chat mode, with a real model (chat_mode.c). */
#ifndef HELPER_CHAT_MODE_H
#define HELPER_CHAT_MODE_H

#include <stdio.h>

#include "helper_core.h"

int chat_main(helper_core *core, const char *models_dir, FILE *log, int think);

#endif
