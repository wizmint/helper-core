/* The files the shell reads and writes for the core: the model registry and the user's settings. The shell only
 * carries them: the core decides what they mean and when a setting is kept. */
#ifndef HELPER_SETTINGS_H
#define HELPER_SETTINGS_H

#include "yyjson.h"

/* The app's model registry as a message for the core; NULL without one (said on stderr). */
char *registry_message(const char *path);

/* The settings kept from earlier sessions, as a message for the core: the whole file (null when it could not be
 * read). NULL when there is no file. */
char *settings_message(const char *path);

typedef enum { SAVED, SAVE_FAILED, SAVE_UNREADABLE } save_result;

/* Puts `key` = `value` in the settings file, keeping its other settings. A file that is there but is not a JSON
 * object is never written over: SAVE_UNREADABLE. */
save_result settings_save(const char *path, const char *key, yyjson_val *value);

#endif
