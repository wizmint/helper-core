/* Messages to the core, as JSON, waiting their turn in a queue; and reading the effects that come back. */
#ifndef HELPER_MESSAGES_H
#define HELPER_MESSAGES_H

#include <stddef.h>
#include <stdint.h>

#include "yyjson.h"

typedef struct {
    char **items;
    size_t head, n, cap;
} queue;

/* Adds a message to the end; it is freed when it fails. 0 when message is NULL or there is no memory. */
int push(queue *q, char *message);

/* The first message, now the caller's to free; NULL when there is none. */
char *pop(queue *q);

/* A message: {"v":1,"kind":kind} for the caller to fill in, then finish() adds "now", writes it and frees it. */
yyjson_mut_doc *message(const char *kind, yyjson_mut_val **root);
char *finish(yyjson_mut_doc *d, yyjson_mut_val *root);

/* Adds "parts": [{"type":"text","text":text}]. */
void add_text_parts(yyjson_mut_doc *d, yyjson_mut_val *root, const char *text);

/* An effect's string field ("" when missing), and its "id". */
const char *str_of(yyjson_val *obj, const char *key);
uint64_t id_of(yyjson_val *effect);

#endif
