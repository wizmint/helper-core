#include "update.h"

#include "registry.h"

#include "plan.h"

typedef struct {
    core_state *s;
    core_memory mem;
    effects *fx;
    bool failed;
    effect sink;
    turn sink_turn;
    str restored_run;
    const turn *restored_last;
    str trimmed_run;
    const turn *trimmed_last;
} step;

static effect *emit(step *st, effect_kind kind, str run_id)
{
    effect *e = &st->sink;
    if (st->fx->n < CORE_MAX_EFFECTS)
        e = &st->fx->at[st->fx->n++];
    else
        st->failed = true;
    *e = (effect){ .kind = kind, .run = run_id, .ok = true };
    return e;
}

static void show(step *st, str run_id, show_event event, str text)
{
    effect *e = emit(st, EFFECT_SHOW, run_id);
    e->event = event;
    e->text = text;
}

static void note(step *st, str run_id, str text)
{
    show(st, run_id, SHOW_NOTE, text);
}

static uint64_t new_id(step *st)
{
    return ++st->s->next_id;
}

static void *keep_alloc(step *st, size_t count, size_t size)
{
    if (count != 0 && size > SIZE_MAX / count) {
        st->failed = true;
        return NULL;
    }
    void *p = arena_alloc(st->mem.keep, count * size);
    if (p == NULL)
        st->failed = true;
    return p;
}

static str keep(step *st, str s)
{
    str c = arena_copy(st->mem.keep, s);
    if (c.p == NULL) {
        st->failed = true;
        return (str){ "", 0 };
    }
    return c;
}

static str concat(step *st, str a, str b)
{
    if (a.n > SIZE_MAX - b.n) {
        st->failed = true;
        return (str){ "", 0 };
    }
    char *p = keep_alloc(st, 1, a.n + b.n);
    if (p == NULL)
        return (str){ "", 0 };
    if (a.n)
        memcpy(p, a.p, a.n);
    if (b.n)
        memcpy(p + a.n, b.p, b.n);
    return (str){ p, a.n + b.n };
}

static str said(step *st, str a, str b)
{
    char *p = a.n <= SIZE_MAX - b.n ? arena_alloc(st->mem.scratch, a.n + b.n) : NULL;
    if (p == NULL) {
        st->failed = true;
        return (str){ "", 0 };
    }
    if (a.n)
        memcpy(p, a.p, a.n);
    if (b.n)
        memcpy(p + a.n, b.p, b.n);
    return (str){ p, a.n + b.n };
}

static str digits_of(char buf[21], uint64_t value)
{
    size_t n = 21;
    do {
        buf[--n] = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0);
    return (str){ buf + n, 21 - n };
}

