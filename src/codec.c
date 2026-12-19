#include "codec.h"

#include <limits.h>

#include "yyjson.h"

static void *alc_malloc(void *ctx, size_t size)
{
    return arena_alloc(ctx, size);
}

static void *alc_realloc(void *ctx, void *ptr, size_t old_size, size_t size)
{
    void *p = arena_alloc(ctx, size);
    if (p != NULL && ptr != NULL)
        memcpy(p, ptr, old_size < size ? old_size : size);
    return p;
}

static void alc_free(void *ctx, void *ptr)
{
    (void)ctx;
    (void)ptr;
}

static yyjson_alc arena_alc(arena *a)
{
    return (yyjson_alc){ alc_malloc, alc_realloc, alc_free, a };
}

typedef struct {
    arena *mem;
    yyjson_alc alc;
    const char *why;
} reader;

static str text_of(yyjson_val *v)
{
    return (str){ yyjson_get_str(v), yyjson_get_len(v) };
}

static bool fail(reader *r, const char *field)
{
    r->why = field;
    return false;
}

static bool get_str(reader *r, yyjson_val *obj, const char *key, bool required, str *out)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    if (v == NULL) {
        *out = (str){ "", 0 };
        return !required || fail(r, key);
    }
    if (!yyjson_is_str(v) || (required && yyjson_get_len(v) == 0))
        return fail(r, key);
    *out = arena_copy(r->mem, text_of(v));
    return out->p != NULL || fail(r, key);
}

static bool get_u64(reader *r, yyjson_val *obj, const char *key, bool required, uint64_t *out)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    if (v == NULL) {
        *out = 0;
        return !required || fail(r, key);
    }
    if (!yyjson_is_uint(v))
        return fail(r, key);
    *out = yyjson_get_uint(v);
    return true;
}

static bool get_i64(reader *r, yyjson_val *obj, const char *key, int64_t fallback, int64_t *out)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    if (v == NULL) {
        *out = fallback;
        return true;
    }
    if (yyjson_is_sint(v))
        *out = yyjson_get_sint(v);
    else if (yyjson_is_uint(v) && yyjson_get_uint(v) <= (uint64_t)INT64_MAX)
        *out = (int64_t)yyjson_get_uint(v);
    else
        return fail(r, key);
    return true;
}

static bool get_long(reader *r, yyjson_val *obj, const char *key, long fallback, long low, long *out)
{
    int64_t v;
    if (!get_i64(r, obj, key, fallback, &v) || v < low || v > LONG_MAX)
        return fail(r, key);
    *out = (long)v;
    return true;
}

static bool get_bool(reader *r, yyjson_val *obj, const char *key, bool fallback, bool *out)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    if (v == NULL) {
        *out = fallback;
        return true;
    }
    if (!yyjson_is_bool(v))
        return fail(r, key);
    *out = yyjson_get_bool(v);
    return true;
}

static bool get_setting(reader *r, yyjson_val *obj, const char *key, double low, double high, unsigned bit,
                        sampling *out, double *field)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    if (v == NULL)
        return true;
    if (!yyjson_is_num(v) || !(yyjson_get_num(v) >= low && yyjson_get_num(v) <= high))
        return fail(r, key);
    *field = yyjson_get_num(v);
    out->given |= bit;
    return true;
}

static bool get_sampling(reader *r, yyjson_val *obj, const char *key, sampling *out)
{
    *out = (sampling){ 0 };
    yyjson_val *v = yyjson_obj_get(obj, key);
    if (v == NULL)
        return true;
    if (!yyjson_is_obj(v))
        return fail(r, key);
    double top_k = 0;
    bool ok = get_setting(r, v, "temperature", 0, 5, SAMPLE_TEMPERATURE, out, &out->temperature)
              && get_setting(r, v, "top_p", 0, 1, SAMPLE_TOP_P, out, &out->top_p)
              && get_setting(r, v, "top_k", 0, 1000, SAMPLE_TOP_K, out, &top_k)
              && get_setting(r, v, "min_p", 0, 1, SAMPLE_MIN_P, out, &out->min_p)
              && get_setting(r, v, "presence_penalty", -2, 2, SAMPLE_PRESENCE, out, &out->presence_penalty);
    if (ok && (out->given & SAMPLE_TOP_K) && top_k != (double)(long)top_k)
        return fail(r, "top_k");
    out->top_k = (long)top_k;
    return ok;
}

static bool write_json(reader *r, yyjson_val *v, str *out)
{
    size_t n = 0;
    char *text = yyjson_val_write_opts(v, YYJSON_WRITE_NOFLAG, &r->alc, &n, NULL);
    if (text == NULL)
        return false;
    *out = (str){ text, n };
    return true;
}

