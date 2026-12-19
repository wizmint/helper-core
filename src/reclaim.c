#include "reclaim.h"

typedef struct {
    arena *into;
    bool failed;
} copier;

static void *alloc(copier *c, size_t count, size_t size)
{
    if (count == 0)
        return NULL;
    void *p = count <= SIZE_MAX / size ? arena_alloc(c->into, count * size) : NULL;
    if (p == NULL)
        c->failed = true;
    return p;
}

static str text(copier *c, str s)
{
    if (s.p == NULL)
        return s;
    str t = arena_copy(c->into, s);
    if (t.p == NULL) {
        c->failed = true;
        return (str){ "", 0 };
    }
    return t;
}

static parts copy_parts(copier *c, parts p)
{
    part *at = alloc(c, p.n, sizeof *at);
    if (at == NULL)
        return (parts){ NULL, 0 };
    for (size_t i = 0; i < p.n; i++)
        at[i] = (part){ p.at[i].kind, text(c, p.at[i].text) };
    return (parts){ at, p.n };
}

static const recall_args *copy_recall(copier *c, const recall_args *a)
{
    if (a == NULL)
        return NULL;
    recall_args *out = alloc(c, 1, sizeof *out);
    str *terms = alloc(c, a->nterms, sizeof *terms);
    if (out == NULL)
        return NULL;
    for (size_t i = 0; terms != NULL && i < a->nterms; i++)
        terms[i] = text(c, a->terms[i]);
    *out = (recall_args){ text(c, a->query), terms, terms != NULL ? a->nterms : 0, a->before, a->limit };
    return out;
}

static tool_calls copy_calls(copier *c, tool_calls calls)
{
    tool_call *at = alloc(c, calls.n, sizeof *at);
    if (at == NULL)
        return (tool_calls){ NULL, 0 };
    for (size_t i = 0; i < calls.n; i++)
        at[i] = (tool_call){ text(c, calls.at[i].id), text(c, calls.at[i].name), text(c, calls.at[i].args),
                             calls.at[i].args_ok, copy_recall(c, calls.at[i].recall) };
    return (tool_calls){ at, calls.n };
}

static const tool_spec *copy_tools(copier *c, const tool_spec *tools, size_t n)
{
    tool_spec *at = alloc(c, n, sizeof *at);
    for (size_t i = 0; at != NULL && i < n; i++)
        at[i] = (tool_spec){ text(c, tools[i].name), text(c, tools[i].description), text(c, tools[i].schema) };
    return at;
}

static model_identity copy_identity(copier *c, model_identity id)
{
    return (model_identity){ text(c, id.basename), text(c, id.size_label), text(c, id.finetune) };
}

static void copy_turns(copier *c, const run *in, run *out)
{
    out->first = out->last = NULL;
    out->forgotten = NULL;
    out->sent_from = NULL;
    out->compact_to = NULL;
    turn *newer = NULL;
    for (const turn *t = in->last; t != NULL; t = t->prev) {
        turn *nt = alloc(c, 1, sizeof *nt);
        if (nt == NULL)
            return;
        *nt = (turn){ .prev = NULL,
                      .kind = t->kind,
                      .content = copy_parts(c, t->content),
                      .calls = copy_calls(c, t->calls),
                      .call_id = text(c, t->call_id),
                      .model = text(c, t->model),
                      .adapter = text(c, t->adapter),
                      .tokens = t->tokens,
                      .seq = t->seq,
                      .unsearchable = t->unsearchable };
        if (t == in->forgotten)
            out->forgotten = nt;
        if (t == in->sent_from)
            out->sent_from = nt;
        if (t == in->compact_to)
            out->compact_to = nt;
        if (newer != NULL)
            newer->prev = nt;
        else
            out->last = nt;
        newer = nt;
        if (t == in->first)
            break;
    }
    out->first = newer;
}

bool core_reclaim(const core_state *in, arena *into, core_state *out)
{
    copier c = { .into = into };
    *out = *in;

    profile *p = &out->profile;
    p->name = text(&c, in->profile.name);
    p->system = text(&c, in->profile.system);
    p->role = text(&c, in->profile.role);
    p->adapter = text(&c, in->profile.adapter);
    p->tools = copy_tools(&c, in->profile.tools, in->profile.ntools);

    model_entry *models = alloc(&c, in->nmodels, sizeof *models);
    bool *failed = alloc(&c, in->nmodels, sizeof *failed);
    for (size_t i = 0; models != NULL && failed != NULL && i < in->nmodels; i++) {
        models[i] = in->models[i];
        models[i].name = text(&c, in->models[i].name);
        models[i].path = text(&c, in->models[i].path);
        models[i].identity = copy_identity(&c, in->models[i].identity);
        failed[i] = in->failed[i];
    }
    out->models = models;
    out->failed = failed;
    out->plan.name = text(&c, in->plan.name);
    out->plan.path = text(&c, in->plan.path);

    registry_entry *registry = alloc(&c, in->nregistry, sizeof *registry);
    for (size_t i = 0; registry != NULL && i < in->nregistry; i++) {
        registry[i] = in->registry[i];
        registry[i].identity = copy_identity(&c, in->registry[i].identity);
    }
    out->registry = registry;

    for (size_t i = 0; i < in->nruns; i++) {
        const run *r = &in->runs[i];
        run *nr = &out->runs[i];
        nr->id = text(&c, r->id);
        nr->parent = text(&c, r->parent);
        nr->tools = r->tools == in->profile.tools ? p->tools : copy_tools(&c, r->tools, r->ntools);
        for (size_t k = 0; k < r->ncalls; k++) {
            nr->calls[k].call_id = text(&c, r->calls[k].call_id);
            nr->calls[k].name = text(&c, r->calls[k].name);
            nr->calls[k].result = copy_parts(&c, r->calls[k].result);
        }
        nr->summary = copy_parts(&c, r->summary);
        copy_turns(&c, r, nr);
    }
    return !c.failed;
}