static str numbered(step *st, str prefix, uint64_t value)
{
    char digits[20];
    size_t n = 0;
    do {
        digits[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0);
    char reversed[20];
    for (size_t i = 0; i < n; i++)
        reversed[i] = digits[n - 1 - i];
    return concat(st, prefix, (str){ reversed, n });
}

static parts one_text(step *st, str text)
{
    part *at = keep_alloc(st, 1, sizeof *at);
    if (at == NULL)
        return (parts){ NULL, 0 };
    *at = (part){ PART_TEXT, text };
    return (parts){ at, 1 };
}

static parts keep_parts(step *st, parts p)
{
    if (p.n == 0)
        return (parts){ NULL, 0 };
    part *at = keep_alloc(st, p.n, sizeof *at);
    if (at == NULL)
        return (parts){ NULL, 0 };
    for (size_t i = 0; i < p.n; i++)
        at[i] = (part){ p.at[i].kind, keep(st, p.at[i].text) };
    return (parts){ at, p.n };
}

static tool_calls keep_calls(step *st, tool_calls c)
{
    if (c.n == 0)
        return (tool_calls){ NULL, 0 };
    tool_call *at = keep_alloc(st, c.n, sizeof *at);
    if (at == NULL)
        return (tool_calls){ NULL, 0 };
    for (size_t i = 0; i < c.n; i++) {
        at[i] = (tool_call){
            .id = c.at[i].id.n ? keep(st, c.at[i].id) : numbered(st, STR("call_"), new_id(st)),
            .name = keep(st, c.at[i].name),
            .args = keep(st, c.at[i].args),
            .args_ok = c.at[i].args_ok,
        };
    }
    return (tool_calls){ at, c.n };
}

static turn *add_turn(step *st, run *r, turn_kind kind)
{
    turn *t = keep_alloc(st, 1, sizeof *t);
    if (t == NULL)
        t = &st->sink_turn;
    *t = (turn){ .prev = r->last, .kind = kind, .tokens = -1, .seq = r->next_seq++ };
    r->last = t;
    if (r->first == NULL)
        r->first = t;
    return t;
}

static void placeholder(step *st, run *r, str text)
{
    turn *t = add_turn(st, r, TURN_ASSISTANT);
    t->content = one_text(st, text);
    t->unsearchable = true;
}

static run *find_run(core_state *s, str id)
{
    for (size_t i = 0; i < s->nruns; i++)
        if (str_eq(s->runs[i].id, id))
            return &s->runs[i];
    return NULL;
}

static size_t offered(const core_state *s, const run *r)
{
    return s->tools_off ? 0 : r->ntools;
}

static bool tool_known(const core_state *s, const run *r, str name)
{
    for (size_t i = 0; i < offered(s, r); i++)
        if (str_eq(r->tools[i].name, name))
            return true;
    return false;
}

static long estimate(parts p)
{
    size_t bytes = 0;
    for (size_t i = 0; i < p.n; i++)
        bytes += (p.at[i].kind == PART_TEXT || p.at[i].kind == PART_REASONING) ? p.at[i].text.n : 2048;
    return (long)(bytes / 4) + 1;
}

static long turn_tokens(const turn *t)
{
    if (t->tokens >= 0)
        return t->tokens;
    long n = estimate(t->content);
    for (size_t i = 0; i < t->calls.n; i++)
        n += (long)((t->calls.at[i].name.n + t->calls.at[i].args.n) / 4) + 1;
    return n;
}

static long tools_tokens(const core_state *s, const run *r)
{
    size_t bytes = 0;
    for (size_t i = 0; i < offered(s, r); i++)
        bytes += r->tools[i].name.n + r->tools[i].description.n + r->tools[i].schema.n;
    return (long)(bytes / 4);
}

static bool summary_sent(const core_state *s, const run *r)
{
    return r->summary.n > 0 && s->memory < 0 && r->forgotten == NULL;
}

enum { SCALE_ONE = 1000, SCALE_LEAST = 250, SCALE_MOST = 8000 };

static long fixed_tokens(const step *st, const run *r)
{
    return (long)(st->s->profile.system.n / 4) + tools_tokens(st->s, r);
}

static long turns_budget(const step *st, const run *r)
{
    const profile *p = &st->s->profile;
    long summary = summary_sent(st->s, r) ? estimate(r->summary) + 16 : 0;
    long room = st->s->plan.context - p->max_reply_tokens;
    if (st->s->scale > 0)
        room = room * SCALE_ONE / st->s->scale;
    return room - fixed_tokens(st, r) - summary;
}

static long clamped_scale(long scale)
{
    return scale < SCALE_LEAST ? SCALE_LEAST : scale > SCALE_MOST ? SCALE_MOST : scale;
}

static void measured(core_state *s, run *r, const message *m)
{
    if (m->prompt_tokens > 0 && r->sent_estimate > 0)
        s->scale = clamped_scale(m->prompt_tokens * SCALE_ONE / r->sent_estimate);
}

static const turn *latest_user(const run *r)
{
    const turn *t = r->last;
    while (t != NULL && t->kind != TURN_USER)
        t = t->prev;
    return t;
}

static const turn *view_start(const core_state *s, const run *r)
{
    long limit = s->memory < 0 ? -1 : s->memory + 1, users = 0;
    const turn *start = r->last, *oldest_user = NULL;
    for (const turn *t = r->last; t != NULL && t != r->forgotten; t = t->prev) {
        if (t->kind == TURN_USER) {
            if (users == limit)
                break;
            users++;
            oldest_user = t;
        }
        start = t;
        if (t == r->first)
            break;
    }
    return oldest_user != NULL ? oldest_user : start;
}

static long fit_context(step *st, run *r, const turn **from)
{
    long budget = turns_budget(st, r);
    const turn *start = view_start(st->s, r);
    *from = start;
    size_t n = 0;
    for (const turn *t = r->last; t != NULL; t = t->prev) {
        n++;
        if (t == start)
            break;
    }
    if (n == 0)
        return 0;
    const turn **list = arena_alloc(st->mem.scratch, n * sizeof *list);
    if (list == NULL) {
        st->failed = true;
        return 0;
    }
    long total = 0;
    size_t i = n;
    for (const turn *t = r->last; i > 0; t = t->prev) {
        list[--i] = t;
        total += turn_tokens(t);
    }
    if (total <= budget)
        return total;
    size_t cut = 0;
    while (cut < n && total > budget / 2)
        total -= turn_tokens(list[cut++]);
    while (cut < n && list[cut]->kind != TURN_USER)
        cut++;
    if (cut == n) {
        cut = n - 1;
        while (cut > 0 && list[cut]->kind != TURN_USER)
            cut--;
    }
    r->first = list[cut];
    r->ahead_failed = false;
    *from = list[cut];
    total = 0;
    for (size_t j = cut; j < n; j++)
        total += turn_tokens(list[j]);
    return total;
}

static sampling layer(sampling below, sampling above)
{
    if (above.given & SAMPLE_TEMPERATURE)
        below.temperature = above.temperature;
    if (above.given & SAMPLE_TOP_P)
        below.top_p = above.top_p;
    if (above.given & SAMPLE_TOP_K)
        below.top_k = above.top_k;
    if (above.given & SAMPLE_MIN_P)
        below.min_p = above.min_p;
    if (above.given & SAMPLE_PRESENCE)
        below.presence_penalty = above.presence_penalty;
    below.given |= above.given;
    return below;
}

static void end_turn(step *st, run *r, str error);
static void summarize(step *st, run *r, const turn *from, const turn *to);

static void call_model(step *st, run *r)
{
    const profile *p = &st->s->profile;
    const turn *from, *was = r->first;
    bool may_summarize = st->s->compact_auto && st->s->memory < 0 && r->forgotten == NULL;
    long tokens = fit_context(st, r, &from), room = turns_budget(st, r);
    if (r->shrink && from == r->sent_from && latest_user(r) != NULL && latest_user(r) != from) {
        r->first = latest_user(r);
        tokens = fit_context(st, r, &from);
    }
    if (r->shrink && from == r->sent_from) {
        r->shrink = false;
        placeholder(st, r, STR("(this reply failed)"));
        end_turn(st, r, STR("the message is too long for the model's context by itself"));
        return;
    }
    if (r->shrink)
        note(st, r->id, STR("the conversation was longer than estimated; sending less of it"));
    r->shrink = false;
    if (may_summarize && was != NULL && r->first != was) {
        summarize(st, r, was, r->first);
        return;
    }
    if (tokens > room) {
        char a[21], b[21];
        str why = said(st, STR("this is too long for the model's context: about "), digits_of(a, (uint64_t)tokens));
        why = said(st, why, STR(" tokens, and there is room for "));
        why = said(st, why, room > 0 ? digits_of(b, (uint64_t)room) : STR("none"));
        placeholder(st, r, STR("(not sent: too long for the model's context)"));
        end_turn(st, r, why);
        return;
    }
    r->rounds++;
    r->sent_estimate = tokens + fixed_tokens(st, r) + (summary_sent(st->s, r) ? estimate(r->summary) + 16 : 0);
    r->sent_from = from;
    r->model_effect = new_id(st);
    r->phase = RUN_WAITING_MODEL;
    effect *e = emit(st, EFFECT_CALL_MODEL, r->id);
    e->id = r->model_effect;
    e->first = from;
    e->last = r->last;
    e->system =
        summary_sent(st->s, r)
            ? said(st, said(st, p->system, STR("\n\nA summary of the earlier conversation:\n")), r->summary.at[0].text)
            : p->system;
    e->ntools = offered(st->s, r);
    e->tools = e->ntools ? r->tools : NULL;
    e->role = p->role;
    e->adapter = p->adapter;
    e->max_tokens = p->max_reply_tokens;
    e->sampling = r->think ? st->s->sampling_thinking : st->s->sampling;
    e->think = r->think;
    e->slot = 0;
}

static void compact_ahead(step *st, run *r);

static void end_turn(step *st, run *r, str error)
{
    r->phase = RUN_IDLE;
    r->model_effect = 0;
    r->ncalls = 0;
    if (error.n)
        show(st, r->id, SHOW_ERROR, error);
    show(st, r->id, SHOW_DONE, (str){ NULL, 0 });
    compact_ahead(st, r);
}

static void answer_all(step *st, run *r, tool_calls calls, str why)
{
    for (size_t i = 0; i < calls.n; i++) {
        turn *t = add_turn(st, r, TURN_TOOL);
        t->call_id = calls.at[i].id;
        t->content = one_text(st, why);
    }
}

static void finish_tools(step *st, run *r)
{
    for (size_t i = 0; i < r->ncalls; i++) {
        turn *t = add_turn(st, r, TURN_TOOL);
        t->call_id = r->calls[i].call_id;
        t->content = r->calls[i].result;
    }
    r->ncalls = 0;
    call_model(st, r);
}

static uint64_t hash_text(uint64_t h, str s, unsigned char end)
{
    for (size_t i = 0; i < s.n; i++)
        h = (h ^ (unsigned char)s.p[i]) * 1099511628211u;
    return (h ^ end) * 1099511628211u;
}

static uint64_t calls_hash(tool_calls calls)
{
    uint64_t h = 14695981039346656037u;
    for (size_t i = 0; i < calls.n; i++)
        h = hash_text(hash_text(h, calls.at[i].name, 0x1f), calls.at[i].args, 0x1e);
    return h;
}

static void start_tools(step *st, run *r, tool_calls calls)
{
    bool running = false;
    r->ncalls = 0;
    for (size_t i = 0; i < calls.n; i++) {
        const tool_call *c = &calls.at[i];
        pending_call *pc = &r->calls[r->ncalls++];
        *pc = (pending_call){ .call_id = c->id, .name = c->name, .stage = CALL_PROPOSED };
        if (st->s->tools_off) {
            pc->stage = CALL_FAILED;
            pc->result = one_text(st, STR("error: the user has turned the tools off"));
        } else if (!tool_known(st->s, r, c->name)) {
            pc->stage = CALL_FAILED;
            pc->result = one_text(st, concat(st, STR("error: there is no tool named "), c->name));
        } else if (!c->args_ok) {
            pc->stage = CALL_FAILED;
            pc->result = one_text(st, STR("error: the arguments were not a JSON object"));
        } else {
            pc->stage = CALL_RUNNING;
            pc->effect = new_id(st);
            effect *e = emit(st, EFFECT_RUN_TOOL, r->id);
            e->id = pc->effect;
            e->call = *c;
            show(st, r->id, SHOW_TOOL_STARTED, c->name);
            running = true;
        }
    }
    if (running)
        r->phase = RUN_WAITING_TOOLS;
    else
        finish_tools(st, r);
}

enum { SUMMARY_MAX = 1024, SUMMARY_MIN = 64 };

static const char SUMMARIZER[] =
    "You summarize conversations. Write a short summary of the conversation you are given that keeps every fact the "
    "user may ask about later: names, numbers, dates, places, decisions, and what was asked and answered. If an "
    "earlier summary is given, merge it in. Write only the summary, in plain sentences.";

static long summary_cap(const step *st, const run *r)
{
    long cap = turns_budget(st, r) / 8;
    return cap > SUMMARY_MAX ? SUMMARY_MAX : cap < SUMMARY_MIN ? SUMMARY_MIN : cap;
}

static size_t text_size(parts p)
{
    size_t n = 0;
    for (size_t i = 0; i < p.n; i++)
        if (p.at[i].kind == PART_TEXT)
            n += p.at[i].text.n + 1;
    return n;
}

static char *put(char *at, str s)
{
    if (s.n)
        memcpy(at, s.p, s.n);
    return at + s.n;
}

static char *put_text(char *at, parts p)
{
    bool first = true;
    for (size_t i = 0; i < p.n; i++) {
        if (p.at[i].kind != PART_TEXT)
            continue;
        if (!first)
            *at++ = '\n';
        at = put(at, p.at[i].text);
        first = false;
    }
    return at;
}

static str speaker(turn_kind kind)
{
    return kind == TURN_USER ? STR("User: ") : kind == TURN_ASSISTANT ? STR("Assistant: ") : STR("Tool result: ");
}

static str transcript(step *st, const run *r, const turn *from, const turn *upto, long room)
{
    size_t n = 0;
    for (const turn *t = upto->prev; t != NULL; t = t->prev) {
        n++;
        if (t == from)
            break;
    }
    const turn **list = n ? arena_alloc(st->mem.scratch, n * sizeof *list) : NULL;
    if (n && list == NULL) {
        st->failed = true;
        return (str){ "", 0 };
    }
    size_t i = n, start = n;
    long used = 0;
    for (const turn *t = upto->prev; i > 0; t = t->prev) {
        list[--i] = t;
        used += turn_tokens(t);
        if (used <= room)
            start = i;
    }
    str earlier = STR("An earlier summary:\n"), added = STR("\n\nThe conversation to add:\n");
    str ask = STR("\nWrite the summary now.");
    size_t size = earlier.n + text_size(r->summary) + added.n + ask.n;
    for (i = start; i < n; i++)
        size += speaker(list[i]->kind).n + text_size(list[i]->content) + 1;
    char *p = arena_alloc(st->mem.scratch, size), *at = p;
    if (p == NULL) {
        st->failed = true;
        return (str){ "", 0 };
    }
    if (r->summary.n) {
        at = put(at, earlier);
        at = put_text(at, r->summary);
    }
    at = put(at, r->summary.n ? added : STR("The conversation:\n"));
    for (i = start; i < n; i++) {
        at = put(at, speaker(list[i]->kind));
        at = put_text(at, list[i]->content);
        *at++ = '\n';
    }
    at = put(at, ask);
    return (str){ p, (size_t)(at - p) };
}

static void summarize(step *st, run *r, const turn *from, const turn *to)
{
    long cap = summary_cap(st, r);
    long room = st->s->plan.context - cap - (long)(sizeof SUMMARIZER / 4) - estimate(r->summary) - 64;
    turn *t = arena_alloc(st->mem.scratch, sizeof *t);
    part *at = arena_alloc(st->mem.scratch, sizeof *at);
    if (t == NULL || at == NULL) {
        st->failed = true;
        return;
    }
    *at = (part){ PART_TEXT, transcript(st, r, from, to, room) };
    *t = (turn){ .kind = TURN_USER, .content = { at, 1 }, .tokens = -1 };
    r->phase = RUN_SUMMARIZING;
    r->summary_effect = new_id(st);
    if (!r->ahead)
        show(st, r->id, SHOW_COMPACTING, (str){ NULL, 0 });
    effect *e = emit(st, EFFECT_CALL_MODEL, r->id);
    e->id = r->summary_effect;
    e->background = r->ahead;
    e->first = e->last = t;
    e->system = STR(SUMMARIZER);
    e->role = STR("fast");
    e->max_tokens = cap;
    e->sampling = st->s->sampling;
    e->summarize = true;
}

static void summary_dropped(step *st, run *r, str why)
{
    r->phase = RUN_IDLE;
    r->summary_effect = 0;
    if (r->ahead) {
        r->ahead = false;
        r->ahead_failed = true;
        r->compact_to = NULL;
        note(st, r->id,
             said(st, STR("compacting ahead did not work, so it waits until the conversation is full: "), why));
        if (r->answer_after) {
            r->answer_after = false;
            call_model(st, r);
        }
        return;
    }
    if (r->compact_to != NULL) {
        r->compact_to = NULL;
        note(st, r->id, said(st, STR("the conversation was not compacted: "), why));
        show(st, r->id, SHOW_DONE, (str){ NULL, 0 });
        return;
    }
    show(st, r->id, SHOW_NOTE,
         said(st, STR("the oldest part of the conversation was dropped, as it could not be summarized: "), why));
    call_model(st, r);
}

static void summarized(step *st, run *r, const message *m)
{
    size_t size = text_size(m->content);
    char *p = size ? keep_alloc(st, 1, size) : NULL;
    str text = p != NULL ? (str){ p, (size_t)(put_text(p, m->content) - p) } : (str){ "", 0 };
    while (text.n > 0 && (text.p[text.n - 1] == ' ' || text.p[text.n - 1] == '\n'))
        text.n--;
    if (m->calls.n > 0 || text.n == 0) {
        summary_dropped(st, r, STR("the model wrote no summary"));
        return;
    }
    r->summary = one_text(st, text);
    r->phase = RUN_IDLE;
    r->summary_effect = 0;
    const turn *to = r->compact_to;
    bool ahead = r->ahead, answer = r->answer_after;
    if (to != NULL)
        r->first = to;
    r->compact_to = NULL;
    r->ahead = r->answer_after = false;
    effect *e = emit(st, EFFECT_SAVE_SUMMARY, r->id);
    e->content = r->summary;
    e->value = r->first != NULL ? r->first->seq : 0;
    if (ahead) {
        if (answer)
            call_model(st, r);
        return;
    }
    if (to != NULL) {
        show(st, r->id, SHOW_DONE, (str){ NULL, 0 });
        return;
    }
    call_model(st, r);
}

static run *open_run(step *st, const message *m)
{
    core_state *s = st->s;
    run *r = find_run(s, m->run);
    if (r == NULL) {
        if (s->nruns == CORE_MAX_RUNS) {
            show(st, m->run, SHOW_ERROR, STR("too many runs at once: end one first"));
            return NULL;
        }
        r = &s->runs[s->nruns++];
        *r = (run){ .id = keep(st, m->run),
                    .parent = keep(st, m->parent),
                    .tools = s->profile.tools,
                    .ntools = s->profile.ntools };
    }
    return r;
}

static run *begin_turn(step *st, const message *m, turn **added)
{
    if (st->s->model != MODEL_READY) {
        show(st, m->run, SHOW_ERROR, STR("no model is loaded yet"));
        return NULL;
    }
    run *r = open_run(st, m);
    bool queue = r != NULL && r->ahead && !r->answer_after && added == NULL;
    if (r != NULL && r->phase != RUN_IDLE && !queue) {
        show(st, r->id, SHOW_ERROR,
             r->ahead ? STR("wait for the compacting to finish, or stop it first") : STR("a turn is already running"));
        return NULL;
    }
    if (r == NULL)
        return NULL;
    turn *t = add_turn(st, r, TURN_USER);
    t->content = keep_parts(st, m->content);
    t->tokens = m->tokens;
    if (added != NULL)
        *added = t;
    r->think = m->think;
    r->rounds = 0;
    r->repeats = 0;
    r->retried = false;
    r->last_calls = 0;
    if (queue)
        r->answer_after = true;
    return r;
}

static void on_user_said(step *st, const message *m)
{
    run *r = begin_turn(st, m, NULL);
    if (r != NULL && !r->answer_after)
        call_model(st, r);
}

enum { RECALL_TERMS = 16, RECALL_LIMIT = 6, RECALL_LEAST_BYTES = 400, RECALL_MOST_BYTES = 8000 };

static bool common_word(str w)
{
    static const char *const words[] = {
        "a",    "about",   "again",     "an",    "and",  "any",   "are",   "as",      "at",     "be",       "before",
        "but",  "by",      "can",       "could", "did",  "do",    "does",  "earlier", "ever",   "for",      "from",
        "had",  "has",     "have",      "how",   "i",    "if",    "in",    "is",      "it",     "its",      "know",
        "me",   "mention", "mentioned", "my",    "of",   "on",    "or",    "our",     "recall", "remember", "said",
        "say",  "so",      "tell",      "than",  "that", "the",   "their", "them",    "then",   "there",    "these",
        "they", "this",    "to",        "told",  "was",  "we",    "were",  "what",    "when",   "where",    "which",
        "who",  "whom",    "why",       "will",  "with", "would", "you",   "your",
    };
    for (size_t i = 0; i < sizeof words / sizeof *words; i++)
        if (str_eq(w, (str){ words[i], strlen(words[i]) }))
            return true;
    return false;
}

static char lower(char c)
{
    if (c >= 'A' && c <= 'Z')
        c = (char)(c + ('a' - 'A'));
    return c;
}

static bool word_byte(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80;
}

static size_t search_terms(step *st, str question, bool skip_common, str *out)
{
    size_t n = 0;
    for (size_t i = 0; i < question.n && n < RECALL_TERMS;) {
        size_t start = i;
        while (i < question.n && word_byte((unsigned char)question.p[i]))
            i++;
        if (i == start) {
            i++;
            continue;
        }
        char *w = arena_alloc(st->mem.scratch, i - start);
        if (w == NULL) {
            st->failed = true;
            return n;
        }
        for (size_t k = start; k < i; k++) {
            w[k - start] = lower(question.p[k]);
        }
        str word = { w, i - start };
        bool seen = false;
        for (size_t k = 0; k < n; k++)
            seen = seen || str_eq(out[k], word);
        if (!seen && !(skip_common && common_word(word)))
            out[n++] = keep(st, word);
    }
    return n;
}

static long recall_bytes(const step *st, const run *r)
{
    long bytes = turns_budget(st, r) / 5 * 4;
    return bytes < RECALL_LEAST_BYTES ? RECALL_LEAST_BYTES : bytes > RECALL_MOST_BYTES ? RECALL_MOST_BYTES : bytes;
}

static void on_recall(step *st, const message *m)
{
    size_t size = text_size(m->content);
    char *p = size ? arena_alloc(st->mem.scratch, size) : NULL;
    str question = p != NULL ? (str){ p, (size_t)(put_text(p, m->content) - p) } : (str){ "", 0 };
    if (question.n == 0) {
        show(st, m->run, SHOW_ERROR, STR("recall takes a question"));
        return;
    }
    turn *asked = NULL;
    run *r = begin_turn(st, m, &asked);
    if (r == NULL)
        return;
    asked->unsearchable = true;
    recall_args *a = keep_alloc(st, 1, sizeof *a);
    str *terms = keep_alloc(st, RECALL_TERMS, sizeof *terms);
    tool_call *c = keep_alloc(st, 1, sizeof *c);
    if (a == NULL || terms == NULL || c == NULL)
        return;
    size_t nterms = search_terms(st, question, true, terms);
    if (nterms == 0)
        nterms = search_terms(st, question, false, terms);
    *a = (recall_args){ .query = r->last->content.n ? r->last->content.at[0].text : question,
                        .terms = terms,
                        .nterms = nterms,
                        .before = asked->seq,
                        .limit = RECALL_LIMIT };
    *c = (tool_call){
        .id = numbered(st, STR("call_"), new_id(st)), .name = STR("recall"), .args_ok = true, .recall = a
    };
    add_turn(st, r, TURN_ASSISTANT)->calls = (tool_calls){ c, 1 };
    pending_call *pc = &r->calls[0];
    *pc = (pending_call){ .call_id = c->id, .name = c->name, .stage = CALL_RUNNING, .effect = new_id(st) };
    r->ncalls = 1;
    r->phase = RUN_WAITING_TOOLS;
    effect *e = emit(st, EFFECT_RUN_TOOL, r->id);
    e->id = pc->effect;
    e->call = *c;
    show(st, r->id, SHOW_TOOL_STARTED, c->name);
}

static bool term_at(str text, size_t i, str term)
{
    size_t n = term.n < 5 ? term.n : 5;
    if (i + n > text.n)
        return false;
    for (size_t k = 0; k < n; k++) {
        if (lower(text.p[i + k]) != term.p[k])
            return false;
    }
    return true;
}

static size_t utf8_start(str text, size_t i)
{
    while (i > 0 && i < text.n && ((unsigned char)text.p[i] & 0xC0) == 0x80)
        i--;
    return i;
}

static str excerpt(step *st, str text, const recall_args *a, size_t room)
{
    if (text.n <= room)
        return text;
    size_t hit = 0;
    bool found = false;
    for (size_t i = 0; a != NULL && i < text.n && !found; i++)
        for (size_t k = 0; k < a->nterms && !found; k++)
            if (term_at(text, i, a->terms[k])) {
                hit = i;
                found = true;
            }
    size_t from = found && hit > room / 3 ? hit - room / 3 : 0;
    if (from + room > text.n)
        from = text.n - room;
    for (size_t k = from; from > 0 && k < text.n && k < from + room / 4; k++)
        if (text.p[k] == ' ') {
            from = k + 1;
            break;
        }
    from = utf8_start(text, from);
    size_t to = utf8_start(text, from + room < text.n ? from + room : text.n);
    str out = (str){ text.p + from, to - from };
    if (from > 0)
        out = said(st, STR("…"), out);
    return to < text.n ? said(st, out, STR("…")) : out;
}

static const passage *partner_of(const message *m, const passage *p)
{
    long want = str_eq(p->role, STR("user")) ? p->seq + 1 : p->seq - 1;
    for (size_t i = 0; i < m->npassages; i++)
        if (!m->passages[i].match && m->passages[i].seq == want)
            return &m->passages[i];
    for (size_t i = 0; i < m->npassages; i++)
        if (m->passages[i].seq == want)
            return &m->passages[i];
    return NULL;
}

static str speaker_of(str role)
{
    return str_eq(role, STR("user")) ? STR("\n  User: ") : STR("\n  Assistant: ");
}

static parts recall_result(step *st, const run *r, const message *m, const recall_args *a)
{
    size_t matches = 0;
    for (size_t i = 0; i < m->npassages; i++)
        matches += m->passages[i].match;
    if (matches == 0)
        return one_text(st, STR("Nothing earlier in this conversation matches the question. "
                                "Answer from what you can see, or say that you do not know."));
    size_t room = (size_t)recall_bytes(st, r) / matches;
    long *shown = arena_alloc(st->mem.scratch, 2 * m->npassages * sizeof *shown);
    size_t nshown = 0;
    str out = STR("Passages from earlier in this conversation, best match first:");
    for (size_t i = 0; shown != NULL && i < m->npassages; i++) {
        const passage *p = &m->passages[i], *q = p->match ? partner_of(m, p) : NULL;
        bool again = false;
        for (size_t k = 0; k < nshown; k++)
            again = again || shown[k] == p->seq;
        if (!p->match || again)
            continue;
        shown[nshown++] = p->seq;
        if (q != NULL)
            shown[nshown++] = q->seq;
        const passage *one = q != NULL && q->seq < p->seq ? q : p, *two = one == p ? q : p;
        size_t own = q != NULL ? room * 2 / 3 : room;
        out = said(st, said(st, out, STR("\n- On ")), p->day.n ? p->day : STR("an earlier day"));
        out = said(st, out, STR(":"));
        out = said(st, said(st, out, speaker_of(one->role)), excerpt(st, one->text, a, one == p ? own : room - own));
        if (two != NULL)
            out =
                said(st, said(st, out, speaker_of(two->role)), excerpt(st, two->text, a, two == p ? own : room - own));
    }
    return one_text(st, keep(st, out));
}

static void answer_unanswered(step *st, run *r)
{
    const turn *t = r->last;
    size_t answered = 0;
    while (t != NULL && t->kind == TURN_TOOL) {
        answered++;
        t = t->prev;
    }
    if (t == NULL || t->kind != TURN_ASSISTANT || t->calls.n <= answered)
        return;
    for (size_t i = 0; i < t->calls.n; i++) {
        bool done = false;
        for (const turn *u = r->last; u != t; u = u->prev)
            done = done || str_eq(u->call_id, t->calls.at[i].id);
        if (done)
            continue;
        turn *a = add_turn(st, r, TURN_TOOL);
        a->call_id = t->calls.at[i].id;
        a->content = one_text(st, STR("not run: the app was closed first"));
    }
}

static void on_restore(step *st, const message *m)
{
    run *r = find_run(st->s, m->run);
    if (r != NULL && (r->last != NULL || r->phase != RUN_IDLE)) {
        show(st, m->run, SHOW_ERROR, STR("there is already a conversation here; it was not replaced"));
        return;
    }
    if (m->nrestored == 0)
        return;
    r = open_run(st, m);
    if (r == NULL)
        return;
    const turn *first = NULL;
    for (size_t i = 0; i < m->nrestored; i++) {
        const turn *from = &m->restored[i];
        turn *t = add_turn(st, r, from->kind);
        t->content = keep_parts(st, from->content);
        t->calls = keep_calls(st, from->calls);
        t->call_id = keep(st, from->call_id);
        t->model = keep(st, from->model);
        t->adapter = keep(st, from->adapter);
        t->tokens = from->tokens;
        if (from->seq >= 0 && (t->prev == NULL || from->seq > t->prev->seq)) {
            t->seq = from->seq;
            r->next_seq = from->seq + 1;
        }
        if (t->seq == m->first && t->kind == TURN_USER)
            first = t;
    }
    if (m->summary.n > 0 && first != NULL) {
        r->summary = one_text(st, keep(st, m->summary));
        r->first = first;
    }
    st->restored_run = r->id;
    st->restored_last = r->last;
    answer_unanswered(st, r);
    char digits[21];
    str n = digits_of(digits, (uint64_t)m->nrestored);
    show(st, r->id, SHOW_NOTE,
         said(st, said(st, STR("continuing the saved conversation of "), n),
              m->nrestored == 1 ? STR(" message") : STR(" messages")));
}

static void on_model_replied(step *st, const message *m)
{
    const profile *p = &st->s->profile;
    run *r = find_run(st->s, m->run);
    if (r != NULL && r->phase == RUN_SUMMARIZING && m->re == r->summary_effect) {
        summarized(st, r, m);
        return;
    }
    if (r == NULL || r->phase != RUN_WAITING_MODEL || m->re != r->model_effect)
        return;
    measured(st->s, r, m);
    if (m->cut_off) {
        char n[21];
        note(st, r->id,
             said(st,
                  said(st, STR("the reply was cut off at the limit of "), digits_of(n, (uint64_t)p->max_reply_tokens)),
                  STR(" tokens")));
    }
    turn *t = add_turn(st, r, TURN_ASSISTANT);
    t->content = keep_parts(st, m->content);
    t->calls = keep_calls(st, m->calls);
    t->model = keep(st, m->model);
    t->adapter = keep(st, m->adapter);
    t->tokens = m->tokens;
    r->model_effect = 0;
    if (t->content.n > 0) {
        effect *e = emit(st, EFFECT_SHOW, r->id);
        e->event = SHOW_TEXT;
        e->content = t->content;
    }
    if (t->calls.n == 0) {
        end_turn(st, r, (str){ NULL, 0 });
        return;
    }
    uint64_t sig = calls_hash(t->calls);
    r->repeats = r->rounds > 1 && sig == r->last_calls ? r->repeats + 1 : 0;
    r->last_calls = sig;
    if (r->repeats >= p->max_repeats) {
        answer_all(st, r, t->calls, STR("not run: the same tool calls were made again"));
        end_turn(st, r, STR("the model kept repeating the same tool calls"));
        return;
    }
    if (r->rounds >= p->max_rounds) {
        answer_all(st, r, t->calls, STR("not run: the turn reached its limit of model calls"));
        end_turn(st, r, STR("the turn reached its limit of model calls"));
        return;
    }
    if (t->calls.n > CORE_MAX_CALLS) {
        answer_all(st, r, t->calls, STR("not run: too many tool calls at once"));
        call_model(st, r);
        return;
    }
    start_tools(st, r, t->calls);
}

static void on_tool_finished(step *st, const message *m)
{
    run *r = find_run(st->s, m->run);
    if (r == NULL || r->phase != RUN_WAITING_TOOLS)
        return;
    pending_call *pc = NULL;
    for (size_t i = 0; i < r->ncalls; i++)
        if (r->calls[i].stage == CALL_RUNNING && r->calls[i].effect == m->re)
            pc = &r->calls[i];
    if (pc == NULL)
        return;
    pc->stage = m->ok ? CALL_DONE : CALL_FAILED;
    const recall_args *a = NULL;
    for (const turn *t = r->last; t != NULL && a == NULL && t->kind != TURN_USER; t = t->prev)
        for (size_t i = 0; i < t->calls.n; i++)
            if (str_eq(t->calls.at[i].id, pc->call_id))
                a = t->calls.at[i].recall;
    if (a != NULL && m->ok && m->has_passages)
        pc->result = recall_result(st, r, m, a);
    else
        pc->result = m->content.n ? keep_parts(st, m->content) : one_text(st, STR("(no output)"));
    effect *e = emit(st, EFFECT_SHOW, r->id);
    e->event = SHOW_TOOL_DONE;
    e->text = pc->name;
    e->ok = m->ok;
    for (size_t i = 0; i < r->ncalls; i++)
        if (r->calls[i].stage == CALL_RUNNING)
            return;
    finish_tools(st, r);
}

static void stop_run(step *st, run *r)
{
    effect *e = emit(st, EFFECT_CANCEL, r->id);
    if (r->phase == RUN_SUMMARIZING && r->compact_to != NULL) {
        e->cancel[e->ncancel++] = r->summary_effect;
        if (r->answer_after)
            placeholder(st, r, STR("(the user stopped this reply)"));
        r->compact_to = NULL;
        r->summary_effect = 0;
        r->ahead = r->answer_after = false;
    } else if (r->phase == RUN_WAITING_MODEL || r->phase == RUN_SUMMARIZING) {
        e->cancel[e->ncancel++] = r->phase == RUN_SUMMARIZING ? r->summary_effect : r->model_effect;
        placeholder(st, r, STR("(the user stopped this reply)"));
    } else {
        for (size_t i = 0; i < r->ncalls; i++) {
            pending_call *pc = &r->calls[i];
            if (pc->stage != CALL_RUNNING)
                continue;
            e->cancel[e->ncancel++] = pc->effect;
            pc->stage = CALL_CANCELLED;
            pc->result = one_text(st, STR("cancelled: the user stopped the turn"));
        }
        for (size_t i = 0; i < r->ncalls; i++) {
            turn *t = add_turn(st, r, TURN_TOOL);
            t->call_id = r->calls[i].call_id;
            t->content = r->calls[i].result;
        }
    }
    r->phase = RUN_IDLE;
    r->model_effect = 0;
    r->summary_effect = 0;
    r->ncalls = 0;
    show(st, r->id, SHOW_STOPPED, (str){ NULL, 0 });
}

static void on_stop(step *st, const message *m)
{
    run *r = find_run(st->s, m->run);
    if (r != NULL && r->phase != RUN_IDLE)
        stop_run(st, r);
}

enum { MEMORY_MAX = 100000, MEMORY_WRONG = -2 };

static long memory_of(str s)
{
    if (str_eq(s, STR("auto")))
        return -1;
    long n = 0;
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] < '0' || s.p[i] > '9')
            return MEMORY_WRONG;
        n = n * 10 + (s.p[i] - '0');
        if (n > MEMORY_MAX)
            return MEMORY_WRONG;
    }
    return s.n > 0 ? n : MEMORY_WRONG;
}