static yyjson_val *get_arr(reader *r, yyjson_val *obj, const char *key, bool *ok)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    *ok = v == NULL || yyjson_is_arr(v) || fail(r, key);
    return v != NULL && yyjson_is_arr(v) ? v : NULL;
}

static void *alloc_items(reader *r, size_t count, size_t size)
{
    if (count == 0 || size > SIZE_MAX / count)
        return NULL;
    return arena_alloc(r->mem, count * size);
}

static bool get_parts(reader *r, yyjson_val *obj, parts *out)
{
    static const char *const names[] = { "text", "reasoning", "image", "file" };
    bool ok;
    yyjson_val *arr = get_arr(r, obj, "parts", &ok);
    *out = (parts){ NULL, 0 };
    if (arr == NULL || yyjson_arr_size(arr) == 0)
        return ok;
    part *at = alloc_items(r, yyjson_arr_size(arr), sizeof *at);
    if (at == NULL)
        return fail(r, "parts");
    size_t i, max;
    yyjson_val *v;
    yyjson_arr_foreach (arr, i, max, v) {
        str type;
        if (!yyjson_is_obj(v) || !get_str(r, v, "type", true, &type))
            return fail(r, "parts");
        size_t kind = 0;
        while (kind < 4 && !str_eq(type, (str){ names[kind], strlen(names[kind]) }))
            kind++;
        if (kind == 4)
            return fail(r, "parts.type");
        at[i].kind = (part_kind)kind;
        if (!get_str(r, v, kind <= PART_REASONING ? "text" : "ref", kind > PART_REASONING, &at[i].text))
            return false;
    }
    *out = (parts){ at, max };
    return true;
}

static bool get_args(reader *r, yyjson_val *call, tool_call *c)
{
    yyjson_val *v = yyjson_obj_get(call, "args");
    c->args_ok = false;
    if (v == NULL) {
        c->args = STR("{}");
        c->args_ok = true;
        return true;
    }
    if (yyjson_is_obj(v)) {
        c->args_ok = true;
        return write_json(r, v, &c->args) || fail(r, "args");
    }
    if (yyjson_is_str(v)) {
        yyjson_doc *doc =
            yyjson_read_opts((char *)yyjson_get_str(v), yyjson_get_len(v), YYJSON_READ_NOFLAG, &r->alc, NULL);
        if (doc != NULL && yyjson_is_obj(yyjson_doc_get_root(doc))) {
            c->args_ok = true;
            return write_json(r, yyjson_doc_get_root(doc), &c->args) || fail(r, "args");
        }
        c->args = arena_copy(r->mem, text_of(v));
        return c->args.p != NULL || fail(r, "args");
    }
    return write_json(r, v, &c->args) || fail(r, "args");
}

static bool get_calls(reader *r, yyjson_val *obj, tool_calls *out)
{
    bool ok;
    yyjson_val *arr = get_arr(r, obj, "tool_calls", &ok);
    *out = (tool_calls){ NULL, 0 };
    if (arr == NULL || yyjson_arr_size(arr) == 0)
        return ok;
    tool_call *at = alloc_items(r, yyjson_arr_size(arr), sizeof *at);
    if (at == NULL)
        return fail(r, "tool_calls");
    size_t i, max;
    yyjson_val *v;
    yyjson_arr_foreach (arr, i, max, v) {
        if (!yyjson_is_obj(v) || !get_str(r, v, "id", false, &at[i].id) || !get_str(r, v, "name", true, &at[i].name)
            || !get_args(r, v, &at[i]))
            return fail(r, "tool_calls");
    }
    *out = (tool_calls){ at, max };
    return true;
}

static bool get_identity(reader *r, yyjson_val *obj, model_identity *out)
{
    *out = (model_identity){ { "", 0 }, { "", 0 }, { "", 0 } };
    yyjson_val *v = yyjson_obj_get(obj, "identity");
    if (v == NULL)
        return true;
    return (yyjson_is_obj(v) || fail(r, "identity")) && get_str(r, v, "basename", false, &out->basename)
           && get_str(r, v, "size_label", false, &out->size_label) && get_str(r, v, "finetune", false, &out->finetune);
}

static bool get_kind(reader *r, yyjson_val *obj, bool *cannot_chat)
{
    str kind = { NULL, 0 };
    if (!get_str(r, obj, "kind", false, &kind))
        return false;
    *cannot_chat = kind.n > 0 && !str_eq(kind, STR("chat"));
    return true;
}

