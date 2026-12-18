/* Messages to the core and effects from it, as JSON (messages.h). */
#include "messages.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

static int64_t now_ms(void)
{
    struct timespec ts;
    if (timespec_get(&ts, TIME_UTC) != TIME_UTC)
        return (int64_t)time(NULL) * 1000;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int push(queue *q, char *message)
{
    if (message == NULL)
        return 0;
    if (q->head + q->n == q->cap) {
        if (q->head > 0) {
            memmove(q->items, q->items + q->head, q->n * sizeof *q->items);
            q->head = 0;
        } else {
            size_t bigger = q->cap ? q->cap * 2 : 16;
            char **p = realloc(q->items, bigger * sizeof *p);
            if (p == NULL) {
                free(message);
                return 0;
            }
            q->items = p;
            q->cap = bigger;
        }
    }
    q->items[q->head + q->n++] = message;
    return 1;
}

char *pop(queue *q)
{
    if (q->n == 0)
        return NULL;
    q->n--;
    return q->items[q->head++];
}

/* A message: {"v":1,"kind":kind,"now":...} for the caller to fill in, then finish() writes and frees it. */
yyjson_mut_doc *message(const char *kind, yyjson_mut_val **root)
{
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    *root = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, *root);
    yyjson_mut_obj_add_int(d, *root, "v", 1);
    yyjson_mut_obj_add_str(d, *root, "kind", kind);
    return d;
}

char *finish(yyjson_mut_doc *d, yyjson_mut_val *root)
{
    yyjson_mut_obj_add_sint(d, root, "now", now_ms());
    char *text = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return text;
}

void add_text_parts(yyjson_mut_doc *d, yyjson_mut_val *root, const char *text)
{
    yyjson_mut_val *parts = yyjson_mut_arr(d), *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, p, "type", "text");
    yyjson_mut_obj_add_strcpy(d, p, "text", text);
    yyjson_mut_arr_add_val(parts, p);
    yyjson_mut_obj_add_val(d, root, "parts", parts);
}

const char *str_of(yyjson_val *obj, const char *key)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    return v != NULL && yyjson_is_str(v) ? yyjson_get_str(v) : "";
}

uint64_t id_of(yyjson_val *effect)
{
    return yyjson_get_uint(yyjson_obj_get(effect, "id"));
}