static str memory_said(step *st, long memory, bool now)
{
    char buf[21];
    str gets = now ? STR("the model now gets ") : STR("the model gets ");
    if (memory < 0)
        return said(st, gets, STR("as much of the conversation as fits"));
    if (memory == 0)
        return said(st, gets, STR("only your new message"));
    if (memory == 1)
        return said(st, gets, STR("your new message and the last exchange"));
    return said(st, said(st, said(st, gets, STR("your new message and the last ")), digits_of(buf, (uint64_t)memory)),
                STR(" exchanges"));
}

static void on_memory(step *st, const message *m)
{
    if (m->setting.p == NULL) {
        note(st, (str){ NULL, 0 }, memory_said(st, st->s->memory, false));
        return;
    }
    long memory = memory_of(m->setting);
    if (memory == MEMORY_WRONG) {
        show(st, (str){ NULL, 0 }, SHOW_ERROR,
             STR("the memory setting takes a number of exchanges, 0 or more, or auto"));
        return;
    }
    st->s->memory = memory;
    note(st, (str){ NULL, 0 }, memory_said(st, memory, true));
    effect *e = emit(st, EFFECT_SAVE_SETTING, (str){ NULL, 0 });
    e->text = STR("memory");
    e->value = memory;
    if (memory < 0)
        e->value_text = STR("auto");
}

