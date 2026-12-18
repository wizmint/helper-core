/* A scripted stand-in for the model (model.h), so the terminal shell's chat mode can be tested in milliseconds,
 * without llama.cpp or a model: `make shell-test` links the same chat_mode.c, tools.c and cli.c against this file.
 *
 * A fake model file is a .gguf file holding JSON instead of a model:
 *
 *   {"kind": "chat", "bytes": 1000000, "ctx_max": 32768,
 *    "identity": {"basename": "...", "size_label": "...", "finetune": "..."},
 *    "sampling": {"temperature": 0.6},                  what the header would recommend
 *    "load_error": "...",                               model_load fails with this
 *    "replies": [ ... ]}                                one per model_generate call, in order
 *
 * A reply: {"reasoning": ["piece", ...], "text": ["piece", ...], "tool_calls": [{"name": "...", "args": "{...}"}],
 * "error": "..." (the call fails), "interrupt_after": N (Ctrl-C after N pieces, as a user pressing it), "interrupts":
 * 2 (press it twice there: the shell quits)}. Pieces are
 * shown through the progress callback one by one, as a real model streams them.
 *
 * Each call prints a line starting with "[fake]" with what the shell asked for: the turns and tools in the request,
 * think, and the sampling. Real files (starting with "GGUF") are not fake models: model_inspect says no. */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "yyjson.h"

struct helper_model {
    yyjson_doc *doc;
    size_t next;   /* the next reply */
};

static yyjson_doc *read_fake(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return NULL;
    char *text = NULL;
    size_t n = 0, cap = 0;
    for (;;) {
        if (n == cap) {
            char *bigger = realloc(text, cap = cap ? cap * 2 : 4096);
            if (bigger == NULL)
                break;
            text = bigger;
        }
        size_t got = fread(text + n, 1, cap - n, f);
        n += got;
        if (got == 0)
            break;
    }
    fclose(f);
    yyjson_doc *doc = text != NULL && n > 0 && text[0] == '{' ? yyjson_read(text, n, 0) : NULL;
    free(text);
    return doc;
}

static void copy_str(yyjson_val *obj, const char *key, char *into, size_t size)
{
    const char *s = yyjson_get_str(yyjson_obj_get(obj, key));
    snprintf(into, size, "%s", s != NULL ? s : "");
}

int model_inspect(const char *path, model_info *out)
{
    yyjson_doc *doc = read_fake(path);
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        return 0;
    }
    memset(out, 0, sizeof *out);
    out->bytes = yyjson_get_uint(yyjson_obj_get(root, "bytes"));
    out->ctx_max = (long)yyjson_get_int(yyjson_obj_get(root, "ctx_max"));
    const char *kind = yyjson_get_str(yyjson_obj_get(root, "kind"));
    /* model_info keeps a pointer: the kinds it can be are fixed strings */
    out->kind = kind == NULL || strcmp(kind, "chat") == 0 ? "chat" : strcmp(kind, "embedding") == 0 ? "embedding"
                                                                                                    : "projector";
    yyjson_val *id = yyjson_obj_get(root, "identity");
    copy_str(id, "basename", out->basename, sizeof out->basename);
    copy_str(id, "size_label", out->size_label, sizeof out->size_label);
    copy_str(id, "finetune", out->finetune, sizeof out->finetune);
    yyjson_val *sm = yyjson_obj_get(root, "sampling");
    static const char *keys[] = { "temperature", "top_p", "top_k", "min_p", "presence_penalty" };
    double *fields[] = { &out->sampling.temperature, &out->sampling.top_p, NULL, &out->sampling.min_p,
                         &out->sampling.presence_penalty };
    for (unsigned i = 0; i < 5; i++) {
        yyjson_val *v = yyjson_obj_get(sm, keys[i]);
        if (!yyjson_is_num(v))
            continue;
        out->sampling.given |= 1u << i;
        if (fields[i] != NULL)
            *fields[i] = yyjson_get_num(v);
        else
            out->sampling.top_k = (long)yyjson_get_num(v);
    }
    yyjson_doc_free(doc);
    return 1;
}

helper_model *model_load(const char *path, int context, char *err, size_t errlen)
{
    (void)context;
    yyjson_doc *doc = read_fake(path);
    const char *fail = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(doc), "load_error"));
    helper_model *m = doc != NULL && fail == NULL ? calloc(1, sizeof *m) : NULL;
    if (m == NULL) {
        snprintf(err, errlen, "%s", fail != NULL ? fail : "not a fake model");
        yyjson_doc_free(doc);
        return NULL;
    }
    m->doc = doc;
    return m;
}

void model_free(helper_model *m)
{
    if (m == NULL)
        return;
    yyjson_doc_free(m->doc);
    free(m);
}

void model_clear_cache(helper_model *m)
{
    (void)m;
    printf("[fake] cache cleared\n");
}

