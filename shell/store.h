#ifndef HELPER_STORE_H
#define HELPER_STORE_H

#include <stddef.h>
#include <stdint.h>

#include "yyjson.h"

typedef struct store store;

store *store_open(const char *path, char *err, size_t errlen);
void store_close(store *s);

int store_save_turn(store *s, const char *run, long seq, yyjson_val *turn, int64_t at);
int store_save_summary(store *s, const char *run, const char *text, long first);

char *store_restore_message(store *s, const char *run);

int store_delete(store *s, const char *run);

int store_recall(store *s, const char *run, const char *query, long before, char *out, size_t outlen);

int store_count(store *s, const char *run, long *messages, int64_t *since);

#endif