static str tools_said(step *st, bool now)
{
    const profile *p = &st->s->profile;
    if (p->ntools == 0)
        return STR("there are no tools");
    str out = st->s->tools_off
                  ? (now ? STR("tools are now off; the model will not be offered:")
                         : STR("tools are off; the model is not offered:"))
                  : (now ? STR("tools are now on; the model is offered:") : STR("tools are on; the model is offered:"));
    for (size_t i = 0; i < p->ntools; i++)
        out = said(st, said(st, said(st, said(st, out, STR("\n  ")), p->tools[i].name), STR(": ")),
                   p->tools[i].description);
    return out;
}

static bool tools_of(str s, bool *off)
{
    if (str_eq(s, STR("on")) || str_eq(s, STR("off"))) {
        *off = str_eq(s, STR("off"));
        return true;
    }
    return false;
}

static void on_tools(step *st, const message *m)
{
    if (m->setting.p == NULL) {
        note(st, (str){ NULL, 0 }, tools_said(st, false));
        return;
    }
    bool off;
    if (!tools_of(m->setting, &off)) {
        show(st, (str){ NULL, 0 }, SHOW_ERROR, STR("the tools setting takes on or off"));
        return;
    }
    st->s->tools_off = off;
    note(st, (str){ NULL, 0 }, tools_said(st, true));
    effect *e = emit(st, EFFECT_SAVE_SETTING, (str){ NULL, 0 });
    e->text = STR("tools");
    e->value_text = off ? STR("off") : STR("on");
}

