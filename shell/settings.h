#ifndef HELPER_SETTINGS_H
#define HELPER_SETTINGS_H

#include "yyjson.h"

char *registry_message(const char *path);

char *settings_message(const char *path);

typedef enum { SAVED, SAVE_FAILED, SAVE_UNREADABLE } save_result;

save_result settings_save(const char *path, const char *key, yyjson_val *value);

#endif