static bool get_registry(reader *r, yyjson_val *obj, message *m)
{
    bool ok;
    yyjson_val *arr = get_arr(r, obj, "models", &ok);
    if (!ok || arr == NULL)
        return fail(r, "models");
    size_t count = yyjson_arr_size(arr);
    if (count > CORE_MAX_REGISTRY)
        return fail(r, "models (more than the core takes)");
    m->nregistry = 0;
    if (count == 0)
        return true;
    registry_entry *at = alloc_items(r, count, sizeof *at);
    if (at == NULL)
        return fail(r, "models");
    size_t i, max;
    yyjson_val *v;
    yyjson_arr_foreach (arr, i, max, v) {
        if (i == count)
            break;
        if (!yyjson_is_obj(v) || !get_identity(r, v, &at[i].identity) || at[i].identity.basename.n == 0
            || !get_sampling(r, v, "sampling", &at[i].sampling)
            || !get_sampling(r, v, "sampling_thinking", &at[i].sampling_thinking))
            return fail(r, "models");
    }
    m->registry = at;
    m->nregistry = count;
    return true;
}

static bool get_models(reader *r, yyjson_val *obj, message *m)
{
    bool ok;
    yyjson_val *arr = get_arr(r, obj, "models", &ok);
    if (!ok || arr == NULL)
        return fail(r, "models");
    size_t count = yyjson_arr_size(arr);
    if (count > CORE_MAX_MODELS)
        return fail(r, "models (more than the core takes)");
    m->nmodels = 0;
    if (count == 0)
        return true;
    model_entry *at = alloc_items(r, count, sizeof *at);
    if (at == NULL)
        return fail(r, "models");
    size_t i, max;
    yyjson_val *v;
    yyjson_arr_foreach (arr, i, max, v) {
        if (i == count)
            break;
        if (!yyjson_is_obj(v) || !get_str(r, v, "name", true, &at[i].name) || !get_str(r, v, "path", true, &at[i].path)
            || !get_identity(r, v, &at[i].identity) || !get_kind(r, v, &at[i].cannot_chat)
            || !get_u64(r, v, "bytes", true, &at[i].bytes) || !get_long(r, v, "ctx_max", 0, 0, &at[i].ctx_max)
            || !get_u64(r, v, "kv_per_token", false, &at[i].kv_per_token)
            || !get_sampling(r, v, "sampling", &at[i].sampling)
            || !get_sampling(r, v, "sampling_local", &at[i].sampling_local)
            || !get_sampling(r, v, "sampling_local_thinking", &at[i].sampling_local_thinking))
            return fail(r, "models");
    }
    m->models = at;
    m->nmodels = count;
    return true;
}

static const struct {
    const char *name;
    message_kind kind;
} message_kinds[] = {
    { "start", MSG_START },
    { "hardware_detected", MSG_HARDWARE },
    { "inventory", MSG_INVENTORY },
    { "model_loaded", MSG_MODEL_LOADED },
    { "model_failed", MSG_MODEL_FAILED },
    { "user_said", MSG_USER_SAID },
    { "model_replied", MSG_MODEL_REPLIED },
    { "tool_finished", MSG_TOOL_FINISHED },
    { "stop", MSG_STOP },
    { "feedback", MSG_FEEDBACK },
    { "registry", MSG_REGISTRY },
    { "end_run", MSG_END_RUN },
    { "memory", MSG_MEMORY },
    { "forget", MSG_FORGET },
    { "remember", MSG_REMEMBER },
    { "retry", MSG_RETRY },
    { "undo", MSG_UNDO },
    { "settings", MSG_SETTINGS },
    { "tools", MSG_TOOLS },
    { "compact", MSG_COMPACT },
    { "recall", MSG_RECALL },
    { "restore", MSG_RESTORE },
};

static bool get_setting_text(reader *r, yyjson_val *obj, const char *key, str *out)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    *out = (str){ NULL, 0 };
    if (v == NULL)
        return true;
    if (yyjson_is_str(v)) {
        *out = arena_copy(r->mem, (str){ yyjson_get_str(v), yyjson_get_len(v) });
    } else if (yyjson_is_uint(v)) {
        char buf[21];
        size_t n = 21;
        uint64_t u = yyjson_get_uint(v);
        do {
            buf[--n] = (char)('0' + u % 10);
            u /= 10;
        } while (u != 0);
        *out = arena_copy(r->mem, (str){ buf + n, 21 - n });
    } else {
        *out = arena_copy(r->mem, STR("?"));
    }
    return out->p != NULL || fail(r, key);
}