/* Shows the pieces under `key` one by one; 0 when the user stopped the reply on the way. */
static int stream(yyjson_val *reply, const char *key, int reasoning, size_t *shown, size_t interrupt_after,
                  int presses, volatile sig_atomic_t *stop, generate_progress progress, void *ctx, int *tokens)
{
    size_t i, max;
    yyjson_val *piece;
    yyjson_arr_foreach(yyjson_obj_get(reply, key), i, max, piece) {
        if (*stop)
            return 0;
        const char *s = yyjson_get_str(piece);
        progress(ctx, reasoning ? s : "", reasoning ? "" : s, ++*tokens);
        if (++*shown == interrupt_after) {
            fflush(stdout);
            for (int press = 0; press < presses; press++)
                raise(SIGINT);   /* through the shell's own handler, as a key press would */
        }
    }
    return !*stop;
}

static void joined(yyjson_mut_doc *d, yyjson_mut_val *parts, yyjson_val *reply, const char *key, const char *type)
{
    size_t i, max, n = 0;
    yyjson_val *piece;
    char *text = calloc(1, 1);
    yyjson_arr_foreach(yyjson_obj_get(reply, key), i, max, piece) {
        const char *s = yyjson_get_str(piece);
        size_t len = strlen(s);
        char *bigger = realloc(text, n + len + 1);
        if (bigger == NULL)
            break;
        text = bigger;
        memcpy(text + n, s, len + 1);
        n += len;
    }
    if (n > 0) {
        yyjson_mut_val *p = yyjson_mut_arr_add_obj(d, parts);
        yyjson_mut_obj_add_str(d, p, "type", type);
        yyjson_mut_obj_add_strcpy(d, p, "text", text);
    }
    free(text);
}

generate_status model_generate(helper_model *m, const char *request_json, int max_tokens,
                               const model_sampling *sampling, int think, volatile sig_atomic_t *stop,
                               generate_progress progress, void *ctx, char **reply, char *err, size_t errlen)
{
    yyjson_doc *req = yyjson_read(request_json, strlen(request_json), 0);
    yyjson_val *rr = yyjson_doc_get_root(req);
    printf("[fake] call: %zu turns, %zu tools, think %d, max_tokens %d, sampling %g %g %ld %g %g\n",
           yyjson_arr_size(yyjson_obj_get(rr, "turns")), yyjson_arr_size(yyjson_obj_get(rr, "tools")), think,
           max_tokens, sampling->temperature, sampling->top_p, sampling->top_k, sampling->min_p,
           sampling->presence_penalty);
    fflush(stdout);
    yyjson_doc_free(req);

    yyjson_val *r = yyjson_arr_get(yyjson_obj_get(yyjson_doc_get_root(m->doc), "replies"), m->next++);
    if (r == NULL) {
        snprintf(err, errlen, "the fake model has no more replies");
        return GENERATE_FAILED;
    }
    const char *fail = yyjson_get_str(yyjson_obj_get(r, "error"));
    if (fail != NULL) {
        snprintf(err, errlen, "%s", fail);
        return GENERATE_FAILED;
    }
    size_t shown = 0, interrupt_after = (size_t)yyjson_get_uint(yyjson_obj_get(r, "interrupt_after"));
    int tokens = 0, presses = yyjson_is_int(yyjson_obj_get(r, "interrupts"))
                                  ? (int)yyjson_get_int(yyjson_obj_get(r, "interrupts")) : 1;
    if (!stream(r, "reasoning", think, &shown, interrupt_after, presses, stop, progress, ctx, &tokens)
        || !stream(r, "text", 0, &shown, interrupt_after, presses, stop, progress, ctx, &tokens))
        return GENERATE_STOPPED;

    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_val *parts = yyjson_mut_obj_add_arr(d, root, "parts");
    if (think)
        joined(d, parts, r, "reasoning", "reasoning");
    joined(d, parts, r, "text", "text");
    yyjson_mut_val *calls = yyjson_mut_obj_add_arr(d, root, "tool_calls");
    size_t i, max;
    yyjson_val *c;
    yyjson_arr_foreach(yyjson_obj_get(r, "tool_calls"), i, max, c) {
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, calls);
        char id[32];
        snprintf(id, sizeof id, "call_%zu_%zu", m->next, i);
        yyjson_mut_obj_add_strcpy(d, o, "id", id);
        yyjson_mut_obj_add_strcpy(d, o, "name", yyjson_get_str(yyjson_obj_get(c, "name")));
        yyjson_mut_obj_add_strcpy(d, o, "args", yyjson_get_str(yyjson_obj_get(c, "args")));
    }
    yyjson_mut_obj_add_int(d, root, "tokens", tokens);
    *reply = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return *reply != NULL ? GENERATE_DONE : GENERATE_FAILED;
}
