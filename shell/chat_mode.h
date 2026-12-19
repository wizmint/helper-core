#ifndef HELPER_CHAT_MODE_H
#define HELPER_CHAT_MODE_H

#include <stdio.h>

#include "helper_core.h"

int chat_main(helper_core *core, const char *models_dir, const char *registry_path, const char *settings_path,
              const char *store_path, FILE *log, int think);

#endif
