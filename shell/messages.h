#ifndef HELPER_MESSAGES_H
#define HELPER_MESSAGES_H

#include <stddef.h>
#include <stdint.h>

#include "yyjson.h"

typedef struct {
    char **items;
    size_t head, n, cap;
} queue;

int push(queue *q, char *message);

char *pop(queue *q);

yyjson_mut_doc *message(const char *kind, yyjson_mut_val **root);
char *finish(yyjson_mut_doc *d, yyjson_mut_val *root);

void add_text_parts(yyjson_mut_doc *d, yyjson_mut_val *root, const char *text);

const char *str_of(yyjson_val *obj, const char *key);
uint64_t id_of(yyjson_val *effect);

#endif