static bool get_restored(reader *r, yyjson_val *root, message *m)
{
    static const char *const roles[] = { "user", "assistant", "tool" };
    bool ok;
    yyjson_val *arr = get_arr(r, root, "turns", &ok);
    m->nrestored = 0;
    if (!ok)
        return false;
    size_t count = arr != NULL ? yyjson_arr_size(arr) : 0;
    if (count > CORE_MAX_RESTORED)
        return fail(r, "turns (more than the core takes)");
    if (count == 0)
        return true;
    turn *at = alloc_items(r, count, sizeof *at);
    if (at == NULL)
        return fail(r, "turns");
    size_t i, max;
    yyjson_val *v;
    yyjson_arr_foreach (arr, i, max, v) {
        str role;
        if (!yyjson_is_obj(v) || !get_str(r, v, "role", true, &role))
            return fail(r, "turns");
        size_t kind = 0;
        while (kind < 3 && !str_eq(role, (str){ roles[kind], strlen(roles[kind]) }))
            kind++;
        if (kind == 3)
            return fail(r, "turns.role");
        at[i] = (turn){ .kind = (turn_kind)kind };
        if (!get_parts(r, v, &at[i].content) || !get_calls(r, v, &at[i].calls)
            || !get_str(r, v, "call", kind == TURN_TOOL, &at[i].call_id) || !get_str(r, v, "model", false, &at[i].model)
            || !get_str(r, v, "adapter", false, &at[i].adapter) || !get_long(r, v, "tokens", -1, -1, &at[i].tokens)
            || !get_long(r, v, "seq", -1, -1, &at[i].seq))
            return fail(r, "turns");
    }
    m->restored = at;
    m->nrestored = count;
    return true;
}

static bool get_passages(reader *r, yyjson_val *root, message *m)
{
    bool ok;
    yyjson_val *arr = get_arr(r, root, "passages", &ok);
    m->has_passages = arr != NULL;
    m->npassages = 0;
    if (!ok)
        return false;
    size_t count = arr != NULL ? yyjson_arr_size(arr) : 0;
    if (count > CORE_MAX_PASSAGES)
        return fail(r, "passages (more than the core takes)");
    if (count == 0)
        return true;
    passage *at = alloc_items(r, count, sizeof *at);
    if (at == NULL)
        return fail(r, "passages");
    size_t i, max;
    yyjson_val *v;
    yyjson_arr_foreach (arr, i, max, v) {
        if (!yyjson_is_obj(v) || !get_long(r, v, "seq", 0, 0, &at[i].seq) || !get_str(r, v, "role", true, &at[i].role)
            || !get_str(r, v, "day", false, &at[i].day) || !get_str(r, v, "text", false, &at[i].text)
            || !get_bool(r, v, "match", false, &at[i].match))
            return fail(r, "passages");
    }
    m->passages = at;
    m->npassages = count;
    return true;
}

static bool get_measured(reader *r, yyjson_val *root, message *m)
{
    return get_long(r, root, "prompt_tokens", -1, -1, &m->prompt_tokens)
           && get_bool(r, root, "too_long", false, &m->too_long) && get_bool(r, root, "cut_off", false, &m->cut_off);
}

static bool decode_fields(reader *r, yyjson_val *root, message *m)
{
    str ignored;
    switch (m->kind) {
    case MSG_START: return true;
    case MSG_HARDWARE:
        return get_u64(r, root, "re", true, &m->re) && get_u64(r, root, "ram", true, &m->hw.ram)
               && get_u64(r, root, "gpu", false, &m->hw.gpu);
    case MSG_INVENTORY: return get_u64(r, root, "re", true, &m->re) && get_models(r, root, m);
    case MSG_MODEL_LOADED: return get_u64(r, root, "re", true, &m->re);
    case MSG_MODEL_FAILED:
        return get_u64(r, root, "re", true, &m->re) && get_str(r, root, "reason", false, &m->reason)
               && get_str(r, root, "run", false, &m->run) && get_measured(r, root, m);
    case MSG_USER_SAID:
    case MSG_RECALL:
        return get_str(r, root, "run", true, &m->run) && get_str(r, root, "parent", false, &m->parent)
               && get_parts(r, root, &m->content) && get_long(r, root, "tokens", -1, -1, &m->tokens)
               && get_bool(r, root, "think", false, &m->think);
    case MSG_MODEL_REPLIED:
        return get_str(r, root, "run", true, &m->run) && get_u64(r, root, "re", true, &m->re)
               && get_parts(r, root, &m->content) && get_calls(r, root, &m->calls)
               && get_long(r, root, "tokens", -1, -1, &m->tokens) && get_str(r, root, "model", false, &m->model)
               && get_str(r, root, "adapter", false, &m->adapter) && get_measured(r, root, m);
    case MSG_TOOL_FINISHED:
        return get_str(r, root, "run", true, &m->run) && get_u64(r, root, "re", true, &m->re)
               && get_parts(r, root, &m->content) && get_bool(r, root, "ok", true, &m->ok) && get_passages(r, root, m);
    case MSG_STOP:
    case MSG_END_RUN:
    case MSG_FORGET:
    case MSG_REMEMBER:
    case MSG_RETRY:
    case MSG_UNDO: return get_str(r, root, "run", true, &m->run);
    case MSG_MEMORY: return get_setting_text(r, root, "exchanges", &m->setting);
    case MSG_SETTINGS: {
        yyjson_val *saved = yyjson_obj_get(root, "settings");
        if (saved == NULL || !yyjson_is_obj(saved)) {
            m->settings_wrong = saved != NULL;
            return true;
        }
        return get_setting_text(r, saved, "memory", &m->setting)
               && get_setting_text(r, saved, "tools", &m->tools_setting)
               && get_setting_text(r, saved, "compact", &m->compact_setting);
    }
    case MSG_TOOLS:
    case MSG_COMPACT: return get_setting_text(r, root, "state", &m->setting) && get_str(r, root, "run", false, &m->run);
    case MSG_RESTORE:
        return get_str(r, root, "run", true, &m->run) && get_restored(r, root, m)
               && get_str(r, root, "summary", false, &m->summary) && get_long(r, root, "first", 0, 0, &m->first);
    case MSG_REGISTRY: return get_registry(r, root, m);
    case MSG_FEEDBACK:
        return get_str(r, root, "run", false, &m->run) && get_str(r, root, "item", false, &ignored)
               && get_str(r, root, "signal", true, &ignored);
    }
    return false;
}