static str compact_said(bool on, bool now)
{
    if (on)
        return now ? STR("compaction is now auto: when the conversation stops fitting, its oldest part is summarized")
                   : STR("compaction is auto: when the conversation stops fitting, its oldest part is summarized");
    return now ? STR("compaction is now off: when the conversation stops fitting, its oldest part is dropped")
               : STR("compaction is off: when the conversation stops fitting, its oldest part is dropped");
}

static bool compact_of(str s, bool *on)
{
    if (str_eq(s, STR("auto")) || str_eq(s, STR("off"))) {
        *on = str_eq(s, STR("auto"));
        return true;
    }
    return false;
}

enum { AHEAD_OF_FOUR = 3 };

/* Once what is sent passes three quarters of the room, the cut fit_context would make when it is full is summarized
   now, while the user reads the reply, so that nobody waits for it later. The turns move only when the summary is
   in, and a message sent meanwhile waits behind it. */
static void compact_ahead(step *st, run *r)
{
    const core_state *s = st->s;
    if (!s->compact_auto || s->memory >= 0 || r->forgotten != NULL || r->ahead_failed || r->phase != RUN_IDLE)
        return;
    long budget = turns_budget(st, r), total = 0;
    const turn *start = view_start(s, r);
    for (const turn *t = r->last; t != NULL; t = t->prev) {
        total += turn_tokens(t);
        if (t == start)
            break;
    }
    if (budget <= 0 || total * 4 <= budget * AHEAD_OF_FOUR)
        return;
    const turn *to = NULL;
    long kept = 0;
    for (const turn *t = r->last; t != NULL && t != start; t = t->prev) {
        kept += turn_tokens(t);
        if (kept > budget / 2)
            break;
        if (t->kind == TURN_USER)
            to = t;
    }
    if (to == NULL)
        to = latest_user(r);
    if (to == NULL || to == start)
        return;
    r->compact_to = to;
    r->ahead = true;
    summarize(st, r, start, to);
}

