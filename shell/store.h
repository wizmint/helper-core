#ifndef HELPER_STORE_H
#define HELPER_STORE_H

#include <stddef.h>
#include <stdint.h>

#include "yyjson.h"

typedef struct store store;

store *store_open(const char *path, char *err, size_t errlen);
void store_close(store *s);

int store_save_turn(store *s, const char *run, long seq, yyjson_val *turn, int searchable, int64_t at);
int store_save_summary(store *s, const char *run, const char *text, long first);

char *store_restore_message(store *s, const char *run);

int store_delete(store *s, const char *run);

int store_delete_turns(store *s, const char *run, long from);

int store_search(store *s, const char *run, yyjson_val *terms, long before, long limit, yyjson_mut_doc *d,
                 yyjson_mut_val *passages);

int store_count(store *s, const char *run, long *messages, int64_t *since);

/* The saved summary, malloc'd, or NULL when there is none; *first is the turn it ends before. */
char *store_summary(store *s, const char *run, long *first);

#endif
