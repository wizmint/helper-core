#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "yyjson.h"

enum { MAX_RUNS = 64, MAX_TURNS = 4096, LINE_MAX_BYTES = 1 << 22 };

typedef struct {
    char *id;
    char *head;
    char *turns[MAX_TURNS];
    size_t nturns;
    int changed;
    int seen;
} conversation;

typedef struct {
    conversation runs[MAX_RUNS];
    size_t nruns;
    long calls, kept, later, fresh, broken;
} checker;

static const char *const CAUSES[] = { "settings", "tools",   "compact",      "memory", "forget", "remember",
                                      "restore",  "end_run", "model_loaded", "retry",  "undo" };

static char *copied(const char *text)
{
    size_t n = strlen(text) + 1;
    char *out = malloc(n);
    if (out != NULL)
        memcpy(out, text, n);
    return out;
}

static char *written(yyjson_val *v)
{
    return v != NULL ? yyjson_val_write(v, 0, NULL) : copied("");
}

static conversation *find(checker *c, const char *id)
{
    for (size_t i = 0; i < c->nruns; i++)
        if (strcmp(c->runs[i].id, id) == 0)
            return &c->runs[i];
    if (c->nruns == MAX_RUNS)
        return NULL;
    conversation *r = &c->runs[c->nruns++];
    memset(r, 0, sizeof *r);
    r->id = copied(id);
    return r;
}

static void forget_turns(conversation *r)
{
    for (size_t i = 0; i < r->nturns; i++)
        free(r->turns[i]);
    r->nturns = 0;
}

static void caused(checker *c, const char *run)
{
    for (size_t i = 0; i < c->nruns; i++)
        if (run == NULL || strcmp(c->runs[i].id, run) == 0)
            c->runs[i].changed = 1;
}

static int is_cause(const char *kind)
{
    for (size_t i = 0; i < sizeof CAUSES / sizeof *CAUSES; i++)
        if (strcmp(kind, CAUSES[i]) == 0)
            return 1;
    return 0;
}

static int continues(const conversation *r, size_t k, char **now, size_t count)
{
    for (size_t i = 0; k + i < r->nturns; i++)
        if (i >= count || strcmp(r->turns[k + i], now[i]) != 0)
            return 0;
    return 1;
}

static int sent_again(const char *turn, char **now, size_t count)
{
    for (size_t i = 0; i < count; i++)
        if (strcmp(turn, now[i]) == 0)
            return 1;
    return 0;
}

static void call(checker *c, yyjson_val *e, const char *file, long line)
{
    const char *purpose = yyjson_get_str(yyjson_obj_get(e, "purpose"));
    const char *run = yyjson_get_str(yyjson_obj_get(e, "run"));
    if (run == NULL)
        return;
    if (purpose != NULL && strcmp(purpose, "summary") == 0) {
        caused(c, run);
        return;
    }
    conversation *r = find(c, run);
    if (r == NULL)
        return;
    yyjson_val *req = yyjson_obj_get(e, "request");
    char *system = written(yyjson_obj_get(req, "system")), *tools = written(yyjson_obj_get(req, "tools"));
    size_t n = strlen(system) + strlen(tools) + 2;
    char *head = malloc(n);
    snprintf(head, n, "%s\n%s", system, tools);
    free(system);
    free(tools);
    yyjson_val *turns = yyjson_obj_get(req, "turns");
    size_t count = yyjson_arr_size(turns);
    char **now = calloc(count ? count : 1, sizeof *now);
    for (size_t i = 0; i < count; i++)
        now[i] = written(yyjson_arr_get(turns, i));
    c->calls++;
    if (r->seen) {
        int ok = 1;
        if (strcmp(head, r->head) != 0 && !r->changed) {
            printf("%s:%ld: the system prompt or tools changed with no cause\n", file, line);
            ok = 0;
        }
        size_t k = 0;
        while (k < r->nturns && !continues(r, k, now, count))
            k++;
        if (k < r->nturns) {
            if (ok && k == 0)
                c->kept++;
            else if (ok)
                c->later++;
        } else if (!r->changed && r->nturns > 0 && sent_again(r->turns[r->nturns - 1], now, count)) {
            printf("%s:%ld: a turn that was sent before has changed\n", file, line);
            ok = 0;
        } else {
            c->fresh += ok;
        }
        c->broken += !ok;
    }
    free(r->head);
    forget_turns(r);
    r->head = head;
    for (size_t i = 0; i < count && i < MAX_TURNS; i++)
        r->turns[r->nturns++] = now[i];
    for (size_t i = MAX_TURNS; i < count; i++)
        free(now[i]);
    free(now);
    r->changed = 0;
    r->seen = 1;
}

static void check_file(checker *c, const char *file)
{
    FILE *f = fopen(file, "rb");
    if (f == NULL) {
        printf("%s: cannot be read\n", file);
        c->broken++;
        return;
    }
    char *buf = malloc(LINE_MAX_BYTES);
    long line = 0;
    while (fgets(buf, LINE_MAX_BYTES, f) != NULL) {
        line++;
        if ((buf[0] != '<' && buf[0] != '>') || buf[1] != ' ')
            continue;
        yyjson_doc *d = yyjson_read(buf + 2, strlen(buf + 2), 0);
        yyjson_val *v = yyjson_doc_get_root(d);
        const char *kind = yyjson_get_str(yyjson_obj_get(v, "kind"));
        const char *run = yyjson_get_str(yyjson_obj_get(v, "run"));
        int input = buf[0] == '<';
        if (kind != NULL && (input ? is_cause(kind) : strcmp(kind, "save_summary") == 0))
            caused(c, run);
        else if (kind != NULL && !input && strcmp(kind, "call_model") == 0)
            call(c, v, file, line);
        yyjson_doc_free(d);
    }
    free(buf);
    fclose(f);
    for (size_t i = 0; i < c->nruns; i++) {
        free(c->runs[i].id);
        free(c->runs[i].head);
        forget_turns(&c->runs[i]);
    }
    c->nruns = 0;
}

int main(int argc, char **argv)
{
    static checker c;
    for (int i = 1; i < argc; i++)
        check_file(&c, argv[i]);
    printf("check_prefix: %ld model calls; after the first of each conversation, %ld kept the whole earlier request, "
           "%ld dropped its oldest turns, %ld kept none of it, %ld changed a turn already sent\n",
           c.calls, c.kept, c.later, c.fresh, c.broken);
    return c.broken > 0;
}