static void compact_now(step *st, const message *m)
{
    run *r = find_run(st->s, m->run);
    const turn *to = r != NULL ? latest_user(r) : NULL;
    if (r != NULL && r->phase != RUN_IDLE) {
        show(st, r->id, SHOW_ERROR,
             r->ahead ? STR("wait for the compacting to finish, or stop it first")
                      : STR("wait for the reply to finish, or stop it first"));
        return;
    }
    if (st->s->memory >= 0 || (r != NULL && r->forgotten != NULL)) {
        note(st, m->run,
             STR("the model is not sent the whole conversation now (/memory or /forget), so there is nothing to "
                 "compact"));
        return;
    }
    if (to == NULL || to == r->first || view_start(st->s, r) == to) {
        note(st, m->run, STR("there is nothing to compact yet: only your last message and its reply"));
        return;
    }
    r->compact_to = to;
    summarize(st, r, view_start(st->s, r), to);
}

static void on_compact(step *st, const message *m)
{
    if (m->setting.p == NULL && m->run.n > 0) {
        compact_now(st, m);
        return;
    }
    if (m->setting.p == NULL) {
        note(st, (str){ NULL, 0 }, compact_said(st->s->compact_auto, false));
        return;
    }
    bool on;
    if (!compact_of(m->setting, &on)) {
        show(st, (str){ NULL, 0 }, SHOW_ERROR, STR("the compact setting takes auto or off"));
        return;
    }
    st->s->compact_auto = on;
    note(st, (str){ NULL, 0 }, compact_said(on, true));
    effect *e = emit(st, EFFECT_SAVE_SETTING, (str){ NULL, 0 });
    e->text = STR("compact");
    e->value_text = on ? STR("auto") : STR("off");
}