decode_status decode_message(arena *scratch, const char *json, size_t len, message *m, const char **why)
{
    reader r = { .mem = scratch, .alc = arena_alc(scratch) };
    yyjson_doc *doc = yyjson_read_opts((char *)json, len, YYJSON_READ_NOFLAG, &r.alc, NULL);
    yyjson_val *root = doc != NULL ? yyjson_doc_get_root(doc) : NULL;
    if (root == NULL || !yyjson_is_obj(root))
        return NOT_JSON;
    yyjson_val *v = yyjson_obj_get(root, "v");
    if (v == NULL || !yyjson_is_uint(v) || yyjson_get_uint(v) != CORE_VERSION)
        return WRONG_VERSION;
    str kind;
    if (!get_str(&r, root, "kind", true, &kind)) {
        *why = "kind";
        return BAD_FIELD;
    }
    size_t k = 0;
    size_t count = sizeof message_kinds / sizeof message_kinds[0];
    while (k < count && !str_eq(kind, (str){ message_kinds[k].name, strlen(message_kinds[k].name) }))
        k++;
    if (k == count)
        return UNKNOWN_KIND;
    *m = (message){ .kind = message_kinds[k].kind, .tokens = -1, .ok = true };
    if (!get_i64(&r, root, "now", 0, &m->now) || !decode_fields(&r, root, m) || !write_json(&r, root, &m->logged)) {
        *why = r.why != NULL ? r.why : "message";
        return BAD_FIELD;
    }
    return DECODED;
}

static bool get_tools(reader *r, yyjson_val *obj, profile *p)
{
    bool ok;
    yyjson_val *arr = get_arr(r, obj, "tools", &ok);
    p->tools = NULL;
    p->ntools = 0;
    if (arr == NULL || yyjson_arr_size(arr) == 0)
        return ok;
    if (yyjson_arr_size(arr) > CORE_MAX_TOOLS)
        return fail(r, "tools");
    tool_spec *at = alloc_items(r, yyjson_arr_size(arr), sizeof *at);
    if (at == NULL)
        return fail(r, "tools");
    size_t i, max;
    yyjson_val *v;
    yyjson_arr_foreach (arr, i, max, v) {
        yyjson_val *schema = yyjson_is_obj(v) ? yyjson_obj_get(v, "schema") : NULL;
        if (!yyjson_is_obj(v) || !get_str(r, v, "name", true, &at[i].name)
            || !get_str(r, v, "description", false, &at[i].description) || schema == NULL || !yyjson_is_obj(schema)
            || !write_json(r, schema, &at[i].schema))
            return fail(r, "tools");
        for (size_t j = 0; j < i; j++)
            if (str_eq(at[j].name, at[i].name))
                return fail(r, "tools: the same name twice");
    }
    p->tools = at;
    p->ntools = max;
    return true;
}

