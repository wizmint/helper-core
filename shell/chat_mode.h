/* The terminal shell's chat mode, with a real model (chat_mode.c). */
#ifndef HELPER_CHAT_MODE_H
#define HELPER_CHAT_MODE_H

#include <stdio.h>

#include "helper_core.h"

/* settings_path: the user's settings file, read at the start and written when a setting changes; NULL for none. */
int chat_main(helper_core *core, const char *models_dir, const char *registry_path, const char *settings_path,
              FILE *log, int think);

#endif