static void settings_compact(step *st, str saved)
{
    bool on;
    if (saved.p == NULL)
        return;
    if (!compact_of(saved, &on)) {
        show(st, (str){ NULL, 0 }, SHOW_ERROR, STR("the saved compact setting is not auto or off: compaction is off"));
        st->s->compact_auto = false;
        return;
    }
    st->s->compact_auto = on;
    if (on)
        note(st, (str){ NULL, 0 }, compact_said(true, false));
}

static void settings_tools(step *st, str saved)
{
    bool off;
    if (saved.p == NULL)
        return;
    if (!tools_of(saved, &off)) {
        show(st, (str){ NULL, 0 }, SHOW_ERROR, STR("the saved tools setting is not on or off: the tools are on"));
        st->s->tools_off = false;
        return;
    }
    st->s->tools_off = off;
    if (off)
        note(st, (str){ NULL, 0 }, STR("tools are off"));
}

static void on_settings(step *st, const message *m)
{
    if (m->settings_wrong) {
        show(st, (str){ NULL, 0 }, SHOW_ERROR,
             STR("the settings file could not be read: the settings are the defaults"));
        st->s->memory = -1;
        st->s->tools_off = false;
        st->s->compact_auto = false;
        return;
    }
    settings_tools(st, m->tools_setting);
    settings_compact(st, m->compact_setting);
    if (m->setting.p == NULL)
        return;
    long memory = memory_of(m->setting);
    if (memory == MEMORY_WRONG) {
        show(st, (str){ NULL, 0 }, SHOW_ERROR,
             STR("the saved memory setting is not a number of exchanges or auto: the model gets as much as fits"));
        st->s->memory = -1;
        return;
    }
    st->s->memory = memory;
    if (memory >= 0)
        note(st, (str){ NULL, 0 }, memory_said(st, memory, false));
}

static void on_forget(step *st, const message *m)
{
    run *r = find_run(st->s, m->run);
    if (r == NULL || r->last == NULL) {
        note(st, m->run, STR("there is nothing to forget yet"));
        return;
    }
    const turn *mark = r->last;
    if (r->phase != RUN_IDLE) {
        const turn *u = r->last;
        while (u != NULL && u->kind != TURN_USER)
            u = u->prev;
        mark = u != NULL ? u->prev : NULL;
    }
    if (mark == NULL) {
        note(st, r->id, STR("there is nothing to forget yet"));
        return;
    }
    r->forgotten = mark;
    note(st, r->id, STR("the model has forgotten the conversation so far"));
}

static void on_remember(step *st, const message *m)
{
    run *r = find_run(st->s, m->run);
    if (r == NULL || r->forgotten == NULL) {
        note(st, m->run, STR("nothing was forgotten"));
        return;
    }
    r->forgotten = NULL;
    note(st, r->id, STR("the model remembers the conversation again, as much of it as fits"));
}

static bool removed(const run *r, const turn *keep, const turn *t)
{
    for (const turn *u = r->last; u != NULL && u != keep; u = u->prev)
        if (u == t)
            return true;
    return false;
}

static void trim_to(step *st, run *r, const turn *keep)
{
    if (r->first != NULL && removed(r, keep, r->first))
        keep = NULL;
    const turn *oldest = NULL;
    for (const turn *u = r->last; u != NULL && u != keep; u = u->prev)
        oldest = u;
    if (oldest == NULL)
        return;
    emit(st, EFFECT_DELETE_TURNS, r->id)->value = oldest->seq;
    r->next_seq = oldest->seq;
    if (r->forgotten != NULL && removed(r, keep, r->forgotten))
        r->forgotten = keep;
    if (r->sent_from != NULL && removed(r, keep, r->sent_from))
        r->sent_from = NULL;
    r->last = (turn *)keep;
    if (keep == NULL)
        r->first = NULL;
    st->trimmed_run = r->id;
    st->trimmed_last = keep;
}

static run *idle_run(step *st, const message *m, str nothing)
{
    run *r = find_run(st->s, m->run);
    if (r == NULL || latest_user(r) == NULL) {
        note(st, m->run, nothing);
        return NULL;
    }
    if (r->phase != RUN_IDLE) {
        show(st, r->id, SHOW_ERROR,
             r->ahead ? STR("wait for the compacting to finish, or stop it first")
                      : STR("wait for the reply to finish, or stop it first"));
        return NULL;
    }
    return r;
}

static void on_undo(step *st, const message *m)
{
    run *r = idle_run(st, m, STR("there is nothing to take back"));
    if (r == NULL)
        return;
    trim_to(st, r, latest_user(r)->prev);
    note(st, r->id, STR("took back your last message and its reply"));
}

static void on_retry(step *st, const message *m)
{
    run *r = idle_run(st, m, STR("there is no reply to write again"));
    if (r == NULL)
        return;
    const turn *keep = latest_user(r), *next = NULL;
    for (const turn *u = r->last; u != NULL && u != keep; u = u->prev)
        next = u;
    if (next != NULL && next->calls.n > 0 && next->calls.at[0].recall != NULL) {
        keep = next;
        for (const turn *u = r->last; u != NULL && u != next; u = u->prev)
            if (u->kind == TURN_TOOL && u->prev == keep)
                keep = u;
    }
    trim_to(st, r, keep);
    if (r->last == NULL) {
        note(st, r->id, STR("that message is no longer in the conversation, so there is nothing to answer"));
        return;
    }
    r->rounds = 0;
    r->repeats = 0;
    r->retried = false;
    note(st, r->id, STR("writing the last reply again"));
    call_model(st, r);
}

static void on_end_run(step *st, const message *m)
{
    core_state *s = st->s;
    emit(st, EFFECT_DELETE_SAVED, m->run);
    run *r = find_run(s, m->run);
    if (r == NULL)
        return;
    if (r->phase != RUN_IDLE)
        stop_run(st, r);
    size_t i = (size_t)(r - s->runs);
    for (; i + 1 < s->nruns; i++)
        s->runs[i] = s->runs[i + 1];
    s->nruns--;
    if (s->model == MODEL_READY)
        emit(st, EFFECT_CLEAR_CACHE, m->run)->slot = 0;
}

static void settle_sampling(core_state *s)
{
    const sampling defaults = { SAMPLE_ALL, 0.8, 0.95, 40, 0.05, 0.0 };
    const profile *p = &s->profile;
    const model_entry *m = &s->models[s->plan.index];
    const registry_entry *known = registry_find(s->registry, s->nregistry, &m->identity);
    sampling listed = known != NULL ? known->sampling : (sampling){ 0 };
    sampling base = layer(defaults, m->sampling);
    s->sampling = layer(layer(layer(base, listed), m->sampling_local), p->sampling);
    if (known != NULL)
        listed = layer(listed, known->sampling_thinking);
    s->sampling_thinking = layer(layer(layer(base, listed), layer(m->sampling_local, m->sampling_local_thinking)),
                                 layer(p->sampling, p->sampling_thinking));
}

static void plan_and_load(step *st)
{
    core_state *s = st->s;
    if (!s->have_hardware || !s->have_inventory)
        return;
    if (!plan_model(&s->hw, s->models, s->nmodels, s->failed, s->profile.context, &s->plan)) {
        s->model = MODEL_FAILED;
        show(st, (str){ NULL, 0 }, SHOW_ERROR, STR("no installed model can be loaded on this device"));
        return;
    }
    s->model = MODEL_LOADING;
    s->load_effect = new_id(st);
    effect *e = emit(st, EFFECT_LOAD_MODEL, (str){ NULL, 0 });
    e->id = s->load_effect;
    e->plan = s->plan;
    show(st, (str){ NULL, 0 }, SHOW_LOADING, s->plan.name);
}

