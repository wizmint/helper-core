/* The public interface: it owns the memory, decodes, runs the pure update and encodes (DESIGN.md section 3). */
#define HELPER_CORE_BUILD
#include "helper_core.h"

#include <stdlib.h>

#include "codec.h"
#include "compact.h"
#include "update.h"

enum { BLOCK = 64 * 1024 };

/* The keep arena is compacted when it reaches twice what was live after the last time, and not below this. */
static const size_t COMPACT_FLOOR = 4u << 20;

struct helper_core {
    arena keep;
    core_state state;
    size_t compact_at;
};

static void *grow(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void release(void *ctx, void *block)
{
    (void)ctx;
    free(block);
}

helper_core *helper_core_new(const char *config_json, const char **why)
{
    const char *reason = "no configuration";
    helper_core *c = malloc(sizeof *c);
    if (c == NULL) {
        if (why != NULL)
            *why = "out of memory";
        return NULL;
    }
    arena_init(&c->keep, grow, release, NULL, BLOCK);
    arena scratch;
    arena_init(&scratch, grow, release, NULL, BLOCK);
    profile p;
    bool ok = config_json != NULL
           && decode_config(&c->keep, &scratch, config_json, strlen(config_json), &p, &reason);
    arena_reset(&scratch);
    if (!ok) {
        arena_reset(&c->keep);
        free(c);
        if (why != NULL)
            *why = reason;
        return NULL;
    }
    core_init(&c->state, &p);
    c->compact_at = COMPACT_FLOOR;
    return c;
}

int helper_core_compact(helper_core *c)
{
    arena fresh;
    arena_init(&fresh, grow, release, NULL, BLOCK);
    core_state *next = malloc(sizeof *next);
    if (next == NULL || !core_compact(&c->state, &fresh, next)) {
        free(next);
        arena_reset(&fresh);
        return 0;
    }
    arena_reset(&c->keep);
    c->keep = fresh;
    c->state = *next;
    free(next);
    size_t live = arena_size(&c->keep);
    c->compact_at = live > COMPACT_FLOOR / 2 ? 2 * live : COMPACT_FLOOR;
    return 1;
}

static str joined(arena *a, const char *first, const char *second)
{
    str x = { first, strlen(first) }, y = { second, strlen(second) };
    char *p = arena_alloc(a, x.n + y.n);
    if (p == NULL)
        return x;
    memcpy(p, x.p, x.n);
    memcpy(p + x.n, y.p, y.n);
    return (str){ p, x.n + y.n };
}

static str decode_error(arena *a, decode_status status, const char *why)
{
    switch (status) {
    case NOT_JSON:      return STR("the message is not a JSON object");
    case WRONG_VERSION: return STR("the message's version is not 1");
    case UNKNOWN_KIND:  return STR("the message's kind is unknown");
    case BAD_FIELD:     return joined(a, "the message has a missing or wrong field: ", why);
    case DECODED:       break;
    }
    return STR("the message could not be read");
}

static char *copy_text(const char *text)
{
    size_t n = strlen(text) + 1;
    char *p = malloc(n);
    if (p != NULL)
        memcpy(p, text, n);
    return p;
}

char *helper_core_send(helper_core *c, const char *message_json)
{
    arena scratch;
    arena_init(&scratch, grow, release, NULL, BLOCK);
    effects *fx = arena_alloc(&scratch, sizeof *fx);
    core_state *next = arena_alloc(&scratch, sizeof *next);
    char *out = NULL;
    if (fx != NULL && next != NULL) {
        message m;
        const char *why = "";
        decode_status status = message_json != NULL
            ? decode_message(&scratch, message_json, strlen(message_json), &m, &why)
            : NOT_JSON;
        if (status != DECODED) {
            fx->n = 1;
            fx->at[0] = (effect){ .kind = EFFECT_ERROR, .text = decode_error(&scratch, status, why) };
        } else if (core_update(&c->state, &m, (core_memory){ &c->keep, &scratch }, next, fx)) {
            c->state = *next;
        } else {
            fx->n = 1;
            fx->at[0] = (effect){ .kind = EFFECT_ERROR, .text = STR("out of memory; the message was not taken") };
        }
        out = encode_effects(&scratch, fx);
    }
    arena_reset(&scratch);
    if (arena_size(&c->keep) > c->compact_at)
        (void)helper_core_compact(c);   /* when it cannot, the core goes on as it was, and tries again later */
    if (out == NULL)
        out = copy_text("{\"effects\":[{\"v\":1,\"kind\":\"error\",\"reason\":\"out of memory\"}]}");
    return out;
}

void helper_core_free_str(char *text)
{
    free(text);
}

void helper_core_free(helper_core *c)
{
    if (c == NULL)
        return;
    arena_reset(&c->keep);
    free(c);
}