bool decode_config(arena *keep, arena *scratch, const char *json, size_t len, profile *p, const char **why)
{
    yyjson_alc scratch_alc = arena_alc(scratch);
    reader r = { .mem = keep, .alc = arena_alc(keep) };
    yyjson_doc *doc = yyjson_read_opts((char *)json, len, YYJSON_READ_NOFLAG, &scratch_alc, NULL);
    yyjson_val *root = doc != NULL ? yyjson_doc_get_root(doc) : NULL;
    if (root == NULL || !yyjson_is_obj(root)) {
        *why = "the configuration is not a JSON object";
        return false;
    }
    yyjson_val *v = yyjson_obj_get(root, "v");
    if (v == NULL || !yyjson_is_uint(v) || yyjson_get_uint(v) != CORE_VERSION) {
        *why = "the configuration's version is not 1";
        return false;
    }
    yyjson_val *obj = yyjson_obj_get(root, "profile");
    if (obj == NULL || !yyjson_is_obj(obj)) {
        *why = "the configuration has no profile";
        return false;
    }
    long rounds, repeats;
    *p = (profile){ 0 };
    bool ok = get_str(&r, obj, "name", false, &p->name) && get_str(&r, obj, "system", false, &p->system)
              && get_str(&r, obj, "role", false, &p->role) && get_str(&r, obj, "adapter", false, &p->adapter)
              && get_long(&r, obj, "context", 8192, 256, &p->context)
              && get_long(&r, obj, "max_reply_tokens", 1024, 16, &p->max_reply_tokens)
              && get_long(&r, obj, "max_rounds", 8, 1, &rounds) && get_long(&r, obj, "max_repeats", 2, 1, &repeats)
              && rounds <= 1000 && repeats <= 1000 && p->max_reply_tokens < p->context && get_tools(&r, obj, p)
              && get_sampling(&r, obj, "sampling", &p->sampling)
              && get_sampling(&r, obj, "sampling_thinking", &p->sampling_thinking);
    if (!ok) {
        *why = r.why != NULL ? r.why : "a limit in the profile is out of range";
        return false;
    }
    if (p->role.n == 0)
        p->role = STR("main");
    p->max_rounds = (int)rounds;
    p->max_repeats = (int)repeats;
    return true;
}

static yyjson_mut_val *jstr(yyjson_mut_doc *d, str s)
{
    return yyjson_mut_strn(d, s.p != NULL ? s.p : "", s.n);
}

static void add_str(yyjson_mut_doc *d, yyjson_mut_val *obj, const char *key, str s)
{
    yyjson_mut_obj_add_val(d, obj, key, jstr(d, s));
}

static yyjson_mut_val *write_parts(yyjson_mut_doc *d, parts p)
{
    static const char *const names[] = { "text", "reasoning", "image", "file" };
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (size_t i = 0; i < p.n; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, o, "type", names[p.at[i].kind]);
        add_str(d, o, p.at[i].kind <= PART_REASONING ? "text" : "ref", p.at[i].text);
        yyjson_mut_arr_add_val(arr, o);
    }
    return arr;
}

static yyjson_mut_val *write_recall(yyjson_mut_doc *d, const recall_args *a)
{
    yyjson_mut_val *o = yyjson_mut_obj(d), *terms = yyjson_mut_arr(d);
    add_str(d, o, "query", a->query);
    for (size_t i = 0; i < a->nterms; i++)
        yyjson_mut_arr_add_val(terms, jstr(d, a->terms[i]));
    yyjson_mut_obj_add_val(d, o, "terms", terms);
    yyjson_mut_obj_add_sint(d, o, "before", a->before);
    yyjson_mut_obj_add_sint(d, o, "limit", a->limit);
    return o;
}

static yyjson_mut_val *write_call(yyjson_mut_doc *d, const tool_call *c)
{
    yyjson_mut_val *o = yyjson_mut_obj(d);
    add_str(d, o, "id", c->id);
    add_str(d, o, "name", c->name);
    yyjson_mut_obj_add_val(d, o, "args",
                           c->recall != NULL ? write_recall(d, c->recall)
                           : c->args_ok      ? yyjson_mut_rawn(d, c->args.p, c->args.n)
                                             : jstr(d, c->args));
    return o;
}

static yyjson_mut_val *write_turn(yyjson_mut_doc *d, const turn *t)
{
    static const char *const roles[] = { "user", "assistant", "tool" };
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, o, "role", roles[t->kind]);
    if (t->kind == TURN_TOOL)
        add_str(d, o, "call", t->call_id);
    yyjson_mut_obj_add_val(d, o, "parts", write_parts(d, t->content));
    if (t->calls.n > 0) {
        yyjson_mut_val *calls = yyjson_mut_arr(d);
        for (size_t j = 0; j < t->calls.n; j++)
            yyjson_mut_arr_add_val(calls, write_call(d, &t->calls.at[j]));
        yyjson_mut_obj_add_val(d, o, "tool_calls", calls);
    }
    if (t->model.n)
        add_str(d, o, "model", t->model);
    if (t->adapter.n)
        add_str(d, o, "adapter", t->adapter);
    if (t->tokens >= 0)
        yyjson_mut_obj_add_sint(d, o, "tokens", t->tokens);
    return o;
}