static void on_start(step *st)
{
    core_state *s = st->s;
    if (s->model != MODEL_NONE) {
        show(st, (str){ NULL, 0 }, SHOW_ERROR, STR("already started"));
        return;
    }
    s->model = MODEL_PROBING;
    s->probe_effect = new_id(st);
    effect *e = emit(st, EFFECT_PROBE_HARDWARE, (str){ NULL, 0 });
    e->id = s->probe_effect;
}

static void on_hardware(step *st, const message *m)
{
    core_state *s = st->s;
    if (s->model != MODEL_PROBING || m->re != s->probe_effect)
        return;
    s->hw = m->hw;
    s->have_hardware = true;
    plan_and_load(st);
}

static void on_inventory(step *st, const message *m)
{
    core_state *s = st->s;
    if (s->model != MODEL_PROBING || m->re != s->probe_effect)
        return;
    size_t n = m->nmodels;
    model_entry *models = n ? keep_alloc(st, n, sizeof *models) : NULL;
    bool *failed = n ? keep_alloc(st, n, sizeof *failed) : NULL;
    if (n && (models == NULL || failed == NULL))
        return;
    for (size_t i = 0; i < n; i++) {
        models[i] = m->models[i];
        models[i].name = keep(st, m->models[i].name);
        models[i].path = keep(st, m->models[i].path);
        models[i].identity.basename = keep(st, m->models[i].identity.basename);
        models[i].identity.size_label = keep(st, m->models[i].identity.size_label);
        models[i].identity.finetune = keep(st, m->models[i].identity.finetune);
        failed[i] = false;
    }
    s->models = models;
    s->nmodels = n;
    s->failed = failed;
    s->have_inventory = true;
    plan_and_load(st);
}

static void on_registry(step *st, const message *m)
{
    core_state *s = st->s;
    size_t n = m->nregistry;
    registry_entry *at = n ? keep_alloc(st, n, sizeof *at) : NULL;
    if (n && at == NULL)
        return;
    for (size_t i = 0; i < n; i++) {
        at[i] = m->registry[i];
        at[i].identity.basename = keep(st, m->registry[i].identity.basename);
        at[i].identity.size_label = keep(st, m->registry[i].identity.size_label);
        at[i].identity.finetune = keep(st, m->registry[i].identity.finetune);
    }
    s->registry = at;
    s->nregistry = n;
    if (s->model == MODEL_READY)
        settle_sampling(s);
}

static void on_model_loaded(step *st, const message *m)
{
    core_state *s = st->s;
    if (s->model != MODEL_LOADING || m->re != s->load_effect)
        return;
    s->model = MODEL_READY;
    s->scale = 0;
    settle_sampling(s);
    show(st, (str){ NULL, 0 }, SHOW_READY, s->plan.name);
}

static void on_model_failed(step *st, const message *m)
{
    core_state *s = st->s;
    if (m->run.n) {
        run *r = find_run(s, m->run);
        if (r != NULL && r->phase == RUN_SUMMARIZING && m->re == r->summary_effect) {
            summary_dropped(st, r, m->reason.n ? m->reason : STR("the model failed"));
            return;
        }
        if (r != NULL && r->phase == RUN_WAITING_MODEL && m->re == r->model_effect) {
            measured(s, r, m);
            if (m->too_long && !r->retried) {
                r->retried = true;
                r->shrink = true;
                if (m->prompt_tokens <= 0)
                    s->scale = clamped_scale((s->scale > 0 ? s->scale : SCALE_ONE) * 3 / 2);
                call_model(st, r);
                return;
            }
            placeholder(st, r, STR("(this reply failed)"));
            end_turn(st, r, said(st, STR("the model failed: "), m->reason));
        }
        return;
    }
    if (s->model != MODEL_LOADING || m->re != s->load_effect)
        return;
    bool *failed = keep_alloc(st, s->nmodels, sizeof *failed);
    if (failed == NULL)
        return;
    for (size_t i = 0; i < s->nmodels; i++)
        failed[i] = s->failed[i];
    failed[s->plan.index] = true;
    s->failed = failed;
    str why = said(st, said(st, STR("could not load "), s->plan.name), STR(": "));
    show(st, (str){ NULL, 0 }, SHOW_ERROR, said(st, why, m->reason));
    plan_and_load(st);
}

static const run *find_run_in(const core_state *s, str id)
{
    for (size_t i = 0; i < s->nruns; i++)
        if (str_eq(s->runs[i].id, id))
            return &s->runs[i];
    return NULL;
}

static void save_new_turns(step *st, const core_state *before)
{
    for (size_t i = 0; i < st->s->nruns; i++) {
        const run *r = &st->s->runs[i];
        const run *old = find_run_in(before, r->id);
        const turn *stop = old != NULL ? old->last : NULL;
        if (st->restored_run.p != NULL && str_eq(r->id, st->restored_run))
            stop = st->restored_last;
        if (st->trimmed_run.p != NULL && str_eq(r->id, st->trimmed_run))
            stop = st->trimmed_last;
        size_t n = 0;
        for (const turn *t = r->last; t != NULL && t != stop; t = t->prev)
            n++;
        if (n == 0)
            continue;
        const turn **list = arena_alloc(st->mem.scratch, n * sizeof *list);
        if (list == NULL) {
            st->failed = true;
            return;
        }
        size_t k = n;
        for (const turn *t = r->last; k > 0; t = t->prev)
            list[--k] = t;
        for (k = 0; k < n; k++)
            emit(st, EFFECT_SAVE_TURN, r->id)->last = list[k];
    }
}

void core_init(core_state *state, const profile *p)
{
    *state = (core_state){ .profile = *p, .memory = -1 };
}

bool core_update(const core_state *state, const message *m, core_memory mem, core_state *out, effects *fx)
{
    *out = *state;
    fx->n = 0;
    step st = { .s = out, .mem = mem, .fx = fx };
    if (m->now > out->now)
        out->now = m->now;
    emit(&st, EFFECT_APPEND_LOG, (str){ NULL, 0 })->logged = m->logged;
    switch (m->kind) {
    case MSG_START: on_start(&st); break;
    case MSG_HARDWARE: on_hardware(&st, m); break;
    case MSG_INVENTORY: on_inventory(&st, m); break;
    case MSG_MODEL_LOADED: on_model_loaded(&st, m); break;
    case MSG_MODEL_FAILED: on_model_failed(&st, m); break;
    case MSG_USER_SAID: on_user_said(&st, m); break;
    case MSG_MODEL_REPLIED: on_model_replied(&st, m); break;
    case MSG_TOOL_FINISHED: on_tool_finished(&st, m); break;
    case MSG_STOP: on_stop(&st, m); break;
    case MSG_REGISTRY: on_registry(&st, m); break;
    case MSG_END_RUN: on_end_run(&st, m); break;
    case MSG_MEMORY: on_memory(&st, m); break;
    case MSG_FORGET: on_forget(&st, m); break;
    case MSG_REMEMBER: on_remember(&st, m); break;
    case MSG_RETRY: on_retry(&st, m); break;
    case MSG_UNDO: on_undo(&st, m); break;
    case MSG_SETTINGS: on_settings(&st, m); break;
    case MSG_TOOLS: on_tools(&st, m); break;
    case MSG_COMPACT: on_compact(&st, m); break;
    case MSG_RECALL: on_recall(&st, m); break;
    case MSG_RESTORE: on_restore(&st, m); break;
    case MSG_FEEDBACK: break;
    }
    if (!st.failed)
        save_new_turns(&st, state);
    return !st.failed;
}