static yyjson_mut_val *write_turns(yyjson_mut_doc *d, arena *scratch, const turn *first, const turn *last)
{
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    size_t n = 0;
    for (const turn *t = last; t != NULL; t = t->prev) {
        n++;
        if (t == first)
            break;
    }
    if (n == 0)
        return arr;
    const turn **list = arena_alloc(scratch, n * sizeof *list);
    if (list == NULL)
        return NULL;
    size_t i = n;
    for (const turn *t = last; i > 0; t = t->prev)
        list[--i] = t;
    for (i = 0; i < n; i++)
        yyjson_mut_arr_add_val(arr, write_turn(d, list[i]));
    return arr;
}

static yyjson_mut_val *write_request(yyjson_mut_doc *d, arena *scratch, const effect *e)
{
    yyjson_mut_val *req = yyjson_mut_obj(d);
    add_str(d, req, "system", e->system);
    yyjson_mut_val *tools = yyjson_mut_arr(d);
    for (size_t i = 0; i < e->ntools; i++) {
        yyjson_mut_val *t = yyjson_mut_obj(d);
        add_str(d, t, "name", e->tools[i].name);
        add_str(d, t, "description", e->tools[i].description);
        yyjson_mut_obj_add_val(d, t, "schema", yyjson_mut_rawn(d, e->tools[i].schema.p, e->tools[i].schema.n));
        yyjson_mut_arr_add_val(tools, t);
    }
    yyjson_mut_obj_add_val(d, req, "tools", tools);
    yyjson_mut_obj_add_val(d, req, "turns", write_turns(d, scratch, e->first, e->last));
    return req;
}

static const char *const effect_names[] = {
    [EFFECT_PROBE_HARDWARE] = "probe_hardware",
    [EFFECT_LOAD_MODEL] = "load_model",
    [EFFECT_CALL_MODEL] = "call_model",
    [EFFECT_RUN_TOOL] = "run_tool",
    [EFFECT_CANCEL] = "cancel",
    [EFFECT_SHOW] = "show",
    [EFFECT_APPEND_LOG] = "append_log",
    [EFFECT_ERROR] = "error",
    [EFFECT_SAVE_SETTING] = "save_setting",
    [EFFECT_CLEAR_CACHE] = "clear_cache",
    [EFFECT_SAVE_TURN] = "save_turn",
    [EFFECT_SAVE_SUMMARY] = "save_summary",
    [EFFECT_DELETE_SAVED] = "delete_saved",
    [EFFECT_DELETE_TURNS] = "delete_turns",
};

static const char *const show_names[] = {
    [SHOW_LOADING] = "loading",     [SHOW_READY] = "ready",
    [SHOW_TEXT] = "text",           [SHOW_TOOL_STARTED] = "tool_started",
    [SHOW_TOOL_DONE] = "tool_done", [SHOW_STOPPED] = "stopped",
    [SHOW_DONE] = "done",           [SHOW_ERROR] = "error",
    [SHOW_NOTE] = "note",           [SHOW_COMPACTING] = "compacting",
};

static void write_show(yyjson_mut_doc *d, yyjson_mut_val *o, const effect *e)
{
    yyjson_mut_obj_add_str(d, o, "event", show_names[e->event]);
    switch (e->event) {
    case SHOW_LOADING:
    case SHOW_READY: add_str(d, o, "model", e->text); break;
    case SHOW_TEXT: yyjson_mut_obj_add_val(d, o, "parts", write_parts(d, e->content)); break;
    case SHOW_TOOL_STARTED: add_str(d, o, "tool", e->text); break;
    case SHOW_TOOL_DONE:
        add_str(d, o, "tool", e->text);
        yyjson_mut_obj_add_bool(d, o, "ok", e->ok);
        break;
    case SHOW_ERROR: add_str(d, o, "reason", e->text); break;
    case SHOW_NOTE: add_str(d, o, "text", e->text); break;
    case SHOW_STOPPED:
    case SHOW_DONE:
    case SHOW_COMPACTING: break;
    }
}

static yyjson_mut_val *write_effect(yyjson_mut_doc *d, arena *scratch, const effect *e)
{
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_uint(d, o, "v", CORE_VERSION);
    yyjson_mut_obj_add_str(d, o, "kind", effect_names[e->kind]);
    if (e->id)
        yyjson_mut_obj_add_uint(d, o, "id", e->id);
    if (e->run.n)
        add_str(d, o, "run", e->run);
    switch (e->kind) {
    case EFFECT_PROBE_HARDWARE: break;
    case EFFECT_LOAD_MODEL: {
        yyjson_mut_val *m = yyjson_mut_obj(d);
        add_str(d, m, "name", e->plan.name);
        add_str(d, m, "path", e->plan.path);
        yyjson_mut_obj_add_sint(d, m, "context", e->plan.context);
        yyjson_mut_obj_add_sint(d, m, "slots", e->plan.slots);
        yyjson_mut_obj_add_val(d, o, "model", m);
        break;
    }
    case EFFECT_CALL_MODEL:
        add_str(d, o, "role", e->role);
        yyjson_mut_obj_add_sint(d, o, "slot", e->slot);
        if (e->adapter.n)
            add_str(d, o, "adapter", e->adapter);
        yyjson_mut_obj_add_sint(d, o, "max_tokens", e->max_tokens);
        yyjson_mut_val *sm = yyjson_mut_obj(d);
        yyjson_mut_obj_add_real(d, sm, "temperature", e->sampling.temperature);
        yyjson_mut_obj_add_real(d, sm, "top_p", e->sampling.top_p);
        yyjson_mut_obj_add_sint(d, sm, "top_k", e->sampling.top_k);
        yyjson_mut_obj_add_real(d, sm, "min_p", e->sampling.min_p);
        yyjson_mut_obj_add_real(d, sm, "presence_penalty", e->sampling.presence_penalty);
        yyjson_mut_obj_add_val(d, o, "sampling", sm);
        if (e->think)
            yyjson_mut_obj_add_bool(d, o, "think", true);
        if (e->summarize)
            yyjson_mut_obj_add_str(d, o, "purpose", "summary");
        if (e->background)
            yyjson_mut_obj_add_bool(d, o, "background", true);
        yyjson_mut_obj_add_val(d, o, "request", write_request(d, scratch, e));
        break;
    case EFFECT_RUN_TOOL: yyjson_mut_obj_add_val(d, o, "call", write_call(d, &e->call)); break;
    case EFFECT_CANCEL: {
        yyjson_mut_val *ids = yyjson_mut_arr(d);
        for (size_t i = 0; i < e->ncancel; i++)
            yyjson_mut_arr_add_val(ids, yyjson_mut_uint(d, e->cancel[i]));
        yyjson_mut_obj_add_val(d, o, "ids", ids);
        break;
    }
    case EFFECT_SHOW: write_show(d, o, e); break;
    case EFFECT_APPEND_LOG:
        yyjson_mut_obj_add_val(d, o, "message", yyjson_mut_rawn(d, e->logged.p, e->logged.n));
        break;
    case EFFECT_ERROR: add_str(d, o, "reason", e->text); break;
    case EFFECT_CLEAR_CACHE: yyjson_mut_obj_add_int(d, o, "slot", e->slot); break;
    case EFFECT_SAVE_TURN:
        yyjson_mut_obj_add_sint(d, o, "seq", e->last->seq);
        if (e->last->unsearchable)
            yyjson_mut_obj_add_bool(d, o, "searchable", false);
        yyjson_mut_obj_add_val(d, o, "turn", write_turn(d, e->last));
        break;
    case EFFECT_SAVE_SUMMARY:
        add_str(d, o, "text", e->content.n ? e->content.at[0].text : (str){ "", 0 });
        yyjson_mut_obj_add_sint(d, o, "first", e->value);
        break;
    case EFFECT_DELETE_SAVED: break;
    case EFFECT_DELETE_TURNS: yyjson_mut_obj_add_sint(d, o, "from", e->value); break;
    case EFFECT_SAVE_SETTING:
        add_str(d, o, "key", e->text);
        if (e->value_text.p != NULL)
            add_str(d, o, "value", e->value_text);
        else
            yyjson_mut_obj_add_uint(d, o, "value", (uint64_t)e->value);
        break;
    }
    return o;
}

char *encode_effects(arena *scratch, const effects *fx)
{
    yyjson_alc alc = arena_alc(scratch);
    yyjson_mut_doc *d = yyjson_mut_doc_new(&alc);
    if (d == NULL)
        return NULL;
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    if (root == NULL || arr == NULL)
        return NULL;
    for (size_t i = 0; i < fx->n; i++) {
        yyjson_mut_val *o = write_effect(d, scratch, &fx->at[i]);
        if (o == NULL || !yyjson_mut_arr_add_val(arr, o))
            return NULL;
    }
    yyjson_mut_obj_add_val(d, root, "effects", arr);
    yyjson_mut_doc_set_root(d, root);
    return yyjson_mut_write_opts(d, YYJSON_WRITE_NOFLAG, NULL, NULL, NULL);
}
